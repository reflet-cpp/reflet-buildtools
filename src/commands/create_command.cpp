#include "commands/create_command.h"

#include "commands/config_command.h"
#include "commands/platform_scaffold.h"
#include "github/kit_manifest.h"
#include "github/registry.h"
#include "github/toolchain_versions.h"
#include "platform/paths.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string_view>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    bool isValidProjectName(std::string_view name) noexcept {
      if (name.empty() || !std::isalpha(static_cast<unsigned char>(name.front()))) {
        return false;
      }
      for (const unsigned char c : name) {
        if (!std::isalnum(c) && c != '_' && c != '-') {
          return false;
        }
      }
      return true;
    }

    std::string kitTargetName(const KitRegistry* reg, std::string_view kit, bool github_mode) {
      if (reg) {
        if (const KitRegistryEntry* entry = reg->find(kit)) {
          if (!github_mode && !entry->cmake_package.empty()) {
            return entry->cmake_package;
          }
          if (!entry->cmake_target.empty()) {
            return entry->cmake_target;
          }
        }
      }
      const std::string k = toLowerAscii(kit);
      std::string pascal;
      bool cap = true;
      for (const char c : k) {
        if (c == '_' || c == '-') {
          cap = true;
        } else if (cap) {
          pascal.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
          cap = false;
        } else {
          pascal.push_back(c);
        }
      }
      return github_mode ? ("Reflet::Kit::" + pascal) : ("RefletKit" + pascal);
    }

    std::string renderRefletToml(const CreateOptions& opts,
                                 const std::vector<std::string>& kits,
                                 const std::vector<std::string>& platforms) {
      std::string out;
      out += "[project]\n";
      out += "name = \"" + opts.name + "\"\n";
      out += "version = \"0.1.0\"\n";
      out += "template = \"" + opts.tmpl + "\"\n";
      out += "org = \"" + opts.org + "\"\n";
      out += "platforms = [";
      for (std::size_t i = 0; i < platforms.size(); ++i) {
        if (i > 0) {
          out += ", ";
        }
        out += "\"" + platforms[i] + "\"";
      }
      out += "]\n\n";

      out += "[engine]\n";
      out += "standard = \"26\"\n";
      out += "backend = [\"ALL\"]\n";
      out += "strip_unused = true\n";
      out += std::string("traceql = ") + (opts.traceql ? "true\n" : "false\n");
      if (opts.tmpl == "embedded") {
        out += "shader_tiers = \"BASELINE\"\n";
        out += "blur_quality = \"FAST\"\n";
      }

      out += "\n[kits]\n";
      out += "source = \"" + opts.kit_source + "\"\n";
      if (kits.empty()) {
        out += "enabled = [\"NONE\"]\n";
      } else {
        out += "enabled = [";
        for (std::size_t i = 0; i < kits.size(); ++i) {
          if (i > 0) {
            out += ", ";
          }
          out += "\"" + kits[i] + "\"";
        }
        out += "]\n";
      }

      const bool has_material =
          std::any_of(kits.begin(), kits.end(), [](const std::string& k) { return toLowerAscii(k) == "material"; });
      if (has_material) {
        std::string default_kit = "MaterialExpressiveKit";
        if (opts.preset == "m2") {
          default_kit = "Material2Kit";
        } else if (opts.preset == "m3") {
          default_kit = "MaterialKit";
        }
        out += "\n[material]\n";
        out += "default_kit = \"" + default_kit + "\"\n";
        out += "fonts = \"GoogleSansFlex\"\n";
        out += "icons_style = \"Rounded\"\n";
      }

      out += "\n[assets]\n";
      out += "mode = \"" + opts.assets_mode + "\"\n";
      out += "clean_stale = true\n";
      out += std::string("default_fonts = ") + (opts.tmpl == "embedded" ? "false\n" : "true\n");
      out += "system_fonts = false\n";
      if (opts.assets_mode == "fpak") {
        out += "\n[assets.fpak]\n";
        out += "output = \"${CMAKE_BINARY_DIR}/bin/" + opts.name + ".fpak\"\n";
        out += "assets = [\"assets\"]\n";
        out += "preserve_dirs = true\n";
      } else if (opts.assets_mode == "embedded") {
        out += "extra_assets = [\"assets\"]\n";
      } else {
        out += "extra_fonts = [\"assets\"]\n";
      }

      if (opts.strip_fonts) {
        out += "\n[assets.strip]\n";
        out += "scan_dirs = [\"src\"]\n";
        out += "unicode_ranges = \"U+0020-007E\"\n";
        out += "extra_icons = []\n\n";
        out += "[assets.msdf]\n";
        out += "quality = \"balanced\"\n";
        out += "atlas_size = 1024\n";
        out += "charset = \"U+0020-007E\"\n";
      }

      if (opts.ota) {
        out += "\n[patch]\n";
        out += "enabled = true\n";
        out += "min_engine_abi = 1\n";
        out += "slot_dir = \"patches\"\n";
        out += "platforms = [\"linux\", \"windows\", \"android\"]\n";
      }
      return out;
    }

    std::string renderCMakeLists(const CreateOptions& opts,
                                 std::string_view reflet_path,
                                 const std::vector<std::string>& kits,
                                 const KitRegistry* reg,
                                 std::string_view engine_repo) {
      const bool github = (opts.kit_source == "github");
      const bool submodule = (opts.kit_source == "submodule");
      std::string out;
      out += "cmake_minimum_required(VERSION 3.22)\n";
      out += "project(" + opts.name + " LANGUAGES CXX)\n\n";
      const std::string rp_slash = replaceAll(std::string(reflet_path), "\\", "/");
      out += "# Generated by `reflet create` / `reflet config sync` from reflet.toml.\n";
      out += "include(\"${CMAKE_CURRENT_SOURCE_DIR}/reflet.kits.cmake\")\n\n";
      out += "if(NOT TARGET Reflet::Ui)\n";
      out += "  set(REFLET_BUILD_TESTS OFF CACHE BOOL \"\" FORCE)\n";
      out += "  set(REFLET_BUILD_DEMOS OFF CACHE BOOL \"\" FORCE)\n";
      out += "endif()\n\n";
      if (github) {
        const std::string repo = engine_repo.empty() ? std::string("reflet") : std::string(engine_repo);
        out += "include(FetchContent)\n";
        out += "if(NOT TARGET Reflet::Ui)\n";
        out += "  FetchContent_Declare(\n";
        out += "    reflet\n";
        out += "    GIT_REPOSITORY " + repo + "\n";
        out += "    GIT_TAG main\n";
        out += "    GIT_SHALLOW TRUE\n";
        out += "  )\n";
        out += "  FetchContent_Populate(reflet)\n";
        out += "  include(\"${reflet_SOURCE_DIR}/CMake/RefletProject.cmake\")\n";
        out += "  include(\"${CMAKE_CURRENT_SOURCE_DIR}/reflet.config.cmake\")\n";
        out += "  add_subdirectory(\"${reflet_SOURCE_DIR}\" \"${reflet_BINARY_DIR}\")\n";
        out += "endif()\n\n";

        for (const auto& k : kits) {
          const KitRegistryEntry* entry = reg ? reg->find(k) : nullptr;
          if (!entry || entry->kind != "external" || entry->repo.empty()) {
            continue;
          }
          const std::string target = entry->cmake_target.empty() ? kitTargetName(reg, k, true) : entry->cmake_target;
          out += "if(NOT TARGET " + target + ")\n";
          out += "  FetchContent_Declare(\n";
          out += "    reflet_" + toLowerAscii(k) + "\n";
          out += "    GIT_REPOSITORY " + entry->repo + "\n";
          out += "    GIT_TAG main\n";
          out += "    GIT_SHALLOW TRUE\n";
          out += "  )\n";
          out += "  FetchContent_MakeAvailable(reflet_" + toLowerAscii(k) + ")\n";
          out += "endif()\n\n";
        }
      } else if (submodule) {
        out += "if(EXISTS \"${CMAKE_CURRENT_SOURCE_DIR}/third_party/reflet/CMake/RefletProject.cmake\")\n";
        out += "  include(\"${CMAKE_CURRENT_SOURCE_DIR}/third_party/reflet/CMake/RefletProject.cmake\")\n";
        out += "  include(\"${CMAKE_CURRENT_SOURCE_DIR}/reflet.config.cmake\")\n";
        out += "endif()\n\n";
        out += "if(NOT TARGET Reflet::Ui)\n";
        out +=
            "  add_subdirectory(\"${CMAKE_CURRENT_SOURCE_DIR}/third_party/reflet\" \"${CMAKE_BINARY_DIR}/reflet\")\n";
        out += "endif()\n\n";
      } else {
        out += "include(\"" + rp_slash + "/CMake/RefletProject.cmake\")\n";
        out += "include(\"${CMAKE_CURRENT_SOURCE_DIR}/reflet.config.cmake\")\n";
        out += "add_subdirectory(\"" + rp_slash + "\" \"${CMAKE_BINARY_DIR}/reflet\")\n\n";
      }

      out += "if(COMMAND reflet_link_project_kits)\n";
      out += "  reflet_link_project_kits(reflet_project_kits)\n";
      out += "endif()\n\n";

      const std::string slug = projectSlug(opts.name);
      out += "if(ANDROID)\n";
      out += "  add_library(" + opts.name + " SHARED src/main.cpp src/android_bridge.cpp)\n";
      out += "  set_target_properties(" + opts.name + " PROPERTIES OUTPUT_NAME \"" + slug + "\")\n";
      out += "  target_link_libraries(" + opts.name + " PRIVATE\n";
      out += "    android\n";
      out += "    log\n";
      out += "    RefletUi\n";
      out += "    RefletWindowing\n";
      out += "    reflet_project_kits\n";
      out += "  )\n";
      out += "elseif(EMSCRIPTEN)\n";
      out += "  add_executable(" + opts.name + " src/main.cpp)\n";
      out += "  set_target_properties(" + opts.name + " PROPERTIES SUFFIX \".html\")\n";
      out += "  target_link_options(" + opts.name +
             " PRIVATE \"-sUSE_WEBGL2=1\" \"-sFULL_ES3=1\" \"-sALLOW_MEMORY_GROWTH=1\" "
             "\"--shell-file=${CMAKE_CURRENT_SOURCE_DIR}/web/index.html\")\n";
      out += "  target_link_libraries(" + opts.name + " PRIVATE\n";
      out += "    RefletUi\n";
      out += "    RefletWindowing\n";
      out += "    reflet_project_kits\n";
      out += "  )\n";
      out += "else()\n";
      out += "  add_executable(" + opts.name + " src/main.cpp)\n";
      out += "  if(APPLE)\n";
      out += "    set_target_properties(" + opts.name +
             " PROPERTIES MACOSX_BUNDLE TRUE MACOSX_BUNDLE_INFO_PLIST "
             "\"${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist\")\n";
      out += "  elseif(WIN32)\n";
      out += "    if(EXISTS \"${CMAKE_CURRENT_SOURCE_DIR}/windows/app.rc\")\n";
      out += "      target_sources(" + opts.name + " PRIVATE \"${CMAKE_CURRENT_SOURCE_DIR}/windows/app.rc\")\n";
      out += "    endif()\n";
      out += "  elseif(UNIX)\n";
      out += "    if(EXISTS \"${CMAKE_CURRENT_SOURCE_DIR}/linux/" + slug + ".desktop\")\n";
      out += "      install(TARGETS " + opts.name + " RUNTIME DESTINATION bin)\n";
      out += "      install(FILES \"${CMAKE_CURRENT_SOURCE_DIR}/linux/" + slug +
             ".desktop\" DESTINATION share/applications)\n";
      out += "    endif()\n";
      out += "  endif()\n";
      out += "  target_link_libraries(" + opts.name + " PRIVATE\n";
      out += "    RefletUi\n";
      out += "    RefletWindowing\n";
      out += "    reflet_project_kits\n";
      out += "  )\n";
      out += "endif()\n";
      return out;
    }

    std::string renderCMakePresets(std::string_view name, bool has_web) {
      json presets;
      presets["version"] = 6;
      json cfg = json::array({
          {
              {"name", "debug"},
              {"displayName", std::string(name) + " Debug (Ninja)"},
              {"generator", "Ninja"},
              {"binaryDir", "${sourceDir}/build/debug"},
              {"cacheVariables", {{"CMAKE_BUILD_TYPE", "Debug"}}},
          },
          {
              {"name", "release"},
              {"displayName", std::string(name) + " Release (Ninja)"},
              {"generator", "Ninja"},
              {"binaryDir", "${sourceDir}/build/release"},
              {"cacheVariables", {{"CMAKE_BUILD_TYPE", "Release"}}},
          },
      });
      json bld = json::array({
          {{"name", "debug"}, {"configurePreset", "debug"}},
          {{"name", "release"}, {"configurePreset", "release"}},
      });
      if (has_web) {
        cfg.push_back({
            {"name", "web"},
            {"displayName", std::string(name) + " Web (Emscripten)"},
            {"generator", "Ninja"},
            {"binaryDir", "${sourceDir}/build/web"},
            {"cacheVariables", {{"CMAKE_BUILD_TYPE", "Release"}}},
        });
        bld.push_back({{"name", "web"}, {"configurePreset", "web"}});
      }
      presets["configurePresets"] = std::move(cfg);
      presets["buildPresets"] = std::move(bld);
      return presets.dump(2) + "\n";
    }

    std::string renderMainCpp(std::string_view name, std::string_view tmpl, std::string_view preset) {
      if (tmpl == "material") {
        std::string scheme = "kExpressiveLightScheme";
        if (preset == "m2") {
          scheme = "kMaterial2LightScheme";
        } else if (preset == "m3") {
          scheme = "kLightScheme";
        }
        return "#if !defined(__ANDROID__)\n"
               "#include <reflet_graphics/rendering/resources/shader.h>\n"
               "#include <reflet_kits/material/material_kit.h>\n"
               "#include <reflet_windowing/base/native_window.h>\n\n"
               "#include <cstdio>\n\n"
               "int main() {\n"
               "  using namespace reflet;\n"
               "  using namespace reflet::kit::material;\n\n"
               "  NativeWindow window;\n"
               "  if (!window.open(\"" +
               std::string(name) +
               "\", 960, 640, GraphicsApi::Auto)) {\n"
               "    std::fprintf(stderr, \"Failed to open window.\\n\");\n"
               "    return 1;\n"
               "  }\n\n"
               "  ShaderCache shaders;\n"
               "  FontAtlas atlas;\n"
               "  Canvas canvas;\n"
               "  if (!shaders.initialize() || !atlas.initializeDefault() ||\n"
               "      !canvas.initialize(static_cast<uint16_t>(window.width()),\n"
               "                         static_cast<uint16_t>(window.height()), &shaders, &atlas)) {\n"
               "    std::fprintf(stderr, \"Failed to initialize Reflet.\\n\");\n"
               "    return 1;\n"
               "  }\n\n"
               "  const auto& scheme = " +
               scheme +
               ";\n"
               "  while (window.isRunning()) {\n"
               "    window.pollEvents();\n"
               "    canvas.beginFrame(0, static_cast<uint16_t>(window.width()),\n"
               "                      static_cast<uint16_t>(window.height()));\n"
               "    canvas.color(scheme.background)\n"
               "        .roundedRect(Bounds(0.f, 0.f, static_cast<float>(window.width()),\n"
               "                            static_cast<float>(window.height())), 0.f);\n"
               "    canvas.endFrame();\n"
               "    bgfx::frame();\n"
               "  }\n"
               "  return 0;\n"
               "}\n"
               "#endif\n";
      }

      if (tmpl == "embedded") {
        return "#if !defined(__ANDROID__)\n"
               "#include <reflet_graphics/rendering/resources/shader.h>\n"
               "#include <reflet_windowing/base/native_window.h>\n\n"
               "#include <cstdio>\n\n"
               "int main() {\n"
               "  using namespace reflet;\n\n"
               "  NativeWindow window;\n"
               "  if (!window.open(\"" +
               std::string(name) +
               "\", 480, 320, GraphicsApi::Auto)) {\n"
               "    std::fprintf(stderr, \"Failed to open window.\\n\");\n"
               "    return 1;\n"
               "  }\n\n"
               "  ShaderCache shaders;\n"
               "  Canvas canvas;\n"
               "  if (!shaders.initialize() ||\n"
               "      !canvas.initialize(static_cast<uint16_t>(window.width()),\n"
               "                         static_cast<uint16_t>(window.height()), &shaders, nullptr)) {\n"
               "    std::fprintf(stderr, \"Failed to initialize Reflet.\\n\");\n"
               "    return 1;\n"
               "  }\n\n"
               "  while (window.isRunning()) {\n"
               "    window.waitEvents(100);\n"
               "    canvas.beginFrame(0, static_cast<uint16_t>(window.width()),\n"
               "                      static_cast<uint16_t>(window.height()));\n"
               "    canvas.color(\"#101418\"_color)\n"
               "        .roundedRect(Bounds(0.f, 0.f, static_cast<float>(window.width()),\n"
               "                            static_cast<float>(window.height())), 0.f);\n"
               "    canvas.endFrame();\n"
               "    bgfx::frame();\n"
               "  }\n"
               "  return 0;\n"
               "}\n"
               "#endif\n";
      }

      const std::string bg = (tmpl == "cupertino") ? "#f2f2f7" : "#0f172a";
      return "#if !defined(__ANDROID__)\n"
             "#include <reflet_graphics/rendering/resources/shader.h>\n"
             "#include <reflet_windowing/base/native_window.h>\n\n"
             "#include <cstdio>\n\n"
             "int main() {\n"
             "  using namespace reflet;\n\n"
             "  NativeWindow window;\n"
             "  if (!window.open(\"" +
             std::string(name) +
             "\", 1024, 640, GraphicsApi::Auto)) {\n"
             "    std::fprintf(stderr, \"Failed to open window.\\n\");\n"
             "    return 1;\n"
             "  }\n\n"
             "  ShaderCache shaders;\n"
             "  FontAtlas atlas;\n"
             "  Canvas canvas;\n"
             "  if (!shaders.initialize() || !atlas.initializeDefault() ||\n"
             "      !canvas.initialize(static_cast<uint16_t>(window.width()),\n"
             "                         static_cast<uint16_t>(window.height()), &shaders, &atlas)) {\n"
             "    std::fprintf(stderr, \"Failed to initialize Reflet.\\n\");\n"
             "    return 1;\n"
             "  }\n\n"
             "  while (window.isRunning()) {\n"
             "    window.pollEvents();\n"
             "    canvas.beginFrame(0, static_cast<uint16_t>(window.width()),\n"
             "                      static_cast<uint16_t>(window.height()));\n"
             "    canvas.color(\"" +
             bg +
             "\"_color)\n"
             "        .roundedRect(Bounds(0.f, 0.f, static_cast<float>(window.width()),\n"
             "                            static_cast<float>(window.height())), 0.f);\n"
             "    canvas.endFrame();\n"
             "    bgfx::frame();\n"
             "  }\n"
             "  return 0;\n"
             "}\n"
             "#endif\n";
    }

  }  // namespace

  int runCreateCommand(const CliContext& ctx, const CreateOptions& opts) {
    if (!isValidProjectName(opts.name)) {
      std::fprintf(stderr, "ERROR: Invalid project name '%s' (must start with a letter and use [A-Za-z0-9_-]).\n",
                   opts.name.c_str());
      return 1;
    }

    std::vector<std::string> kits;
    for (const auto& raw : opts.kits) {
      std::size_t pos = 0;
      while (pos <= raw.size()) {
        const std::size_t sep = raw.find_first_of(",;", pos);
        const std::size_t len = (sep == std::string::npos) ? (raw.size() - pos) : (sep - pos);
        const std::string tok(trimView(std::string_view(raw.data() + pos, len)));
        if (!tok.empty() && toLowerAscii(tok) != "none" && std::find(kits.begin(), kits.end(), tok) == kits.end()) {
          kits.push_back(tok);
        }
        if (sep == std::string::npos) {
          break;
        }
        pos = sep + 1u;
      }
    }

    if (!opts.kits_specified) {
      if (opts.tmpl == "material") {
        kits.push_back("material");
      } else if (opts.tmpl == "cupertino") {
        kits.push_back("cupertino");
      }
      if (opts.ota && std::find(kits.begin(), kits.end(), "ota") == kits.end()) {
        kits.push_back("ota");
      }
    } else if (opts.ota && std::find(kits.begin(), kits.end(), "ota") == kits.end()) {
      kits.push_back("ota");
    }

    std::error_code ec;
    const fs::path parent_abs = fs::weakly_canonical(fs::path(opts.parent_dir), ec);
    const fs::path project_dir = (ec ? fs::path(opts.parent_dir) : parent_abs) / opts.name;
    ec.clear();
    if (fs::exists(project_dir, ec) && !ec) {
      auto it = fs::directory_iterator(project_dir, ec);
      if (!ec && it != fs::directory_iterator{}) {
        std::fprintf(stderr, "ERROR: Target directory is not empty: %s\n", pathToUtf8(project_dir).c_str());
        return 1;
      }
    }

    std::string reflet_path;
    if (!opts.reflet_path.empty()) {
      reflet_path = pathToUtf8(fs::weakly_canonical(fs::path(opts.reflet_path), ec));
      if (ec) {
        reflet_path = opts.reflet_path;
      }
    } else if (const auto root = ctx.resolveRefletRoot()) {
      reflet_path = pathToUtf8(*root);
    } else {
      reflet_path = "../reflet";
    }

    fs::create_directories(project_dir / "src", ec);
    fs::create_directories(project_dir / "assets", ec);

    std::vector<std::string> platforms;
    std::string plat_err;
    if (!parsePlatformList(opts.platforms, platforms, plat_err)) {
      std::fprintf(stderr, "ERROR: %s\n", plat_err.c_str());
      return 1;
    }
    const bool has_web = std::find(platforms.begin(), platforms.end(), "web") != platforms.end();

    const fs::path toml_path = project_dir / "reflet.toml";
    const fs::path cfg_path = project_dir / "reflet.config.cmake";
    if (!writeAllText(toml_path, renderRefletToml(opts, kits, platforms))) {
      std::fprintf(stderr, "ERROR: Failed to write %s\n", pathToUtf8(toml_path).c_str());
      return 1;
    }

    std::string sync_err;
    if (!syncConfigFile(toml_path, cfg_path, sync_err)) {
      std::fprintf(stderr, "ERROR: %s\n", sync_err.c_str());
      return 1;
    }

    const fs::path kits_cmake_path = project_dir / "reflet.kits.cmake";
    if (!syncKitsCmakeFile(ctx, toml_path, kits_cmake_path, sync_err)) {
      std::fprintf(stderr, "ERROR: %s\n", sync_err.c_str());
      return 1;
    }

    KitRegistry reg;
    std::string reg_err;
    const KitRegistry* reg_ptr = loadKitRegistry(ctx, reg, reg_err) ? &reg : nullptr;
    ToolchainCatalog tc_catalog;
    (void)loadToolchainCatalog(ctx, tc_catalog, false);

    const bool ok =
        writeAllText(project_dir / "CMakeLists.txt",
                     renderCMakeLists(opts, reflet_path, kits, reg_ptr, tc_catalog.engine_repo)) &&
        writeAllText(project_dir / "CMakePresets.json", renderCMakePresets(opts.name, has_web)) &&
        writeAllText(project_dir / "src" / "main.cpp", renderMainCpp(opts.name, opts.tmpl, opts.preset)) &&
        writeAllText(project_dir / "assets" / ".gitkeep", "") &&
        writeAllText(project_dir / ".gitignore", "build/\nCMake/build/\n*.fpak\n*.rpatch\n.reflet_assets.lock.json\n");
    if (!ok) {
      std::fprintf(stderr, "ERROR: Failed writing project files in %s\n", pathToUtf8(project_dir).c_str());
      return 1;
    }

    std::vector<std::string> plat_files;
    PlatformScaffoldOptions sopts;
    sopts.name = opts.name;
    sopts.org = opts.org;
    sopts.ota = opts.ota;
    if (std::find(platforms.begin(), platforms.end(), "android") != platforms.end()) {
      const AndroidToolchainVersions tv = resolveAndroidToolchainVersions(ctx, false);
      sopts.gradle_version = tv.gradle_version;
      sopts.gradle_download_url = tv.gradle_download_url;
      sopts.agp_version = tv.agp_version;
      sopts.kotlin_version = tv.kotlin_version;
    }
    for (const auto& p : platforms) {
      if (!scaffoldPlatform(project_dir, p, sopts, plat_files, plat_err)) {
        std::fprintf(stderr, "ERROR: %s\n", plat_err.c_str());
        return 1;
      }
    }

    std::printf("Created Reflet project '%s' in %s (kit-source=%s)\n", opts.name.c_str(),
                pathToUtf8(project_dir).c_str(), opts.kit_source.c_str());
    for (const char* rel : {"reflet.toml", "reflet.config.cmake", "reflet.kits.cmake", "CMakeLists.txt",
                            "CMakePresets.json", "src/main.cpp", "assets/.gitkeep", ".gitignore"}) {
      std::printf("  + %s\n", rel);
    }
    for (const auto& rel : plat_files) {
      std::printf("  + %s\n", rel.c_str());
    }
    return 0;
  }

}  // namespace reflet::cli
