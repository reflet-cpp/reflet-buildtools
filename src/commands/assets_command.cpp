#include "commands/assets_command.h"

#include "assets/icon_generator.h"
#include "assets/icon_scanner.h"
#include "assets/subsetter.h"
#include "commands/config_command.h"
#include "commands/platform_scaffold.h"
#include "github/registry.h"
#include "github/upstream.h"
#include "platform/paths.h"

#include <cstdio>
#include <filesystem>
#include <set>
#include <system_error>

namespace reflet::cli {

  int runAssetsFetchCommand(const CliContext& ctx, const AssetsFetchOptions& opts) {
    return upstreamFetchAssets(ctx, opts.kit,
                               opts.out_dir.empty() ? std::filesystem::path{} : std::filesystem::path(opts.out_dir),
                               opts.track, opts.force, opts.keep_old);
  }

  int runAssetsStripCommand(const CliContext& ctx, const AssetsStripOptions& opts) {
    if (opts.src_dirs.empty() || opts.out_dir.empty()) {
      std::fprintf(stderr, "ERROR: --src and --out are required.\n");
      return 1;
    }

    namespace fs = std::filesystem;
    const fs::path out_dir(opts.out_dir);
    std::error_code ec;
    fs::create_directories(out_dir, ec);

    IconTables tables;
    fs::path header_path;
    if (const auto mat = resolveKitSource(ctx, "material")) {
      header_path = mat->kit_dir / "icons" / "material_icons.h";
    }
    loadMaterialIconTables(header_path, opts.codepoints_file.empty() ? fs::path{} : fs::path(opts.codepoints_file),
                           tables);

    const IconScanResult scan = scanPathsForIcons(opts.src_dirs, tables, opts.extra_icons);
    std::printf("Scanned %zu source path(s): found %zu MaterialIcon glyph(s)\n", opts.src_dirs.size(),
                scan.used.size());
    if (!scan.used.empty()) {
      std::printf("  icons: ");
      std::size_t shown = 0;
      for (const auto& [name, cp] : scan.used) {
        if (shown > 0) {
          std::printf(", ");
        }
        if (shown >= 12u) {
          std::printf("... (+%zu more)", scan.used.size() - 12u);
          break;
        }
        std::printf("%s(U+%04X)", name.c_str(), static_cast<unsigned>(cp));
        ++shown;
      }
      std::printf("\n");
    }
    for (const auto& bad : scan.unresolved) {
      std::fprintf(stderr, "  [!] unresolved icon reference: %s\n", bad.c_str());
    }

    if (!opts.emit_header.empty()) {
      if (!emitUsedIconsHeader(fs::path(opts.emit_header), scan.used)) {
        std::fprintf(stderr, "ERROR: Failed to write header %s\n", opts.emit_header.c_str());
        return 1;
      }
      std::printf("  [header] wrote %s\n", opts.emit_header.c_str());
    }

    if (!opts.icons_font.empty() || !opts.text_font.empty()) {
      const SubsetterTool tool = findFontSubsetter(ctx);
      if (!tool.valid()) {
        if (!opts.allow_unstripped) {
          printMissingSubsetterError();
          return 1;
        }
        std::fprintf(
            stderr,
            "WARNING: hb-subset/pyftsubset not found; copying FULL unstripped font(s) due to --allow-unstripped!\n");
        auto copyFull = [&](const std::string& in_str, const char* label) -> bool {
          const fs::path src(in_str);
          const fs::path dst = out_dir / src.filename();
          std::error_code cec;
          fs::copy_file(src, dst, fs::copy_options::overwrite_existing, cec);
          if (cec) {
            std::fprintf(stderr, "ERROR: Failed to copy %s -> %s: %s\n", pathToUtf8(src).c_str(),
                         pathToUtf8(dst).c_str(), cec.message().c_str());
            return false;
          }
          std::printf("  [%s] copied UNSTRIPPED %s -> %s\n", label, pathToUtf8(src).c_str(), pathToUtf8(dst).c_str());
          return true;
        };
        if (!opts.icons_font.empty() && !copyFull(opts.icons_font, "icons")) {
          return 1;
        }
        if (!opts.text_font.empty() && !copyFull(opts.text_font, "text")) {
          return 1;
        }
        return 0;
      }

      std::printf("Using font subsetter: %s (%s)\n", tool.kind.c_str(), pathToUtf8(tool.path).c_str());

      if (!opts.icons_font.empty()) {
        const fs::path icon_in(opts.icons_font);
        const fs::path icon_out = out_dir / icon_in.filename();
        std::set<uint32_t> cps;
        for (const auto& [_, cp] : scan.used) {
          cps.insert(cp);
        }
        if (cps.empty()) {
          std::printf("  [!] No MaterialIcon codepoints found; skipping --icons-font subset.\n");
        } else {
          std::string uni_csv;
          for (const uint32_t cp : cps) {
            if (!uni_csv.empty()) {
              uni_csv.push_back(',');
            }
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%04X", static_cast<unsigned>(cp));
            uni_csv += buf;
          }
          if (!runFontSubsetter(tool, icon_in, icon_out, uni_csv, opts.variations)) {
            return 1;
          }
          printSubsetSizeDelta("icons", icon_in, icon_out);
        }
      }

      if (!opts.text_font.empty()) {
        const fs::path text_in(opts.text_font);
        const fs::path text_out = out_dir / text_in.filename();
        std::string uni_csv;
        std::string rerr;
        if (!parseUnicodeRanges(opts.ranges, uni_csv, rerr)) {
          std::fprintf(stderr, "ERROR: %s\n", rerr.c_str());
          return 1;
        }
        if (!runFontSubsetter(tool, text_in, text_out, uni_csv, opts.variations)) {
          return 1;
        }
        printSubsetSizeDelta("text", text_in, text_out);
      }
    }
    return 0;
  }

  int runAssetsPackCommand(const std::string& in_dir, const std::string& kind, PackOptions pack_opts) {
    if (!in_dir.empty()) {
      if (kind == "shader") {
        pack_opts.shader_dirs.push_back(in_dir);
      } else if (kind == "font") {
        pack_opts.font_dirs.push_back(in_dir);
      } else if (kind == "pipeline") {
        pack_opts.pipeline_dirs.push_back(in_dir);
      } else {
        pack_opts.asset_dirs.push_back(in_dir);
      }
    }
    return runPackCommand(pack_opts);
  }

  int runAssetsCleanCommand(const CliContext& ctx, const std::string& dir) {
    return upstreamCleanAssets(ctx, std::filesystem::path(dir));
  }

  int runAssetsIconsCommand(const CliContext& ctx, const AssetsIconsOptions& opts) {
    namespace fs = std::filesystem;
    const fs::path project_dir = opts.project_dir.empty() ? fs::path(".") : fs::path(opts.project_dir);
    const fs::path toml_path =
        fs::path(opts.config_file).is_absolute() ? fs::path(opts.config_file) : (project_dir / opts.config_file);

    IconGenOptions gopts;
    gopts.project_dir = project_dir;
    gopts.background_hex = opts.background;
    if (!opts.source.empty()) {
      gopts.source_png = opts.source;
    }
    if (!opts.monochrome.empty()) {
      gopts.monochrome_png = opts.monochrome;
    }

    std::error_code ec;
    const bool has_toml = fs::is_regular_file(toml_path, ec) && !ec;
    if (has_toml) {
      toml::table doc;
      std::string err;
      if (loadTomlFile(toml_path, doc, err)) {
        if (auto n = doc.at_path("project.name").value<std::string>()) {
          gopts.app_name = *n;
          gopts.slug = projectSlug(*n);
        }
        if (gopts.source_png.empty()) {
          if (auto s = doc.at_path("assets.icon.source").value<std::string>()) {
            const fs::path sp(*s);
            gopts.source_png = sp.is_absolute() ? sp : (project_dir / sp);
          }
        }
        if (gopts.monochrome_png.empty()) {
          if (auto m = doc.at_path("assets.icon.monochrome").value<std::string>()) {
            const fs::path mp(*m);
            gopts.monochrome_png = mp.is_absolute() ? mp : (project_dir / mp);
          }
        }
        if (opts.background == "#1E293B") {
          if (auto bg = doc.at_path("assets.icon.background").value<std::string>()) {
            gopts.background_hex = *bg;
          }
        }
        if (auto tc = doc.at_path("web.theme_color").value<std::string>()) {
          gopts.theme_color = *tc;
        }
      }
    }

    if (gopts.source_png.empty()) {
      std::fprintf(stderr, "ERROR: --source <icon.png> is required (or set [assets.icon].source in reflet.toml).\n");
      return 1;
    }
    if (!opts.platforms.empty()) {
      std::string perr;
      if (!parsePlatformList(opts.platforms, gopts.platforms, perr)) {
        std::fprintf(stderr, "ERROR: %s\n", perr.c_str());
        return 1;
      }
    }

    IconGenResult res;
    std::string err;
    if (!generateAppIcons(gopts, res, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::printf("Generated %zu icon asset file(s):\n", res.generated_files.size());
    for (const auto& f : res.generated_files) {
      std::printf("  [icon] %s\n", f.c_str());
    }

    if (has_toml) {
      std::string serr;
      if (!syncPlatformIdentitiesFromToml(ctx, toml_path, serr)) {
        std::fprintf(stderr, "WARNING: Icon files generated, but platform sync failed: %s\n", serr.c_str());
      } else {
        std::printf("Synced platform manifests/resources with generated icons.\n");
      }
    }
    return 0;
  }

}  // namespace reflet::cli
