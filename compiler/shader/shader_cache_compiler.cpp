#include "compiler/shader/shader_cache_compiler.h"

#include "compiler/driver/process_runner.h"
#include "compiler/shader/shader_lowerer.h"
#include "compiler/util/sha256.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <set>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    bool isHorizSpace(char c) noexcept {
      return c == ' ' || c == '\t';
    }

    std::string makeUniqueSuffix() {
      static std::atomic<uint64_t> counter{0};
      const uint64_t seq = counter.fetch_add(1u, std::memory_order_relaxed);
      const uint64_t ns = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
#if defined(_WIN32)
      const uint64_t pid = static_cast<uint64_t>(_getpid());
#else
      const uint64_t pid = static_cast<uint64_t>(getpid());
#endif
      const std::string seed = std::to_string(pid) + "-" + std::to_string(ns) + "-" + std::to_string(seq);
      return sha256Hex(seed).substr(0u, 16u);
    }

    fs::path normalizeRealPath(const fs::path& p) {
      std::error_code ec;
      fs::path rp = fs::weakly_canonical(p, ec);
      if (ec) {
        ec.clear();
        rp = fs::absolute(p, ec).lexically_normal();
        if (ec) {
          return p;
        }
      }
      return rp;
    }

    fs::path normalizeAbsPath(const fs::path& p) {
      std::error_code ec;
      fs::path ap = fs::absolute(p, ec).lexically_normal();
      if (ec) {
        return p;
      }
      return ap;
    }

    std::string joinSemicolon(const std::vector<std::string>& items) {
      std::string out;
      for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0u) {
          out.push_back(';');
        }
        out.append(items[i]);
      }
      return out;
    }

    bool parseAnyInclude(std::string_view line, std::string_view& out_inc, bool& out_angle) {
      std::size_t i = 0;
      while (i < line.size() && isHorizSpace(line[i])) {
        ++i;
      }
      if (i >= line.size() || line[i] != '#') {
        return false;
      }
      ++i;
      while (i < line.size() && isHorizSpace(line[i])) {
        ++i;
      }
      if (line.substr(i, 7u) != "include") {
        return false;
      }
      i += 7u;
      while (i < line.size() && isHorizSpace(line[i])) {
        ++i;
      }
      if (i >= line.size() || (line[i] != '"' && line[i] != '<')) {
        return false;
      }
      out_angle = (line[i] == '<');
      const char close_ch = out_angle ? '>' : '"';
      ++i;
      const std::size_t start = i;
      while (i < line.size() && line[i] != close_ch && line[i] != '"' && line[i] != '>') {
        ++i;
      }
      if (i == start || i >= line.size() || line[i] != close_ch) {
        return false;
      }
      out_inc = line.substr(start, i - start);
      return true;
    }

    std::vector<fs::path> collectTransitiveIncludes(const fs::path& shader_abs,
                                                    const std::vector<fs::path>& norm_inc_dirs) {
      std::set<std::string> visited;
      std::deque<fs::path> queue;
      std::vector<fs::path> found;

      visited.insert(shader_abs.generic_string());
      queue.push_back(shader_abs);

      std::error_code ec;
      while (!queue.empty()) {
        const fs::path cur = std::move(queue.front());
        queue.pop_front();
        if (!fs::exists(cur, ec) || ec) {
          ec.clear();
          continue;
        }
        std::string text;
        if (!readTextFile(cur, text, nullptr)) {
          continue;
        }
        const fs::path cur_dir = cur.parent_path();

        std::size_t pos = 0;
        while (pos < text.size()) {
          std::size_t nl = text.find('\n', pos);
          if (nl == std::string::npos) {
            nl = text.size();
          }
          std::string_view line(text.data() + pos, nl - pos);
          if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1u);
          }
          pos = nl + 1u;

          std::string_view inc_rel;
          bool is_angle = false;
          if (!parseAnyInclude(line, inc_rel, is_angle)) {
            continue;
          }

          fs::path resolved;
          auto tryResolve = [&](const fs::path& dir) -> bool {
            const fs::path cand = dir / inc_rel;
            std::error_code rec;
            if (fs::exists(cand, rec) && !rec) {
              resolved = normalizeRealPath(cand);
              return true;
            }
            return false;
          };

          if (is_angle) {
            for (const auto& dir : norm_inc_dirs) {
              if (tryResolve(dir)) {
                break;
              }
            }
            if (resolved.empty()) {
              tryResolve(cur_dir);
            }
          } else {
            if (!tryResolve(cur_dir)) {
              for (const auto& dir : norm_inc_dirs) {
                if (tryResolve(dir)) {
                  break;
                }
              }
            }
          }

          if (!resolved.empty()) {
            const std::string key = resolved.generic_string();
            if (visited.insert(key).second) {
              found.push_back(resolved);
              queue.push_back(resolved);
            }
          }
        }
      }

      std::sort(found.begin(), found.end(),
                [](const fs::path& a, const fs::path& b) { return a.generic_string() < b.generic_string(); });
      return found;
    }

    struct ScopedRemoveFile {
      fs::path path;
      ~ScopedRemoveFile() {
        if (!path.empty()) {
          std::error_code ec;
          fs::remove(path, ec);
        }
      }
    };

    std::vector<std::string> stripOutputArg(const std::vector<std::string>& args) {
      std::vector<std::string> out;
      out.reserve(args.size());
      for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "-o") {
          if (i + 1u < args.size()) {
            ++i;
          }
          continue;
        }
        out.push_back(args[i]);
      }
      return out;
    }

    std::vector<std::string> replaceInputFileArg(const std::vector<std::string>& args,
                                                 const fs::path& orig_input,
                                                 const fs::path& lowered_input) {
      const std::string orig_norm = normalizeAbsPath(orig_input).generic_string();
      std::vector<std::string> out;
      out.reserve(args.size());
      for (std::size_t i = 0; i < args.size(); ++i) {
        out.push_back(args[i]);
        if ((args[i] == "-f" || args[i] == "--file") && i + 1u < args.size()) {
          const std::string next_norm = normalizeAbsPath(fs::path(args[i + 1u])).generic_string();
          if (next_norm == orig_norm || args[i + 1u] == orig_input.string()) {
            out.push_back(lowered_input.string());
          } else {
            out.push_back(args[i + 1u]);
          }
          ++i;
        }
      }
      return out;
    }

  }  // namespace

  bool compileShaderCached(const ShaderCompileOptions& opts, std::string* err, bool* out_cache_hit) {
    if (out_cache_hit != nullptr) {
      *out_cache_hit = false;
    }
    if (opts.shaderc.empty() || opts.input.empty() || opts.output.empty()) {
      if (err) {
        *err = "Reflet: shaderc, input, and output are required for shader compile.";
      }
      return false;
    }

    const fs::path shader_abs = normalizeRealPath(opts.input);
    std::vector<fs::path> norm_inc_dirs;
    std::vector<std::string> norm_inc_strings;
    for (const auto& dir : opts.include_dirs) {
      if (dir.empty()) {
        continue;
      }
      const fs::path abs_dir = normalizeAbsPath(dir);
      norm_inc_dirs.push_back(abs_dir);
      norm_inc_strings.push_back(abs_dir.generic_string());
    }

    std::string key_input = "v2\n";
    key_input.append("args=" + joinSemicolon(opts.shaderc_args) + "\n");
    key_input.append("incdirs=" + joinSemicolon(norm_inc_strings) + "\n");

    std::error_code ec;
    if (!opts.shaderc_hash.empty()) {
      key_input.append("shaderc_sha256=" + opts.shaderc_hash + "\n");
    } else if (fs::exists(opts.shaderc, ec) && !ec) {
      std::string sc_hash;
      if (!sha256File(opts.shaderc, sc_hash, err)) {
        return false;
      }
      key_input.append("shaderc_sha256=" + sc_hash + "\n");
    }

    std::string src_hash;
    if (!sha256File(opts.input, src_hash, err)) {
      return false;
    }
    key_input.append("src=" + src_hash + "\n");

    if (!opts.varying_def.empty() && fs::exists(opts.varying_def, ec) && !ec) {
      std::string var_hash;
      if (!sha256File(opts.varying_def, var_hash, err)) {
        return false;
      }
      key_input.append("varying=" + var_hash + "\n");
    }

    const auto includes = collectTransitiveIncludes(shader_abs, norm_inc_dirs);
    for (const auto& inc : includes) {
      std::string inc_hash;
      if (!sha256File(inc, inc_hash, err)) {
        return false;
      }
      key_input.append("inc:" + inc.generic_string() + "=" + inc_hash + "\n");
    }

    std::string effective_stage;
    if (opts.auto_lower) {
      effective_stage = opts.stage.empty() ? std::string(inferShaderStage(opts.input)) : opts.stage;
      if (effective_stage != "vs" && effective_stage != "fs" && effective_stage != "cs") {
        if (err) {
          *err = "Reflet: Unknown stage '" + effective_stage + "' for --auto-lower (expected vs, fs, or cs)";
        }
        return false;
      }
      key_input.append("auto_lower=" + effective_stage + "\n");
    }

    bool use_cache = !opts.cache_dir.empty();
    const fs::path out_dir = opts.output.parent_path();
    if (!out_dir.empty()) {
      fs::create_directories(out_dir, ec);
      if (ec) {
        if (err) {
          *err = "Reflet: Failed to create output directory '" + out_dir.string() + "': " + ec.message();
        }
        return false;
      }
    }

    ScopedRemoveFile lowered_cleanup;
    std::vector<std::string> effective_args = opts.shaderc_args;
    auto ensureLowered = [&]() -> bool {
      if (!opts.auto_lower || !lowered_cleanup.path.empty()) {
        return true;
      }
      const fs::path work_dir = !opts.cache_dir.empty() ? opts.cache_dir : (out_dir.empty() ? fs::path(".") : out_dir);
      std::error_code mk_ec;
      fs::create_directories(work_dir, mk_ec);
      lowered_cleanup.path = work_dir / (".lowered." + makeUniqueSuffix() + ".sc");
      if (!lowerShaderFile(opts.input, lowered_cleanup.path, effective_stage, norm_inc_dirs, err)) {
        return false;
      }
      effective_args = replaceInputFileArg(opts.shaderc_args, opts.input, lowered_cleanup.path);
      return true;
    };

    if (use_cache && opts.preprocess) {
      if (opts.auto_lower && !ensureLowered()) {
        return false;
      }
      fs::create_directories(opts.cache_dir, ec);
      const fs::path preproc_tmp = opts.cache_dir / (".pp." + makeUniqueSuffix() + ".tmp");
      ScopedRemoveFile pp_cleanup{preproc_tmp};

      std::vector<std::string> pp_argv;
      pp_argv.push_back(opts.shaderc.string());
      auto stripped = stripOutputArg(effective_args);
      pp_argv.insert(pp_argv.end(), stripped.begin(), stripped.end());
      pp_argv.push_back("--preprocess");
      pp_argv.push_back("-o");
      pp_argv.push_back(preproc_tmp.string());

      const ProcessResult pp_res = runProcess(pp_argv, true);
      if (pp_res.launch_error.empty() && pp_res.exit_code == 0 && fs::exists(preproc_tmp, ec) && !ec) {
        std::string pp_hash;
        if (sha256File(preproc_tmp, pp_hash, nullptr)) {
          key_input.append("preproc=" + pp_hash + "\n");
        } else {
          use_cache = false;
        }
      } else {
        // Bypass cache on preprocess failure so the real shaderc invocation emits the exact error.
        use_cache = false;
      }
    }

    std::string cache_key;
    fs::path cache_file;
    if (use_cache) {
      cache_key = sha256Hex(key_input);
      cache_file = opts.cache_dir / (cache_key + ".bin");
      if (fs::exists(cache_file, ec) && !ec) {
        const uintmax_t cf_size = fs::file_size(cache_file, ec);
        if (!ec && cf_size > 0u) {
          if (copyFileIfDifferent(cache_file, opts.output, nullptr)) {
            if (out_cache_hit != nullptr) {
              *out_cache_hit = true;
            }
            return true;
          }
        } else {
          fs::remove(cache_file, ec);
        }
      }
    }

    if (opts.auto_lower && !ensureLowered()) {
      return false;
    }

    std::vector<std::string> argv;
    argv.push_back(opts.shaderc.string());
    argv.insert(argv.end(), effective_args.begin(), effective_args.end());
    argv.push_back("-o");
    argv.push_back(opts.output.string());

    const ProcessResult res = runProcess(argv, true);
    if (!res.launch_error.empty() || res.exit_code != 0) {
      if (!res.stdout_text.empty()) {
        std::fwrite(res.stdout_text.data(), 1u, res.stdout_text.size(), stdout);
        if (res.stdout_text.back() != '\n') {
          std::fputc('\n', stdout);
        }
      }
      if (!res.stderr_text.empty()) {
        std::fwrite(res.stderr_text.data(), 1u, res.stderr_text.size(), stderr);
        if (res.stderr_text.back() != '\n') {
          std::fputc('\n', stderr);
        }
      }
      fs::remove(opts.output, ec);
      if (err) {
        if (!res.launch_error.empty()) {
          *err = "Reflet: shaderc failed to launch: " + res.launch_error;
        } else {
          *err = "Reflet: shaderc failed (" + std::to_string(res.exit_code) + ") for '" + opts.input.string() + "'";
        }
      }
      return false;
    }

    if (use_cache && fs::exists(opts.output, ec) && !ec) {
      const uintmax_t out_size = fs::file_size(opts.output, ec);
      if (!ec && out_size > 0u) {
        fs::create_directories(opts.cache_dir, ec);
        const fs::path tmp_file = opts.cache_dir / ("." + cache_key + "." + makeUniqueSuffix() + ".tmp");
        std::error_code io_ec;
        fs::copy_file(opts.output, tmp_file, fs::copy_options::overwrite_existing, io_ec);
        if (!io_ec) {
          fs::rename(tmp_file, cache_file, io_ec);
          if (io_ec) {
            fs::remove(tmp_file, io_ec);
          }
        } else {
          fs::remove(tmp_file, io_ec);
        }
      }
    }

    return true;
  }

}  // namespace reflet::compiler
