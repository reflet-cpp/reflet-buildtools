#include "cli/base/cli_context.h"
#include "cli/base/version.h"
#include "cli/commands/assets/assets_command.h"
#include "cli/commands/assets/font_command.h"
#include "cli/commands/build/build_command.h"
#include "cli/commands/build/dev_command.h"
#include "cli/commands/build/package_command.h"
#include "cli/commands/build/release_command.h"
#include "cli/commands/env/doctor_command.h"
#include "cli/commands/env/schema_command.h"
#include "cli/commands/env/setup_command.h"
#include "cli/commands/ota/diff_command.h"
#include "cli/commands/ota/patch_command.h"
#include "cli/commands/project/config_command.h"
#include "cli/commands/project/create_command.h"
#include "cli/commands/project/migrate_command.h"
#include "cli/commands/project/platform_command.h"
#include "cli/commands/project/upgrade_command.h"
#include "cli/commands/registry/kit_command.h"
#include "cli/github/release/publish_client.h"
#include "cli/platform/paths.h"
#include "compiler/driver/compiler_cli.h"
#include "compiler/font/fmts_baker.h"
#include "compiler/pack/fpak_packer.h"

#include <CLI/CLI.hpp>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

  void registerPackFlags(CLI::App* cmd, reflet::compiler::PackOptions& opts) {
    cmd->add_option("--out", opts.out_path, "Output .fpak bundle path")->required();
    cmd->add_option("--key", opts.hmac_key, "Sign bundle with HMAC-SHA256");
    cmd->add_option("--ed25519-key", opts.ed25519_key, "Sign bundle with Ed25519 seed (file or 64-char hex)");
    cmd->add_option("--compression", opts.compression, "Entry compression: none | lz4 | zstd | lzma | auto")
        ->check(CLI::IsMember({"none", "lz4", "zstd", "lzma", "auto"}));
    cmd->add_flag("--no-sign", opts.no_sign, "Skip SHA-256 / HMAC manifest signing");
    cmd->add_flag("--preserve-dirs", opts.preserve_dirs, "Preserve relative paths inside directory inputs");
    cmd->add_flag("--verbose", opts.verbose, "Print each packed entry");
    cmd->add_option("--exclude", opts.excludes, "Exclude matching filenames/relative paths (repeatable)");
    cmd->add_option("--shaders", opts.shader_dirs, "Pack shaders recursively (auto-detects cs_* compute)");
    cmd->add_option("--shader-file", opts.shader_files, "Pack a single shader file");
    cmd->add_option("--fonts", opts.font_dirs, "Pack .fmts font atlases recursively");
    cmd->add_option("--font-file", opts.font_files, "Pack a single .fmts font file");
    cmd->add_option("--assets", opts.asset_dirs, "Pack generic assets recursively");
    cmd->add_option("--file", opts.asset_files, "Pack a single generic asset file");
    cmd->add_option("--pipelines", opts.pipeline_dirs, "Pack pipeline blobs recursively");
    cmd->add_option("--pipeline-file", opts.pipeline_files, "Pack a single pipeline blob file");
  }

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 2 && (std::strcmp(argv[1], "shader") == 0 || std::strcmp(argv[1], "embed") == 0)) {
    return reflet::compiler::runCompilerCommand(argc, argv);
  }

  CLI::App app{"Reflet CLI — standalone toolchain for building, packaging, and patching Reflet apps", "reflet"};
  app.require_subcommand(1);

  reflet::cli::CliContext ctx;
  std::string cli_cache_dir;
  bool cli_local_cache = false;
  app.add_option("--reflet-root", ctx.explicit_reflet_root, "Path to the Reflet engine repository root");
  app.add_option("--cache-dir", cli_cache_dir, "Override Reflet cache directory (hermetic/project-local mode)");
  app.add_flag("--local-cache", cli_local_cache, "Use project-local ./.reflet cache directory instead of global cache");
  app.add_flag("-v,--verbose", ctx.verbose, "Enable verbose output");
  app.parse_complete_callback([&]() {
    if (!cli_cache_dir.empty()) {
      reflet::cli::setActiveRefletCacheDir(cli_cache_dir);
    } else if (cli_local_cache) {
      reflet::cli::setActiveRefletCacheDir(std::filesystem::path(".") / ".reflet");
    } else {
      reflet::cli::activateProjectCacheFromToml(".");
    }
  });
  app.set_version_flag("-V,--version", std::string(reflet::cli::kCliName) + " " +
                                           std::string(reflet::cli::kCliVersion) + " (" +
                                           std::string(reflet::cli::hostOsName()) + "-" +
                                           std::string(reflet::cli::hostArchName()) + ")");

  int exit_code = 0;

  // State structs live for the full duration of `app.parse(argc, argv)`.
  struct DoctorArgs {
    bool json{false};
    bool verbose{false};
  } doctor_args;

  struct SetupArgs {
    std::string tool{"all"};
    bool check_only{false};
    bool update{false};
  } setup_args;

  reflet::cli::CreateOptions create_opts;

  struct ConfigSyncArgs {
    std::string file{"reflet.toml"};
    std::string out{"reflet.config.cmake"};
  } config_args;

  reflet::compiler::PackOptions pack_opts;

  struct FontBakeArgs {
    std::string bin_path;
    std::string json_path;
    std::string out_path;
    std::vector<std::string> gen_cmd;
  } font_args;

  reflet::cli::FontSearchOptions font_search_opts;
  reflet::cli::FontAddOptions font_add_opts;
  reflet::cli::FontRemoveOptions font_remove_opts;
  reflet::cli::FontSyncOptions font_sync_opts;
  std::string font_default_family;
  std::string font_source_name;
  std::string font_source_url;
  std::string font_toml_path{"reflet.toml"};

  reflet::cli::AssetsFetchOptions assets_fetch_opts;
  reflet::cli::AssetsStripOptions assets_strip_opts;

  struct AssetsPackArgs {
    std::string in_dir;
    std::string kind{"asset"};
    reflet::compiler::PackOptions opts;
  } assets_pack_args;

  std::string assets_clean_dir;

  reflet::cli::ReleaseCreateOptions release_opts;
  reflet::cli::ReleasePublishOptions release_pub_opts;
  reflet::cli::PatchCreateOptions patch_create_opts;
  reflet::cli::PatchPublishOptions patch_pub_opts;
  reflet::cli::PatchRolloutOptions patch_rollout_opts;
  reflet::cli::PatchRollbackOptions patch_rollback_opts;

  struct PatchInspectArgs {
    std::string file;
    std::string key;
    std::string ed25519_pub;
  } patch_inspect_args;

  std::string patch_keygen_out{"."};

  reflet::cli::PatchVerifyOptions patch_verify_opts;
  reflet::cli::DiffOptions diff_opts;
  reflet::cli::ApplyOptions apply_opts;
  struct PlatformArgs {
    std::string spec;
    bool delete_files{false};
    bool force{false};
    bool dry_run{false};
    std::string file{"reflet.toml"};
  } platform_args;

  reflet::cli::ProjectSetOptions project_set_opts;
  reflet::cli::BuildOptions build_opts;
  reflet::cli::BuildOptions run_opts;
  reflet::cli::LogsOptions logs_opts;
  reflet::cli::TestOptions test_opts;
  reflet::cli::PackageOptions pkg_opts;
  bool devices_json = false;
  bool clean_all = false;

  // reflet doctor
  {
    auto* cmd = app.add_subcommand("doctor", "Inspect toolchain, SDKs, GPU, companion tools & GitHub auth");
    cmd->add_flag("--json", doctor_args.json, "Emit machine-readable JSON report");
    cmd->add_flag("-v,--verbose", doctor_args.verbose, "Show detailed compiler and tool versions");
    cmd->callback([&]() {
      exit_code = reflet::cli::runDoctorCommand(ctx, ctx.verbose || doctor_args.verbose, doctor_args.json);
    });
  }

  // reflet setup
  {
    auto* cmd = app.add_subcommand("setup", "Download or inspect companion tools and SDK toolchains");
    cmd->add_option("--tool", setup_args.tool,
                    "Tool to install/inspect: refletc | keepsync | hb-subset | shaderc | msdf-atlas-gen | gradle | "
                    "emsdk | android | all");
    cmd->add_flag("--check", setup_args.check_only, "Only check presence without downloading");
    cmd->add_flag("--update,--force-update", setup_args.update,
                  "Refresh latest versions and update installed toolchains");
    cmd->callback([&]() {
      exit_code = reflet::cli::runSetupCommand(ctx, setup_args.tool, setup_args.check_only, setup_args.update);
    });
  }

  // reflet schema
  static bool schema_json = false;
  static std::string schema_name;
  {
    auto* schema = app.add_subcommand("schema", "List or print embedded JSON Schemas for Reflet manifests");
    schema->require_subcommand(1);
    auto* list_cmd = schema->add_subcommand("list", "List embedded JSON Schemas and their $id URLs");
    list_cmd->add_flag("--json", schema_json, "Emit machine-readable JSON array");
    list_cmd->callback([&]() { exit_code = reflet::cli::runSchemaListCommand(schema_json); });

    auto* print_cmd = schema->add_subcommand("print", "Print a JSON Schema document to stdout");
    print_cmd->add_option("name", schema_name, "Schema filename or stem (e.g. reflet.toml or assets-manifest)")
        ->required();
    print_cmd->callback([&]() { exit_code = reflet::cli::runSchemaPrintCommand(schema_name); });
  }

  // reflet create
  {
    auto* cmd = app.add_subcommand("create", "Scaffold a new Reflet application project");
    cmd->add_option("name", create_opts.name, "Project name")->required();
    cmd->add_option("--dir", create_opts.parent_dir, "Parent directory");
    cmd->add_option("--template", create_opts.tmpl, "Project template: app | material | cupertino | embedded")
        ->check(CLI::IsMember({"app", "material", "cupertino", "embedded"}));
    cmd->add_option("--preset", create_opts.preset, "Material default preset: m2 | m3 | expressive")
        ->check(CLI::IsMember({"m2", "m3", "expressive"}));
    auto* kits_opt = cmd->add_option("--kits", create_opts.kits, "Kits to enable (comma-separated or repeatable)");
    auto* kit_source_opt =
        cmd->add_option("--kit-source", create_opts.kit_source, "Kit source: local | submodule | github")
            ->check(CLI::IsMember({"local", "submodule", "github"}));
    cmd->add_option("--toolchain-storage", create_opts.toolchain_storage,
                    "Toolchain/cache storage: global | project (default: global)")
        ->check(CLI::IsMember({"global", "project"}));
    cmd->add_option("--cache-dir", create_opts.cache_dir,
                    "Relative cache directory when --toolchain-storage project (default: .reflet)");
    cmd->add_flag("--local-cache", create_opts.local_cache,
                  "Store toolchain, tools, and fetched deps inside project .reflet/ (hermetic mode)");
    cmd->add_flag("--init-submodules", create_opts.init_submodules,
                  "Initialize git and add third_party/reflet submodule when --kit-source submodule");
    cmd->add_option("--assets", create_opts.assets_mode, "Asset mode: embedded | fpak | directory")
        ->check(CLI::IsMember({"embedded", "fpak", "directory"}));
    cmd->add_flag("--strip-fonts", create_opts.strip_fonts, "Add [assets.strip] and [assets.msdf] sections");
    cmd->add_flag("--no-default-font", create_opts.no_default_font,
                  "Skip auto-downloading the default Lato font into assets/fonts/");
    cmd->add_flag("--traceql", create_opts.traceql, "Enable TraceQL telemetry bridge");
    cmd->add_flag("--ota", create_opts.ota, "Add Shorebird-style [patch] OTA section and ota kit");
    cmd->add_option("--reflet-path", create_opts.reflet_path, "Path to Reflet engine checkout");
    cmd->add_option("--platforms", create_opts.platforms,
                    "Target platforms CSV: linux,windows,macos,android,web (aliases: desktop, mobile, all)");
    cmd->add_option("--org", create_opts.org, "Reverse-DNS organization identifier (default: com.example)");
    cmd->callback([&, kits_opt, kit_source_opt]() {
      create_opts.kits_specified = kits_opt->count() > 0;
      create_opts.kit_source_explicit = kit_source_opt->count() > 0;
      exit_code = reflet::cli::runCreateCommand(ctx, create_opts);
    });
  }

  // reflet migrate
  reflet::cli::MigrateOptions migrate_opts;
  {
    auto* cmd =
        app.add_subcommand("migrate", "Migrate reflet.toml to the latest schema version and remove deprecated keys");
    cmd->add_option("--file", migrate_opts.toml_path, "Input reflet.toml path");
    cmd->add_flag("--dry-run", migrate_opts.dry_run, "Show planned migration actions without modifying files");
    cmd->add_option("--to", migrate_opts.target_version, "Target schema version (default: latest)");
    cmd->callback([&]() { exit_code = reflet::cli::runMigrateCommand(ctx, migrate_opts); });
  }

  // reflet upgrade
  reflet::cli::UpgradeOptions upgrade_opts;
  {
    auto* cmd = app.add_subcommand("upgrade", "Upgrade project schema, engine pin, kits, tools & platform scaffolds");
    cmd->add_option("--file", upgrade_opts.toml_path, "Input reflet.toml path");
    cmd->add_option("--engine", upgrade_opts.engine_version, "Target Reflet engine version/tag to pin");
    cmd->add_flag("--kits", upgrade_opts.kits, "Refresh kit registry metadata");
    cmd->add_flag("--tools", upgrade_opts.tools, "Check/upgrade companion tools (refletc, keepsync, shaderc, ...)");
    cmd->add_flag("--platforms", upgrade_opts.platforms, "Update managed regions in platform scaffolds");
    cmd->add_flag("--dry-run", upgrade_opts.dry_run, "Preview upgrades without writing changes");
    cmd->add_flag("--offline", upgrade_opts.offline, "Skip network refreshes and downloads");
    cmd->callback([&]() { exit_code = reflet::cli::runUpgradeCommand(ctx, upgrade_opts); });
  }

  // reflet config sync
  {
    auto* cfg = app.add_subcommand("config", "Manage reflet.toml and generated CMake config");
    cfg->require_subcommand(1);
    auto* sync = cfg->add_subcommand("sync", "Generate flag-free reflet.config.cmake from reflet.toml");
    sync->add_option("--file", config_args.file, "Input reflet.toml path");
    sync->add_option("--out", config_args.out, "Output reflet.config.cmake path");
    sync->callback([&]() { exit_code = reflet::cli::runConfigSyncCommand(config_args.file, config_args.out); });
  }

  // reflet pack
  {
    auto* cmd = app.add_subcommand("pack", "Pack assets, shaders, fonts & pipelines into a .fpak bundle");
    registerPackFlags(cmd, pack_opts);
    cmd->callback([&]() { exit_code = reflet::compiler::runPackCommand(pack_opts); });
  }

  // reflet font <search|add|list|remove|default|sync|sources|bake-fmts>
  {
    auto* font = app.add_subcommand("font", "Download, manage, and bake project fonts");
    font->require_subcommand(1);

    auto* search = font->add_subcommand("search", "Search fonts across Fontsource, Bunny, Google, and custom sources");
    search->add_option("query", font_search_opts.query, "Font family search query")->required();
    search->add_option("--source", font_search_opts.source, "Provider: all | fontsource | bunny | google | <custom>");
    search->add_option("--subset", font_search_opts.subset, "Filter by subset (e.g. latin, cyrillic)");
    search->add_option("--limit", font_search_opts.limit, "Maximum results (default: 20)");
    search->add_option("--file", font_search_opts.toml_path, "Path to reflet.toml");
    search->callback([&]() { exit_code = reflet::cli::runFontSearchCommand(ctx, font_search_opts); });

    auto* add = font->add_subcommand("add", "Download and install a font family or direct URL into the project");
    add->add_option("family_or_url", font_add_opts.family_or_url, "Font family name or direct .ttf/.otf/.woff2 URL")
        ->required();
    add->add_option("--weights", font_add_opts.weights, "Comma-separated weights (default: 400,700)");
    add->add_flag("--italic", font_add_opts.italic, "Include italic variants");
    add->add_option("--subsets", font_add_opts.subsets, "Comma-separated subsets (default: latin)");
    add->add_option("--source", font_add_opts.source, "Provider: auto | fontsource | bunny | google | url | <custom>");
    add->add_flag("--default", font_add_opts.make_default, "Set as [fonts].default");
    add->add_option("--out", font_add_opts.out_dir, "Output font directory (default: assets/fonts)");
    add->add_option("--file", font_add_opts.toml_path, "Path to reflet.toml");
    add->callback([&]() { exit_code = reflet::cli::runFontAddCommand(ctx, font_add_opts); });

    auto* list = font->add_subcommand("list", "List fonts configured in reflet.toml");
    list->add_option("--file", font_toml_path, "Path to reflet.toml");
    list->callback([&]() { exit_code = reflet::cli::runFontListCommand(font_toml_path); });

    auto* remove = font->add_subcommand("remove", "Remove a font family from reflet.toml");
    remove->add_option("family", font_remove_opts.family, "Font family name")->required();
    remove->add_flag("--delete-files", font_remove_opts.delete_files, "Also delete installed font files");
    remove->add_option("--file", font_remove_opts.toml_path, "Path to reflet.toml");
    remove->callback([&]() { exit_code = reflet::cli::runFontRemoveCommand(font_remove_opts); });

    auto* def = font->add_subcommand("default", "Set the project default font family");
    def->add_option("family", font_default_family, "Installed font family name")->required();
    def->add_option("--file", font_toml_path, "Path to reflet.toml");
    def->callback([&]() { exit_code = reflet::cli::runFontDefaultCommand(font_default_family, font_toml_path); });

    auto* sync = font->add_subcommand("sync", "Install declared fonts (or auto-fetch Lato when none declared)");
    sync->add_option("--out", font_sync_opts.out_dir, "Output font directory (default: assets/fonts)");
    sync->add_option("--file", font_sync_opts.toml_path, "Path to reflet.toml");
    sync->callback([&]() { exit_code = reflet::cli::runFontSyncCommand(ctx, font_sync_opts); });

    auto* sources = font->add_subcommand("sources", "Manage custom JSON font server sources");
    auto* src_list = sources->add_subcommand("list", "List built-in and custom font sources");
    src_list->add_option("--file", font_toml_path, "Path to reflet.toml");
    src_list->callback([&]() { exit_code = reflet::cli::runFontSourcesListCommand(font_toml_path); });

    auto* src_add = sources->add_subcommand("add", "Add or update a custom JSON font source");
    src_add->add_option("name", font_source_name, "Source name")->required();
    src_add->add_option("url", font_source_url, "JSON registry URL or local path")->required();
    src_add->callback([&]() { exit_code = reflet::cli::runFontSourcesAddCommand(font_source_name, font_source_url); });

    auto* src_rm = sources->add_subcommand("remove", "Remove a custom JSON font source");
    src_rm->add_option("name", font_source_name, "Source name")->required();
    src_rm->callback([&]() { exit_code = reflet::cli::runFontSourcesRemoveCommand(font_source_name); });

    sources->callback([&]() {
      if (sources->get_subcommands().empty()) {
        exit_code = reflet::cli::runFontSourcesListCommand(font_toml_path);
      }
    });

    auto* bake = font->add_subcommand("bake-fmts", "Convert msdf-atlas-gen .bin + .json to .fmts v1");
    bake->add_option("atlas_bin", font_args.bin_path, "Input RGBA8 atlas .bin")->required();
    bake->add_option("atlas_json", font_args.json_path, "Input msdf-atlas-gen .json")->required();
    bake->add_option("out_fmts", font_args.out_path, "Output .fmts file")->required();
    bake->add_option("--generate", font_args.gen_cmd,
                     "Optional trailing generator command (enforces -charset coverage)")
        ->expected(1, -1);
    bake->allow_extras();
    bake->callback([&, bake]() {
      std::vector<std::string> full_gen = font_args.gen_cmd;
      const auto extras = bake->remaining();
      full_gen.insert(full_gen.end(), extras.begin(), extras.end());
      exit_code =
          reflet::compiler::runFmtsBakeCommand(font_args.bin_path, font_args.json_path, font_args.out_path, full_gen);
    });
  }

  // reflet assets <fetch|strip|pack|clean>
  {
    auto* assets = app.add_subcommand("assets", "Manage upstream assets, glyph subsetting & .fpak bundles");
    assets->require_subcommand(1);

    auto* fetch = assets->add_subcommand("fetch", "Fetch pinned upstream assets into local directory");
    fetch->add_option("--kit", assets_fetch_opts.kit, "Kit identifier (default: material)");
    fetch->add_option("--out", assets_fetch_opts.out_dir, "Output directory");
    fetch->add_option("--track", assets_fetch_opts.track, "Only fetch a specific track");
    fetch->add_flag("--force", assets_fetch_opts.force, "Re-download existing files");
    fetch->add_flag("--keep-old", assets_fetch_opts.keep_old, "Do not prune stale lockfile-tracked assets");
    fetch->callback([&]() { exit_code = reflet::cli::runAssetsFetchCommand(ctx, assets_fetch_opts); });

    auto* strip = assets->add_subcommand("strip", "Scan sources for MaterialIcon usage and subset fonts");
    strip->add_option("--src", assets_strip_opts.src_dirs, "Source files/directories to scan")
        ->required()
        ->expected(1, -1);
    strip->add_option("--out", assets_strip_opts.out_dir, "Output directory")->required();
    strip->add_option("--icons-font", assets_strip_opts.icons_font, "Input Material Symbols TTF font");
    strip->add_option("--text-font", assets_strip_opts.text_font, "Input UI/text TTF font");
    strip->add_option("--ranges", assets_strip_opts.ranges, "Unicode ranges for --text-font (default: U+0020-007E)");
    strip->add_option("--extra-icons", assets_strip_opts.extra_icons, "Extra icon enum or snake_case names (CSV)");
    strip->add_option("--variations", assets_strip_opts.variations, "OpenType axis bounds/values (e.g. wght=400..700)");
    strip->add_option("--codepoints", assets_strip_opts.codepoints_file, "Optional .codepoints supplement");
    strip->add_option("--emit-header", assets_strip_opts.emit_header, "Emit reflet_used_icons.h");
    strip->add_flag("--allow-unstripped", assets_strip_opts.allow_unstripped,
                    "Copy full font with warning if hb-subset/pyftsubset is missing");
    strip->callback([&]() { exit_code = reflet::cli::runAssetsStripCommand(ctx, assets_strip_opts); });

    auto* pack = assets->add_subcommand("pack", "Pack an asset directory into a .fpak bundle");
    pack->add_option("--in", assets_pack_args.in_dir, "Input directory shorthand");
    pack->add_option("--kind", assets_pack_args.kind, "Entry kind for --in: asset | shader | font | pipeline")
        ->check(CLI::IsMember({"asset", "shader", "font", "pipeline"}));
    registerPackFlags(pack, assets_pack_args.opts);
    pack->callback([&]() {
      exit_code =
          reflet::cli::runAssetsPackCommand(assets_pack_args.in_dir, assets_pack_args.kind, assets_pack_args.opts);
    });

    auto* clean = assets->add_subcommand("clean", "Prune stale lockfile-tracked assets");
    clean->add_option("--dir", assets_clean_dir, "Assets directory containing .reflet_assets.lock.json")->required();
    clean->callback([&]() { exit_code = reflet::cli::runAssetsCleanCommand(ctx, assets_clean_dir); });

    auto registerIconFlags = [&](CLI::App* cmd, const std::shared_ptr<reflet::cli::AssetsIconsOptions>& iopts) {
      cmd->add_option("--source", iopts->source,
                      "Master icon path (.svg, .png, or .jpg; omit for built-in default Reflet icon)");
      cmd->add_option("--foreground", iopts->foreground,
                      "Optional separate adaptive foreground layer (.svg, .png, or .jpg)");
      cmd->add_option("--monochrome", iopts->monochrome, "Optional Android 13+ monochrome layer (.svg, .png, or .jpg)");
      cmd->add_option("--background", iopts->background,
                      "Adaptive/PWA background hex color (#RRGGBB) or image/SVG path (default: #DCE1E9)");
      cmd->add_option("--theme-color", iopts->theme_color, "PWA manifest theme_color (default: #DCE1E9)");
      auto* no_adaptive = cmd->add_flag("--no-adaptive", "Disable Android adaptive icon layers");
      cmd->add_option("--platforms", iopts->platforms, "Target platforms CSV (default: all existing platform folders)");
      cmd->add_option("--project", iopts->project_dir, "Project directory (default: .)");
      cmd->add_option("--config", iopts->config_file, "Path to reflet.toml");
      cmd->callback([&, iopts, no_adaptive]() {
        if (no_adaptive->count() > 0) {
          iopts->adaptive = false;
          iopts->adaptive_explicit = true;
        }
        exit_code = reflet::cli::runAssetsIconsCommand(ctx, *iopts);
      });
    };

    auto icons_opts_ptr = std::make_shared<reflet::cli::AssetsIconsOptions>();
    auto* icons = assets->add_subcommand("icons", "Generate cross-platform app icons (SVG, PNG, JPG, or default)");
    registerIconFlags(icons, icons_opts_ptr);

    auto* top_icons = app.add_subcommand("icons", "Generate cross-platform app icons (SVG, PNG, JPG, or default)");
    top_icons->require_subcommand(1);
    auto top_icons_opts = std::make_shared<reflet::cli::AssetsIconsOptions>();
    auto* icons_gen = top_icons->add_subcommand("generate", "Generate platform app icons from SVG/PNG/JPG or default");
    registerIconFlags(icons_gen, top_icons_opts);

    auto assets_sync_opts = std::make_shared<reflet::cli::AssetsSyncOptions>();
    auto* sync = assets->add_subcommand("sync", "Generate human-readable reflet.assets.lock manifest in project root");
    sync->add_option("--project", assets_sync_opts->project_dir, "Project directory (default: .)");
    sync->add_option("--out", assets_sync_opts->output, "Output lockfile path (default: reflet.assets.lock)");
    sync->callback([&, assets_sync_opts]() { exit_code = reflet::cli::runAssetsSyncCommand(ctx, *assets_sync_opts); });
  }

  // reflet kit & reflet upstream alias (state held in shared_ptr so both subcommand trees are independent).
  struct KitAddArgs {
    std::string name;
    std::string source{"local"};
    std::string ref{};
    std::string id{};
    std::string target{};
    std::string file{"reflet.toml"};
  };
  struct KitRemoveArgs {
    std::string id;
    bool delete_files{false};
    std::string file{"reflet.toml"};
  };
  struct KitNameArg {
    std::string kit{"material"};
  };
  struct KitUpdateArgs {
    std::string url{};
  };
  struct KitGenerateArgs {
    std::string kit{"material"};
    bool check_only{false};
  };
  struct KitPlanArgs {
    std::string kit{"material"};
    std::string track{};
    bool json_out{false};
  };
  std::vector<std::shared_ptr<KitAddArgs>> kit_add_pool;
  std::vector<std::shared_ptr<KitRemoveArgs>> kit_remove_pool;
  std::vector<std::shared_ptr<KitNameArg>> kit_name_pool;
  std::vector<std::shared_ptr<KitUpdateArgs>> kit_update_pool;
  std::vector<std::shared_ptr<KitGenerateArgs>> kit_gen_pool;
  std::vector<std::shared_ptr<KitPlanArgs>> kit_plan_pool;

  auto registerKitSubcommands = [&](CLI::App* parent) {
    parent->require_subcommand(1);

    auto* list = parent->add_subcommand("list", "List available Reflet kits from registry and custom entries");
    list->callback([&]() { exit_code = reflet::cli::runKitListCommand(ctx); });

    auto upd_args = std::make_shared<KitUpdateArgs>();
    kit_update_pool.push_back(upd_args);
    auto* upd = parent->add_subcommand("update", "Fetch latest kits.json from reflet-registry");
    upd->add_option("--url", upd_args->url, "Override registry URL");
    upd->callback([&, upd_args]() { exit_code = reflet::cli::runKitUpdateCommand(ctx, upd_args->url); });

    auto add_args = std::make_shared<KitAddArgs>();
    kit_add_pool.push_back(add_args);
    auto* add = parent->add_subcommand("add", "Add a registry, git, or local kit to reflet.toml and sync CMake");
    add->add_option("name", add_args->name, "Kit id, git URL, or local directory path")->required();
    add->add_option("--source", add_args->source, "Kit source: local | submodule | git | github")
        ->check(CLI::IsMember({"local", "submodule", "git", "github"}));
    add->add_option("--ref", add_args->ref, "Git branch, tag, or commit ref");
    add->add_option("--id", add_args->id, "Override kit identifier");
    add->add_option("--target", add_args->target, "Override CMake target name");
    add->add_option("--file", add_args->file, "Path to reflet.toml");
    add->callback([&, add_args]() {
      exit_code = reflet::cli::runKitAddCommand(ctx, add_args->name, add_args->source, add_args->ref, add_args->id,
                                                add_args->target, add_args->file);
    });

    auto rm_args = std::make_shared<KitRemoveArgs>();
    kit_remove_pool.push_back(rm_args);
    auto* rm = parent->add_subcommand("remove", "Remove a kit from reflet.toml and resync CMake");
    rm->add_option("id", rm_args->id, "Kit id to remove")->required();
    rm->add_flag("--delete", rm_args->delete_files, "Delete local/vendored kit directory when safe");
    rm->add_option("--file", rm_args->file, "Path to reflet.toml");
    rm->callback([&, rm_args]() {
      exit_code = reflet::cli::runKitRemoveCommand(ctx, rm_args->id, rm_args->delete_files, rm_args->file);
    });

    for (const char* sub_name : {"status", "check", "verify-map", "history"}) {
      auto arg = std::make_shared<KitNameArg>();
      kit_name_pool.push_back(arg);
      const std::string sub_str(sub_name);
      auto* s = parent->add_subcommand(sub_str, "Run upstream " + sub_str);
      s->add_option("--kit", arg->kit, "Kit name (default: material)");
      s->callback([&, sub_str, arg]() { exit_code = reflet::cli::runKitSubcommand(ctx, sub_str, arg->kit); });
    }

    auto gen_args = std::make_shared<KitGenerateArgs>();
    kit_gen_pool.push_back(gen_args);
    auto* gen = parent->add_subcommand("generate", "Generate *_upstream.h from upstream.json");
    gen->add_option("--kit", gen_args->kit, "Kit name (default: material)");
    gen->add_flag("--check", gen_args->check_only, "Verify generated header is up to date without writing");
    gen->callback(
        [&, gen_args]() { exit_code = reflet::cli::runKitGenerateCommand(ctx, gen_args->kit, gen_args->check_only); });

    auto plan_args = std::make_shared<KitPlanArgs>();
    kit_plan_pool.push_back(plan_args);
    auto* plan = parent->add_subcommand("plan", "Generate native upstream sync plan via GitHub Compare API");
    plan->add_option("--kit", plan_args->kit, "Kit name (default: material)");
    plan->add_option("--track", plan_args->track, "Filter to a single track ID");
    plan->add_flag("--json", plan_args->json_out, "Emit machine-readable JSON plan");
    plan->callback([&, plan_args]() {
      exit_code = reflet::cli::runKitPlanCommand(ctx, plan_args->kit, plan_args->track, plan_args->json_out);
    });
  };
  registerKitSubcommands(app.add_subcommand("kit", "Manage kits and inspect upstream parity"));
  registerKitSubcommands(app.add_subcommand("upstream", "Alias for `reflet kit` upstream commands"));

  // reflet release create
  {
    auto* rel = app.add_subcommand("release", "Record base releases for OTA patching");
    rel->require_subcommand(1);
    auto* create = rel->add_subcommand("create", "Record a base release manifest & SHA-256");
    create->add_option("--version", release_opts.version, "Release semver (major.minor.patch)")->required();
    create->add_option("--base-fpak", release_opts.base_fpak, "Path to base .fpak bundle")->required();
    create->add_option("--out-dir", release_opts.out_dir, "Release metadata directory");
    create->add_option("--channel", release_opts.channel, "Release channel");
    create->add_option("--engine-abi", release_opts.engine_abi, "Engine ABI version");
    create->add_option("--kit-abi", release_opts.kit_abi, "Kit ABI version");
    create->add_option("--design-schema", release_opts.design_schema, "Design token schema hash (dec or 0x hex)");
    create->add_option("--ui-schema", release_opts.ui_schema, "Declarative UI schema hash (dec or 0x hex)");
    create->add_option("--host-api-hash", release_opts.host_api_hash, "Host API table hash (dec or 0x hex)");
    create->add_option("--ed25519-key", release_opts.ed25519_key,
                       "Optional Ed25519 seed (file or 64-char hex) to sign base release SHA-256");
    create->callback([&]() { exit_code = reflet::cli::runReleaseCreateCommand(release_opts); });

    auto* pub = rel->add_subcommand("publish", "Publish a base release to reflet-ota-server / GitHub Releases");
    pub->add_option("--server", release_pub_opts.server, "OTA server base URL");
    pub->add_option("--token", release_pub_opts.token, "Bearer admin token (fallback: $REFLET_OTA_TOKEN)");
    pub->add_option("--app-id", release_pub_opts.app_id, "Application identifier")->required();
    pub->add_option("--app-name", release_pub_opts.app_name, "Optional display name for auto-created app");
    pub->add_option("--channel", release_pub_opts.channel, "Release channel (default: stable)");
    pub->add_option("--version", release_pub_opts.version, "Release semver (major.minor.patch)")->required();
    pub->add_option("--platform", release_pub_opts.platform, "Target platform")->required();
    pub->add_option("--arch", release_pub_opts.arch, "Target CPU architecture")->required();
    pub->add_option("--file", release_pub_opts.file_path, "Path to release artifact (.fpak/archive)")->required();
    pub->add_option("--ed25519-pub", release_pub_opts.ed25519_pub, "Optional Ed25519 public key (file or 64-char hex)");
    pub->add_option("--github-release", release_pub_opts.github_release, "Upload asset to GitHub Release owner/repo");
    pub->add_option("--tag", release_pub_opts.tag, "Optional GitHub Release tag (default: v<version>)");
    pub->callback([&]() { exit_code = reflet::cli::runReleasePublishCommand(ctx, release_pub_opts); });
  }

  // reflet patch <create|inspect|verify>
  {
    auto* patch = app.add_subcommand("patch", "Build, inspect & verify contract-checked .rpatch bundles");
    patch->require_subcommand(1);

    auto* keygen = patch->add_subcommand("keygen", "Generate an Ed25519 signing keypair (ota_ed25519.{key,pub})");
    keygen->add_option("--out", patch_keygen_out, "Output directory (default: .)");
    keygen->callback([&]() { exit_code = reflet::cli::runPatchKeygenCommand(patch_keygen_out); });

    auto* create = patch->add_subcommand("create", "Create a delta .rpatch bundle against a base .fpak");
    create->add_option("--base", patch_create_opts.base_path, "Base .fpak bundle")->required();
    create->add_option("--new", patch_create_opts.new_path, "Updated .fpak bundle")->required();
    create->add_option("--out", patch_create_opts.out_path, "Output .rpatch bundle")->required();
    create->add_option("--patch-number", patch_create_opts.patch_number, "Monotonic patch number (>= 1)")->required();
    create
        ->add_option("--platform", patch_create_opts.platform, "Target platform: any|linux|windows|android|macos|wasm")
        ->required();
    create->add_option("--kind", patch_create_opts.kind, "Patch kind: assets | native");
    create->add_option("--min-abi", patch_create_opts.min_abi, "Minimum engine ABI");
    create->add_option("--key", patch_create_opts.hmac_key, "Optional HMAC-SHA256 signing key");
    create->add_option("--ed25519-key", patch_create_opts.ed25519_key,
                       "Optional Ed25519 signing seed (file or 64-char hex)");
    create->add_option("--compression", patch_create_opts.compression, "Entry compression: auto | zstd | lzma | none")
        ->check(CLI::IsMember({"auto", "zstd", "lzma", "none"}));
    create->add_flag("--no-delta", patch_create_opts.no_delta, "Disable binary delta encoding against --base");
    create->add_option("--design", patch_create_opts.design_path, "Optional OTDG design patch payload");
    create->add_option("--ui", patch_create_opts.ui_path, "Optional OTUI declarative UI patch payload");
    create->add_option("--native-module", patch_create_opts.native_module_path,
                       "Optional native module (linux/windows only)");
    create->add_option("--channel", patch_create_opts.channel, "Target channel");
    create->add_option("--contract-engine-abi", patch_create_opts.contract_engine_abi, "Contract engine ABI");
    create->add_option("--contract-kit-abi", patch_create_opts.contract_kit_abi, "Contract kit ABI");
    create->add_option("--contract-design-schema", patch_create_opts.contract_design_schema,
                       "Design schema hash (dec or 0x hex)");
    create->add_option("--contract-ui-schema", patch_create_opts.contract_ui_schema, "UI schema hash (dec or 0x hex)");
    create->add_option("--contract-host-api-hash", patch_create_opts.contract_host_api_hash,
                       "Host API hash (dec or 0x hex)");
    create->add_option("--contract-min-host", patch_create_opts.contract_min_host, "Minimum host semver");
    create->add_option("--contract-max-host", patch_create_opts.contract_max_host, "Maximum host semver");
    create->callback([&]() { exit_code = reflet::cli::runPatchCreateCommand(patch_create_opts); });

    auto* inspect = patch->add_subcommand("inspect", "Inspect header, metadata, contract & TOC of .fpak/.rpatch");
    inspect->add_option("file", patch_inspect_args.file, "Input .fpak or .rpatch file")->required();
    inspect->add_option("--key", patch_inspect_args.key, "Optional HMAC-SHA256 key");
    inspect->add_option("--ed25519-pub", patch_inspect_args.ed25519_pub,
                        "Optional Ed25519 public key (file or 64-char hex)");
    inspect->callback([&]() {
      exit_code = reflet::cli::runPatchInspectCommand(patch_inspect_args.file, patch_inspect_args.key,
                                                      patch_inspect_args.ed25519_pub);
    });

    auto* verify = patch->add_subcommand("verify", "Cryptographically and contract-verify a .rpatch bundle");
    verify->add_option("file", patch_verify_opts.file_path, "Input .rpatch file")->required();
    verify->add_option("--base", patch_verify_opts.base_path, "Base .fpak to verify SHA-256 against");
    verify->add_option("--key", patch_verify_opts.hmac_key, "Optional HMAC-SHA256 verification key");
    verify->add_option("--ed25519-pub", patch_verify_opts.ed25519_pub,
                       "Optional Ed25519 public key (file or 64-char hex)");
    verify->add_option("--platform", patch_verify_opts.platform, "Target platform check");
    auto* eabi_opt = verify->add_option("--engine-abi", patch_verify_opts.engine_abi, "Runtime engine ABI");
    auto* kabi_opt = verify->add_option("--kit-abi", patch_verify_opts.kit_abi, "Runtime kit ABI");
    verify->add_option("--host-version", patch_verify_opts.host_version, "Runtime host semver (major.minor.patch)");
    verify->callback([&, eabi_opt, kabi_opt]() {
      patch_verify_opts.has_engine_abi = eabi_opt->count() > 0;
      patch_verify_opts.has_kit_abi = kabi_opt->count() > 0;
      exit_code = reflet::cli::runPatchVerifyCommand(patch_verify_opts);
    });

    auto* pub = patch->add_subcommand("publish", "Publish a .rpatch bundle to reflet-ota-server / GitHub Releases");
    pub->add_option("--server", patch_pub_opts.server, "OTA server base URL");
    pub->add_option("--token", patch_pub_opts.token, "Bearer admin token (fallback: $REFLET_OTA_TOKEN)");
    pub->add_option("--app-id", patch_pub_opts.app_id, "Application identifier")->required();
    pub->add_option("--channel", patch_pub_opts.channel, "Release channel (default: stable)");
    pub->add_option("--version", patch_pub_opts.version, "Target host semver")->required();
    pub->add_option("--platform", patch_pub_opts.platform, "Target platform")->required();
    pub->add_option("--arch", patch_pub_opts.arch, "Target CPU architecture")->required();
    pub->add_option("--file", patch_pub_opts.file_path, "Path to .rpatch bundle")->required();
    pub->add_option("--patch-number", patch_pub_opts.patch_number, "Optional monotonic patch number");
    pub->add_option("--rollout", patch_pub_opts.rollout_pct, "Initial rollout percentage (0-100)")
        ->check(CLI::Range(0u, 100u));
    pub->add_flag("--delta", patch_pub_opts.is_delta, "Mark patch as containing binary delta entries");
    pub->add_option("--compression", patch_pub_opts.compression, "Compression label: none | zstd | lzma | auto")
        ->check(CLI::IsMember({"none", "zstd", "lzma", "auto"}));
    pub->add_option("--ed25519-pub", patch_pub_opts.ed25519_pub, "Optional Ed25519 public key (file or 64-char hex)");
    pub->add_option("--ed25519-sig", patch_pub_opts.ed25519_sig, "Optional Ed25519 signature (file or hex)");
    pub->add_option("--ed25519-key", patch_pub_opts.ed25519_key,
                    "Optional Ed25519 seed to sign static manifest.json.sig");
    pub->add_option("--github-release", patch_pub_opts.github_release, "Upload asset to GitHub Release owner/repo");
    pub->add_option("--tag", patch_pub_opts.tag, "Optional GitHub Release tag (default: v<version>)");
    pub->add_option("--static-out", patch_pub_opts.static_out, "Write/merge static CDN manifest.json and patch tree");
    pub->add_option("--min-supported-version", patch_pub_opts.min_supported_version,
                    "Minimum supported release semver (version policy kill-switch)");
    pub->add_option("--force-update-url", patch_pub_opts.force_update_url, "Forced update download URL");
    pub->callback([&]() { exit_code = reflet::cli::runPatchPublishCommand(ctx, patch_pub_opts); });

    auto* rollout = patch->add_subcommand("rollout", "Update rollout percentage of a published patch");
    rollout->add_option("--server", patch_rollout_opts.server, "OTA server base URL")->required();
    rollout->add_option("--token", patch_rollout_opts.token, "Bearer admin token (fallback: $REFLET_OTA_TOKEN)");
    rollout->add_option("--id", patch_rollout_opts.patch_id, "Patch ID")->required();
    rollout->add_option("--pct", patch_rollout_opts.pct, "Target rollout percentage (0-100)")
        ->required()
        ->check(CLI::Range(0u, 100u));
    rollout->callback([&]() { exit_code = reflet::cli::runPatchRolloutCommand(ctx, patch_rollout_opts); });

    auto* rollback = patch->add_subcommand("rollback", "Roll back a published patch (server or static CDN manifest)");
    rollback->add_option("--server", patch_rollback_opts.server, "OTA server base URL");
    rollback->add_option("--token", patch_rollback_opts.token, "Bearer admin token (fallback: $REFLET_OTA_TOKEN)");
    rollback->add_option("--id", patch_rollback_opts.patch_id, "Patch ID (server mode)");
    rollback->add_flag("--static-rollback", patch_rollback_opts.static_rollback,
                       "Roll back a patch inside a static CDN manifest.json");
    rollback->add_option("--static-out", patch_rollback_opts.static_out, "Static CDN directory");
    rollback->add_option("--version", patch_rollback_opts.version, "Target host semver (static mode)");
    rollback->add_option("--platform", patch_rollback_opts.platform, "Target platform (static mode)");
    rollback->add_option("--arch", patch_rollback_opts.arch, "Target arch (static mode)");
    rollback->add_option("--patch-number", patch_rollback_opts.patch_number, "Patch number to recall (static mode)");
    rollback->add_option("--ed25519-key", patch_rollback_opts.ed25519_key,
                         "Optional Ed25519 seed to re-sign manifest.json.sig");
    rollback->callback([&]() { exit_code = reflet::cli::runPatchRollbackCommand(ctx, patch_rollback_opts); });
  }

  // reflet diff
  {
    auto* cmd = app.add_subcommand("diff", "Create a signed delta .fpatch between two files or directories");
    cmd->add_option("--base", diff_opts.base_path, "Base file or directory")->required();
    cmd->add_option("--new", diff_opts.new_path, "New file or directory")->required();
    cmd->add_option("--out", diff_opts.out_path, "Output .fpatch file")->required();
    cmd->add_option("--version", diff_opts.version, "Target version label");
    cmd->add_option("--base-version", diff_opts.base_version, "Base version label");
    cmd->add_option("--compression", diff_opts.compression, "Entry compression: auto | zstd | lzma | none")
        ->check(CLI::IsMember({"auto", "zstd", "lzma", "none"}));
    cmd->add_flag("--no-delta", diff_opts.no_delta, "Disable binary delta encoding");
    cmd->add_option("--ed25519-key", diff_opts.ed25519_key, "Optional Ed25519 seed (file or 64-char hex)");
    cmd->add_option("--key", diff_opts.hmac_key, "Optional HMAC-SHA256 signing key");
    cmd->callback([&]() { exit_code = reflet::cli::runDiffCommand(diff_opts); });
  }

  // reflet apply
  {
    auto* cmd = app.add_subcommand("apply", "Verify and atomically apply a .fpatch to a file or directory");
    cmd->add_option("--patch", apply_opts.patch_path, "Input .fpatch file")->required();
    cmd->add_option("--target", apply_opts.target_path, "Target file or directory")->required();
    cmd->add_option("--ed25519-pub", apply_opts.ed25519_pub, "Optional Ed25519 public key (file or 64-char hex)");
    cmd->add_option("--key", apply_opts.hmac_key, "Optional HMAC-SHA256 key");
    cmd->add_option("--backup-dir", apply_opts.backup_dir, "Keep backup copies of replaced/deleted files here");
    cmd->add_flag("--dry-run", apply_opts.dry_run, "Verify and print plan without modifying target");
    cmd->callback([&]() { exit_code = reflet::cli::runApplyCommand(apply_opts); });
  }

  // reflet platform <list|add|remove>
  {
    auto* plat = app.add_subcommand("platform", "Manage multiplatform target folders in reflet.toml");
    plat->require_subcommand(1);

    auto* plist = plat->add_subcommand("list", "List enabled platforms and folder status");
    plist->add_option("--file", platform_args.file, "Path to reflet.toml");
    plist->callback([&]() { exit_code = reflet::cli::runPlatformListCommand(platform_args.file); });

    auto* padd = plat->add_subcommand("add", "Scaffold platform folder(s) and enable in reflet.toml");
    padd->add_option("platform", platform_args.spec, "android | macos | windows | linux | web | all")->required();
    padd->add_option("--file", platform_args.file, "Path to reflet.toml");
    padd->callback(
        [&]() { exit_code = reflet::cli::runPlatformAddCommand(ctx, platform_args.spec, platform_args.file); });

    auto* pupd = plat->add_subcommand("update", "Non-destructively update platform managed regions & versions");
    pupd->add_option("platform", platform_args.spec, "android | macos | windows | linux | web | all")->required();
    pupd->add_option("--file", platform_args.file, "Path to reflet.toml");
    pupd->add_flag("--force", platform_args.force, "Overwrite user-modified scaffold files");
    pupd->add_flag("--dry-run", platform_args.dry_run, "Show planned changes without writing files");
    pupd->callback([&]() {
      exit_code = reflet::cli::runPlatformUpdateCommand(ctx, platform_args.spec, platform_args.file,
                                                        platform_args.force, platform_args.dry_run);
    });

    auto* prm = plat->add_subcommand("remove", "Disable a platform in reflet.toml");
    prm->add_option("platform", platform_args.spec, "android | macos | windows | linux | web")->required();
    prm->add_flag("--delete", platform_args.delete_files, "Delete the platform folder");
    prm->add_option("--file", platform_args.file, "Path to reflet.toml");
    prm->callback([&]() {
      exit_code =
          reflet::cli::runPlatformRemoveCommand(platform_args.spec, platform_args.delete_files, platform_args.file);
    });
  }

  // reflet project set
  {
    auto* proj = app.add_subcommand("project", "Manage project identity & metadata across all platforms");
    proj->require_subcommand(1);

    auto* pset = proj->add_subcommand("set", "Update name, org, app-id, version, or version-code and sync platforms");
    pset->add_option("--name", project_set_opts.name, "Display name of the application");
    pset->add_option("--org", project_set_opts.org, "Reverse-DNS organization prefix (e.g. com.acme)");
    pset->add_option("--app-id", project_set_opts.app_id, "Explicit full application ID / bundle ID");
    pset->add_option("--version", project_set_opts.version, "Semantic version string (e.g. 1.2.3)");
    pset->add_option("--version-code", project_set_opts.version_code, "Monotonic integer build/version code");
    pset->add_option("--file", project_set_opts.file, "Path to reflet.toml");
    pset->callback([&]() { exit_code = reflet::cli::runProjectSetCommand(ctx, project_set_opts); });
  }

  // reflet build
  {
    auto* cmd = app.add_subcommand("build", "Sync config/kits CMake, optionally strip/pack assets, and build");
    cmd->add_option("--preset", build_opts.preset, "CMake configure/build preset");
    cmd->add_option("--platform", build_opts.platform,
                    "Target platform: host | linux | windows | macos | android | web")
        ->check(CLI::IsMember({"host", "linux", "windows", "macos", "android", "web"}));
    cmd->add_option("--config", build_opts.config_file, "Path to reflet.toml");
    cmd->add_flag("--strip", build_opts.strip, "Run `reflet assets strip` before building");
    cmd->add_flag("--pack", build_opts.pack, "Run `reflet assets pack` before building");
    cmd->add_flag("--bundle", build_opts.bundle, "Build Android App Bundle (.aab) instead of APK");
    cmd->callback([&]() { exit_code = reflet::cli::runBuildCommand(ctx, build_opts); });
  }

  // reflet devices
  {
    auto* cmd = app.add_subcommand("devices", "List connected desktop, web, and Android adb targets");
    cmd->add_flag("--json", devices_json, "Emit machine-readable JSON");
    cmd->callback([&]() { exit_code = reflet::cli::runDevicesCommand(ctx, devices_json); });
  }

  // reflet logs
  {
    auto* cmd = app.add_subcommand("logs", "Stream Android logcat filtered by app tag");
    cmd->add_option("--device", logs_opts.device, "Android adb device serial");
    cmd->add_option("--tag", logs_opts.tag, "Explicit Logcat tag filter");
    cmd->add_option("--config", logs_opts.config_file, "Path to reflet.toml");
    cmd->add_flag("--clear", logs_opts.clear, "Clear logcat buffer before streaming");
    cmd->callback([&]() { exit_code = reflet::cli::runLogsCommand(ctx, logs_opts); });
  }

  // reflet clean
  {
    auto* cmd = app.add_subcommand("clean", "Remove build, staging, and intermediate output directories");
    cmd->add_flag("--all", clean_all, "Also clear .reflet/icon-cache.json");
    cmd->callback([&]() { exit_code = reflet::cli::runCleanCommand(clean_all); });
  }

  // reflet test
  {
    auto* cmd = app.add_subcommand("test", "Run project CTest suite");
    cmd->add_option("--preset", test_opts.preset, "Build preset directory under build/");
    cmd->add_option("--filter", test_opts.filter, "CTest regex filter (-R)");
    cmd->callback([&]() { exit_code = reflet::cli::runTestCommand(ctx, test_opts); });
  }

  // reflet package
  {
    auto* cmd =
        app.add_subcommand("package", "Package distributable app bundles (aab, apk, AppImage, deb, nsis, dmg, web)");
    cmd->add_option("--platform", pkg_opts.platform, "Target platform: host | linux | windows | macos | android | web")
        ->check(CLI::IsMember({"host", "linux", "windows", "macos", "android", "web"}));
    cmd->add_option("--format", pkg_opts.format,
                    "Output format: auto | aab | apk | appimage | deb | tar | nsis | zip | dmg | web");
    cmd->add_option("--preset", pkg_opts.preset, "Build preset (default: release)");
    cmd->add_option("--out", pkg_opts.out_dir, "Output directory (default: dist)");
    cmd->add_option("--config", pkg_opts.config_file, "Path to reflet.toml");
    cmd->add_option("--sign-identity", pkg_opts.sign_identity, "macOS codesign identity");
    cmd->add_flag("--skip-build", pkg_opts.skip_build, "Package existing build outputs without rebuilding");
    cmd->callback([&]() { exit_code = reflet::cli::runPackageCommand(ctx, pkg_opts); });
  }

  // reflet run
  {
    auto* cmd = app.add_subcommand("run", "Build (if needed) and launch the project executable, APK, or web server");
    cmd->add_option("--preset", run_opts.preset, "CMake configure/build preset");
    cmd->add_option("--platform", run_opts.platform, "Target platform: host | linux | windows | macos | android | web")
        ->check(CLI::IsMember({"host", "linux", "windows", "macos", "android", "web"}));
    cmd->add_option("--device", run_opts.device, "Android adb device serial");
    cmd->add_option("--port", run_opts.port, "Local HTTP port for --platform web (default: 8080)");
    cmd->add_option("--config", run_opts.config_file, "Path to reflet.toml");
    cmd->add_flag("--strip", run_opts.strip, "Run `reflet assets strip` before building");
    cmd->add_flag("--pack", run_opts.pack, "Run `reflet assets pack` before building");
    cmd->allow_extras();
    cmd->callback([&, cmd]() { exit_code = reflet::cli::runRunCommand(ctx, run_opts, cmd->remaining()); });
  }

  try {
    app.parse(argc, argv);
  } catch (const CLI::ParseError& e) {
    return app.exit(e);
  }
  return exit_code;
}
