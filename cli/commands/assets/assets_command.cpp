#include "cli/commands/assets/assets_command.h"

#include "cli/assets/fonts/subsetter.h"
#include "cli/assets/icons/icon_generator.h"
#include "cli/assets/icons/icon_scanner.h"
#include "cli/commands/project/config_command.h"
#include "cli/commands/project/platform_scaffold.h"
#include "cli/github/registry/registry.h"
#include "cli/github/release/upstream.h"
#include "cli/platform/paths.h"
#include "compiler/util/hex.h"
#include "compiler/util/schema_registry.h"

#include <cstdio>
#include <filesystem>
#include <fpak/hash.hpp>
#include <nlohmann/json.hpp>
#include <set>
#include <span>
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

  int runAssetsPackCommand(const std::string& in_dir,
                           const std::string& kind,
                           reflet::compiler::PackOptions pack_opts) {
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
    return reflet::compiler::runPackCommand(pack_opts);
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
    gopts.background_hex = "#DCE1E9";
    gopts.theme_color = "#DCE1E9";
    gopts.adaptive = opts.adaptive;

    auto resolvePathOrKeep = [&](const std::string& raw) -> fs::path {
      const fs::path p(raw);
      return p.is_absolute() ? p : (project_dir / p);
    };
    auto isHexSpec = [](std::string_view s) { return !s.empty() && s.front() == '#'; };

    if (!opts.source.empty()) {
      gopts.source_png = opts.source;
    }
    if (!opts.foreground.empty()) {
      gopts.foreground_path = opts.foreground;
    }
    if (!opts.monochrome.empty()) {
      gopts.monochrome_png = opts.monochrome;
    }
    if (!opts.background.empty()) {
      gopts.background = opts.background;
      if (isHexSpec(opts.background)) {
        gopts.background_hex = opts.background;
      }
    }
    if (!opts.theme_color.empty()) {
      gopts.theme_color = opts.theme_color;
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
        // Prefer canonical [icons] table; fall back to legacy [assets.icon].
        if (gopts.source_png.empty()) {
          if (auto s = doc.at_path("icons.source").value<std::string>()) {
            gopts.source_png = resolvePathOrKeep(*s);
          } else if (auto ls = doc.at_path("assets.icon.source").value<std::string>()) {
            gopts.source_png = resolvePathOrKeep(*ls);
          }
        }
        if (gopts.foreground_path.empty()) {
          if (auto fg = doc.at_path("icons.foreground").value<std::string>()) {
            gopts.foreground_path = resolvePathOrKeep(*fg);
          }
        }
        if (gopts.monochrome_png.empty()) {
          if (auto m = doc.at_path("icons.monochrome").value<std::string>()) {
            gopts.monochrome_png = resolvePathOrKeep(*m);
          } else if (auto lm = doc.at_path("assets.icon.monochrome").value<std::string>()) {
            gopts.monochrome_png = resolvePathOrKeep(*lm);
          }
        }
        if (gopts.background.empty()) {
          if (auto bg = doc.at_path("icons.background").value<std::string>()) {
            if (isHexSpec(*bg)) {
              gopts.background = *bg;
              gopts.background_hex = *bg;
            } else {
              gopts.background = pathToUtf8(resolvePathOrKeep(*bg));
            }
          } else if (auto lbg = doc.at_path("assets.icon.background").value<std::string>()) {
            if (isHexSpec(*lbg)) {
              gopts.background = *lbg;
              gopts.background_hex = *lbg;
            } else {
              gopts.background = pathToUtf8(resolvePathOrKeep(*lbg));
            }
          }
        }
        if (!opts.adaptive_explicit) {
          if (auto ad = doc.at_path("icons.adaptive").value<bool>()) {
            gopts.adaptive = *ad;
          }
        }
        if (opts.theme_color.empty()) {
          if (auto tc = doc.at_path("icons.theme_color").value<std::string>()) {
            gopts.theme_color = *tc;
          } else if (auto wtc = doc.at_path("web.theme_color").value<std::string>()) {
            gopts.theme_color = *wtc;
          }
        }
      }
    }

    if (gopts.source_png.empty() && gopts.foreground_path.empty()) {
      std::printf("No custom icon configured; using built-in default Mid Gray Duo Reflet icon.\n");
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

  bool syncKitAssetsFromToml(const CliContext& ctx, const std::filesystem::path& toml_path, std::string& err_out) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_regular_file(toml_path, ec) || ec) {
      return true;
    }

    toml::table doc;
    if (!loadTomlFile(toml_path, doc, err_out)) {
      return false;
    }

    bool material_enabled = false;
    if (const auto* arr = doc.at_path("kits.enabled").as_array()) {
      for (const auto& elem : *arr) {
        if (auto s = elem.value<std::string>()) {
          if (toLowerAscii(*s) == "material") {
            material_enabled = true;
            break;
          }
        }
      }
    }
    if (!material_enabled) {
      return true;
    }

    std::string style = doc.at_path("material.icons_style").value_or(std::string("Rounded"));
    const std::string style_lower = toLowerAscii(style);
    if (style_lower == "outlined") {
      style = "Outlined";
    } else if (style_lower == "sharp") {
      style = "Sharp";
    } else {
      style = "Rounded";
    }
    const bool strip_unused = doc.at_path("engine.strip_unused").value_or(true);

    const fs::path base_cache = refletCacheDir();
    if (base_cache.empty()) {
      err_out = "Unable to resolve Reflet cache directory for kit symbol fonts.";
      return false;
    }
    const fs::path cache_assets_dir = base_cache / "kits" / "material" / "assets";
    const std::string base_name = "MaterialSymbols" + style + "[FILL,GRAD,opsz,wght]";
    const fs::path cached_ttf = cache_assets_dir / (base_name + ".ttf");
    const fs::path cached_cp = cache_assets_dir / (base_name + ".codepoints");

    if (!fs::is_regular_file(cached_ttf, ec) || ec || !fs::is_regular_file(cached_cp, ec) || ec) {
      std::printf("Downloading official Material Symbols (%s) into cache...\n", style.c_str());
      if (upstreamFetchAssets(ctx, "material", cache_assets_dir, "icons", false, false) != 0) {
        err_out =
            "Failed to automatically download Material Symbols assets. Check network or run `reflet assets fetch "
            "--kit material --track icons`.";
        return false;
      }
    }

    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    const fs::path dst_dir = proj_dir / "assets" / "fonts";
    const fs::path dst_ttf = dst_dir / ("MaterialSymbols" + style + ".ttf");

    std::string uni_csv;
    std::set<uint32_t> cps;
    std::size_t scanned_count = 0u;
    if (strip_unused) {
      IconTables tables;
      fs::path header_path;
      const auto mat = resolveKitSource(ctx, "material");
      if (mat) {
        header_path = mat->kit_dir / "icons" / "material_icons.h";
      }
      loadMaterialIconTables(header_path, cached_cp, tables);

      std::vector<std::string> scan_dirs;
      if (const auto* arr = doc.at_path("assets.strip.scan_dirs").as_array()) {
        for (const auto& elem : *arr) {
          if (auto s = elem.value<std::string>()) {
            const fs::path p(*s);
            scan_dirs.push_back(pathToUtf8(p.is_absolute() ? p : (proj_dir / p)));
          }
        }
      }
      if (scan_dirs.empty()) {
        const fs::path app_dir = proj_dir / "app";
        const fs::path src_dir = proj_dir / "src";
        if (fs::is_directory(app_dir, ec) && !ec) {
          scan_dirs.push_back(pathToUtf8(app_dir));
        } else {
          ec.clear();
          if (fs::is_directory(src_dir, ec) && !ec) {
            scan_dirs.push_back(pathToUtf8(src_dir));
          }
        }
      }
      if (mat && fs::is_directory(mat->kit_dir, ec) && !ec) {
        scan_dirs.push_back(pathToUtf8(mat->kit_dir));
      }

      std::string extra_csv;
      if (const auto* ex = doc.at_path("assets.strip.extra_icons").as_array()) {
        for (const auto& elem : *ex) {
          if (auto s = elem.value<std::string>()) {
            if (!extra_csv.empty()) {
              extra_csv.push_back(',');
            }
            extra_csv += *s;
          }
        }
      }

      const IconScanResult scan = scanPathsForIcons(scan_dirs, tables, extra_csv);
      scanned_count = scan.used.size();
      for (const auto& [_, cp] : scan.used) {
        cps.insert(cp);
      }
      for (const uint32_t cp : cps) {
        if (!uni_csv.empty()) {
          uni_csv.push_back(',');
        }
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%04X", static_cast<unsigned>(cp));
        uni_csv += buf;
      }
    }

    const auto src_size = fs::file_size(cached_ttf, ec);
    const std::string digest_input =
        style + "|" + (strip_unused ? "strip" : "full") + "|" + std::to_string(src_size) + "|" + uni_csv;
    const std::string digest_hex = reflet::compiler::toHex(fpak::Sha256::hash(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(digest_input.data()), digest_input.size())));

    const fs::path cache_file = proj_dir / ".reflet" / "kit-assets-cache.json";
    if (fs::is_regular_file(dst_ttf, ec) && !ec) {
      if (const auto prev = readAllText(cache_file)) {
        const auto j = nlohmann::json::parse(*prev, nullptr, false);
        if (j.is_object() && j.value("digest", "") == digest_hex) {
          return true;
        }
      }
    }

    fs::create_directories(dst_dir, ec);
    if (!strip_unused || cps.empty()) {
      fs::copy_file(cached_ttf, dst_ttf, fs::copy_options::overwrite_existing, ec);
      if (ec) {
        err_out = "Failed to copy Material Symbols font: " + ec.message();
        return false;
      }
      std::printf("  [kit-assets] copied %s -> %s\n", pathToUtf8(cached_ttf.filename()).c_str(),
                  pathToUtf8(dst_ttf).c_str());
    } else {
      const SubsetterTool tool = findFontSubsetter(ctx);
      if (!tool.valid()) {
        printMissingSubsetterError();
        err_out = "hb-subset or pyftsubset is required when [engine].strip_unused = true.";
        return false;
      }
      if (!runFontSubsetter(tool, cached_ttf, dst_ttf, uni_csv, "")) {
        err_out = "Failed to subset Material Symbols font.";
        return false;
      }
      std::printf("  [kit-assets] auto-subsetted %zu MaterialIcon glyph(s) using %s\n", scanned_count,
                  tool.kind.c_str());
      printSubsetSizeDelta("material-icons", cached_ttf, dst_ttf);
    }

    fs::create_directories(cache_file.parent_path(), ec);
    const nlohmann::json out_j = {
        {"digest", digest_hex},          {"style", style}, {"strip_unused", strip_unused}, {"glyph_count", cps.size()},
        {"output", pathToUtf8(dst_ttf)},
    };
    static_cast<void>(writeAllText(cache_file, out_j.dump(2) + "\n"));
    return true;
  }

  int runAssetsSyncCommand(const CliContext&, const AssetsSyncOptions& opts) {
    namespace fs = std::filesystem;
    const fs::path proj_dir(opts.project_dir);
    const fs::path assets_dir = proj_dir / "assets";
    std::error_code ec;

    nlohmann::json entries = nlohmann::json::array();
    std::size_t total_bytes = 0u;
    if (fs::is_directory(assets_dir, ec) && !ec) {
      std::vector<fs::path> files;
      for (const auto& entry : fs::recursive_directory_iterator(assets_dir, ec)) {
        if (ec) {
          break;
        }
        std::error_code fec;
        if (entry.is_regular_file(fec) && !fec) {
          files.push_back(entry.path());
        }
      }
      std::sort(files.begin(), files.end());
      for (const auto& p : files) {
        const fs::path rel = fs::relative(p, proj_dir, ec);
        const std::string rel_str = pathToGenericUtf8(ec ? p : rel);
        ec.clear();
        const std::string ext = toLowerAscii(pathToUtf8(p.extension()));
        std::string kind = "asset";
        if (ext == ".ttf" || ext == ".otf" || ext == ".ttc" || ext == ".woff2" || ext == ".fmts") {
          kind = "font";
        } else if (ext == ".svg" || ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" ||
                   ext == ".gif" || ext == ".bmp") {
          kind = "image";
        } else if (ext == ".sc") {
          kind = "shader";
        }
        const auto sz = fs::file_size(p, ec);
        if (ec) {
          ec.clear();
          continue;
        }
        const uint64_t id = fpak::fnv1a64(rel_str);
        char id_buf[24];
        std::snprintf(id_buf, sizeof(id_buf), "0x%016llxULL", static_cast<unsigned long long>(id));
        total_bytes += static_cast<std::size_t>(sz);
        entries.push_back({
            {"id", std::string(id_buf)},
            {"kind", kind},
            {"path", rel_str},
            {"bytes", static_cast<uint64_t>(sz)},
        });
      }
    }

    const fs::path out_path = fs::path(opts.output).is_absolute() ? fs::path(opts.output) : (proj_dir / opts.output);
    const nlohmann::json manifest = {
        {"schema", reflet::compiler::assetsLockSchema()},
        {"total_entries", entries.size()},
        {"total_bytes", total_bytes},
        {"entries", std::move(entries)},
    };
    if (!writeAllText(out_path, manifest.dump(2) + "\n")) {
      std::fprintf(stderr, "ERROR: Failed to write asset manifest lockfile: %s\n", pathToUtf8(out_path).c_str());
      return 1;
    }
    std::printf("[reflet assets sync] wrote %zu asset(s) (%zu B) -> %s\n", manifest["total_entries"].get<std::size_t>(),
                total_bytes, pathToUtf8(out_path).c_str());
    return 0;
  }

}  // namespace reflet::cli
