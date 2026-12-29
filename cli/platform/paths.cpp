#include "cli/platform/paths.h"

#include <sago/platform_folders.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#include <vector>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <pwd.h>
#endif
#endif

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

#if defined(_WIN32)
    std::wstring utf8ToWide(std::string_view s) noexcept {
      if (s.empty()) {
        return {};
      }
      const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
      if (needed <= 0) {
        return {};
      }
      std::wstring out(static_cast<std::size_t>(needed), L'\0');
      MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
      return out;
    }

    std::string wideToUtf8(std::wstring_view ws) noexcept {
      if (ws.empty()) {
        return {};
      }
      const int needed =
          WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
      if (needed <= 0) {
        return {};
      }
      std::string out(static_cast<std::size_t>(needed), '\0');
      WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), needed, nullptr, nullptr);
      return out;
    }
#endif

    bool isExecutableFile(const fs::path& p) noexcept {
      std::error_code ec;
      if (!fs::is_regular_file(p, ec) || ec) {
        return false;
      }
#if defined(_WIN32)
      return true;
#else
      return ::access(p.c_str(), X_OK) == 0;
#endif
    }

    std::optional<fs::path> probeCandidateWithExeSuffixes(const fs::path& base) noexcept {
      if (isExecutableFile(base)) {
        return base;
      }
#if defined(_WIN32)
      if (base.extension().empty()) {
        for (const char* ext : {".exe", ".cmd", ".bat"}) {
          fs::path with_ext = base;
          with_ext += ext;
          if (isExecutableFile(with_ext)) {
            return with_ext;
          }
        }
      }
#endif
      return std::nullopt;
    }

    std::FILE* openStdioFile(const fs::path& p, const char* mode) noexcept {
#if defined(_MSC_VER)
      wchar_t wmode[8]{};
      for (std::size_t i = 0; i < 7 && mode[i] != '\0'; ++i) {
        wmode[i] = static_cast<wchar_t>(mode[i]);
      }
      std::FILE* f = nullptr;
      if (_wfopen_s(&f, p.c_str(), wmode) != 0) {
        return nullptr;
      }
      return f;
#elif defined(_WIN32)
      wchar_t wmode[8]{};
      for (std::size_t i = 0; i < 7 && mode[i] != '\0'; ++i) {
        wmode[i] = static_cast<wchar_t>(mode[i]);
      }
      return _wfopen(p.c_str(), wmode);
#else
      return std::fopen(p.c_str(), mode);
#endif
    }

  }  // namespace

  std::string pathToUtf8(const std::filesystem::path& p) noexcept {
#if defined(_WIN32)
    return wideToUtf8(p.native());
#else
    return p.string();
#endif
  }

  std::string pathToGenericUtf8(const std::filesystem::path& p) noexcept {
    std::string s = pathToUtf8(p);
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
  }

  std::string getEnvVar(std::string_view name) noexcept {
    if (name.empty()) {
      return {};
    }
#if defined(_WIN32)
    const std::wstring wname = utf8ToWide(name);
    if (wname.empty()) {
      return {};
    }
    const DWORD len = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
    if (len == 0) {
      return {};
    }
    std::wstring buf(static_cast<std::size_t>(len), L'\0');
    const DWORD written = GetEnvironmentVariableW(wname.c_str(), buf.data(), len);
    if (written == 0) {
      return {};
    }
    buf.resize(static_cast<std::size_t>(written));
    return wideToUtf8(buf);
#else
    const std::string key(name);
    const char* val = std::getenv(key.c_str());
    return val ? std::string(val) : std::string{};
#endif
  }

  std::filesystem::path homeDir() noexcept {
#if defined(_WIN32)
    const std::string profile = getEnvVar("USERPROFILE");
    if (!profile.empty()) {
      return fs::path(utf8ToWide(profile));
    }
    const std::string drive = getEnvVar("HOMEDRIVE");
    const std::string path = getEnvVar("HOMEPATH");
    if (!drive.empty() && !path.empty()) {
      return fs::path(utf8ToWide(drive + path));
    }
    return {};
#else
    const std::string home = getEnvVar("HOME");
    if (!home.empty()) {
      return fs::path(home);
    }
#if !defined(__APPLE__)
    long buf_size = sysconf(_SC_GETPW_R_SIZE_MAX);
    if (buf_size <= 0) {
      buf_size = 16384;
    }
    std::vector<char> buf(static_cast<std::size_t>(buf_size));
    struct passwd pwd{};
    struct passwd* result = nullptr;
    if (getpwuid_r(getuid(), &pwd, buf.data(), buf.size(), &result) == 0 && result && result->pw_dir &&
        result->pw_dir[0] != '\0') {
      return fs::path(result->pw_dir);
    }
#endif
    return {};
#endif
  }

  std::filesystem::path cacheDir() noexcept {
    try {
      const std::string dir = sago::getCacheDir();
      if (!dir.empty()) {
#if defined(_WIN32)
        return fs::path(utf8ToWide(dir));
#else
        return fs::path(dir);
#endif
      }
    } catch (...) {
    }
    const fs::path h = homeDir();
#if defined(_WIN32)
    return h.empty() ? fs::path{} : (h / "AppData" / "Local");
#elif defined(__APPLE__)
    return h.empty() ? fs::path{} : (h / "Library" / "Caches");
#else
    return h.empty() ? fs::path{} : (h / ".cache");
#endif
  }

  namespace {
    std::filesystem::path g_active_reflet_cache_dir;
  }  // namespace

  void setActiveRefletCacheDir(std::filesystem::path dir) noexcept {
    try {
      if (dir.empty()) {
        g_active_reflet_cache_dir.clear();
        return;
      }
      std::error_code ec;
      const fs::path abs = fs::weakly_canonical(dir, ec);
      g_active_reflet_cache_dir = ec ? std::move(dir) : abs;
    } catch (...) {
    }
  }

  void clearActiveRefletCacheDir() noexcept {
    g_active_reflet_cache_dir.clear();
  }

  bool hasActiveRefletCacheDirOverride() noexcept {
    return !g_active_reflet_cache_dir.empty() || !getEnvVar("REFLET_CACHE_DIR").empty();
  }

  std::filesystem::path refletCacheDir() noexcept {
    if (!g_active_reflet_cache_dir.empty()) {
      return g_active_reflet_cache_dir;
    }
    const std::string env = getEnvVar("REFLET_CACHE_DIR");
    if (!env.empty()) {
#if defined(_WIN32)
      return fs::path(utf8ToWide(env));
#else
      return fs::path(env);
#endif
    }
    const fs::path cdir = cacheDir();
    return cdir.empty() ? fs::path{} : (cdir / "reflet");
  }

  void activateProjectCacheFromToml(const std::filesystem::path& project_dir) noexcept {
    if (!g_active_reflet_cache_dir.empty() || !getEnvVar("REFLET_CACHE_DIR").empty()) {
      return;
    }
    try {
      const fs::path toml_path = project_dir / "reflet.toml";
      std::error_code ec;
      if (!fs::is_regular_file(toml_path, ec) || ec) {
        return;
      }
      const auto text = readAllText(toml_path);
      if (!text) {
        return;
      }
      // Lightweight scan so paths.cpp stays decoupled from heavy TOML parsing.
      bool in_toolchain = false;
      bool is_project_storage = false;
      std::string cache_rel = ".reflet";
      std::size_t pos = 0;
      while (pos < text->size()) {
        const std::size_t nl = text->find('\n', pos);
        const std::size_t len = (nl == std::string::npos) ? (text->size() - pos) : (nl - pos);
        std::string_view line = trimView(std::string_view(text->data() + pos, len));
        pos = (nl == std::string::npos) ? text->size() : (nl + 1u);
        if (line.empty() || line.front() == '#') {
          continue;
        }
        if (line.front() == '[' && line.back() == ']') {
          in_toolchain = (trimView(line.substr(1, line.size() - 2)) == "toolchain");
          continue;
        }
        if (!in_toolchain) {
          continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
          continue;
        }
        const std::string_view k = trimView(line.substr(0, eq));
        std::string_view v = trimView(line.substr(eq + 1u));
        if (v.size() >= 2 && ((v.front() == '"' && v.back() == '"') || (v.front() == '\'' && v.back() == '\''))) {
          v = v.substr(1, v.size() - 2);
        }
        if (k == "storage" && toLowerAscii(v) == "project") {
          is_project_storage = true;
        } else if (k == "cache_dir" && !v.empty()) {
          cache_rel.assign(v);
        }
      }
      if (is_project_storage) {
        const fs::path p(cache_rel);
        setActiveRefletCacheDir(p.is_absolute() ? p : (project_dir / p));
      }
    } catch (...) {
    }
  }

  std::filesystem::path configDir() noexcept {
    try {
      const std::string dir = sago::getConfigHome();
      if (!dir.empty()) {
#if defined(_WIN32)
        return fs::path(utf8ToWide(dir));
#else
        return fs::path(dir);
#endif
      }
    } catch (...) {
    }
    const fs::path h = homeDir();
#if defined(_WIN32)
    return h.empty() ? fs::path{} : (h / "AppData" / "Roaming");
#elif defined(__APPLE__)
    return h.empty() ? fs::path{} : (h / "Library" / "Application Support");
#else
    return h.empty() ? fs::path{} : (h / ".config");
#endif
  }

  std::filesystem::path executablePath() noexcept {
#if defined(_WIN32)
    std::wstring buf(MAX_PATH, L'\0');
    for (int attempt = 0; attempt < 4; ++attempt) {
      const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
      if (n == 0) {
        return {};
      }
      if (n < buf.size()) {
        buf.resize(static_cast<std::size_t>(n));
        return fs::path(buf);
      }
      buf.resize(buf.size() * 2u);
    }
    return {};
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size == 0) {
      return {};
    }
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) {
      return {};
    }
    std::error_code ec;
    const fs::path canon = fs::canonical(fs::path(buf.c_str()), ec);
    return ec ? fs::path(buf.c_str()) : canon;
#else
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path{} : exe;
#endif
  }

  bool looksLikeRefletRoot(const std::filesystem::path& dir) noexcept {
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec) || ec) {
      return false;
    }
    const bool has_fpak = fs::is_regular_file(dir / "reflet_base" / "io" / "fpak.h", ec) && !ec;
    ec.clear();
    const bool has_project_cmake = fs::is_regular_file(dir / "CMake" / "RefletProject.cmake", ec) && !ec;
    return has_fpak && has_project_cmake;
  }

  std::optional<std::filesystem::path> findExecutable(
      std::string_view name,
      const std::optional<std::filesystem::path>& reflet_root) noexcept {
    if (name.empty()) {
      return std::nullopt;
    }

    const fs::path name_path(name);
    if (name_path.is_absolute()) {
      return probeCandidateWithExeSuffixes(name_path);
    }

    // 1. <reflet_cache>/bin/<name> and cached SDK/versioned tool installs
    if (const fs::path rcdir = refletCacheDir(); !rcdir.empty()) {
      if (auto found = probeCandidateWithExeSuffixes(rcdir / "bin" / name_path)) {
        return found;
      }
      std::error_code ec;
      const fs::path tools_root = rcdir / "tools";
      if (fs::is_directory(tools_root, ec) && !ec) {
        // Versioned prebuilt layout: <reflet_cache>/tools/<name>/<ver>/<plat>/<name>[.exe]
        const fs::path tool_ver_root = tools_root / name_path;
        std::error_code tec;
        if (fs::is_directory(tool_ver_root, tec) && !tec) {
          const std::string plat = std::string(hostOsName()) + "-" + std::string(hostArchName());
          std::vector<fs::path> ver_dirs;
          for (const auto& entry : fs::directory_iterator(tool_ver_root, tec)) {
            if (tec) {
              break;
            }
            std::error_code dec;
            if (entry.is_directory(dec) && !dec) {
              ver_dirs.push_back(entry.path());
            }
          }
          std::sort(ver_dirs.begin(), ver_dirs.end(), std::greater<>{});
          for (const auto& vdir : ver_dirs) {
            if (auto found = probeCandidateWithExeSuffixes(vdir / plat / name_path)) {
              return found;
            }
          }
        }
        if (name == "gradle") {
          std::vector<fs::path> candidates;
          for (const auto& entry : fs::directory_iterator(tools_root, ec)) {
            if (ec) {
              break;
            }
            const std::string dname = pathToUtf8(entry.path().filename());
            if (dname.starts_with("gradle-")) {
              candidates.push_back(entry.path() / "bin" / "gradle");
            }
          }
          std::sort(candidates.begin(), candidates.end(), std::greater<>{});
          for (const auto& cand : candidates) {
            if (auto found = probeCandidateWithExeSuffixes(cand)) {
              return found;
            }
          }
        } else if (name == "emcc" || name == "em++" || name == "emcmake" || name == "emconfigure") {
          const fs::path em_bin = tools_root / "emsdk" / "upstream" / "emscripten" / name_path;
          if (auto found = probeCandidateWithExeSuffixes(em_bin)) {
            return found;
          }
        }
      }
    }

    // 2. Bundled reflet-buildtools bin/<tool>/<os>/ (relative to executable, reflet_root, or CWD)
    auto probeToolDir = [&](const fs::path& tool_dir) -> std::optional<fs::path> {
      std::error_code ec;
      if (!fs::is_directory(tool_dir, ec) || ec) {
        return std::nullopt;
      }
      const std::array<const char*, 4> os_dirs = {
#if defined(_WIN32)
          "win32", "windows", "x64", "bin"
#elif defined(__APPLE__)
          "macos", "darwin", "osx", "bin"
#else
          "linux", "posix", "x64", "bin"
#endif
      };
      for (const char* sub : os_dirs) {
        if (auto found = probeCandidateWithExeSuffixes(tool_dir / sub / name_path)) {
          return found;
        }
      }
      if (auto found = probeCandidateWithExeSuffixes(tool_dir / name_path)) {
        return found;
      }
      for (const auto& entry : fs::recursive_directory_iterator(tool_dir, ec)) {
        if (ec) {
          break;
        }
        std::error_code fec;
        if (!entry.is_regular_file(fec) || fec) {
          continue;
        }
        const std::string stem = pathToUtf8(entry.path().stem());
        const std::string fname = pathToUtf8(entry.path().filename());
        if ((fname == name || stem == name) && isExecutableFile(entry.path())) {
          return entry.path();
        }
      }
      return std::nullopt;
    };

    if (const fs::path exe = executablePath(); !exe.empty()) {
      fs::path cur = exe.parent_path();
      for (int i = 0; i < 4 && !cur.empty(); ++i) {
        if (auto found = probeToolDir(cur / "bin" / name_path)) {
          return found;
        }
        if (auto found = probeToolDir(cur / name_path)) {
          return found;
        }
        const fs::path parent = cur.parent_path();
        if (parent == cur) {
          break;
        }
        cur = parent;
      }
    }

    auto probeBuildtoolsSiblings = [&](const fs::path& base) -> std::optional<fs::path> {
      if (base.empty() || base.parent_path().empty()) {
        return std::nullopt;
      }
      const fs::path parent = base.parent_path();
      for (const char* sibling : {"reflet-buildtools"}) {
        if (auto found = probeToolDir(parent / sibling / "bin" / name_path)) {
          return found;
        }
      }
      return std::nullopt;
    };

    if (reflet_root) {
      if (auto found = probeBuildtoolsSiblings(*reflet_root)) {
        return found;
      }
    }
    {
      std::error_code ec;
      const fs::path cwd = fs::current_path(ec);
      if (!ec) {
        if (auto found = probeToolDir(cwd / "bin" / name_path)) {
          return found;
        }
        if (auto found = probeBuildtoolsSiblings(cwd)) {
          return found;
        }
      }
    }

    // 3. Sibling/explicit Reflet root build outputs
    auto probeRoot = [&](const fs::path& root) -> std::optional<fs::path> {
      std::error_code ec;
      const fs::path build_root = root / "CMake" / "build";
      if (fs::is_directory(build_root, ec) && !ec) {
        for (const auto& entry : fs::directory_iterator(build_root, ec)) {
          if (ec) {
            break;
          }
          std::error_code dec;
          if (!entry.is_directory(dec) || dec) {
            continue;
          }
          if (auto found = probeCandidateWithExeSuffixes(entry.path() / "bin" / name_path)) {
            return found;
          }
        }
      }
      return std::nullopt;
    };

    if (reflet_root) {
      if (auto found = probeRoot(*reflet_root)) {
        return found;
      }
    }

    // Also probe sibling directories relative to CWD for a Reflet engine root.
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (!ec && !cwd.parent_path().empty()) {
      for (const auto& entry : fs::directory_iterator(cwd.parent_path(), ec)) {
        if (ec) {
          break;
        }
        std::error_code dec;
        if (entry.is_directory(dec) && !dec && looksLikeRefletRoot(entry.path())) {
          if (auto found = probeRoot(entry.path())) {
            return found;
          }
        }
      }
    }

    // 4. PATH
    const std::string path_env = getEnvVar("PATH");
    if (!path_env.empty()) {
#if defined(_WIN32)
      constexpr char kSep = ';';
#else
      constexpr char kSep = ':';
#endif
      std::size_t start = 0;
      while (start <= path_env.size()) {
        const std::size_t sep = path_env.find(kSep, start);
        const std::size_t len = (sep == std::string::npos) ? (path_env.size() - start) : (sep - start);
        if (len > 0) {
          const std::string_view dir_sv(path_env.data() + start, len);
#if defined(_WIN32)
          fs::path dir(utf8ToWide(dir_sv));
#else
          fs::path dir(dir_sv);
#endif
          if (auto found = probeCandidateWithExeSuffixes(dir / name_path)) {
            return found;
          }
        }
        if (sep == std::string::npos) {
          break;
        }
        start = sep + 1;
      }
    }

    // 4. Standard Unix prefixes
#if !defined(_WIN32)
    for (const char* prefix : {"/usr/bin", "/usr/local/bin", "/opt/homebrew/bin"}) {
      if (auto found = probeCandidateWithExeSuffixes(fs::path(prefix) / name_path)) {
        return found;
      }
    }
#endif

    return std::nullopt;
  }

  std::optional<std::vector<uint8_t>> readAllBytes(const std::filesystem::path& p) noexcept {
    std::FILE* f = openStdioFile(p, "rb");
    if (!f) {
      return std::nullopt;
    }
    std::vector<uint8_t> out;
    if (std::fseek(f, 0, SEEK_END) == 0) {
      const long sz = std::ftell(f);
      if (sz >= 0 && std::fseek(f, 0, SEEK_SET) == 0) {
        if (sz == 0) {
          std::fclose(f);
          return out;
        }
        out.resize(static_cast<std::size_t>(sz));
        const std::size_t got = std::fread(out.data(), 1u, out.size(), f);
        std::fclose(f);
        if (got != out.size()) {
          return std::nullopt;
        }
        return out;
      }
    }
    std::rewind(f);
    uint8_t buf[4096];
    std::size_t n = 0;
    while ((n = std::fread(buf, 1u, sizeof(buf), f)) > 0) {
      out.insert(out.end(), buf, buf + n);
    }
    const bool err = std::ferror(f) != 0;
    std::fclose(f);
    if (err) {
      return std::nullopt;
    }
    return out;
  }

  std::optional<std::string> readAllText(const std::filesystem::path& p) noexcept {
    auto bytes = readAllBytes(p);
    if (!bytes) {
      return std::nullopt;
    }
    return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
  }

  bool writeAllBytes(const std::filesystem::path& p, std::span<const uint8_t> data) noexcept {
    if (p.empty()) {
      return false;
    }
    std::error_code ec;
    const fs::path parent = p.parent_path();
    if (!parent.empty()) {
      fs::create_directories(parent, ec);
      if (ec) {
        return false;
      }
    }
    std::FILE* f = openStdioFile(p, "wb");
    if (!f) {
      return false;
    }
    const bool write_ok = data.empty() || (std::fwrite(data.data(), 1u, data.size(), f) == data.size());
    const bool close_ok = std::fclose(f) == 0;
    return write_ok && close_ok;
  }

  bool writeAllText(const std::filesystem::path& p, std::string_view text) noexcept {
    return writeAllBytes(p, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
  }

  std::string_view trimView(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) {
      s.remove_prefix(1u);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) {
      s.remove_suffix(1u);
    }
    return s;
  }

  std::string firstLine(std::string_view text) {
    std::size_t pos = 0;
    while (pos < text.size()) {
      const std::size_t nl = text.find('\n', pos);
      const std::size_t len = (nl == std::string_view::npos) ? (text.size() - pos) : (nl - pos);
      const std::string_view line = trimView(text.substr(pos, len));
      if (!line.empty()) {
        return std::string(line);
      }
      if (nl == std::string_view::npos) {
        break;
      }
      pos = nl + 1u;
    }
    return {};
  }

  std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
      out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
  }

  std::string toUpperAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
      out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }
    return out;
  }

  std::string replaceAll(std::string text, std::string_view from, std::string_view to) {
    if (from.empty()) {
      return text;
    }
    std::size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
      text.replace(pos, from.size(), to);
      pos += to.size();
    }
    return text;
  }

}  // namespace reflet::cli
