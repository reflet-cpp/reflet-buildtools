#include "cli/base/cli_context.h"

#include "cli/platform/paths.h"

#include <sstream>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    std::optional<fs::path> walkUpForRoot(fs::path start) noexcept {
      std::error_code ec;
      if (start.empty()) {
        return std::nullopt;
      }
      if (fs::is_regular_file(start, ec) && !ec) {
        start = start.parent_path();
      }
      fs::path cur = start;
      for (int depth = 0; depth < 12; ++depth) {
        if (looksLikeRefletRoot(cur)) {
          return cur;
        }
        const fs::path parent = cur.parent_path();
        if (parent.empty() || parent == cur) {
          break;
        }
        cur = parent;
      }
      return std::nullopt;
    }

    std::optional<fs::path> probeSiblings(const fs::path& base) noexcept {
      if (base.empty()) {
        return std::nullopt;
      }
      std::error_code ec;
      const fs::path abs = fs::weakly_canonical(base, ec);
      const fs::path start = ec ? base : abs;
      const fs::path parent = start.parent_path();
      if (parent.empty()) {
        return std::nullopt;
      }

      std::optional<fs::path> fallback;
      ec.clear();
      for (const auto& entry : fs::directory_iterator(parent, ec)) {
        if (ec) {
          break;
        }
        std::error_code dec;
        if (!entry.is_directory(dec) || dec) {
          continue;
        }
        if (looksLikeRefletRoot(entry.path())) {
          if (entry.path().filename() == "reflet") {
            return entry.path();
          }
          if (!fallback) {
            fallback = entry.path();
          }
        }
      }
      return fallback;
    }

  }  // namespace

  std::optional<std::filesystem::path> CliContext::resolveRefletRoot() const noexcept {
    if (!explicit_reflet_root.empty()) {
      const fs::path p(explicit_reflet_root);
      if (looksLikeRefletRoot(p)) {
        std::error_code ec;
        const fs::path canon = fs::weakly_canonical(p, ec);
        return ec ? p : canon;
      }
      return std::nullopt;
    }

    if (const std::string env_root = getEnvVar("REFLET_ROOT"); !env_root.empty()) {
      const fs::path p(env_root);
      if (looksLikeRefletRoot(p)) {
        return p;
      }
    }

    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (!ec) {
      if (auto found = walkUpForRoot(cwd)) {
        return found;
      }
      if (auto sib = probeSiblings(cwd)) {
        return sib;
      }
    }

    if (const fs::path exe = executablePath(); !exe.empty()) {
      if (auto found = walkUpForRoot(exe)) {
        return found;
      }
      fs::path cur = exe.parent_path();
      for (int i = 0; i < 6 && !cur.empty(); ++i) {
        if (auto sib = probeSiblings(cur)) {
          return sib;
        }
        const fs::path parent = cur.parent_path();
        if (parent == cur) {
          break;
        }
        cur = parent;
      }
    }

    return std::nullopt;
  }

  std::optional<std::filesystem::path> CliContext::findTool(std::string_view name) const noexcept {
    return findExecutable(name, resolveRefletRoot());
  }

  bool loadTomlFile(const std::filesystem::path& path, toml::table& out_table, std::string& err_out) {
    const auto text = readAllText(path);
    if (!text) {
      err_out = "Config file not found or unreadable: " + pathToUtf8(path);
      return false;
    }
    return parseTomlText(*text, out_table, err_out);
  }

  bool parseTomlText(std::string_view text, toml::table& out_table, std::string& err_out) {
    err_out.clear();
    try {
      out_table = toml::parse(text);
      return true;
    } catch (const toml::parse_error& e) {
      std::ostringstream oss;
      oss << e.description() << " (line " << e.source().begin.line << ", column " << e.source().begin.column << ")";
      err_out = oss.str();
      return false;
    }
  }

}  // namespace reflet::cli
