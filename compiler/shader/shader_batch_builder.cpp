#include "compiler/shader/shader_batch_builder.h"

#include "compiler/shader/shader_cache_compiler.h"
#include "compiler/shader/shader_codegen.h"
#include "compiler/shader/shader_lowerer.h"
#include "compiler/util/fs_util.h"
#include "compiler/util/schema_registry.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <fpak/hash.hpp>
#include <fpak/lz4_block.hpp>
#include <mutex>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    struct BatchTarget {
      std::string stage;       // vs | fs | cs
      std::string clean_name;  // stripped C identifier
      std::string orig_base;   // file stem
      std::string backend;     // Vulkan | Direct3D | OpenGL | OpenGLES | Metal | NONE
      std::string tier;        // Baseline | Standard | Modern | NONE
      fs::path source_file;
      fs::path varying_def;
      fs::path output_bin;
      std::vector<std::string> shaderc_args;
      std::string defines;
      bool emit_cpp_unit{false};
      fs::path embed_cpp_out;
      bool embed_into_registry{true};
    };

    struct BatchResult {
      bool ok{false};
      bool cache_hit{false};
      std::string error;
      fs::path final_bin;
      uint32_t raw_size{0u};
      uint32_t stored_size{0u};
      uint32_t uncompressed_size{0u};  // > 0 when LZ4 compressed
      std::string codec{"none"};
    };

    std::string escapeDepfilePath(const fs::path& p) {
      std::string s = pathToGenericUtf8(p);
      std::string out;
      out.reserve(s.size() + 8u);
      for (const char c : s) {
        if (c == ' ' || c == '#') {
          out.push_back('\\');
        }
        out.push_back(c);
      }
      return out;
    }

    void collectIncludesForDepfile(const fs::path& root_file,
                                   const std::vector<fs::path>& inc_dirs,
                                   std::set<std::string>& out_deps) {
      std::set<std::string> visited;
      std::deque<fs::path> queue;
      std::error_code ec;
      const fs::path root_abs = fs::weakly_canonical(root_file, ec);
      const fs::path start = ec ? root_file : root_abs;
      visited.insert(pathToGenericUtf8(start));
      out_deps.insert(pathToGenericUtf8(start));
      queue.push_back(start);

      while (!queue.empty()) {
        const fs::path cur = std::move(queue.front());
        queue.pop_front();
        std::string text;
        if (!readTextFile(cur, text, nullptr)) {
          continue;
        }
        std::size_t pos = 0u;
        while (pos < text.size()) {
          std::size_t nl = text.find('\n', pos);
          const bool has_nl = (nl != std::string::npos);
          const std::size_t end = has_nl ? nl : text.size();
          std::string_view line(text.data() + pos, end - pos);
          pos = has_nl ? (nl + 1u) : text.size();

          std::size_t i = 0u;
          while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
          }
          if (i >= line.size() || line[i] != '#') {
            continue;
          }
          ++i;
          while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
          }
          if (line.substr(i, 7u) != "include") {
            continue;
          }
          i += 7u;
          while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
          }
          if (i >= line.size() || (line[i] != '"' && line[i] != '<')) {
            continue;
          }
          const char close_ch = (line[i] == '<') ? '>' : '"';
          ++i;
          const std::size_t start_inc = i;
          while (i < line.size() && line[i] != close_ch) {
            ++i;
          }
          if (i == start_inc || i >= line.size()) {
            continue;
          }
          const std::string_view inc_rel = line.substr(start_inc, i - start_inc);
          const fs::path rel_parent = cur.parent_path() / fs::path(inc_rel);
          std::error_code fec;
          if (fs::is_regular_file(rel_parent, fec) && !fec) {
            const fs::path resolved = fs::weakly_canonical(rel_parent, fec);
            const std::string key = pathToGenericUtf8(fec ? rel_parent : resolved);
            if (visited.insert(key).second) {
              out_deps.insert(key);
              queue.push_back(fec ? rel_parent : resolved);
            }
            continue;
          }
          for (const auto& dir : inc_dirs) {
            const fs::path cand = dir / fs::path(inc_rel);
            fec.clear();
            if (fs::is_regular_file(cand, fec) && !fec) {
              const fs::path resolved = fs::weakly_canonical(cand, fec);
              const std::string key = pathToGenericUtf8(fec ? cand : resolved);
              if (visited.insert(key).second) {
                out_deps.insert(key);
                queue.push_back(fec ? cand : resolved);
              }
              break;
            }
          }
        }
      }
    }

    std::string formatIdHex(uint64_t id) {
      char buf[24];
      std::snprintf(buf, sizeof(buf), "0x%016llxULL", static_cast<unsigned long long>(id));
      return std::string(buf);
    }

  }  // namespace

  bool buildShaderBatch(const ShaderBatchBuildOptions& opts, std::string* err) {
    const auto t0 = std::chrono::steady_clock::now();

    std::string manifest_text;
    if (!readTextFile(opts.manifest_json, manifest_text, err)) {
      return false;
    }

    nlohmann::json spec = nlohmann::json::parse(manifest_text, nullptr, false);
    if (spec.is_discarded() || !spec.is_object()) {
      if (err) {
        *err = "refletc shader build: invalid JSON manifest '" + pathToUtf8(opts.manifest_json) + "'";
      }
      return false;
    }

    const std::string library = spec.value("library", std::string("shaders"));
    const std::string var_namespace = spec.value("namespace", std::string("reflet::shaders"));
    const std::string legacy_namespace = spec.value("legacy_namespace", std::string());
    const std::string strip_prefix = spec.value("strip_prefix", std::string());
    const std::string include_name = spec.value("include_name", std::string("reflet_shaders.h"));
    const std::string api_label = spec.value("api_label", std::string("GPU"));
    const std::string tier_label = spec.value("tier_label", std::string("Auto"));
    const std::string quality_label = spec.value("quality_label", std::string("Auto"));
    const std::string keepsync_status = spec.value("keepsync_status", std::string("OFF"));
    const std::string compression = toLowerAscii(spec.value("compression", std::string("none")));
    const bool use_lz4 = (compression == "lz4");
    const bool use_cpp_embed = spec.value("use_cpp_embed", false);
    const bool strip_names = spec.value("strip_names", false);
    const bool emit_registry = spec.value("emit_registry", true);

    const fs::path shaderc(spec.value("shaderc", std::string()));
    const std::string shaderc_hash = spec.value("shaderc_hash", std::string());
    const fs::path cache_dir(spec.value("cache_dir", std::string()));
    const fs::path lowered_dir(spec.value("lowered_dir", std::string()));
    const fs::path header_path(spec.value("header_path", std::string()));
    const fs::path source_path(spec.value("source_path", std::string()));
    const fs::path manifest_out(spec.value("manifest_out", std::string()));
    const fs::path varying_default(spec.value("varying_def_default", std::string()));

    std::vector<fs::path> include_dirs;
    if (spec.contains("include_dirs") && spec["include_dirs"].is_array()) {
      for (const auto& d : spec["include_dirs"]) {
        if (d.is_string()) {
          include_dirs.emplace_back(d.get<std::string>());
        }
      }
    }

    std::vector<fs::path> all_sources;
    if (spec.contains("sources") && spec["sources"].is_array()) {
      for (const auto& s : spec["sources"]) {
        if (s.is_string()) {
          all_sources.emplace_back(s.get<std::string>());
        }
      }
    }

    std::vector<BatchTarget> targets;
    if (spec.contains("targets") && spec["targets"].is_array()) {
      targets.reserve(spec["targets"].size());
      for (const auto& tj : spec["targets"]) {
        BatchTarget t;
        t.stage = tj.value("stage", std::string());
        t.clean_name = tj.value("clean_name", std::string());
        t.orig_base = tj.value("orig_base", std::string());
        t.backend = tj.value("backend", std::string("NONE"));
        t.tier = tj.value("tier", std::string("NONE"));
        t.source_file = fs::path(tj.value("source", std::string()));
        t.varying_def = tj.contains("varying_def") && !tj["varying_def"].get<std::string>().empty()
                            ? fs::path(tj["varying_def"].get<std::string>())
                            : varying_default;
        t.output_bin = fs::path(tj.value("output", std::string()));
        t.defines = tj.value("defines", std::string());
        t.embed_into_registry = tj.value("embed_into_registry", true);
        if (tj.contains("embed_cpp_out") && !tj["embed_cpp_out"].get<std::string>().empty()) {
          t.emit_cpp_unit = true;
          t.embed_cpp_out = fs::path(tj["embed_cpp_out"].get<std::string>());
        }
        if (tj.contains("args") && tj["args"].is_array()) {
          for (const auto& a : tj["args"]) {
            if (a.is_string()) {
              t.shaderc_args.push_back(a.get<std::string>());
            }
          }
        }
        targets.push_back(std::move(t));
      }
    }

    std::error_code ec;
    if (!lowered_dir.empty()) {
      fs::create_directories(lowered_dir, ec);
    }

    // Deduplicate shader lowering by unique source file stem.
    struct LowerJob {
      fs::path src;
      fs::path dst;
      std::string stage;
    };
    std::vector<LowerJob> lower_jobs;
    std::set<std::string> seen_lower;
    for (const auto& t : targets) {
      if (t.backend == "NONE" || t.source_file.empty()) {
        continue;
      }
      const std::string key = pathToGenericUtf8(t.source_file);
      if (seen_lower.insert(key).second) {
        lower_jobs.push_back({t.source_file, lowered_dir / (t.orig_base + ".sc"), t.stage});
      }
    }

    // Parallel lower pass.
    const unsigned int hw = std::thread::hardware_concurrency();
    const unsigned int num_threads = std::max(1u, opts.jobs > 0u ? opts.jobs : (hw > 0u ? hw : 1u));
    std::atomic<bool> failed{false};
    std::string first_err;
    std::mutex err_mu;

    auto setError = [&](const std::string& msg) {
      failed.store(true, std::memory_order_release);
      std::lock_guard<std::mutex> lock(err_mu);
      if (first_err.empty()) {
        first_err = msg;
      }
    };

    {
      std::atomic<std::size_t> next_idx{0u};
      const unsigned int worker_count =
          std::min<unsigned int>(num_threads, std::max<unsigned int>(1u, static_cast<unsigned int>(lower_jobs.size())));
      std::vector<std::thread> workers;
      workers.reserve(worker_count);
      for (unsigned int w = 0u; w < worker_count; ++w) {
        workers.emplace_back([&]() {
          while (!failed.load(std::memory_order_acquire)) {
            const std::size_t i = next_idx.fetch_add(1u, std::memory_order_relaxed);
            if (i >= lower_jobs.size()) {
              break;
            }
            const auto& job = lower_jobs[i];
            std::string local_err;
            if (!lowerShaderFile(job.src, job.dst, job.stage, include_dirs, &local_err)) {
              setError(local_err.empty() ? ("Failed lowering " + pathToUtf8(job.src)) : local_err);
              break;
            }
            if (opts.verbose) {
              std::printf("  [lower] %s\n", pathToUtf8(job.src.filename()).c_str());
            }
          }
        });
      }
      for (auto& th : workers) {
        th.join();
      }
    }

    if (failed.load()) {
      if (err) {
        *err = first_err;
      }
      return false;
    }

    // Parallel compile (+ optional LZ4 compression + optional single-file cpp embed) pass.
    std::vector<BatchResult> results(targets.size());
    std::atomic<std::size_t> cached_count{0u};
    std::atomic<std::size_t> compiled_count{0u};
    std::atomic<std::size_t> total_raw_bytes{0u};
    std::atomic<std::size_t> total_stored_bytes{0u};
    {
      std::atomic<std::size_t> next_idx{0u};
      const unsigned int worker_count =
          std::min<unsigned int>(num_threads, std::max<unsigned int>(1u, static_cast<unsigned int>(targets.size())));
      std::vector<std::thread> workers;
      workers.reserve(worker_count);
      for (unsigned int w = 0u; w < worker_count; ++w) {
        workers.emplace_back([&]() {
          while (!failed.load(std::memory_order_acquire)) {
            const std::size_t i = next_idx.fetch_add(1u, std::memory_order_relaxed);
            if (i >= targets.size()) {
              break;
            }
            const auto& t = targets[i];
            auto& r = results[i];
            if (t.backend == "NONE" || t.tier == "NONE") {
              r.ok = true;
              continue;
            }

            const fs::path lowered_sc = lowered_dir / (t.orig_base + ".sc");
            ShaderCompileOptions copts;
            copts.shaderc = shaderc;
            copts.input = lowered_sc;
            copts.output = t.output_bin;
            copts.cache_dir = cache_dir;
            if (t.stage != "cs") {
              copts.varying_def = t.varying_def;
            }
            copts.shaderc_hash = shaderc_hash;
            copts.include_dirs = include_dirs;
            copts.preprocess = !cache_dir.empty();
            copts.shaderc_args = t.shaderc_args;
            if (!t.defines.empty()) {
              copts.shaderc_args.emplace_back("--define");
              copts.shaderc_args.push_back(t.defines);
            }

            bool hit = false;
            std::string local_err;
            if (!compileShaderCached(copts, &local_err, &hit)) {
              r.error = local_err.empty() ? ("Failed compiling " + pathToUtf8(t.output_bin.filename())) : local_err;
              setError(r.error);
              break;
            }
            if (hit) {
              cached_count.fetch_add(1u, std::memory_order_relaxed);
            } else {
              compiled_count.fetch_add(1u, std::memory_order_relaxed);
            }
            if (opts.verbose) {
              std::printf("  [%s] %s (%s/%s)\n", hit ? "cache" : "compile", pathToUtf8(t.output_bin.filename()).c_str(),
                          t.backend.c_str(), t.tier.c_str());
            }

            r.final_bin = t.output_bin;
            std::vector<uint8_t> raw_bytes;
            if (readFileBytes(t.output_bin, raw_bytes, &local_err)) {
              r.raw_size = static_cast<uint32_t>(raw_bytes.size());
              r.stored_size = r.raw_size;
              if (use_lz4 && raw_bytes.size() >= 32u) {
                std::vector<uint8_t> compressed;
                if (fpak::lz4::compressBlockHC(raw_bytes, compressed) &&
                    compressed.size() < (raw_bytes.size() * 95u) / 100u) {
                  const fs::path lz4_path = t.output_bin.string() + ".lz4";
                  if (!writeFileIfChangedBytes(lz4_path, compressed, &local_err)) {
                    setError(local_err);
                    break;
                  }
                  r.final_bin = lz4_path;
                  r.stored_size = static_cast<uint32_t>(compressed.size());
                  r.uncompressed_size = r.raw_size;
                  r.codec = "lz4";
                }
              }
              total_raw_bytes.fetch_add(r.raw_size, std::memory_order_relaxed);
              total_stored_bytes.fetch_add(r.stored_size, std::memory_order_relaxed);
            }

            if (t.emit_cpp_unit) {
              if (!embedShaderFile(r.final_bin, t.embed_cpp_out, var_namespace, &local_err)) {
                setError(local_err);
                break;
              }
            }
            r.ok = true;
          }
        });
      }
      for (auto& th : workers) {
        th.join();
      }
    }

    if (failed.load()) {
      if (err) {
        *err = first_err;
      }
      return false;
    }

    // Generate typed C++ ShaderModule registry when requested.
    if (emit_registry && !header_path.empty() && !source_path.empty()) {
      const fs::path gen_dir = source_path.parent_path();
      std::error_code mk_ec;
      fs::create_directories(gen_dir, mk_ec);
      const fs::path reg_manifest = gen_dir / "shader_manifest.txt";
      const fs::path reg_sources = gen_dir / "shader_sources.txt";

      std::ostringstream mstream;
      for (std::size_t i = 0; i < targets.size(); ++i) {
        const auto& t = targets[i];
        if (!t.embed_into_registry) {
          continue;
        }
        const auto& r = results[i];
        mstream << t.stage << '|' << t.clean_name << '|' << t.orig_base << '|' << t.backend << '|' << t.tier << '|'
                << pathToGenericUtf8(r.final_bin) << '|' << r.uncompressed_size << '\n';
      }
      std::ostringstream sstream;
      for (const auto& s : all_sources) {
        sstream << pathToGenericUtf8(s) << '\n';
      }
      if (!writeFileIfChanged(reg_manifest, mstream.str(), err) ||
          !writeFileIfChanged(reg_sources, sstream.str(), err)) {
        return false;
      }

      ShaderGenOptions gopts;
      gopts.header_path = header_path;
      gopts.source_path = source_path;
      gopts.include_name = include_name;
      gopts.manifest_path = reg_manifest;
      gopts.sources_path = reg_sources;
      gopts.var_namespace = var_namespace;
      gopts.strip_prefix = strip_prefix;
      gopts.legacy_namespace = legacy_namespace;
      gopts.use_cpp_embed = use_cpp_embed;
      gopts.strip_names = strip_names;
      gopts.include_dirs = include_dirs;
      if (!generateShaderHeader(gopts, err) || !generateShaderLookup(gopts, err)) {
        return false;
      }
    }

    // Emit external JSON shader manifest outside the binary.
    if (!manifest_out.empty()) {
      nlohmann::json entries = nlohmann::json::array();
      for (std::size_t i = 0; i < targets.size(); ++i) {
        const auto& t = targets[i];
        const auto& r = results[i];
        const std::string logical = t.stage + "_" + t.clean_name + "@" + t.backend + "/" + t.tier;
        entries.push_back({
            {"id", formatIdHex(fpak::fnv1a64(logical))},
            {"kind", t.stage == "cs" ? "compute_shader" : "shader"},
            {"name", t.orig_base},
            {"stage", t.stage},
            {"backend", t.backend},
            {"tier", t.tier},
            {"raw_bytes", r.raw_size},
            {"stored_bytes", r.stored_size},
            {"codec", r.codec},
            {"storage", t.embed_into_registry ? "embedded" : "fpak"},
        });
      }
      nlohmann::json m = {
          {"schema", assetsManifestSchema()},
          {"kind", "shaders"},
          {"library", library},
          {"namespace", var_namespace},
          {"api", api_label},
          {"tier", tier_label},
          {"quality", quality_label},
          {"keepsync", keepsync_status},
          {"compression", use_lz4 ? "lz4" : "none"},
          {"total_raw_bytes", total_raw_bytes.load()},
          {"total_stored_bytes", total_stored_bytes.load()},
          {"entries", std::move(entries)},
      };
      if (!writeFileIfChanged(manifest_out, m.dump(2) + "\n", err)) {
        return false;
      }
    }

    // Emit Ninja-compatible depfile covering all transitive .sh / .sc / varying.def.sc inputs.
    if (!opts.depfile_out.empty()) {
      std::set<std::string> deps;
      for (const auto& t : targets) {
        if (!t.source_file.empty()) {
          collectIncludesForDepfile(t.source_file, include_dirs, deps);
        }
        if (t.stage != "cs" && !t.varying_def.empty()) {
          std::error_code vec;
          if (fs::is_regular_file(t.varying_def, vec) && !vec) {
            deps.insert(pathToGenericUtf8(t.varying_def));
          }
        }
      }
      const fs::path dep_target =
          !header_path.empty() ? header_path : (!manifest_out.empty() ? manifest_out : opts.manifest_json);
      std::ostringstream df;
      df << escapeDepfilePath(dep_target) << ':';
      for (const auto& d : deps) {
        df << " \\\n  " << escapeDepfilePath(fs::path(d));
      }
      df << '\n';
      if (!writeFileIfChanged(opts.depfile_out, df.str(), err)) {
        return false;
      }
    }

    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const std::size_t raw_b = total_raw_bytes.load();
    const std::size_t stored_b = total_stored_bytes.load();

    std::string line;
    if (opts.compact) {
      line = "  refletc: ";
    } else {
      line = "refletc: " + library + " (" + toLowerAscii(api_label) + ", " + toLowerAscii(tier_label) + "): ";
    }
    char counts_buf[64];
    std::snprintf(counts_buf, sizeof(counts_buf), "%zu cached, %zu compiled", cached_count.load(),
                  compiled_count.load());
    line += counts_buf;

    if (use_lz4 && raw_b > 0u) {
      const double pct = 100.0 * static_cast<double>(stored_b) / static_cast<double>(raw_b);
      const double stored_kib = static_cast<double>(stored_b) / 1024.0;
      char lz4_buf[64];
      std::snprintf(lz4_buf, sizeof(lz4_buf), ", lz4 %.0f%% (%.1f KiB)", pct, stored_kib);
      line += lz4_buf;
    }

    if (!keepsync_status.empty() && keepsync_status != "OFF") {
      std::string ks_disp = keepsync_status;
      if (ks_disp.starts_with("ON (") && ks_disp.ends_with(')')) {
        ks_disp = ks_disp.substr(4, ks_disp.size() - 5);
      } else if (ks_disp.starts_with("ON ")) {
        ks_disp = ks_disp.substr(3);
      }
      line += ", keepsync " + toLowerAscii(ks_disp);
    }

    if (!quality_label.empty() && toLowerAscii(quality_label) != "auto") {
      line += ", quality " + toLowerAscii(quality_label);
    }

    char time_buf[32];
    std::snprintf(time_buf, sizeof(time_buf), " (%.2fs)\n", secs);
    line += time_buf;
    std::fputs(line.c_str(), stdout);
    std::fflush(stdout);
    return true;
  }

}  // namespace reflet::compiler
