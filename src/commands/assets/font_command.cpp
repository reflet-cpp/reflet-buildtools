#include "commands/assets/font_command.h"

#include "assets/fmts_baker.h"
#include "platform/paths.h"
#include "platform/process.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string_view>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    int runGenerator(const std::vector<std::string>& cmd) {
      if (cmd.empty()) {
        std::fprintf(stderr, "ERROR: --generate requires a command to execute.\n");
        return 1;
      }
      ProcessOptions opts;
      opts.merge_stderr = true;
      const ProcessResult res = runProcess(cmd, opts);
      if (!res.launched) {
        std::fprintf(stderr, "ERROR: Failed to launch generator executable: %s\n", cmd[0].c_str());
        return 1;
      }
      if (!res.stdout_text.empty()) {
        std::fwrite(res.stdout_text.data(), 1u, res.stdout_text.size(), stdout);
        if (res.stdout_text.back() != '\n') {
          std::fputc('\n', stdout);
        }
      }
      if (res.exit_code != 0) {
        return res.exit_code;
      }
      const bool has_charset = std::find(cmd.begin(), cmd.end(), "-charset") != cmd.end();
      if (has_charset && generatorOutputHasMissingGlyphs(res.stdout_text)) {
        std::fprintf(stderr,
                     "The font does not cover the requested charset. Choose another face or revise the ranges.\n");
        return 1;
      }
      return 0;
    }

    std::vector<std::string> splitCsv(std::string_view s) {
      std::vector<std::string> out;
      std::size_t pos = 0;
      while (pos <= s.size()) {
        const std::size_t sep = s.find(',', pos);
        const std::size_t len = (sep == std::string_view::npos) ? (s.size() - pos) : (sep - pos);
        const std::string_view tok = trimView(s.substr(pos, len));
        if (!tok.empty()) {
          out.emplace_back(tok);
        }
        if (sep == std::string_view::npos) {
          break;
        }
        pos = sep + 1u;
      }
      return out;
    }

    std::vector<int> parseWeights(std::string_view s) {
      std::vector<int> out;
      for (const auto& tok : splitCsv(s)) {
        const int w = std::atoi(tok.c_str());
        if (w > 0 && std::find(out.begin(), out.end(), w) == out.end()) {
          out.push_back(w);
        }
      }
      if (out.empty()) {
        out = {400, 700};
      }
      return out;
    }

    std::string joinInts(const std::vector<int>& vals) {
      std::string out;
      for (std::size_t i = 0; i < vals.size(); ++i) {
        if (i > 0) {
          out.push_back(',');
        }
        out += std::to_string(vals[i]);
      }
      return out;
    }

    std::string joinStrings(const std::vector<std::string>& vals) {
      std::string out;
      for (std::size_t i = 0; i < vals.size(); ++i) {
        if (i > 0) {
          out.push_back(',');
        }
        out += vals[i];
      }
      return out;
    }

    fs::path projectDirForToml(const std::string& toml_path) {
      const fs::path p(toml_path);
      return p.parent_path().empty() ? fs::path(".") : p.parent_path();
    }

  }  // namespace

  int runFontBakeFmtsCommand(const std::string& bin_path,
                             const std::string& json_path,
                             const std::string& out_path,
                             const std::vector<std::string>& generate_cmd) {
    if (!generate_cmd.empty()) {
      const int rc = runGenerator(generate_cmd);
      if (rc != 0) {
        return rc;
      }
    }

    const auto raw_opt = readAllBytes(fs::path(bin_path));
    if (!raw_opt) {
      std::fprintf(stderr, "ERROR: Failed to read atlas binary: %s\n", bin_path.c_str());
      return 1;
    }
    const auto json_opt = readAllText(fs::path(json_path));
    if (!json_opt) {
      std::fprintf(stderr, "ERROR: Failed to read atlas JSON: %s\n", json_path.c_str());
      return 1;
    }

    std::vector<uint8_t> fmts_bytes;
    FmtsBuildStats stats{};
    std::string err;
    if (!encodeFmtsFromMemory(*raw_opt, *json_opt, fmts_bytes, stats, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    if (!writeAllBytes(fs::path(out_path), fmts_bytes)) {
      std::fprintf(stderr, "ERROR: Failed to write output FMTS file: %s\n", out_path.c_str());
      return 1;
    }

    std::printf("wrote %s: %ux%u pxrange=%.6g glyphs=%u px=%zu\n", out_path.c_str(), static_cast<unsigned>(stats.width),
                static_cast<unsigned>(stats.height), static_cast<double>(stats.pxrange),
                static_cast<unsigned>(stats.glyph_count), stats.pixel_bytes);
    return 0;
  }

  int runFontSearchCommand(const CliContext& ctx,
                           const FontSearchOptions& opts,
                           const FontRegistryOptions& reg_opts) {
    FontsConfig cfg;
    std::string cfg_err;
    (void)loadFontsConfigFile(fs::path(opts.toml_path), cfg, cfg_err);

    FontRegistry registry(ctx, reg_opts);
    registry.setCustomSources(mergeFontSources(loadUserFontSources(reg_opts.user_sources_file), cfg.sources));

    std::vector<FontCatalogEntry> entries;
    std::vector<std::string> warnings;
    std::string err;
    if (!registry.search(opts.query, opts.source, opts.subset, opts.limit, entries, warnings, err)) {
      std::fprintf(stderr, "ERROR: Font search failed: %s\n", err.c_str());
      return 1;
    }
    for (const auto& w : warnings) {
      std::fprintf(stderr, "WARN: %s\n", w.c_str());
    }
    if (entries.empty()) {
      std::printf("No fonts matched '%s'.\n", opts.query.c_str());
      return 0;
    }
    for (const auto& e : entries) {
      std::printf("%-28s [%-10s] weights=%s subsets=%s\n", e.family.c_str(), e.source.c_str(),
                  joinInts(e.weights).c_str(), joinStrings(e.subsets).c_str());
    }
    return 0;
  }

  int runFontAddCommand(const CliContext& ctx,
                        const FontAddOptions& opts,
                        const FontRegistryOptions& reg_opts) {
    const fs::path toml_path(opts.toml_path);
    const fs::path project_dir = projectDirForToml(opts.toml_path);

    FontsConfig cfg;
    std::string err;
    if (!loadFontsConfigFile(toml_path, cfg, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    FontRegistry registry(ctx, reg_opts);
    registry.setCustomSources(mergeFontSources(loadUserFontSources(reg_opts.user_sources_file), cfg.sources));

    FontRequest req;
    req.family = opts.family_or_url;
    req.weights = parseWeights(opts.weights);
    req.italic = opts.italic;
    req.subsets = splitCsv(opts.subsets);
    if (req.subsets.empty()) {
      req.subsets = {"latin"};
    }
    req.source = isDirectFontUrl(opts.family_or_url) ? "url" : opts.source;

    FontFamilyConfig installed;
    std::vector<std::string> notes;
    if (!installFontFamilyToProject(registry, project_dir, cfg, req, opts.out_dir, opts.make_default, installed, notes,
                                    err)) {
      std::fprintf(stderr, "ERROR: Failed to install font '%s': %s\n", opts.family_or_url.c_str(), err.c_str());
      return 1;
    }
    if (!saveFontsConfigFile(toml_path, cfg, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    for (const auto& n : notes) {
      std::fprintf(stderr, "WARN: %s\n", n.c_str());
    }
    std::printf("Installed font '%s' from %s (%zu file(s)) into %s%s\n", installed.family.c_str(),
                installed.source.c_str(), installed.files.size(), cfg.dir.c_str(),
                cfg.default_family == installed.family ? " [default]" : "");
    return 0;
  }

  int runFontListCommand(const std::string& toml_path) {
    FontsConfig cfg;
    std::string err;
    if (!loadFontsConfigFile(fs::path(toml_path), cfg, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (cfg.families.empty()) {
      std::printf("No fonts configured in %s (system_fonts=%s).\n", toml_path.c_str(),
                  cfg.system_fonts ? "true" : "false");
      return 0;
    }
    std::printf("Font directory: %s\n", cfg.dir.c_str());
    for (const auto& f : cfg.families) {
      const bool is_def = fontSlug(f.family) == fontSlug(cfg.default_family);
      std::printf("%s %-24s [%-10s] weights=%s subsets=%s files=%zu\n", is_def ? "*" : " ", f.family.c_str(),
                  f.source.c_str(), joinInts(f.weights).c_str(), joinStrings(f.subsets).c_str(), f.files.size());
    }
    return 0;
  }

  int runFontRemoveCommand(const FontRemoveOptions& opts) {
    const fs::path toml_path(opts.toml_path);
    const fs::path project_dir = projectDirForToml(opts.toml_path);

    FontsConfig cfg;
    std::string err;
    if (!loadFontsConfigFile(toml_path, cfg, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    const std::string want = fontSlug(opts.family);
    auto it = std::find_if(cfg.families.begin(), cfg.families.end(), [&](const FontFamilyConfig& f) {
      return fontSlug(f.family) == want;
    });
    if (it == cfg.families.end()) {
      std::fprintf(stderr, "ERROR: Font '%s' is not configured in %s.\n", opts.family.c_str(), opts.toml_path.c_str());
      return 1;
    }

    const FontFamilyConfig removed = *it;
    cfg.families.erase(it);
    if (fontSlug(cfg.default_family) == want) {
      cfg.default_family = cfg.families.empty() ? std::string{} : cfg.families.front().family;
    }

    if (opts.delete_files) {
      const fs::path dir = fs::path(cfg.dir).is_absolute() ? fs::path(cfg.dir) : (project_dir / cfg.dir);
      std::error_code ec;
      for (const auto& fname : removed.files) {
        fs::remove(dir / fname, ec);
      }
    }

    if (!saveFontsConfigFile(toml_path, cfg, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::printf("Removed font '%s' from %s%s\n", removed.family.c_str(), opts.toml_path.c_str(),
                opts.delete_files ? " (deleted files)" : "");
    return 0;
  }

  int runFontDefaultCommand(const std::string& family, const std::string& toml_path) {
    FontsConfig cfg;
    std::string err;
    if (!loadFontsConfigFile(fs::path(toml_path), cfg, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    const FontFamilyConfig* found = cfg.find(family);
    if (!found) {
      std::fprintf(stderr, "ERROR: Font '%s' is not installed in %s. Run 'reflet font add %s' first.\n", family.c_str(),
                   toml_path.c_str(), family.c_str());
      return 1;
    }
    cfg.default_family = found->family;
    if (!saveFontsConfigFile(fs::path(toml_path), cfg, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::printf("Default font set to '%s'.\n", cfg.default_family.c_str());
    return 0;
  }

  int runFontSyncCommand(const CliContext& ctx,
                         const FontSyncOptions& opts,
                         const FontRegistryOptions& reg_opts) {
    const fs::path toml_path(opts.toml_path);
    const fs::path project_dir = projectDirForToml(opts.toml_path);

    FontsConfig cfg;
    std::string err;
    if (!loadFontsConfigFile(toml_path, cfg, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (!opts.out_dir.empty()) {
      cfg.dir = opts.out_dir;
    }

    if (cfg.families.empty()) {
      if (cfg.system_fonts) {
        std::printf("system_fonts is enabled and no project fonts are declared; nothing to sync.\n");
        return 0;
      }
      const FontEnsureResult ensured = ensureDefaultFontFiles(ctx, project_dir, cfg, reg_opts);
      if (ensured.installed) {
        if (!saveFontsConfigFile(toml_path, cfg, err)) {
          std::fprintf(stderr, "ERROR: %s\n", err.c_str());
          return 1;
        }
        std::printf("Installed default font '%s' from %s (%zu file(s)) into %s\n", ensured.family.c_str(),
                    ensured.source.c_str(), ensured.files.size(), cfg.dir.c_str());
        return 0;
      }
      if (!ensured.warning.empty()) {
        std::fprintf(stderr, "%s\n", ensured.warning.c_str());
      }
      return 1;
    }

    FontRegistry registry(ctx, reg_opts);
    registry.setCustomSources(mergeFontSources(loadUserFontSources(reg_opts.user_sources_file), cfg.sources));

    int failures = 0;
    for (const auto& fam : std::vector<FontFamilyConfig>(cfg.families)) {
      const FontRequest req = fontRequestFromConfig(fam);
      FontFamilyConfig installed;
      std::vector<std::string> notes;
      std::string ferr;
      if (!installFontFamilyToProject(registry, project_dir, cfg, req, cfg.dir, false, installed, notes, ferr)) {
        std::fprintf(stderr, "WARN: Failed to sync '%s': %s\n", fam.family.c_str(), ferr.c_str());
        ++failures;
        continue;
      }
      for (const auto& n : notes) {
        std::fprintf(stderr, "WARN: %s: %s\n", fam.family.c_str(), n.c_str());
      }
      std::printf("Synced '%s' from %s (%zu file(s))\n", installed.family.c_str(), installed.source.c_str(),
                  installed.files.size());
    }

    if (!saveFontsConfigFile(toml_path, cfg, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    return failures == 0 ? 0 : 1;
  }

  int runFontSourcesListCommand(const std::string& toml_path, const FontRegistryOptions& reg_opts) {
    FontsConfig cfg;
    std::string err;
    (void)loadFontsConfigFile(fs::path(toml_path), cfg, err);

    std::printf("Built-in sources:\n");
    std::printf("  %-16s %s\n", "fontsource", reg_opts.fontsource_url.c_str());
    std::printf("  %-16s %s\n", "bunny", reg_opts.bunny_url.c_str());
    std::printf("  %-16s %s\n", "google", reg_opts.google_url.c_str());

    const auto merged = mergeFontSources(loadUserFontSources(reg_opts.user_sources_file), cfg.sources);
    if (!merged.empty()) {
      std::printf("Custom sources:\n");
      for (const auto& s : merged) {
        std::printf("  %-16s %s\n", s.name.c_str(), s.location.c_str());
      }
    }
    return 0;
  }

  int runFontSourcesAddCommand(const std::string& name,
                               const std::string& url,
                               const FontRegistryOptions& reg_opts) {
    if (name.empty() || url.empty()) {
      std::fprintf(stderr, "ERROR: Both source name and URL/path are required.\n");
      return 1;
    }
    if (FontRegistry::isBuiltinSource(name) || toLowerAscii(name) == "all" || toLowerAscii(name) == "auto") {
      std::fprintf(stderr, "ERROR: Cannot override built-in source name '%s'.\n", name.c_str());
      return 1;
    }
    auto sources = loadUserFontSources(reg_opts.user_sources_file);
    const std::string lower = toLowerAscii(name);
    auto it = std::find_if(sources.begin(), sources.end(), [&](const FontSourceSpec& s) {
      return toLowerAscii(s.name) == lower;
    });
    if (it != sources.end()) {
      it->location = url;
    } else {
      sources.push_back({name, url});
    }
    std::string err;
    if (!saveUserFontSources(reg_opts.user_sources_file, sources, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::printf("Added font source '%s' -> %s\n", name.c_str(), url.c_str());
    return 0;
  }

  int runFontSourcesRemoveCommand(const std::string& name, const FontRegistryOptions& reg_opts) {
    auto sources = loadUserFontSources(reg_opts.user_sources_file);
    const std::string lower = toLowerAscii(name);
    auto it = std::find_if(sources.begin(), sources.end(), [&](const FontSourceSpec& s) {
      return toLowerAscii(s.name) == lower;
    });
    if (it == sources.end()) {
      std::fprintf(stderr, "ERROR: Custom font source '%s' not found.\n", name.c_str());
      return 1;
    }
    sources.erase(it);
    std::string err;
    if (!saveUserFontSources(reg_opts.user_sources_file, sources, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::printf("Removed font source '%s'\n", name.c_str());
    return 0;
  }

}  // namespace reflet::cli
