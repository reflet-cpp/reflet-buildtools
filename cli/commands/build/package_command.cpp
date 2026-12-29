#include "cli/commands/build/package_command.h"

#include "cli/commands/build/build_command.h"
#include "cli/commands/project/config_command.h"
#include "cli/commands/project/platform_scaffold.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"

#include <cstdio>
#include <filesystem>
#include <sstream>
#include <system_error>
#include <toml++/toml.hpp>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    void copyIfExists(const fs::path& src, const fs::path& dst) {
      std::error_code ec;
      if (fs::is_regular_file(src, ec) && !ec) {
        fs::create_directories(dst.parent_path(), ec);
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
      }
    }

  }  // namespace

  int runPackageCommand(const CliContext& ctx, const PackageOptions& opts) {
    std::string proj_name = "app";
    std::string version = "0.1.0";
    std::string app_id;
    toml::table doc;
    std::string err;
    if (loadTomlFile(opts.config_file, doc, err)) {
      proj_name = doc.at_path("project.name").value_or(proj_name);
      version = doc.at_path("project.version").value_or(version);
      app_id = doc.at_path("project.app_id").value_or(std::string(""));
    }
    const std::string slug = projectSlug(proj_name);
    const std::string target = cmakeTargetName(proj_name);
    std::string plat = toLowerAscii(opts.platform);
    if (plat == "host") {
      plat = defaultHostPlatform();
    }
    std::string fmt = toLowerAscii(opts.format);
    if (fmt == "auto") {
      if (plat == "android") {
        fmt = "aab";
      } else if (plat == "macos") {
        fmt = "dmg";
      } else if (plat == "windows") {
        fmt = "nsis";
      } else if (plat == "web") {
        fmt = "web";
      } else {
        fmt = "tar";
      }
    }

    const fs::path out_dir(opts.out_dir);
    std::error_code ec;
    fs::create_directories(out_dir, ec);

    if (!opts.skip_build) {
      BuildOptions bopts;
      bopts.preset = opts.preset;
      bopts.platform = plat;
      bopts.config_file = opts.config_file;
      bopts.bundle = (plat == "android" && fmt == "aab");
      const int brc = runBuildCommand(ctx, bopts);
      if (brc != 0) {
        return brc;
      }
    }

    ProcessOptions popts;
    popts.inherit_stdio = true;

    if (plat == "android") {
      const bool is_debug = (toLowerAscii(opts.preset) == "debug");
      const std::string variant = is_debug ? "debug" : "release";
      if (fmt == "aab") {
        const fs::path aab_dir = fs::path("android") / "app" / "build" / "outputs" / "bundle" / variant;
        const fs::path src = aab_dir / ("app-" + variant + ".aab");
        if (!fs::is_regular_file(src, ec) || ec) {
          std::fprintf(stderr, "ERROR: AAB not found at %s.\n", pathToUtf8(src).c_str());
          return 1;
        }
        const fs::path dst = out_dir / (slug + "-" + version + ".aab");
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        std::printf("Packaged Android App Bundle: %s\n", pathToUtf8(dst).c_str());
        return 0;
      }
      const fs::path apk_dir = fs::path("android") / "app" / "build" / "outputs" / "apk" / variant;
      fs::path src = apk_dir / ("app-" + variant + ".apk");
      if (!fs::is_regular_file(src, ec) || ec) {
        ec.clear();
        src = apk_dir / ("app-" + variant + "-unsigned.apk");
      }
      if (!fs::is_regular_file(src, ec) || ec) {
        std::fprintf(stderr, "ERROR: APK not found under %s.\n", pathToUtf8(apk_dir).c_str());
        return 1;
      }
      const fs::path dst = out_dir / (slug + "-" + version + ".apk");
      fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
      std::printf("Packaged Android APK: %s\n", pathToUtf8(dst).c_str());
      return 0;
    }

    if (plat == "web") {
      const fs::path web_out = out_dir / "web";
      fs::create_directories(web_out, ec);
      const fs::path build_web("build/web");
      if (!fs::is_directory(build_web, ec) || ec) {
        std::fprintf(stderr, "ERROR: build/web directory not found.\n");
        return 1;
      }
      for (const auto& entry : fs::directory_iterator(build_web, ec)) {
        if (!entry.is_regular_file(ec) || ec) {
          ec.clear();
          continue;
        }
        const std::string ext = toLowerAscii(pathToUtf8(entry.path().extension()));
        if (ext == ".html" || ext == ".js" || ext == ".wasm" || ext == ".data" || ext == ".fpak") {
          copyIfExists(entry.path(), web_out / entry.path().filename());
        }
      }
      for (const char* asset :
           {"manifest.webmanifest", "favicon.ico", "apple-touch-icon.png", "icon-192.png", "icon-512.png"}) {
        copyIfExists(fs::path("web") / asset, web_out / asset);
      }
      std::printf("Packaged Web/PWA bundle: %s\n", pathToUtf8(web_out).c_str());
      return 0;
    }

    if (plat == "linux") {
      const fs::path build_dir = opts.preset.empty() ? fs::path("build") : (fs::path("build") / opts.preset);
      fs::path bin;
      for (const fs::path& cand : {build_dir / "bin" / target, build_dir / target}) {
        if (fs::is_regular_file(cand, ec) && !ec) {
          bin = cand;
          break;
        }
        ec.clear();
      }
      if (bin.empty()) {
        std::fprintf(stderr, "ERROR: Linux binary '%s' not found under %s.\n", target.c_str(),
                     pathToUtf8(build_dir).c_str());
        return 1;
      }

      const fs::path appdir = out_dir / (slug + ".AppDir");
      fs::remove_all(appdir, ec);
      fs::create_directories(appdir / "usr" / "bin", ec);
      fs::create_directories(appdir / "usr" / "share" / "applications", ec);
      copyIfExists(bin, appdir / "usr" / "bin" / target);
      copyIfExists(fs::path("linux") / (slug + ".desktop"),
                   appdir / "usr" / "share" / "applications" / (slug + ".desktop"));
      copyIfExists(fs::path("linux") / "icons" / "hicolor" / "256x256" / "apps" / (slug + ".png"),
                   appdir / (slug + ".png"));

      if (fmt == "appimage") {
        const auto tool = ctx.findTool("appimagetool");
        if (!tool) {
          std::fprintf(stderr, "ERROR: appimagetool not found on PATH (AppDir staged at %s).\n",
                       pathToUtf8(appdir).c_str());
          return 1;
        }
        const fs::path out_file = out_dir / (slug + "-" + version + ".AppImage");
        const ProcessResult res = runProcess({pathToUtf8(*tool), pathToUtf8(appdir), pathToUtf8(out_file)}, popts);
        return res.launched ? res.exit_code : 1;
      }

      if (fmt == "deb") {
        const auto dpkg = ctx.findTool("dpkg-deb");
        if (!dpkg) {
          std::fprintf(stderr, "ERROR: dpkg-deb not found on PATH.\n");
          return 1;
        }
        fs::create_directories(appdir / "DEBIAN", ec);
        std::ostringstream ctl;
        ctl << "Package: " << slug << "\n"
            << "Version: " << version << "\n"
            << "Architecture: amd64\n"
            << "Maintainer: " << (app_id.empty() ? slug : app_id) << "\n"
            << "Description: " << proj_name << "\n";
        (void)writeAllText(appdir / "DEBIAN" / "control", ctl.str());
        const fs::path out_file = out_dir / (slug + "_" + version + "_amd64.deb");
        const ProcessResult res =
            runProcess({pathToUtf8(*dpkg), "--build", pathToUtf8(appdir), pathToUtf8(out_file)}, popts);
        return res.launched ? res.exit_code : 1;
      }

      if (auto tar = ctx.findTool("tar")) {
        const fs::path out_file = out_dir / (slug + "-" + version + "-linux.tar.gz");
        const ProcessResult res = runProcess(
            {pathToUtf8(*tar), "-czf", pathToUtf8(out_file), "-C", pathToUtf8(out_dir), pathToUtf8(appdir.filename())},
            popts);
        if (res.launched && res.exit_code == 0) {
          std::printf("Packaged Linux archive: %s\n", pathToUtf8(out_file).c_str());
        }
        return res.launched ? res.exit_code : 1;
      }
      std::printf("Staged Linux AppDir: %s\n", pathToUtf8(appdir).c_str());
      return 0;
    }

    if (plat == "windows") {
      const fs::path stage = out_dir / (slug + "-" + version + "-win");
      fs::create_directories(stage, ec);
      const fs::path build_dir = opts.preset.empty() ? fs::path("build") : (fs::path("build") / opts.preset);
      copyIfExists(build_dir / "bin" / (target + ".exe"), stage / (target + ".exe"));
      copyIfExists(build_dir / "Release" / (target + ".exe"), stage / (target + ".exe"));
      copyIfExists(fs::path("windows") / "app.ico", stage / "app.ico");

      std::ostringstream nsi;
      nsi << "Name \"" << proj_name << "\"\n"
          << "OutFile \"" << slug << "-" << version << "-setup.exe\"\n"
          << "InstallDir \"$PROGRAMFILES64\\" << proj_name << "\"\n"
          << "Section\n"
          << "  SetOutPath \"$INSTDIR\"\n"
          << "  File /r \"" << pathToGenericUtf8(stage) << "/*.*\"\n"
          << "SectionEnd\n";
      const fs::path nsi_path = out_dir / (slug + ".nsi");
      (void)writeAllText(nsi_path, nsi.str());

      if (fmt == "nsis") {
        if (auto makensis = ctx.findTool("makensis")) {
          const ProcessResult res = runProcess({pathToUtf8(*makensis), pathToUtf8(nsi_path)}, popts);
          return res.launched ? res.exit_code : 1;
        }
      }
      std::printf("Staged Windows package & NSIS script: %s\n", pathToUtf8(nsi_path).c_str());
      return 0;
    }

    if (plat == "macos") {
      const fs::path build_dir = opts.preset.empty() ? fs::path("build") : (fs::path("build") / opts.preset);
      const fs::path bundle = build_dir / (target + ".app");
      if (!opts.sign_identity.empty()) {
        if (auto cs = ctx.findTool("codesign")) {
          const ProcessResult sres = runProcess(
              {pathToUtf8(*cs), "--deep", "--force", "--sign", opts.sign_identity, pathToUtf8(bundle)}, popts);
          if (!sres.launched || sres.exit_code != 0) {
            return sres.launched ? sres.exit_code : 1;
          }
        }
      }
      if (auto hdi = ctx.findTool("hdiutil")) {
        const fs::path dmg = out_dir / (slug + "-" + version + ".dmg");
        const ProcessResult res = runProcess({pathToUtf8(*hdi), "create", "-volname", proj_name, "-srcfolder",
                                              pathToUtf8(bundle), "-ov", "-format", "UDZO", pathToUtf8(dmg)},
                                             popts);
        return res.launched ? res.exit_code : 1;
      }
      std::fprintf(stderr, "ERROR: hdiutil not found (macOS only).\n");
      return 1;
    }

    std::fprintf(stderr, "ERROR: Unsupported package platform '%s'.\n", plat.c_str());
    return 1;
  }

}  // namespace reflet::cli
