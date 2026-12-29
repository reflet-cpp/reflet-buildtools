#pragma once

/// @file font_registry.h
/// @brief Multi-source font manager: `fontsource`, `bunny`, `google`, custom JSON font servers and direct URLs.
///
/// Layers (bottom-up):
///   1. Pure parsers (`parseFontsource*`, `parseBunnyList`, `parseCss2FontFaces`, `parseGoogleCatalog`,
///      `parseCustomFontRegistry`) — no I/O, unit-testable.
///   2. `FontRegistry` — catalog search, face resolution and download through `curl` into the global cache
///      `<cache>/reflet/fonts/<source>/<family_slug>/`.
///   3. Project helpers — `[fonts]` roundtrip in `reflet.toml`, install into `assets/fonts/`, and the
///      never-fatal `ensureDefaultFont` (auto-Lato).
///
/// No API keys are used anywhere; all providers are queried anonymously.

#include "cli/base/cli_context.h"

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace reflet::cli {

  inline constexpr std::string_view kDefaultFontFamily = "Lato";
  inline constexpr std::string_view kDefaultFontDir = "assets/fonts";

  /// @brief One searchable family in a provider catalog.
  struct FontCatalogEntry {
    std::string id;
    std::string family;
    std::string source;
    std::string category;
    std::vector<std::string> subsets;
    std::vector<int> weights;
    std::vector<std::string> styles;
  };

  /// @brief A single downloadable font file. `urls` is ordered by preference (ttf > otf > woff2 > woff).
  struct FontFace {
    std::string subset;  ///< Empty when the provider serves one file for every subset.
    int weight{400};
    bool italic{false};
    std::vector<std::string> urls;
  };

  /// @brief Provider-side description of one family (metadata + every known face).
  struct FontFamilyMeta {
    std::string id;
    std::string family;
    std::vector<std::string> subsets;
    std::vector<int> weights;
    std::vector<std::string> styles;
    std::vector<FontFace> faces;
  };

  /// @brief What the user asked for (`reflet font add Lato --weights 400,700 --subsets latin`).
  struct FontRequest {
    std::string family;
    std::vector<int> weights{400, 700};
    bool italic{false};
    std::vector<std::string> subsets{"latin"};
    std::string source{"auto"};       ///< auto | fontsource | bunny | google | url | <custom name>
    std::vector<std::string> urls{};  ///< Used by source "url".
  };

  struct FontSourceSpec {
    std::string name;
    std::string location;  ///< http(s) URL or local path of a custom JSON registry.
  };

  struct FontRegistryOptions {
    std::string fontsource_url{"https://api.fontsource.org"};
    std::string fontsource_cdn_url{"https://cdn.jsdelivr.net/fontsource/fonts"};
    std::string bunny_url{"https://fonts.bunny.net"};
    std::string google_url{"https://fonts.googleapis.com"};
    std::string google_catalog_url{"https://fonts.google.com/metadata/fonts"};
    std::string github_raw_url{"https://raw.githubusercontent.com/google/fonts/main"};
    std::filesystem::path cache_dir{};          ///< Root of the font cache (`<cacheDir>/reflet/fonts`).
    std::filesystem::path user_sources_file{};  ///< `<configDir>/reflet/font_sources.toml`.
    bool offline{false};                        ///< Never touch the network; cache only.
    int catalog_ttl_hours{24};

    /// @brief Defaults overridden by `REFLET_FONT_FONTSOURCE_URL`, `REFLET_FONT_FONTSOURCE_CDN_URL`,
    ///        `REFLET_FONT_BUNNY_URL`, `REFLET_FONT_GOOGLE_URL`, `REFLET_FONT_GOOGLE_CATALOG_URL`,
    ///        `REFLET_FONT_GITHUB_RAW_URL`, `REFLET_FONT_CACHE_DIR`, `REFLET_FONT_SOURCES_FILE`
    ///        and `REFLET_FONT_OFFLINE` (1/true/yes/on).
    [[nodiscard]] static FontRegistryOptions fromEnvironment();
  };

  /// @brief One file that now lives in the global cache.
  struct CachedFontFile {
    std::filesystem::path path;
    std::string filename;
    std::string subset;
    int weight{400};
    bool italic{false};
    std::string url;
  };

  struct FetchedFontFamily {
    std::string id;
    std::string family;
    std::string source;
    std::vector<CachedFontFile> files;
    std::vector<std::string> urls;     ///< Original URLs (source `url`).
    std::vector<std::string> missing;  ///< Requested combinations the provider does not offer.
    bool all_from_cache{false};
  };

  // ---------------------------------------------------------------------------------------------
  // Pure helpers / parsers
  // ---------------------------------------------------------------------------------------------

  [[nodiscard]] std::string fontSlug(std::string_view family);
  [[nodiscard]] bool isDirectFontUrl(std::string_view s);
  [[nodiscard]] std::string fontFormatFromUrl(std::string_view url);
  [[nodiscard]] std::string fontFileName(std::string_view slug, const FontFace& face, std::string_view ext);
  [[nodiscard]] int guessFontWeight(std::string_view name);
  [[nodiscard]] FontFace fontFaceFromUrl(std::string_view url);
  [[nodiscard]] std::string familyFromFontUrl(std::string_view url);
  [[nodiscard]] bool looksLikeFontData(std::string_view head);
  [[nodiscard]] std::string resolveRelativeUrl(std::string_view base, std::string_view ref);

  [[nodiscard]] bool parseFontsourceCatalog(std::string_view json_text,
                                            std::vector<FontCatalogEntry>& out,
                                            std::string& err);
  [[nodiscard]] bool parseFontsourceMetadata(std::string_view json_text, FontFamilyMeta& out, std::string& err);
  [[nodiscard]] bool parseBunnyList(std::string_view json_text, std::vector<FontCatalogEntry>& out, std::string& err);
  [[nodiscard]] bool parseGoogleCatalog(std::string_view json_text,
                                        std::vector<FontCatalogEntry>& out,
                                        std::string& err);
  /// @brief Parses a Google/Bunny `css2` response into faces (subset from `/* latin */` comments or file name).
  [[nodiscard]] std::vector<FontFace> parseCss2FontFaces(std::string_view css);
  [[nodiscard]] std::string buildCss2Url(std::string_view base,
                                         std::string_view family,
                                         const std::vector<int>& weights,
                                         bool italic);
  /// @brief Parses `{ "fonts": [ { id, family, subsets, weights, styles, files: { "400-normal": url } } ] }`.
  [[nodiscard]] bool parseCustomFontRegistry(std::string_view json_text,
                                             std::string_view base_location,
                                             std::vector<FontFamilyMeta>& out,
                                             std::string& err);

  // ---------------------------------------------------------------------------------------------
  // Registry (network + cache)
  // ---------------------------------------------------------------------------------------------

  class FontRegistry {
   public:
    struct Stats {
      int http_requests{0};
      int downloads{0};
      int cache_hits{0};
    };

    FontRegistry(const CliContext& ctx, FontRegistryOptions opts);

    void setCustomSources(std::vector<FontSourceSpec> sources);
    [[nodiscard]] const std::vector<FontSourceSpec>& customSources() const noexcept {
      return custom_sources_;
    }
    [[nodiscard]] const FontRegistryOptions& options() const noexcept {
      return opts_;
    }
    [[nodiscard]] const Stats& stats() const noexcept {
      return stats_;
    }
    [[nodiscard]] static bool isBuiltinSource(std::string_view name) noexcept;
    /// @brief Base URL shown by `reflet font sources` for a built-in provider.
    [[nodiscard]] std::string builtinSourceUrl(std::string_view name) const;

    /// @brief Searches the catalog of @p source (`all`, a built-in or a custom name). Per-provider failures are
    ///        appended to @p warnings; the call only fails when no provider produced a catalog.
    [[nodiscard]] bool search(std::string_view query,
                              std::string_view source,
                              std::string_view subset,
                              std::size_t limit,
                              std::vector<FontCatalogEntry>& out,
                              std::vector<std::string>& warnings,
                              std::string& err);

    /// @brief Resolves, downloads (or reuses cached files of) @p req into the global cache.
    [[nodiscard]] bool fetch(const FontRequest& req, FetchedFontFamily& out, std::string& err);

    /// @brief Copies cached files into @p dest_dir. @p installed receives the written file names.
    [[nodiscard]] static bool install(const FetchedFontFamily& family,
                                      const std::filesystem::path& dest_dir,
                                      std::vector<std::string>& installed,
                                      std::string& err);

   private:
    friend struct FontRegistryAccess;

    [[nodiscard]] bool fetchFromSource(const std::string& source,
                                       const FontRequest& req,
                                       FetchedFontFamily& out,
                                       std::string& err);
    [[nodiscard]] bool resolveFontsource(const FontRequest& req, FontFamilyMeta& meta, std::string& err);
    [[nodiscard]] bool resolveCss(const std::string& source,
                                  const FontRequest& req,
                                  FontFamilyMeta& meta,
                                  std::string& err);
    [[nodiscard]] bool resolveGoogle(const FontRequest& req, FontFamilyMeta& meta, std::string& err);
    [[nodiscard]] bool resolveCustom(const std::string& source,
                                     const FontRequest& req,
                                     FontFamilyMeta& meta,
                                     std::string& err);
    [[nodiscard]] bool loadCatalog(const std::string& source, std::vector<FontCatalogEntry>& out, std::string& err);
    [[nodiscard]] bool loadCustomRegistry(const FontSourceSpec& spec,
                                          std::vector<FontFamilyMeta>& out,
                                          std::string& err);
    [[nodiscard]] bool httpGetText(const std::string& url,
                                   const std::string& user_agent,
                                   std::string& body,
                                   std::string& err);
    [[nodiscard]] bool downloadFile(const std::string& url, const std::filesystem::path& dest, std::string& err);
    [[nodiscard]] bool downloadFace(const FontFace& face,
                                    const std::filesystem::path& dir,
                                    std::string_view slug,
                                    CachedFontFile& out,
                                    std::string& err);
    [[nodiscard]] std::filesystem::path familyCacheDir(std::string_view source, std::string_view slug) const;

    const CliContext& ctx_;
    FontRegistryOptions opts_;
    std::vector<FontSourceSpec> custom_sources_;
    std::set<std::string> unreachable_hosts_;
    Stats stats_{};
  };

  // ---------------------------------------------------------------------------------------------
  // Project integration (`reflet.toml` `[fonts]`)
  // ---------------------------------------------------------------------------------------------

  struct FontFamilyConfig {
    std::string family;
    std::string source{"fontsource"};
    std::vector<int> weights;
    std::vector<std::string> subsets;
    bool italic{false};
    std::vector<std::string> files;
    std::vector<std::string> urls;
  };

  struct FontsConfig {
    std::string dir{std::string(kDefaultFontDir)};
    std::string default_family;
    bool system_fonts{false};
    std::vector<FontFamilyConfig> families;
    std::vector<FontSourceSpec> sources;  ///< `[fonts.sources]`.

    [[nodiscard]] FontFamilyConfig* find(std::string_view family) noexcept;
    [[nodiscard]] const FontFamilyConfig* find(std::string_view family) const noexcept;
  };

  [[nodiscard]] FontsConfig readFontsConfig(const toml::table& doc);
  void writeFontsConfig(toml::table& doc, const FontsConfig& cfg);
  /// @brief Missing file is not an error (returns an empty config).
  [[nodiscard]] bool loadFontsConfigFile(const std::filesystem::path& toml_path, FontsConfig& out, std::string& err);
  [[nodiscard]] bool saveFontsConfigFile(const std::filesystem::path& toml_path,
                                         const FontsConfig& cfg,
                                         std::string& err);

  /// @brief Reads `[sources]` / `[fonts.sources]` from `<configDir>/reflet/font_sources.toml`.
  [[nodiscard]] std::vector<FontSourceSpec> loadUserFontSources(const std::filesystem::path& file);
  [[nodiscard]] bool saveUserFontSources(const std::filesystem::path& file,
                                         const std::vector<FontSourceSpec>& sources,
                                         std::string& err);
  /// @brief User sources first, then project `[fonts.sources]` (project wins on name clashes).
  [[nodiscard]] std::vector<FontSourceSpec> mergeFontSources(const std::vector<FontSourceSpec>& user,
                                                             const std::vector<FontSourceSpec>& project);

  /// @brief Fetches @p req, installs it into `<project_dir>/<cfg.dir or out_dir>` and records it in @p cfg.
  [[nodiscard]] bool installFontFamilyToProject(FontRegistry& registry,
                                                const std::filesystem::path& project_dir,
                                                FontsConfig& cfg,
                                                const FontRequest& req,
                                                std::string_view out_dir,
                                                bool make_default,
                                                FontFamilyConfig& installed,
                                                std::vector<std::string>& notes,
                                                std::string& err);

  /// @brief Rebuilds a `FontRequest` from a recorded `[fonts.families.X]` entry.
  [[nodiscard]] FontRequest fontRequestFromConfig(const FontFamilyConfig& fam);

  struct FontEnsureResult {
    bool already_configured{false};
    bool installed{false};
    std::string family;
    std::string source;
    std::vector<std::string> files;
    std::string warning;  ///< Non-empty when the download failed (offline etc.); never fatal.
  };

  /// @brief Core of auto-Lato: if @p cfg has no families and system fonts are off, downloads Lato
  ///        (fontsource -> bunny -> google), installs it and updates @p cfg. Never fails hard.
  [[nodiscard]] FontEnsureResult ensureDefaultFontFiles(const CliContext& ctx,
                                                        const std::filesystem::path& project_dir,
                                                        FontsConfig& cfg,
                                                        const FontRegistryOptions& opts);

  /// @brief `reflet.toml` wrapper around `ensureDefaultFontFiles` (loads and saves `[fonts]`).
  [[nodiscard]] FontEnsureResult ensureDefaultFont(
      const CliContext& ctx,
      const std::filesystem::path& toml_path,
      const FontRegistryOptions& opts = FontRegistryOptions::fromEnvironment());

  /// @brief Human readable warning ending with the `reflet font sync` hint.
  [[nodiscard]] std::string fontOfflineHint(std::string_view family, std::string_view reason);

}  // namespace reflet::cli
