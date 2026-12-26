#include "assets/fmts_baker.h"
#include "assets/font_registry.h"
#include "assets/icon_generator.h"
#include "assets/icon_scanner.h"
#include "base/cli_context.h"
#include "base/hex.h"
#include "commands/build_command.h"
#include "commands/config_command.h"
#include "commands/create_command.h"
#include "commands/dev_command.h"
#include "commands/diff_command.h"
#include "commands/doctor_command.h"
#include "commands/font_command.h"
#include "commands/kit_command.h"
#include "commands/pack_command.h"
#include "commands/package_command.h"
#include "commands/patch_command.h"
#include "commands/platform_command.h"
#include "commands/platform_scaffold.h"
#include "commands/release_command.h"
#include "github/kit_manifest.h"
#include "github/publish_client.h"
#include "github/registry.h"
#include "github/upstream.h"
#include "ota/patch_format.h"
#include "platform/http_server.h"
#include "platform/paths.h"
#include "platform/process.h"

#include <stb_image_write.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fmts/fmts.hpp>
#include <fpak/builder.hpp>
#include <fpak/fpak.hpp>
#include <fpak/hash.hpp>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#if !defined(_WIN32)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <thread>
#endif
#include <vector>

namespace {

  namespace fs = std::filesystem;
  namespace cli = reflet::cli;
  using json = nlohmann::json;

  int g_failures = 0;

  void check(bool cond, const char* expr, int line) {
    if (!cond) {
      std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
      ++g_failures;
    }
  }

#define EXPECT_TRUE(x) check(static_cast<bool>(x), #x, __LINE__)

  std::span<const uint8_t> asBytes(std::string_view sv) {
    return {reinterpret_cast<const uint8_t*>(sv.data()), sv.size()};
  }

  fs::path makeTempDir(const char* label) {
    const fs::path p = fs::temp_directory_path() / (std::string("reflet_cli_test_") + label);
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p;
  }

  void testEd25519KeygenSignVerify() {
    const fs::path tmp = makeTempDir("ed25519");
    const fs::path keys = tmp / "keys";
    EXPECT_TRUE(cli::runPatchKeygenCommand(cli::pathToUtf8(keys)) == 0);
    EXPECT_TRUE(fs::is_regular_file(keys / "ota_ed25519.key"));
    EXPECT_TRUE(fs::is_regular_file(keys / "ota_ed25519.pub"));

    std::string kerr;
    const auto seed = cli::loadKey32(cli::pathToUtf8(keys / "ota_ed25519.key"), kerr);
    const auto pub = cli::loadKey32(cli::pathToUtf8(keys / "ota_ed25519.pub"), kerr);
    EXPECT_TRUE(seed.has_value() && pub.has_value());
    EXPECT_TRUE(fpak::ed25519::derivePublicKey(*seed) == *pub);

    fpak::Builder base_b;
    base_b.add("app/a.txt", asBytes("v1"), static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    const fs::path base_path = tmp / "base.fpak";
    EXPECT_TRUE(cli::writeAllBytes(base_path, base_b.buildEd25519(*seed)));

    fpak::Builder new_b;
    new_b.add("app/a.txt", asBytes("v2"), static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    const fs::path new_path = tmp / "new.fpak";
    EXPECT_TRUE(cli::writeAllBytes(new_path, new_b.buildEd25519(*seed)));

    const fs::path patch_path = tmp / "ed_patch.rpatch";
    cli::PatchCreateOptions pc;
    pc.base_path = cli::pathToUtf8(base_path);
    pc.new_path = cli::pathToUtf8(new_path);
    pc.out_path = cli::pathToUtf8(patch_path);
    pc.patch_number = 1;
    pc.platform = "linux";
    pc.ed25519_key = cli::pathToUtf8(keys / "ota_ed25519.key");
    EXPECT_TRUE(cli::runPatchCreateCommand(pc) == 0);

    cli::PatchVerifyOptions pv;
    pv.file_path = cli::pathToUtf8(patch_path);
    pv.base_path = cli::pathToUtf8(base_path);
    pv.ed25519_pub = cli::pathToUtf8(keys / "ota_ed25519.pub");
    pv.platform = "linux";
    EXPECT_TRUE(cli::runPatchVerifyCommand(pv) == 0);

    // Wrong pubkey must fail
    auto wrong_pub = *pub;
    wrong_pub[0] ^= 0xFFu;
    pv.ed25519_pub = cli::toHex(wrong_pub);
    EXPECT_TRUE(cli::runPatchVerifyCommand(pv) != 0);

    // Tampered payload byte must fail even with right pubkey
    auto raw = cli::readAllBytes(patch_path);
    EXPECT_TRUE(raw.has_value() && raw->size() > 100u);
    if (raw.has_value() && raw->size() > 100u) {
      (*raw)[80] ^= 0x01u;
      const fs::path bad_path = tmp / "tampered.rpatch";
      EXPECT_TRUE(cli::writeAllBytes(bad_path, *raw));
      pv.file_path = cli::pathToUtf8(bad_path);
      pv.ed25519_pub = cli::pathToUtf8(keys / "ota_ed25519.pub");
      EXPECT_TRUE(cli::runPatchVerifyCommand(pv) != 0);
    }

    std::error_code ec;
    fs::remove_all(tmp, ec);
  }

  void testSharedFpakAndOtaRoundTrip() {
    static_assert(sizeof(fpak::Header) == 64);
    static_assert(sizeof(fpak::Entry) == 24);
    static_assert(sizeof(cli::RefletPatchMeta) == 64);
    static_assert(sizeof(cli::OtaContractDescriptor) == 96);

    // FIPS 180-4 SHA-256 & RFC 4231 HMAC-SHA256 via shared `fpak::Sha256`
    EXPECT_TRUE(cli::toHex(fpak::Sha256::hash(asBytes(""))) ==
                "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_TRUE(cli::toHex(fpak::Sha256::hash(asBytes("abc"))) ==
                "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_TRUE(cli::toHex(fpak::Sha256::hmac(asBytes("Jefe"), asBytes("what do ya want for nothing?"))) ==
                "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    EXPECT_TRUE(fpak::crc32(asBytes("123456789")) == 0xCBF43926u);
    EXPECT_TRUE(cli::kPatchMetaEntryId == fpak::fnv1a64("__reflet_patch_meta"));
    EXPECT_TRUE(cli::kOtaContractEntryId == fpak::fnv1a64("__reflet_ota_contract"));

    const fs::path tmp = makeTempDir("fpak");
    const std::string key = "super-secret-hmac";

    fpak::Builder base_b;
    base_b.add("app/theme.json", asBytes("{\"v\":1}"), static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    base_b.add("app/old.txt", asBytes("remove me"), static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    const auto base_bytes = base_b.build(fpak::flags::kHasHmacSha256, asBytes(key));
    const fs::path base_path = tmp / "base.fpak";
    EXPECT_TRUE(cli::writeAllBytes(base_path, base_bytes));

    fpak::Builder new_b;
    new_b.add("app/theme.json", asBytes("{\"v\":2}"), static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    new_b.add("app/new.bin", asBytes("SPV1"), static_cast<uint8_t>(cli::RefletEntryKind::Shader));
    const auto new_bytes = new_b.build(fpak::flags::kHasHmacSha256, asBytes(key));
    const fs::path new_path = tmp / "new.fpak";
    EXPECT_TRUE(cli::writeAllBytes(new_path, new_bytes));

    EXPECT_TRUE(!fpak::View::mount(base_bytes, asBytes("wrong-key")).has_value());
    EXPECT_TRUE(fpak::View::mount(base_bytes, asBytes(key)).has_value());

    const fs::path design_path = tmp / "design.bin";
    const fs::path ui_path = tmp / "ui.bin";
    EXPECT_TRUE(cli::writeAllText(design_path, "OTDG"));
    EXPECT_TRUE(cli::writeAllText(ui_path, "OTUI"));

    const fs::path patch_path = tmp / "patch1.rpatch";
    cli::PatchCreateOptions pc;
    pc.base_path = cli::pathToUtf8(base_path);
    pc.new_path = cli::pathToUtf8(new_path);
    pc.out_path = cli::pathToUtf8(patch_path);
    pc.patch_number = 1;
    pc.platform = "linux";
    pc.hmac_key = key;
    pc.design_path = cli::pathToUtf8(design_path);
    pc.ui_path = cli::pathToUtf8(ui_path);
    pc.contract_engine_abi = 2;
    pc.contract_kit_abi = 3;
    pc.contract_design_schema = "0x1234";
    pc.contract_ui_schema = "0x5678";
    pc.contract_min_host = "1.0.0";
    pc.contract_max_host = "2.0.0";
    EXPECT_TRUE(cli::runPatchCreateCommand(pc) == 0);

    const auto patch_bytes = cli::readAllBytes(patch_path);
    EXPECT_TRUE(patch_bytes.has_value());
    const auto mounted = fpak::View::mount(*patch_bytes, asBytes(key));
    EXPECT_TRUE(mounted.has_value());
    const auto meta = cli::extractPatchMeta(*mounted);
    EXPECT_TRUE(meta.has_value());
    EXPECT_TRUE(meta->patch_number == 1u);
    const auto contract = cli::extractOtaContract(*mounted);
    EXPECT_TRUE(contract.has_value());
    EXPECT_TRUE(contract->engine_abi == 2u && contract->kit_abi == 3u);
    EXPECT_TRUE(cli::hasCapability(contract->capabilities_mask, cli::OtaCapabilities::DesignTokens));
    EXPECT_TRUE(cli::hasCapability(contract->capabilities_mask, cli::OtaCapabilities::DeclarativeUi));

    const auto tomb = mounted->findEntry(fpak::fnv1a64("app/old.txt"));
    EXPECT_TRUE(tomb.has_value() && (tomb->flags & fpak::entry_flags::kTombstone) != 0u);

    cli::PatchVerifyOptions pv;
    pv.file_path = cli::pathToUtf8(patch_path);
    pv.base_path = cli::pathToUtf8(base_path);
    pv.hmac_key = key;
    pv.platform = "linux";
    pv.has_engine_abi = true;
    pv.engine_abi = 2;
    pv.has_kit_abi = true;
    pv.kit_abi = 3;
    pv.host_version = "1.5.0";
    EXPECT_TRUE(cli::runPatchVerifyCommand(pv) == 0);

    pv.engine_abi = 99;
    EXPECT_TRUE(cli::runPatchVerifyCommand(pv) != 0);

    for (const char* blocked : {"android", "wasm", "macos", "any"}) {
      cli::PatchCreateOptions bad = pc;
      bad.out_path = cli::pathToUtf8(tmp / "blocked.rpatch");
      bad.platform = blocked;
      bad.kind = "native";
      EXPECT_TRUE(cli::runPatchCreateCommand(bad) != 0);
    }

    cli::ReleaseCreateOptions rc;
    rc.version = "1.2.3";
    rc.base_fpak = cli::pathToUtf8(base_path);
    rc.out_dir = cli::pathToUtf8(tmp / "releases");
    rc.design_schema = "0x1234";
    rc.ui_schema = "0x5678";
    EXPECT_TRUE(cli::runReleaseCreateCommand(rc) == 0);
    const auto rel_json = cli::readAllText(tmp / "releases" / "1.2.3" / "release.json");
    EXPECT_TRUE(rel_json.has_value());
    EXPECT_TRUE(json::parse(*rel_json)["design_schema_hash"].get<uint64_t>() == 0x1234u);

    std::error_code ec;
    fs::remove_all(tmp, ec);
  }

  void testSharedFmtsBaker() {
    const std::vector<uint8_t> rgba = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
    };
    const std::string meta = R"({
      "atlas": { "type": "mtsdf", "distanceRange": 4, "width": 2, "height": 2, "yOrigin": "bottom" },
      "metrics": { "emSize": 1, "lineHeight": 1.25, "ascender": 0.9, "descender": -0.25, "capHeight": 0.7 },
      "glyphs": [
        {
          "unicode": 65,
          "advance": 0.6,
          "planeBounds": { "left": 0.0, "bottom": 0.0, "right": 0.5, "top": 0.7 },
          "atlasBounds": { "left": 0.0, "bottom": 0.0, "right": 2.0, "top": 2.0 }
        }
      ]
    })";
    std::vector<uint8_t> bytes;
    cli::FmtsBuildStats stats{};
    std::string err;
    EXPECT_TRUE(cli::encodeFmtsFromMemory(rgba, meta, bytes, stats, err));
    const auto view = fmts::View::parse(bytes);
    EXPECT_TRUE(view.has_value());
    EXPECT_TRUE(view->header().magic == fmts::kMagic && view->header().version == fmts::kVersion);
    EXPECT_TRUE(view->glyphCount() == 1u);
    const auto g = view->findGlyph(65);
    EXPECT_TRUE(g.has_value() && g->code_point == 65u);
    const auto px = view->rgba8Pixels();
    EXPECT_TRUE(px.size() == 16u && px[0] == 9u && px[1] == 10u && px[2] == 11u && px[3] == 12u);

    EXPECT_TRUE(cli::generatorOutputHasMissingGlyphs("Loaded geometry of 90 out of 95 glyphs"));
    EXPECT_TRUE(!cli::generatorOutputHasMissingGlyphs("Loaded geometry of 95 out of 95 glyphs"));
    EXPECT_TRUE(cli::generatorOutputHasMissingGlyphs("Warning: missing 3 codepoints"));
    EXPECT_TRUE(!cli::generatorOutputHasMissingGlyphs("Missing 0 codepoints"));
  }

  void testRegistryAndSiblingKitResolution() {
    cli::CliContext ctx;
    cli::KitRegistry reg;
    std::string err;
    EXPECT_TRUE(cli::loadKitRegistry(ctx, reg, err));
    EXPECT_TRUE(reg.schema_version == 1);
    EXPECT_TRUE(reg.find("material") != nullptr);
    EXPECT_TRUE(reg.find("cupertino") != nullptr);
    EXPECT_TRUE(reg.find("ota") != nullptr);

    const auto mat = cli::resolveKitSource(ctx, "material");
    EXPECT_TRUE(mat.has_value());
    EXPECT_TRUE(mat->is_external_sibling);
    EXPECT_TRUE(fs::is_regular_file(mat->manifest_path));

    // Verify native `upstreamGenerate --check` matches regenerated material header cleanly.
    EXPECT_TRUE(cli::upstreamGenerate(ctx, "material", true) == 0);
  }

  void testTomlConfigAndCreate() {
    const fs::path tmp = makeTempDir("create");
    cli::CliContext ctx;
    cli::CreateOptions opts;
    opts.name = "MyDemo";
    opts.parent_dir = cli::pathToUtf8(tmp);
    opts.tmpl = "material";
    opts.preset = "m3";
    opts.kit_source = "github";
    opts.strip_fonts = true;
    opts.traceql = true;
    opts.ota = true;
    EXPECT_TRUE(cli::runCreateCommand(ctx, opts) == 0);

    const fs::path proj = tmp / "MyDemo";
    const auto cfg = cli::readAllText(proj / "reflet.config.cmake");
    EXPECT_TRUE(cfg.has_value());
    EXPECT_TRUE(cfg->find("STANDARD 26") != std::string::npos);
    EXPECT_TRUE(cfg->find("TRACEQL ON") != std::string::npos);
    EXPECT_TRUE(cfg->find("MATERIAL_PRESETS") == std::string::npos);
    EXPECT_TRUE(cfg->find("MATERIAL_ICON_VECTOR_FALLBACK") == std::string::npos);

    // Verify --kit-source submodule emits `if(NOT TARGET ...)` + `third_party/reflet` + `kits/...`
    cli::CreateOptions sub_opts;
    sub_opts.name = "SubDemo";
    sub_opts.parent_dir = cli::pathToUtf8(tmp);
    sub_opts.tmpl = "material";
    sub_opts.kit_source = "submodule";
    EXPECT_TRUE(cli::runCreateCommand(ctx, sub_opts) == 0);
    const auto sub_cm = cli::readAllText(tmp / "SubDemo" / "CMakeLists.txt");
    const auto sub_bs = cli::readAllText(tmp / "SubDemo" / "cmake" / "reflet_bootstrap.cmake");
    const auto sub_kits_cm = cli::readAllText(tmp / "SubDemo" / "reflet.kits.cmake");
    EXPECT_TRUE(sub_cm.has_value());
    EXPECT_TRUE(sub_cm->find("cmake/reflet_bootstrap.cmake") != std::string::npos);
    EXPECT_TRUE(sub_bs.has_value());
    EXPECT_TRUE(sub_bs->find("if(NOT TARGET Reflet::Ui)") != std::string::npos);
    EXPECT_TRUE(sub_bs->find("third_party/reflet") != std::string::npos);
    EXPECT_TRUE(sub_bs->find("reflet.kits.cmake") != std::string::npos);
    EXPECT_TRUE(sub_kits_cm.has_value());
    EXPECT_TRUE(sub_kits_cm->find("kits/material") != std::string::npos);

    const fs::path bad_toml = tmp / "bad.toml";
    EXPECT_TRUE(cli::writeAllText(bad_toml, "[broken\nkey = "));
    std::string err;
    EXPECT_TRUE(!cli::syncConfigFile(bad_toml, tmp / "bad.cmake", err));
    EXPECT_TRUE(!err.empty());

    std::error_code ec;
    fs::remove_all(tmp, ec);
  }

  void testIconScanner() {
    const fs::path tmp = makeTempDir("icons");
    const fs::path hdr = tmp / "material_icons.h";
    EXPECT_TRUE(cli::writeAllText(hdr, R"(
      enum class MaterialIcon : uint16_t { Home, Search, Settings };
      constexpr IconInfo kIcons[] = {
        {0xE88Au, "home"},
        {0xE8B6u, "search"},
        {0xE8B8u, "settings"},
      };
    )"));

    cli::IconTables tables;
    cli::loadMaterialIconTables(hdr, {}, tables);
    cli::IconScanResult scan;
    cli::scanSourceForIcons("auto a = MaterialIcon::Home; auto b = materialIconFromName(\"search\");", tables, scan);
    EXPECT_TRUE(scan.used.size() == 2u);
    EXPECT_TRUE(scan.used["Home"] == 0xE88Au && scan.used["Search"] == 0xE8B6u);

    std::string csv;
    std::string err;
    EXPECT_TRUE(cli::parseUnicodeRanges("U+0020-007E, 0x00A0", csv, err));
    EXPECT_TRUE(csv == "0020-007E,00A0");

    std::error_code ec;
    fs::remove_all(tmp, ec);
  }

  void testCliBinarySmoke() {
    const std::string bin = REFLET_CLI_BIN_PATH;
    const auto ver = cli::runProcess({bin, "--version"});
    EXPECT_TRUE(ver.launched && ver.exit_code == 0 && ver.stdout_text.find("1.0.0") != std::string::npos);

    const auto doc = cli::runProcess({bin, "doctor", "--json"});
    EXPECT_TRUE(doc.launched);
    const json j = json::parse(doc.stdout_text);
    EXPECT_TRUE(j.is_object() && j.contains("checks") && j["checks"].is_array() && !j["checks"].empty());

    const auto klist = cli::runProcess({bin, "kit", "list"});
    EXPECT_TRUE(klist.launched && klist.exit_code == 0 && klist.stdout_text.find("material") != std::string::npos);

    const auto kver = cli::runProcess({bin, "kit", "verify-map", "--kit", "material"});
    EXPECT_TRUE(kver.launched && kver.exit_code == 0 && kver.stdout_text.find("100.0%") != std::string::npos);

    // Help / flag parsing smoke tests for Wave 2 subcommands
    for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{
             {bin, "release", "publish", "--help"},
             {bin, "patch", "publish", "--help"},
             {bin, "patch", "rollout", "--help"},
             {bin, "patch", "rollback", "--help"},
             {bin, "run", "--help"},
             {bin, "kit", "remove", "--help"},
         }) {
      const auto h = cli::runProcess(args);
      EXPECT_TRUE(h.launched && h.exit_code == 0 && !h.stdout_text.empty());
    }

    const auto rel_h = cli::runProcess({bin, "release", "publish", "--help"});
    EXPECT_TRUE(rel_h.stdout_text.find("--server") != std::string::npos &&
                rel_h.stdout_text.find("--github-release") != std::string::npos &&
                rel_h.stdout_text.find("--app-id") != std::string::npos);
    const auto pat_h = cli::runProcess({bin, "patch", "publish", "--help"});
    EXPECT_TRUE(pat_h.stdout_text.find("--rollout") != std::string::npos &&
                pat_h.stdout_text.find("--delta") != std::string::npos &&
                pat_h.stdout_text.find("--compression") != std::string::npos);
  }

  void testUnofficialKitAddAndRemove() {
    const fs::path tmp = makeTempDir("custom_kit");
    const fs::path kit_dir = tmp / "my-fancy-kit";
    const fs::path proj_dir = tmp / "demo-app";
    std::error_code ec;
    fs::create_directories(kit_dir, ec);

    EXPECT_TRUE(cli::writeAllText(kit_dir / "CMakeLists.txt",
                                  "cmake_minimum_required(VERSION 3.25)\n"
                                  "project(my_fancy_kit LANGUAGES CXX)\n"
                                  "add_library(fancy_kit INTERFACE)\n"
                                  "add_library(Fancy::Kit ALIAS fancy_kit)\n"));
    EXPECT_TRUE(cli::writeAllText(kit_dir / "reflet-kit.toml",
                                  "schema = 1\n"
                                  "id = \"fancy\"\n"
                                  "name = \"Fancy Kit\"\n"
                                  "version = \"0.2.0\"\n"
                                  "kind = \"external\"\n"
                                  "description = \"Test custom kit\"\n"
                                  "cmake_target = \"Fancy::Kit\"\n"
                                  "min_reflet_abi = 1\n"));

    cli::CliContext ctx;
    cli::CreateOptions co;
    co.name = "demo-app";
    co.parent_dir = cli::pathToUtf8(tmp);
    co.tmpl = "app";
    co.kit_source = "local";
    EXPECT_TRUE(cli::runCreateCommand(ctx, co) == 0);

    const auto app_cm = cli::readAllText(proj_dir / "CMakeLists.txt");
    const auto app_bs = cli::readAllText(proj_dir / "cmake" / "reflet_bootstrap.cmake");
    EXPECT_TRUE(app_cm.has_value());
    EXPECT_TRUE(app_cm->find("cmake/reflet_bootstrap.cmake") != std::string::npos);
    EXPECT_TRUE(app_bs.has_value());
    EXPECT_TRUE(app_bs->find("reflet.kits.cmake") != std::string::npos);
    EXPECT_TRUE(app_bs->find("reflet_project_kits") != std::string::npos);

    const fs::path toml_path = proj_dir / "reflet.toml";
    EXPECT_TRUE(cli::runKitAddCommand(ctx, cli::pathToUtf8(kit_dir), "local", "", "", "", cli::pathToUtf8(toml_path)) ==
                0);

    const auto toml_after_add = cli::readAllText(toml_path);
    EXPECT_TRUE(toml_after_add.has_value());
    EXPECT_TRUE(toml_after_add->find("[[kits.custom]]") != std::string::npos);
    EXPECT_TRUE(toml_after_add->find("id = \"fancy\"") != std::string::npos);

    const auto kits_cmake = cli::readAllText(proj_dir / "reflet.kits.cmake");
    EXPECT_TRUE(kits_cmake.has_value());
    EXPECT_TRUE(kits_cmake->find("REFLET_EXTRA_KITS") != std::string::npos);
    EXPECT_TRUE(kits_cmake->find("Fancy::Kit") != std::string::npos);
    EXPECT_TRUE(kits_cmake->find("reflet_link_project_kits") != std::string::npos);

    EXPECT_TRUE(cli::runKitRemoveCommand(ctx, "fancy", false, cli::pathToUtf8(toml_path)) == 0);
    const auto kits_cmake_rm = cli::readAllText(proj_dir / "reflet.kits.cmake");
    EXPECT_TRUE(kits_cmake_rm.has_value());
    EXPECT_TRUE(kits_cmake_rm->find("Fancy::Kit") == std::string::npos);

    fs::remove_all(tmp, ec);
  }

  void testDeltaAndCompressionPatch() {
    const fs::path tmp = makeTempDir("delta_patch");
    constexpr size_t kSize = 256u * 1024u;
    std::vector<uint8_t> base_data(kSize);
    for (size_t i = 0; i < kSize; ++i) {
      base_data[i] = static_cast<uint8_t>((i * 131u + 17u) & 0xFFu);
    }
    std::vector<uint8_t> new_data = base_data;
    // Small localized mutation inside a 256 KiB high-entropy asset.
    for (size_t i = 4096; i < 4096 + 64; ++i) {
      new_data[i] ^= 0x5Au;
    }

    fpak::Builder base_b;
    base_b.add("assets/blob.bin", base_data, static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    const fs::path base_path = tmp / "base.fpak";
    EXPECT_TRUE(cli::writeAllBytes(base_path, base_b.build(fpak::flags::kHasSha256)));

    fpak::Builder new_b;
    new_b.add("assets/blob.bin", new_data, static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    const fs::path new_path = tmp / "new.fpak";
    EXPECT_TRUE(cli::writeAllBytes(new_path, new_b.build(fpak::flags::kHasSha256)));

    // 1. Default auto delta compression must shrink 256 KiB by >90%.
    const fs::path auto_patch = tmp / "auto.rpatch";
    cli::PatchCreateOptions pc;
    pc.base_path = cli::pathToUtf8(base_path);
    pc.new_path = cli::pathToUtf8(new_path);
    pc.out_path = cli::pathToUtf8(auto_patch);
    pc.patch_number = 1;
    pc.platform = "linux";
    EXPECT_TRUE(cli::runPatchCreateCommand(pc) == 0);

    std::error_code ec;
    const auto auto_size = fs::file_size(auto_patch, ec);
    EXPECT_TRUE(!ec && auto_size < (kSize / 10u));

    const auto inspect_auto = cli::runProcess({REFLET_CLI_BIN_PATH, "patch", "inspect", cli::pathToUtf8(auto_patch)});
    EXPECT_TRUE(inspect_auto.launched && inspect_auto.exit_code == 0);
    EXPECT_TRUE(inspect_auto.stdout_text.find("[DELTA-ZSTD]") != std::string::npos ||
                inspect_auto.stdout_text.find("[DELTA-LZMA]") != std::string::npos);

    cli::PatchVerifyOptions pv;
    pv.file_path = cli::pathToUtf8(auto_patch);
    pv.base_path = cli::pathToUtf8(base_path);
    pv.platform = "linux";
    EXPECT_TRUE(cli::runPatchVerifyCommand(pv) == 0);

    // 2. --no-delta + --compression lzma
    const fs::path lzma_patch = tmp / "lzma_nodelta.rpatch";
    cli::PatchCreateOptions pc_lzma = pc;
    pc_lzma.out_path = cli::pathToUtf8(lzma_patch);
    pc_lzma.compression = "lzma";
    pc_lzma.no_delta = true;
    EXPECT_TRUE(cli::runPatchCreateCommand(pc_lzma) == 0);

    const auto inspect_lzma = cli::runProcess({REFLET_CLI_BIN_PATH, "patch", "inspect", cli::pathToUtf8(lzma_patch)});
    EXPECT_TRUE(inspect_lzma.launched && inspect_lzma.exit_code == 0);
    EXPECT_TRUE(inspect_lzma.stdout_text.find("[DELTA-") == std::string::npos);
    EXPECT_TRUE(inspect_lzma.stdout_text.find("[LZMA]") != std::string::npos);

    pv.file_path = cli::pathToUtf8(lzma_patch);
    EXPECT_TRUE(cli::runPatchVerifyCommand(pv) == 0);

    fs::remove_all(tmp, ec);
  }

  void testDiffApplyAndStaticCdn() {
    const fs::path tmp = makeTempDir("diff_static");
    const fs::path keys = tmp / "keys";
    EXPECT_TRUE(cli::runPatchKeygenCommand(cli::pathToUtf8(keys)) == 0);
    std::string kerr;
    const auto pub = cli::loadKey32(cli::pathToUtf8(keys / "ota_ed25519.pub"), kerr);
    EXPECT_TRUE(pub.has_value());

    // 1. Single 256 KB executable (+x): >95% delta savings, Ed25519 signed, byte-exact & +x preserved.
    constexpr size_t kSize = 256u * 1024u;
    std::vector<uint8_t> exe_v1(kSize);
    for (size_t i = 0; i < kSize; ++i) {
      exe_v1[i] = static_cast<uint8_t>((i * 197u + 31u) & 0xFFu);
    }
    std::vector<uint8_t> exe_v2 = exe_v1;
    for (size_t i = 8192; i < 8192 + 64; ++i) {
      exe_v2[i] ^= 0xA5u;
    }

    const fs::path f_v1 = tmp / "app_v1";
    const fs::path f_v2 = tmp / "app_v2";
    const fs::path f_target = tmp / "app_target";
    const fs::path f_wrong = tmp / "app_wrong";
    EXPECT_TRUE(cli::writeAllBytes(f_v1, exe_v1));
    EXPECT_TRUE(cli::writeAllBytes(f_v2, exe_v2));
    EXPECT_TRUE(cli::writeAllBytes(f_target, exe_v1));
    auto wrong_bytes = exe_v1;
    wrong_bytes[0] ^= 0xFFu;
    EXPECT_TRUE(cli::writeAllBytes(f_wrong, wrong_bytes));
    std::error_code ec;
#if !defined(_WIN32)
    fs::permissions(f_v1, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add,
                    ec);
    fs::permissions(f_v2, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add,
                    ec);
#endif

    const fs::path fpatch = tmp / "app.fpatch";
    cli::DiffOptions dop;
    dop.base_path = cli::pathToUtf8(f_v1);
    dop.new_path = cli::pathToUtf8(f_v2);
    dop.out_path = cli::pathToUtf8(fpatch);
    dop.version = "1.1.0";
    dop.base_version = "1.0.0";
    dop.ed25519_key = cli::pathToUtf8(keys / "ota_ed25519.key");
    EXPECT_TRUE(cli::runDiffCommand(dop) == 0);
    const auto fpatch_size = fs::file_size(fpatch, ec);
    EXPECT_TRUE(!ec && fpatch_size < (kSize / 20u));  // >95% savings

    // Wrong base must fail and leave target untouched
    cli::ApplyOptions aop;
    aop.patch_path = cli::pathToUtf8(fpatch);
    aop.target_path = cli::pathToUtf8(f_wrong);
    aop.ed25519_pub = cli::pathToUtf8(keys / "ota_ed25519.pub");
    EXPECT_TRUE(cli::runApplyCommand(aop) != 0);
    EXPECT_TRUE(cli::readAllBytes(f_wrong) == wrong_bytes);

    // Valid apply updates byte-exact and preserves +x
    aop.target_path = cli::pathToUtf8(f_target);
    EXPECT_TRUE(cli::runApplyCommand(aop) == 0);
    EXPECT_TRUE(cli::readAllBytes(f_target) == exe_v2);
#if !defined(_WIN32)
    const auto st = fs::status(f_target, ec);
    EXPECT_TRUE(!ec && (st.permissions() & fs::perms::owner_exec) != fs::perms::none);
#endif

    // Second apply must be idempotent (skipped=1)
    const auto idem =
        cli::runProcess({REFLET_CLI_BIN_PATH, "apply", "--patch", cli::pathToUtf8(fpatch), "--target",
                         cli::pathToUtf8(f_target), "--ed25519-pub", cli::pathToUtf8(keys / "ota_ed25519.pub")});
    EXPECT_TRUE(idem.launched && idem.exit_code == 0 && idem.stdout_text.find("skipped=1") != std::string::npos);

    // 2. Multi-file directory diff/apply (add + modify + delete)
    const fs::path dir_v1 = tmp / "dir_v1";
    const fs::path dir_v2 = tmp / "dir_v2";
    const fs::path dir_t = tmp / "dir_t";
    fs::create_directories(dir_v1 / "sub", ec);
    fs::create_directories(dir_v2 / "sub", ec);
    fs::create_directories(dir_t / "sub", ec);
    EXPECT_TRUE(cli::writeAllText(dir_v1 / "keep.txt", "same"));
    EXPECT_TRUE(cli::writeAllText(dir_v2 / "keep.txt", "same"));
    EXPECT_TRUE(cli::writeAllText(dir_t / "keep.txt", "same"));
    EXPECT_TRUE(cli::writeAllText(dir_v1 / "mod.txt", "old-content"));
    EXPECT_TRUE(cli::writeAllText(dir_v2 / "mod.txt", "new-content"));
    EXPECT_TRUE(cli::writeAllText(dir_t / "mod.txt", "old-content"));
    EXPECT_TRUE(cli::writeAllText(dir_v1 / "del.txt", "bye"));
    EXPECT_TRUE(cli::writeAllText(dir_t / "del.txt", "bye"));
    EXPECT_TRUE(cli::writeAllText(dir_v2 / "sub" / "add.txt", "hello"));

    const fs::path dir_patch = tmp / "dir.fpatch";
    cli::DiffOptions ddop;
    ddop.base_path = cli::pathToUtf8(dir_v1);
    ddop.new_path = cli::pathToUtf8(dir_v2);
    ddop.out_path = cli::pathToUtf8(dir_patch);
    EXPECT_TRUE(cli::runDiffCommand(ddop) == 0);

    cli::ApplyOptions daop;
    daop.patch_path = cli::pathToUtf8(dir_patch);
    daop.target_path = cli::pathToUtf8(dir_t);
    EXPECT_TRUE(cli::runApplyCommand(daop) == 0);
    EXPECT_TRUE(cli::readAllText(dir_t / "keep.txt") == "same");
    EXPECT_TRUE(cli::readAllText(dir_t / "mod.txt") == "new-content");
    EXPECT_TRUE(cli::readAllText(dir_t / "sub" / "add.txt") == "hello");
    EXPECT_TRUE(!fs::exists(dir_t / "del.txt"));

    // 3. Static CDN publish (merging 2 platforms + Ed25519 .sig + min_supported_release_version) + rollback
    cli::CliContext ctx;
    const fs::path cdn_dir = tmp / "cdn";
    cli::PatchPublishOptions pp;
    pp.app_id = "demo.app";
    pp.channel = "stable";
    pp.version = "1.0.0";
    pp.platform = "linux";
    pp.arch = "x64";
    pp.patch_number = 1;
    pp.rollout_pct = 50;
    pp.is_delta = true;
    pp.compression = "lzma";
    pp.file_path = cli::pathToUtf8(fpatch);
    pp.static_out = cli::pathToUtf8(cdn_dir);
    pp.ed25519_key = cli::pathToUtf8(keys / "ota_ed25519.key");
    pp.min_supported_version = "0.9.0";
    pp.force_update_url = "https://example.com/update";
    EXPECT_TRUE(cli::runPatchPublishCommand(ctx, pp) == 0);

    cli::PatchPublishOptions pp2 = pp;
    pp2.platform = "windows";
    pp2.patch_number = 2;
    pp2.rollout_pct = 100;
    EXPECT_TRUE(cli::runPatchPublishCommand(ctx, pp2) == 0);

    const auto man_text = cli::readAllText(cdn_dir / "manifest.json");
    const auto sig_text = cli::readAllText(cdn_dir / "manifest.json.sig");
    EXPECT_TRUE(man_text.has_value() && sig_text.has_value());
    const auto sig_bytes = cli::fromHex(*sig_text);
    EXPECT_TRUE(sig_bytes.has_value() && sig_bytes->size() == 64u && pub.has_value());
    if (sig_bytes && sig_bytes->size() == 64u && pub) {
      std::span<const uint8_t> mspan(reinterpret_cast<const uint8_t*>(man_text->data()), man_text->size());
      std::span<const uint8_t, 64> sspan(sig_bytes->data(), 64u);
      EXPECT_TRUE(fpak::ed25519::verify(*pub, mspan, sspan));
    }
    const json mj = json::parse(*man_text);
    EXPECT_TRUE(mj["schema"] == 1 && mj["min_supported_release_version"] == "0.9.0");
    EXPECT_TRUE(mj["releases"]["1.0.0"].contains("linux/x64") && mj["releases"]["1.0.0"].contains("windows/x64"));
    EXPECT_TRUE(mj["releases"]["1.0.0"]["linux/x64"]["patches"][0]["download_url"] ==
                "patches/1.0.0/linux-x64/patch_1.rpatch");

    cli::PatchRollbackOptions rb;
    rb.static_rollback = true;
    rb.static_out = cli::pathToUtf8(cdn_dir);
    rb.version = "1.0.0";
    rb.platform = "linux";
    rb.arch = "x64";
    rb.patch_number = 1;
    rb.ed25519_key = cli::pathToUtf8(keys / "ota_ed25519.key");
    EXPECT_TRUE(cli::runPatchRollbackCommand(ctx, rb) == 0);

    const auto man2 = cli::readAllText(cdn_dir / "manifest.json");
    const auto sig2 = cli::readAllText(cdn_dir / "manifest.json.sig");
    EXPECT_TRUE(man2.has_value() && sig2.has_value());
    const json mj2 = json::parse(*man2);
    EXPECT_TRUE(mj2["releases"]["1.0.0"]["linux/x64"]["patches"].empty());
    EXPECT_TRUE(mj2["releases"]["1.0.0"]["linux/x64"]["rolled_back_patch_numbers"][0] == 1u);
    const auto sig2_bytes = cli::fromHex(*sig2);
    EXPECT_TRUE(sig2_bytes.has_value() && sig2_bytes->size() == 64u && pub.has_value());
    if (sig2_bytes && sig2_bytes->size() == 64u && pub) {
      std::span<const uint8_t> mspan(reinterpret_cast<const uint8_t*>(man2->data()), man2->size());
      std::span<const uint8_t, 64> sspan(sig2_bytes->data(), 64u);
      EXPECT_TRUE(fpak::ed25519::verify(*pub, mspan, sspan));
    }

    fs::remove_all(tmp, ec);
  }

  void testMultiplatformScaffolding() {
    const fs::path tmp = makeTempDir("multiplat");
    cli::CliContext ctx;

    // 1. All 5 platforms with --org dev.reflet
    cli::CreateOptions all_opts;
    all_opts.name = "MultiApp";
    all_opts.parent_dir = cli::pathToUtf8(tmp);
    all_opts.tmpl = "app";
    all_opts.platforms = "android,linux,macos,windows,web";
    all_opts.org = "dev.reflet";
    all_opts.ota = true;
    EXPECT_TRUE(cli::runCreateCommand(ctx, all_opts) == 0);

    const fs::path multi = tmp / "MultiApp";
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "settings.gradle.kts"));
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "build.gradle.kts"));
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "app" / "build.gradle.kts"));
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "app" / "src" / "main" / "AndroidManifest.xml"));
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "app" / "src" / "main" / "java" / "dev" / "reflet" /
                                    "multiapp" / "MainActivity.kt"));
    const auto multi_settings = cli::readAllText(multi / "android" / "settings.gradle.kts");
    const auto multi_gradle = cli::readAllText(multi / "android" / "app" / "build.gradle.kts");
    EXPECT_TRUE(multi_settings.has_value() && multi_settings->find("includeBuild(") != std::string::npos);
    EXPECT_TRUE(multi_gradle.has_value() && multi_gradle->find("dev.reflet:reflet-android:") != std::string::npos &&
                multi_gradle->find("isMinifyEnabled = true") != std::string::npos &&
                multi_gradle->find("c++_static") != std::string::npos &&
                multi_gradle->find("vcsInfo { include = false }") != std::string::npos &&
                multi_gradle->find("reflet-jni-r8-sync.gradle.kts") != std::string::npos);
    EXPECT_TRUE(!fs::exists(multi / "android" / "app" / "src" / "main" / "java" / "dev" / "reflet" / "runtime" /
                            "RefletActivity.kt"));
    EXPECT_TRUE(!fs::exists(multi / "src" / "android_bridge.cpp"));
    EXPECT_TRUE(fs::is_regular_file(multi / "macos" / "Info.plist"));
    EXPECT_TRUE(fs::is_regular_file(multi / "windows" / "app.manifest"));
    EXPECT_TRUE(fs::is_regular_file(multi / "windows" / "app.rc"));
    EXPECT_TRUE(fs::is_regular_file(multi / "linux" / "multiapp.desktop"));
    EXPECT_TRUE(fs::is_regular_file(multi / "web" / "index.html"));

    const auto multi_main = cli::readAllText(multi / "src" / "main.cpp");
    EXPECT_TRUE(multi_main.has_value());
    EXPECT_TRUE(multi_main->find("class MultiAppApp final : public reflet::Application") != std::string::npos);
    EXPECT_TRUE(multi_main->find("REFLET_APP(MultiAppApp)") != std::string::npos);
    EXPECT_TRUE(multi_main->find("int main(") == std::string::npos);

    const auto multi_cm = cli::readAllText(multi / "CMakeLists.txt");
    const auto multi_bs = cli::readAllText(multi / "cmake" / "reflet_bootstrap.cmake");
    EXPECT_TRUE(multi_cm.has_value());
    EXPECT_TRUE(multi_cm->find("cmake/reflet_bootstrap.cmake") != std::string::npos);
    EXPECT_TRUE(multi_bs.has_value());
    EXPECT_TRUE(multi_bs->find("if(ANDROID)") != std::string::npos);
    EXPECT_TRUE(multi_bs->find("add_library(MultiApp SHARED src/main.cpp)") != std::string::npos);
    EXPECT_TRUE(multi_bs->find("android_bridge.cpp") == std::string::npos);
    EXPECT_TRUE(multi_bs->find("elseif(EMSCRIPTEN)") != std::string::npos);
    EXPECT_TRUE(multi_bs->find("MACOSX_BUNDLE TRUE") != std::string::npos);
    const auto web_html = cli::readAllText(multi / "web" / "index.html");
    EXPECT_TRUE(web_html.has_value() && web_html->find("{{{ SCRIPT }}}") != std::string::npos);

    const auto man = cli::readAllText(multi / "android" / "app" / "src" / "main" / "AndroidManifest.xml");
    EXPECT_TRUE(man.has_value() && man->find("android.permission.INTERNET") != std::string::npos);

    // 2. Single-platform create -> no other folders -> platform add android -> platform remove android --delete
    cli::CreateOptions single_opts;
    single_opts.name = "SingleApp";
    single_opts.parent_dir = cli::pathToUtf8(tmp);
    single_opts.tmpl = "app";
    single_opts.platforms = "linux";
    EXPECT_TRUE(cli::runCreateCommand(ctx, single_opts) == 0);

    const fs::path single = tmp / "SingleApp";
    EXPECT_TRUE(fs::is_directory(single / "linux"));
    EXPECT_TRUE(!fs::exists(single / "android"));
    EXPECT_TRUE(!fs::exists(single / "macos"));
    EXPECT_TRUE(!fs::exists(single / "windows"));
    EXPECT_TRUE(!fs::exists(single / "web"));

    const std::string single_toml = cli::pathToUtf8(single / "reflet.toml");
    EXPECT_TRUE(cli::runPlatformAddCommand(ctx, "android", single_toml) == 0);
    EXPECT_TRUE(fs::is_regular_file(single / "android" / "settings.gradle.kts"));
    const auto single_gradle = cli::readAllText(single / "android" / "app" / "build.gradle.kts");
    EXPECT_TRUE(single_gradle.has_value() && single_gradle->find("dev.reflet:reflet-android:") != std::string::npos &&
                single_gradle->find("c++_static") != std::string::npos &&
                single_gradle->find("vcsInfo { include = false }") != std::string::npos &&
                single_gradle->find("reflet-jni-r8-sync.gradle.kts") != std::string::npos);
    EXPECT_TRUE(!fs::exists(single / "android" / "app" / "src" / "main" / "java" / "dev" / "reflet" / "runtime" /
                            "RefletActivity.kt"));
    EXPECT_TRUE(!fs::exists(single / "src" / "android_bridge.cpp"));
    EXPECT_TRUE(cli::runPlatformListCommand(single_toml) == 0);

    EXPECT_TRUE(cli::runPlatformRemoveCommand("android", true, single_toml) == 0);
    EXPECT_TRUE(!fs::exists(single / "android"));

    std::error_code ec;
    fs::remove_all(tmp, ec);
  }

  void testFileTemplatesAndNonDestructiveUpdates() {
    const fs::path tmp = makeTempDir("tpl_guard");
    cli::CliContext ctx;

    cli::CreateOptions opts;
    opts.name = "GuardApp";
    opts.parent_dir = cli::pathToUtf8(tmp);
    opts.tmpl = "app";
    opts.platforms = "android,linux,web";
    opts.org = "dev.reflet";
    EXPECT_TRUE(cli::runCreateCommand(ctx, opts) == 0);

    const fs::path proj = tmp / "GuardApp";
    EXPECT_TRUE(fs::is_regular_file(proj / ".reflet" / "scaffold-lock.json"));
    EXPECT_TRUE(fs::is_regular_file(proj / "cmake" / "reflet_bootstrap.cmake"));

    // Simulate user edits outside managed regions and a stale version inside a managed block.
    const fs::path cm_path = proj / "CMakeLists.txt";
    const auto orig_cm = cli::readAllText(cm_path);
    EXPECT_TRUE(orig_cm.has_value());
    EXPECT_TRUE(cli::writeAllText(cm_path, *orig_cm + "\n# USER_CUSTOM_CMAKE\n"));

    const fs::path main_path = proj / "src" / "main.cpp";
    const auto orig_main = cli::readAllText(main_path);
    EXPECT_TRUE(orig_main.has_value());
    EXPECT_TRUE(cli::writeAllText(main_path, *orig_main + "\n// USER_CUSTOM_MAIN\n"));

    const fs::path app_gradle_path = proj / "android" / "app" / "build.gradle.kts";
    const auto orig_gradle = cli::readAllText(app_gradle_path);
    EXPECT_TRUE(orig_gradle.has_value());
    std::string mod_gradle = *orig_gradle + "\n// USER_CUSTOM_GRADLE_DEP\n";
    const std::size_t cm_beg = mod_gradle.find("// >>> reflet:managed:cmake >>>");
    const std::size_t cm_end = mod_gradle.find("// <<< reflet:managed:cmake <<<");
    EXPECT_TRUE(cm_beg != std::string::npos && cm_end != std::string::npos);
    if (cm_beg != std::string::npos && cm_end != std::string::npos) {
      mod_gradle.replace(cm_beg, cm_end - cm_beg,
                         "// >>> reflet:managed:cmake >>>\n      version = \"3.10.2\"\n      ");
      EXPECT_TRUE(cli::writeAllText(app_gradle_path, mod_gradle));
    }

    const std::string toml = cli::pathToUtf8(proj / "reflet.toml");

    // 1. Dry-run must leave file untouched
    EXPECT_TRUE(cli::runPlatformUpdateCommand(ctx, "android", toml, false, true) == 0);
    const auto after_dry = cli::readAllText(app_gradle_path);
    EXPECT_TRUE(after_dry.has_value() && after_dry->find("3.10.2") != std::string::npos);

    // 2. Non-destructive update patches managed block while keeping user edits
    EXPECT_TRUE(cli::runPlatformUpdateCommand(ctx, "android", toml, false, false) == 0);
    const auto after_upd = cli::readAllText(app_gradle_path);
    EXPECT_TRUE(after_upd.has_value());
    EXPECT_TRUE(after_upd->find("USER_CUSTOM_GRADLE_DEP") != std::string::npos);
    EXPECT_TRUE(after_upd->find("3.10.2") == std::string::npos);

    const auto after_cm = cli::readAllText(cm_path);
    const auto after_main = cli::readAllText(main_path);
    EXPECT_TRUE(after_cm.has_value() && after_cm->find("USER_CUSTOM_CMAKE") != std::string::npos);
    EXPECT_TRUE(after_main.has_value() && after_main->find("USER_CUSTOM_MAIN") != std::string::npos);

    // 3. Config sync refreshes cmake/reflet_bootstrap.cmake without overwriting CMakeLists.txt
    EXPECT_TRUE(cli::runConfigSyncCommand(proj / "reflet.toml", proj / "reflet.config.cmake") == 0);
    const auto after_sync_cm = cli::readAllText(cm_path);
    EXPECT_TRUE(after_sync_cm.has_value() && after_sync_cm->find("USER_CUSTOM_CMAKE") != std::string::npos);

    // 4. Add android manifest user edit outside managed region, then `platform update` keeps it
    const fs::path man_path = proj / "android" / "app" / "src" / "main" / "AndroidManifest.xml";
    const auto orig_man = cli::readAllText(man_path);
    EXPECT_TRUE(orig_man.has_value());
    EXPECT_TRUE(cli::writeAllText(man_path, *orig_man + "<!-- USER_CUSTOM_MANIFEST -->\n"));
    EXPECT_TRUE(cli::runPlatformUpdateCommand(ctx, "android", toml, false, false) == 0);
    const auto after_man = cli::readAllText(man_path);
    EXPECT_TRUE(after_man.has_value() && after_man->find("USER_CUSTOM_MANIFEST") != std::string::npos);

    // 5. All bundled .inja templates render cleanly (smoke check on `reflet doctor`)
    EXPECT_TRUE(cli::runDoctorCommand(ctx, false, true) == 0 || cli::runDoctorCommand(ctx, false, true) == 1);

    std::error_code ec;
    fs::remove_all(tmp, ec);
  }

  void testIdentityRenameAndMigration() {
    const fs::path tmp = makeTempDir("id_migrate");
    cli::CliContext ctx;

    cli::CreateOptions opts;
    opts.name = "OldApp";
    opts.parent_dir = cli::pathToUtf8(tmp);
    opts.tmpl = "app";
    opts.platforms = "android,linux,macos,windows,web";
    opts.org = "com.example";
    EXPECT_TRUE(cli::runCreateCommand(ctx, opts) == 0);

    const fs::path proj = tmp / "OldApp";
    const fs::path old_kt =
        proj / "android" / "app" / "src" / "main" / "java" / "com" / "example" / "oldapp" / "MainActivity.kt";
    EXPECT_TRUE(fs::is_regular_file(old_kt));
    const auto orig_kt = cli::readAllText(old_kt);
    EXPECT_TRUE(orig_kt.has_value());
    EXPECT_TRUE(cli::writeAllText(old_kt, *orig_kt + "\n// CUSTOM_USER_KOTLIN\n"));

    // Rename org, display name, version, version_code via `reflet project set`
    cli::ProjectSetOptions sopt;
    sopt.file = cli::pathToUtf8(proj / "reflet.toml");
    sopt.name = "Renamed App";
    sopt.org = "io.acme";
    sopt.version = "2.3.4";
    sopt.version_code = 42;
    EXPECT_TRUE(cli::runProjectSetCommand(ctx, sopt) == 0);

    // Old MainActivity.kt removed & empty com/example pruned; new io/acme/renamed_app/MainActivity.kt has user edit!
    EXPECT_TRUE(!fs::exists(old_kt));
    EXPECT_TRUE(!fs::exists(proj / "android" / "app" / "src" / "main" / "java" / "com"));
    const fs::path new_kt =
        proj / "android" / "app" / "src" / "main" / "java" / "io" / "acme" / "renamed_app" / "MainActivity.kt";
    const auto migrated_kt = cli::readAllText(new_kt);
    EXPECT_TRUE(migrated_kt.has_value());
    EXPECT_TRUE(migrated_kt->find("package io.acme.renamed_app") != std::string::npos);
    EXPECT_TRUE(migrated_kt->find("CUSTOM_USER_KOTLIN") != std::string::npos);

    const auto gradle = cli::readAllText(proj / "android" / "app" / "build.gradle.kts");
    EXPECT_TRUE(gradle.has_value());
    EXPECT_TRUE(gradle->find("applicationId = \"io.acme.renamed_app\"") != std::string::npos);
    EXPECT_TRUE(gradle->find("versionCode = 42") != std::string::npos);
    EXPECT_TRUE(gradle->find("versionName = \"2.3.4\"") != std::string::npos);

    const auto strings = cli::readAllText(proj / "android" / "app" / "src" / "main" / "res" / "values" / "strings.xml");
    EXPECT_TRUE(strings.has_value() &&
                strings->find("<string name=\"app_name\">Renamed App</string>") != std::string::npos);

    const auto plist = cli::readAllText(proj / "macos" / "Info.plist");
    EXPECT_TRUE(plist.has_value());
    EXPECT_TRUE(plist->find("<string>Renamed App</string>") != std::string::npos);
    EXPECT_TRUE(plist->find("<string>io.acme.renamed_app</string>") != std::string::npos);
    EXPECT_TRUE(plist->find("<string>2.3.4</string>") != std::string::npos);
    EXPECT_TRUE(plist->find("<string>42</string>") != std::string::npos);

    const auto rc = cli::readAllText(proj / "windows" / "app.rc");
    EXPECT_TRUE(rc.has_value());
    EXPECT_TRUE(rc->find("FILEVERSION 2,3,4,42") != std::string::npos);
    EXPECT_TRUE(rc->find("\"ProductName\", \"Renamed App\\0\"") != std::string::npos);

    std::error_code ec;
    fs::remove_all(tmp, ec);
  }

  void testIconGeneratorAllPlatforms() {
    const fs::path tmp = makeTempDir("icons");
    cli::CliContext ctx;

    cli::CreateOptions opts;
    opts.name = "IconApp";
    opts.parent_dir = cli::pathToUtf8(tmp);
    opts.tmpl = "app";
    opts.platforms = "all";
    opts.org = "io.acme";
    EXPECT_TRUE(cli::runCreateCommand(ctx, opts) == 0);

    const fs::path proj = tmp / "IconApp";
    const fs::path master = tmp / "master.png";
    constexpr int kSz = 128;
    std::vector<uint8_t> rgba(static_cast<std::size_t>(kSz * kSz * 4), 0u);
    for (int y = 0; y < kSz; ++y) {
      for (int x = 0; x < kSz; ++x) {
        const std::size_t i = static_cast<std::size_t>((y * kSz + x) * 4);
        const bool inside = (x >= 16 && x < 112 && y >= 16 && y < 112);
        rgba[i + 0] = 0x38;
        rgba[i + 1] = 0xBD;
        rgba[i + 2] = 0xF8;
        rgba[i + 3] = inside ? 255 : 0;
      }
    }
    EXPECT_TRUE(stbi_write_png(cli::pathToUtf8(master).c_str(), kSz, kSz, 4, rgba.data(), kSz * 4) != 0);

    cli::IconGenOptions gopts;
    gopts.project_dir = proj;
    gopts.source_png = master;
    gopts.background_hex = "#0F172A";
    gopts.app_name = "IconApp";
    gopts.slug = "iconapp";
    gopts.theme_color = "#0F172A";
    cli::IconGenResult gres;
    std::string err;
    EXPECT_TRUE(cli::generateAppIcons(gopts, gres, err));
    EXPECT_TRUE(gres.generated_files.size() >= 20u);

    // Check ICO magic: 00 00 01 00
    const auto ico = cli::readAllBytes(proj / "windows" / "app.ico");
    EXPECT_TRUE(ico.has_value() && ico->size() > 64u && (*ico)[0] == 0 && (*ico)[1] == 0 && (*ico)[2] == 1 &&
                (*ico)[3] == 0);

    // Check ICNS magic: 'i' 'c' 'n' 's'
    const auto icns = cli::readAllBytes(proj / "macos" / "AppIcon.icns");
    EXPECT_TRUE(icns.has_value() && icns->size() > 64u && (*icns)[0] == 'i' && (*icns)[1] == 'c' && (*icns)[2] == 'n' &&
                (*icns)[3] == 's');

    // Check Android adaptive + monochrome + Linux hicolor + Web PWA
    EXPECT_TRUE(fs::is_regular_file(proj / "android" / "app" / "src" / "main" / "res" / "mipmap-anydpi-v26" /
                                    "ic_launcher.xml"));
    EXPECT_TRUE(fs::is_regular_file(proj / "android" / "app" / "src" / "main" / "res" / "drawable" /
                                    "ic_launcher_monochrome.png"));
    EXPECT_TRUE(fs::is_regular_file(proj / "linux" / "icons" / "hicolor" / "256x256" / "apps" / "iconapp.png"));
    EXPECT_TRUE(fs::is_regular_file(proj / "web" / "favicon.ico"));
    EXPECT_TRUE(fs::is_regular_file(proj / "web" / "apple-touch-icon.png"));
    EXPECT_TRUE(fs::is_regular_file(proj / "web" / "icon-512.png"));
    EXPECT_TRUE(fs::is_regular_file(proj / "web" / "manifest.webmanifest"));

    // Syncing platforms picks up generated icons automatically.
    EXPECT_TRUE(cli::syncPlatformIdentitiesFromToml(ctx, proj / "reflet.toml", err));
    const auto rc = cli::readAllText(proj / "windows" / "app.rc");
    EXPECT_TRUE(rc.has_value() && rc->find("1 ICON \"app.ico\"") != std::string::npos);
    const auto man = cli::readAllText(proj / "android" / "app" / "src" / "main" / "AndroidManifest.xml");
    EXPECT_TRUE(man.has_value() && man->find("android:icon=\"@mipmap/ic_launcher\"") != std::string::npos);
    const auto plist = cli::readAllText(proj / "macos" / "Info.plist");
    EXPECT_TRUE(plist.has_value() && plist->find("<string>AppIcon</string>") != std::string::npos);
    const auto html = cli::readAllText(proj / "web" / "index.html");
    EXPECT_TRUE(html.has_value() && html->find("manifest.webmanifest") != std::string::npos);

    std::error_code ec;
    fs::remove_all(tmp, ec);
  }

  void testStaticHttpServer() {
#if !defined(_WIN32)
    const fs::path tmp = makeTempDir("http");
    EXPECT_TRUE(cli::writeAllText(tmp / "index.html", "<h1>hello reflet</h1>"));
    EXPECT_TRUE(cli::writeAllText(tmp / "app.wasm", "wasm-bytes"));

    cli::StaticHttpServer srv;
    std::string err;
    EXPECT_TRUE(srv.start(tmp, "127.0.0.1", 0, err));
    EXPECT_TRUE(srv.port() > 0);
    std::thread th([&]() { srv.serveLoop(); });

    auto httpGet = [&](const char* path) -> std::string {
      int fd = socket(AF_INET, SOCK_STREAM, 0);
      if (fd < 0) {
        return {};
      }
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(static_cast<uint16_t>(srv.port()));
      inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
      if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return {};
      }
      const std::string req = std::string("GET ") + path + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
      (void)send(fd, req.data(), req.size(), 0);
      std::string resp;
      char buf[1024];
      ssize_t n = 0;
      while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) {
        resp.append(buf, static_cast<std::size_t>(n));
      }
      close(fd);
      return resp;
    };

    const std::string r_html = httpGet("/");
    EXPECT_TRUE(r_html.find("200 OK") != std::string::npos);
    EXPECT_TRUE(r_html.find("text/html") != std::string::npos);
    EXPECT_TRUE(r_html.find("hello reflet") != std::string::npos);

    const std::string r_wasm = httpGet("/app.wasm");
    EXPECT_TRUE(r_wasm.find("200 OK") != std::string::npos);
    EXPECT_TRUE(r_wasm.find("application/wasm") != std::string::npos);

    const std::string r_trav = httpGet("/../secret");
    EXPECT_TRUE(r_trav.find("403 Forbidden") != std::string::npos);

    srv.stop();
    th.join();

    std::error_code ec;
    fs::remove_all(tmp, ec);
#endif
  }

  void testPlatformConfigSyncAllPlatforms() {
    const fs::path tmp = makeTempDir("plat_cfg");
    cli::CliContext ctx;

    cli::CreateOptions opts;
    opts.name = "CfgApp";
    opts.parent_dir = cli::pathToUtf8(tmp);
    opts.tmpl = "app";
    opts.platforms = "all";
    opts.org = "io.acme";
    EXPECT_TRUE(cli::runCreateCommand(ctx, opts) == 0);

    const fs::path proj = tmp / "CfgApp";
    const fs::path toml_path = proj / "reflet.toml";
    const auto base_toml = cli::readAllText(toml_path);
    EXPECT_TRUE(base_toml.has_value());
    std::string ext_toml = *base_toml;
    const std::string anchor = "[android]";
    const std::size_t pos = ext_toml.find(anchor);
    EXPECT_TRUE(pos != std::string::npos);
    if (pos != std::string::npos) {
      ext_toml.insert(pos + anchor.size(),
                      "\npermissions = [\"android.permission.CAMERA\"]\n"
                      "orientation = \"portrait\"\n"
                      "enable_predictive_back = true");
    }
    ext_toml +=
        "\n[windows]\n"
        "company = \"Acme Corp\"\n"
        "copyright = \"Copyright 2026 Acme\"\n"
        "description = \"Acme Studio\"\n"
        "dpi_awareness = \"PerMonitorV2\"\n"
        "uac_level = \"requireAdministrator\"\n"
        "\n[macos]\n"
        "category = \"public.app-category.graphics-design\"\n"
        "min_version = \"13.0\"\n"
        "copyright = \"Copyright 2026 Acme\"\n"
        "camera_usage = \"Capture preview\"\n"
        "\n[linux]\n"
        "categories = \"Graphics;Design;\"\n"
        "comment = \"Vector Editor\"\n"
        "terminal = false\n"
        "startup_wm_class = \"cfgapp\"\n"
        "\n[web]\n"
        "title = \"CfgApp Web\"\n"
        "theme_color = \"#112233\"\n"
        "background_color = \"#001122\"\n"
        "canvas_id = \"app-canvas\"\n"
        "pwa = true\n"
        "\n[[shortcuts]]\n"
        "id = \"new_doc\"\n"
        "short_label = \"New\"\n"
        "long_label = \"New Document\"\n"
        "route = \"/new\"\n"
        "icon = \"ic_new\"\n"
        "\n[[shortcuts]]\n"
        "id = \"recent\"\n"
        "short_label = \"Recent\"\n"
        "long_label = \"Recent Files\"\n"
        "route = \"/recent\"\n";
    EXPECT_TRUE(cli::writeAllText(toml_path, ext_toml));

    // Add user comment outside managed region to verify non-destructive sync.
    const fs::path web_html_path = proj / "web" / "index.html";
    const auto orig_html = cli::readAllText(web_html_path);
    EXPECT_TRUE(orig_html.has_value());
    EXPECT_TRUE(cli::writeAllText(web_html_path, *orig_html + "<!-- USER_WEB_COMMENT -->\n"));

    std::string err;
    EXPECT_TRUE(cli::syncPlatformIdentitiesFromToml(ctx, toml_path, err));

    const auto man = cli::readAllText(proj / "android" / "app" / "src" / "main" / "AndroidManifest.xml");
    EXPECT_TRUE(man.has_value() && man->find("android.permission.CAMERA") != std::string::npos);
    EXPECT_TRUE(man.has_value() && man->find("android:supportsPictureInPicture=\"true\"") != std::string::npos);
    EXPECT_TRUE(man.has_value() && man->find("android:resizeableActivity=\"true\"") != std::string::npos);
    EXPECT_TRUE(man.has_value() && man->find("android.app.shortcuts") != std::string::npos);

    const auto sc_xml = cli::readAllText(proj / "android" / "app" / "src" / "main" / "res" / "xml" / "shortcuts.xml");
    const auto sc_str =
        cli::readAllText(proj / "android" / "app" / "src" / "main" / "res" / "values" / "shortcuts_strings.xml");
    EXPECT_TRUE(sc_xml.has_value() && sc_xml->find("android:shortcutId=\"new_doc\"") != std::string::npos &&
                sc_xml->find("android:shortcutShortLabel=\"@string/shortcut_new_doc_short\"") != std::string::npos &&
                sc_xml->find("android:shortcutLongLabel=\"@string/shortcut_new_doc_long\"") != std::string::npos &&
                sc_xml->find("android:value=\"/new\"") != std::string::npos &&
                sc_xml->find("android:icon=\"@drawable/ic_new\"") != std::string::npos &&
                sc_xml->find("android:shortcutId=\"recent\"") != std::string::npos);
    EXPECT_TRUE(sc_str.has_value() &&
                sc_str->find("<string name=\"shortcut_new_doc_short\">New</string>") != std::string::npos);

    const auto proj_settings = cli::readAllText(proj / "android" / "settings.gradle.kts");
    const auto proj_gradle = cli::readAllText(proj / "android" / "app" / "build.gradle.kts");
    EXPECT_TRUE(proj_settings.has_value() && proj_settings->find("includeBuild(") != std::string::npos);
    EXPECT_TRUE(proj_gradle.has_value() && proj_gradle->find("dev.reflet:reflet-android:") != std::string::npos &&
                proj_gradle->find("isMinifyEnabled = true") != std::string::npos);
    EXPECT_TRUE(!fs::exists(proj / "android" / "app" / "src" / "main" / "java" / "dev" / "reflet" / "runtime" /
                            "RefletActivity.kt"));

    const auto rc = cli::readAllText(proj / "windows" / "app.rc");
    EXPECT_TRUE(rc.has_value() && rc->find("Acme Corp") != std::string::npos &&
                rc->find("Acme Studio") != std::string::npos);
    const auto wman = cli::readAllText(proj / "windows" / "app.manifest");
    EXPECT_TRUE(wman.has_value() && wman->find("requireAdministrator") != std::string::npos);

    const auto plist = cli::readAllText(proj / "macos" / "Info.plist");
    EXPECT_TRUE(plist.has_value() && plist->find("public.app-category.graphics-design") != std::string::npos &&
                plist->find("NSCameraUsageDescription") != std::string::npos &&
                plist->find("13.0") != std::string::npos &&
                plist->find("UIApplicationShortcutItems") != std::string::npos &&
                plist->find("io.acme.cfgapp.shortcut.new_doc") != std::string::npos &&
                plist->find("/new") != std::string::npos);

    const auto desk = cli::readAllText(proj / "linux" / "cfgapp.desktop");
    EXPECT_TRUE(desk.has_value() && desk->find("Comment=Vector Editor") != std::string::npos &&
                desk->find("StartupWMClass=cfgapp") != std::string::npos &&
                desk->find("Actions=new_doc;recent;") != std::string::npos &&
                desk->find("[Desktop Action new_doc]") != std::string::npos &&
                desk->find("--route=/new") != std::string::npos);

    const auto html = cli::readAllText(web_html_path);
    EXPECT_TRUE(html.has_value() && html->find("CfgApp Web") != std::string::npos &&
                html->find("#112233") != std::string::npos && html->find("USER_WEB_COMMENT") != std::string::npos);

    std::error_code ec;
    fs::remove_all(tmp, ec);
  }

  void testDevPackageAutoIconsAndSigning() {
    const fs::path tmp = makeTempDir("dev_pkg");
    cli::CliContext ctx;

    // 1. devices --json smoke
    EXPECT_TRUE(cli::runDevicesCommand(ctx, true) == 0);

    // 2. Create project with [android.signing] and [assets.icon]
    cli::CreateOptions opts;
    opts.name = "ShipApp";
    opts.parent_dir = cli::pathToUtf8(tmp);
    opts.tmpl = "app";
    opts.platforms = "android,web";
    opts.org = "io.acme";
    EXPECT_TRUE(cli::runCreateCommand(ctx, opts) == 0);

    const fs::path proj = tmp / "ShipApp";
    const fs::path master = tmp / "icon.png";
    std::vector<uint8_t> rgba(64u * 64u * 4u, 200u);
    EXPECT_TRUE(stbi_write_png(cli::pathToUtf8(master).c_str(), 64, 64, 4, rgba.data(), 64 * 4) != 0);

    const fs::path toml_path = proj / "reflet.toml";
    const auto base_toml = cli::readAllText(toml_path);
    EXPECT_TRUE(base_toml.has_value());
    std::string ext = *base_toml;
    ext +=
        "\n[android.signing]\n"
        "store_file = \"release.keystore\"\n"
        "store_password = \"\"\n"
        "key_alias = \"upload\"\n"
        "key_password = \"\"\n"
        "\n[assets.icon]\n"
        "source = \"" +
        cli::pathToGenericUtf8(master) +
        "\"\n"
        "background = \"#112233\"\n";
    EXPECT_TRUE(cli::writeAllText(toml_path, ext));

    std::string err;
    EXPECT_TRUE(cli::syncPlatformIdentitiesFromToml(ctx, toml_path, err));
    const auto gradle = cli::readAllText(proj / "android" / "app" / "build.gradle.kts");
    EXPECT_TRUE(gradle.has_value() && gradle->find("release.keystore") != std::string::npos &&
                gradle->find("upload") != std::string::npos);

    // 3. Auto-icon cache: first call generates, second call skips!
    bool regen1 = false;
    EXPECT_TRUE(cli::ensureIconsUpToDate(ctx, toml_path, regen1, err));
    EXPECT_TRUE(regen1);
    EXPECT_TRUE(fs::is_regular_file(proj / ".reflet" / "icon-cache.json"));

    bool regen2 = true;
    EXPECT_TRUE(cli::ensureIconsUpToDate(ctx, toml_path, regen2, err));
    EXPECT_TRUE(!regen2);

    // 4. Web package staging (--skip-build)
    std::error_code ec;
    const fs::path old_cwd = fs::current_path(ec);
    fs::current_path(proj, ec);
    fs::create_directories("build/web", ec);
    EXPECT_TRUE(cli::writeAllText("build/web/ShipApp.html", "<html></html>"));
    EXPECT_TRUE(cli::writeAllText("build/web/ShipApp.js", "js"));
    EXPECT_TRUE(cli::writeAllText("build/web/ShipApp.wasm", "wasm"));

    cli::PackageOptions popts;
    popts.platform = "web";
    popts.out_dir = "dist";
    popts.skip_build = true;
    EXPECT_TRUE(cli::runPackageCommand(ctx, popts) == 0);
    EXPECT_TRUE(fs::is_regular_file(proj / "dist" / "web" / "ShipApp.wasm"));
    EXPECT_TRUE(fs::is_regular_file(proj / "dist" / "web" / "manifest.webmanifest"));

    // 5. clean removes build/ and dist/
    EXPECT_TRUE(cli::runCleanCommand(true) == 0);
    EXPECT_TRUE(!fs::exists(proj / "build"));
    EXPECT_TRUE(!fs::exists(proj / "dist"));
    EXPECT_TRUE(!fs::exists(proj / ".reflet" / "icon-cache.json"));

    fs::current_path(old_cwd, ec);
    fs::remove_all(tmp, ec);
  }

  void testFontParsers() {
    std::string err;

    // 1. Fontsource catalog + metadata JSON
    std::vector<cli::FontCatalogEntry> fs_cat;
    const char* fs_catalog_json = R"json([
      {"id":"lato","family":"Lato","category":"sans-serif","subsets":["latin","latin-ext"],"weights":[400,700],"styles":["normal","italic"]},
      {"id":"inter","family":"Inter","category":"sans-serif","subsets":["latin","cyrillic"],"weights":[400,500,700],"styles":["normal"]}
    ])json";
    EXPECT_TRUE(cli::parseFontsourceCatalog(fs_catalog_json, fs_cat, err));
    EXPECT_TRUE(fs_cat.size() == 2u);
    EXPECT_TRUE(fs_cat[0].id == "lato" && fs_cat[0].family == "Lato" && fs_cat[0].source == "fontsource");
    EXPECT_TRUE(fs_cat[1].subsets.size() == 2u && fs_cat[1].subsets[1] == "cyrillic");

    cli::FontFamilyMeta fs_meta;
    const char* fs_meta_json = R"json({
      "id":"lato",
      "family":"Lato",
      "subsets":["latin","latin-ext"],
      "weights":[400,700],
      "styles":["normal"],
      "variants":{
        "400":{"normal":{"latin":{"url":{"ttf":"https://example.test/lato-latin-400.ttf","woff2":"https://example.test/lato-latin-400.woff2"}}}},
        "700":{"normal":{"latin":{"url":{"woff2":"https://example.test/lato-latin-700.woff2"}}}}
      }
    })json";
    EXPECT_TRUE(cli::parseFontsourceMetadata(fs_meta_json, fs_meta, err));
    EXPECT_TRUE(fs_meta.id == "lato" && fs_meta.faces.size() == 2u);
    EXPECT_TRUE(fs_meta.faces[0].urls.front().ends_with(".ttf"));  // ttf preferred over woff2

    // 2. Bunny list JSON
    std::vector<cli::FontCatalogEntry> bunny_cat;
    const char* bunny_json = R"json({
      "roboto":{"familyName":"Roboto","category":"sans-serif","subsets":["latin","cyrillic"],"weights":[400,700],"styles":["normal","italic"]}
    })json";
    EXPECT_TRUE(cli::parseBunnyList(bunny_json, bunny_cat, err));
    EXPECT_TRUE(bunny_cat.size() == 1u && bunny_cat[0].family == "Roboto" && bunny_cat[0].source == "bunny");

    // 3. Google / Bunny CSS2 extraction
    const char* css2 = R"css(
/* cyrillic */
@font-face {
  font-family: 'Lato';
  font-style: normal;
  font-weight: 400;
  src: url(https://fonts.gstatic.com/s/lato/v24/lato-cyr.ttf) format('truetype');
}
/* latin */
@font-face {
  font-family: 'Lato';
  font-style: normal;
  font-weight: 400;
  src: url(https://fonts.gstatic.com/s/lato/v24/lato-latin-400.woff2) format('woff2');
}
/* latin */
@font-face {
  font-family: 'Lato';
  font-style: italic;
  font-weight: 700;
  src: url(https://fonts.gstatic.com/s/lato/v24/lato-latin-700i.ttf) format('truetype');
}
)css";
    const auto faces = cli::parseCss2FontFaces(css2);
    EXPECT_TRUE(faces.size() == 3u);
    EXPECT_TRUE(faces[0].subset == "cyrillic" && faces[0].weight == 400 && !faces[0].italic);
    EXPECT_TRUE(faces[1].subset == "latin" && faces[1].urls.front().ends_with(".woff2"));
    EXPECT_TRUE(faces[2].subset == "latin" && faces[2].weight == 700 && faces[2].italic);

    const std::string gurl = cli::buildCss2Url("https://fonts.googleapis.com", "Open Sans", {700, 400}, true);
    EXPECT_TRUE(gurl.find("Open+Sans") != std::string::npos);
    EXPECT_TRUE(gurl.find("ital,wght@0,400;0,700;1,400;1,700") != std::string::npos);

    // 4. Google catalog JSON (with XSSI prefix)
    std::vector<cli::FontCatalogEntry> g_cat;
    const char* g_json = ")]}'\n{\"familyMetadataList\":[{\"family\":\"Inter\",\"category\":\"SANS_SERIF\",\"subsets\":[\"latin\"],\"fonts\":{\"400\":{},\"700i\":{}}}]}";
    EXPECT_TRUE(cli::parseGoogleCatalog(g_json, g_cat, err));
    EXPECT_TRUE(g_cat.size() == 1u && g_cat[0].id == "inter" && g_cat[0].weights.size() == 2u);

    // 5. Custom JSON registry parsing
    std::vector<cli::FontFamilyMeta> custom_metas;
    const char* custom_json = R"json({
      "fonts": [{
        "id": "brand-sans",
        "family": "Brand Sans",
        "subsets": ["latin"],
        "weights": [400, 700],
        "styles": ["normal"],
        "files": {
          "400-normal": "files/brand-400.ttf",
          "700-normal": "https://cdn.example.test/brand-700.woff2"
        }
      }]
    })json";
    EXPECT_TRUE(cli::parseCustomFontRegistry(custom_json, "http://127.0.0.1:9999/registry.json", custom_metas, err));
    EXPECT_TRUE(custom_metas.size() == 1u && custom_metas[0].faces.size() == 2u);
    bool saw_resolved = false;
    for (const auto& f : custom_metas[0].faces) {
      if (f.weight == 400 && f.urls.front() == "http://127.0.0.1:9999/files/brand-400.ttf") {
        saw_resolved = true;
      }
    }
    EXPECT_TRUE(saw_resolved);
    EXPECT_TRUE(cli::isDirectFontUrl("https://example.test/MyFont-Regular.ttf"));
    EXPECT_TRUE(!cli::isDirectFontUrl("Lato"));
    EXPECT_TRUE(cli::fontSlug("Open Sans") == "open-sans");
  }

  void testFontRegistryMockServerAndConfigSync() {
#if !defined(_WIN32)
    const fs::path tmp = makeTempDir("font_mock");
    const fs::path srv_root = tmp / "srv";
    const fs::path proj = tmp / "proj";
    const fs::path cache = tmp / "cache";
    const fs::path sources_toml = tmp / "font_sources.toml";
    std::error_code mkdir_ec;
    fs::create_directories(srv_root / "v1" / "fonts", mkdir_ec);
    fs::create_directories(srv_root / "cdn" / "lato@latest", mkdir_ec);
    fs::create_directories(srv_root / "direct", mkdir_ec);
    fs::create_directories(proj, mkdir_ec);

    // Minimal valid TrueType binary header (sfnt 0x00010000).
    const std::string fake_ttf("\x00\x01\x00\x00\x00\x0C\x00\x80\x00\x03\x00\x40", 12u);
    EXPECT_TRUE(cli::writeAllText(srv_root / "cdn" / "lato@latest" / "latin-400-normal.ttf", fake_ttf));
    EXPECT_TRUE(cli::writeAllText(srv_root / "cdn" / "lato@latest" / "latin-700-normal.ttf", fake_ttf));
    EXPECT_TRUE(cli::writeAllText(srv_root / "cdn" / "lato@latest" / "latin-ext-400-normal.ttf", fake_ttf));
    EXPECT_TRUE(cli::writeAllText(srv_root / "cdn" / "lato@latest" / "latin-ext-700-normal.ttf", fake_ttf));
    EXPECT_TRUE(cli::writeAllText(srv_root / "direct" / "MyBrand-Regular.ttf", fake_ttf));

    cli::StaticHttpServer srv;
    std::string err;
    EXPECT_TRUE(srv.start(srv_root, "127.0.0.1", 0, err));
    const std::string base = "http://127.0.0.1:" + std::to_string(srv.port());

    const std::string fs_catalog =
        R"([{"id":"lato","family":"Lato","category":"sans-serif","subsets":["latin","latin-ext"],"weights":[400,700],"styles":["normal"]}])";
    const std::string fs_lato =
        R"({"id":"lato","family":"Lato","subsets":["latin","latin-ext"],"weights":[400,700],"styles":["normal"],"variants":{)"
        R"("400":{"normal":{"latin":{"url":{"ttf":")" + base + R"(/cdn/lato@latest/latin-400-normal.ttf"}},"latin-ext":{"url":{"ttf":")" + base + R"(/cdn/lato@latest/latin-ext-400-normal.ttf"}}}},)"
        R"("700":{"normal":{"latin":{"url":{"ttf":")" + base + R"(/cdn/lato@latest/latin-700-normal.ttf"}},"latin-ext":{"url":{"ttf":")" + base + R"(/cdn/lato@latest/latin-ext-700-normal.ttf"}}}}}})";
    EXPECT_TRUE(cli::writeAllText(srv_root / "v1" / "fonts.json", fs_catalog));
    EXPECT_TRUE(cli::writeAllText(srv_root / "v1" / "fonts" / "lato", fs_lato));

    const std::string custom_reg =
        R"({"fonts":[{"id":"brand","family":"Brand","subsets":["latin"],"weights":[400],"styles":["normal"],"files":{"400-normal":")" + base + R"(/direct/MyBrand-Regular.ttf"}}]})";
    EXPECT_TRUE(cli::writeAllText(srv_root / "custom.json", custom_reg));

    std::thread th([&]() { srv.serveLoop(); });

    cli::CliContext ctx;
    cli::FontRegistryOptions reg_opts;
    reg_opts.fontsource_url = base;
    reg_opts.fontsource_cdn_url = base + "/cdn";
    reg_opts.bunny_url = "http://127.0.0.1:1";
    reg_opts.google_url = "http://127.0.0.1:1";
    reg_opts.google_catalog_url = "http://127.0.0.1:1";
    reg_opts.cache_dir = cache;
    reg_opts.user_sources_file = sources_toml;

    const fs::path toml_path = proj / "reflet.toml";
    EXPECT_TRUE(cli::writeAllText(toml_path, "[project]\nname = \"FontApp\"\n\n[assets]\nmode = \"directory\"\n"));

    // Auto-Lato via ensureDefaultFont
    const cli::FontEnsureResult ens = cli::ensureDefaultFont(ctx, toml_path, reg_opts);
    EXPECT_TRUE(ens.installed && ens.family == "Lato" && ens.source == "fontsource");
    EXPECT_TRUE(fs::is_regular_file(proj / "assets" / "fonts" / "lato-latin-400-normal.ttf"));
    EXPECT_TRUE(fs::is_regular_file(proj / "assets" / "fonts" / "lato-latin-700-normal.ttf"));
    EXPECT_TRUE(fs::is_regular_file(cache / "fontsource" / "lato" / "lato-latin-400-normal.ttf"));

    // Cache hit verification on second fetch
    {
      cli::FontRegistry reg(ctx, reg_opts);
      cli::FontRequest req;
      req.family = "Lato";
      req.weights = {400, 700};
      req.subsets = {"latin", "latin-ext"};
      req.source = "fontsource";
      cli::FetchedFontFamily fetched;
      EXPECT_TRUE(reg.fetch(req, fetched, err));
      EXPECT_TRUE(fetched.all_from_cache && reg.stats().downloads == 0 && reg.stats().cache_hits == 4);
    }

    // sources add / list / remove + add from custom source + direct URL
    EXPECT_TRUE(cli::runFontSourcesAddCommand("corp", base + "/custom.json", reg_opts) == 0);
    EXPECT_TRUE(cli::runFontSourcesListCommand(cli::pathToUtf8(toml_path), reg_opts) == 0);

    cli::FontAddOptions add_custom;
    add_custom.family_or_url = "Brand";
    add_custom.source = "corp";
    add_custom.weights = "400";
    add_custom.subsets = "latin";
    add_custom.toml_path = cli::pathToUtf8(toml_path);
    EXPECT_TRUE(cli::runFontAddCommand(ctx, add_custom, reg_opts) == 0);

    cli::FontAddOptions add_url;
    add_url.family_or_url = base + "/direct/MyBrand-Regular.ttf";
    add_url.make_default = true;
    add_url.toml_path = cli::pathToUtf8(toml_path);
    EXPECT_TRUE(cli::runFontAddCommand(ctx, add_url, reg_opts) == 0);

    EXPECT_TRUE(cli::runFontListCommand(cli::pathToUtf8(toml_path)) == 0);
    EXPECT_TRUE(cli::runFontDefaultCommand("Lato", cli::pathToUtf8(toml_path)) == 0);

    cli::FontRemoveOptions rm_opts;
    rm_opts.family = "Brand";
    rm_opts.delete_files = true;
    rm_opts.toml_path = cli::pathToUtf8(toml_path);
    EXPECT_TRUE(cli::runFontRemoveCommand(rm_opts) == 0);

    cli::FontSyncOptions sync_opts;
    sync_opts.toml_path = cli::pathToUtf8(toml_path);
    EXPECT_TRUE(cli::runFontSyncCommand(ctx, sync_opts, reg_opts) == 0);
    EXPECT_TRUE(cli::runFontSourcesRemoveCommand("corp", reg_opts) == 0);

    // config sync wires REFLET_EXTRA_FONT_DIRS & REFLET_DEFAULT_FONT_FAMILY,
    // and bootstrap template uses REFLET_BUILD_DEMO + EXCLUDE_FROM_ALL.
    const fs::path cfg_out = proj / "reflet.config.cmake";
    EXPECT_TRUE(cli::runConfigSyncCommand(toml_path, cfg_out) == 0);
    const auto cfg_text = cli::readAllText(cfg_out);
    EXPECT_TRUE(cfg_text.has_value());
    EXPECT_TRUE(cfg_text->find("REFLET_EXTRA_FONT_DIRS assets/fonts") != std::string::npos ||
                cfg_text->find("REFLET_EXTRA_FONT_DIRS \"assets/fonts\"") != std::string::npos);
    EXPECT_TRUE(cfg_text->find("REFLET_DEFAULT_FONT_FAMILY \"Lato\"") != std::string::npos);

    // Verify bootstrap template fix (REFLET_BUILD_DEMO + EXCLUDE_FROM_ALL)
    const fs::path boot_proj = tmp / "boot_proj";
    cli::CreateOptions copts;
    copts.name = "BootApp";
    copts.parent_dir = cli::pathToUtf8(boot_proj);
    copts.tmpl = "app";
    copts.no_default_font = true;
    EXPECT_TRUE(cli::runCreateCommand(ctx, copts) == 0);
    const auto boot_text = cli::readAllText(boot_proj / "BootApp" / "cmake" / "reflet_bootstrap.cmake");
    EXPECT_TRUE(boot_text.has_value());
    EXPECT_TRUE(boot_text->find("REFLET_BUILD_DEMO OFF") != std::string::npos);
    EXPECT_TRUE(boot_text->find("REFLET_BUILD_DEMOS") == std::string::npos);
    EXPECT_TRUE(boot_text->find("EXCLUDE_FROM_ALL") != std::string::npos);

    // Offline auto-Lato with an empty cache never hard-fails
    cli::FontRegistryOptions offline_opts = reg_opts;
    offline_opts.cache_dir = tmp / "empty_cache";
    offline_opts.offline = true;
    const cli::FontEnsureResult off =
        cli::ensureDefaultFont(ctx, boot_proj / "BootApp" / "reflet.toml", offline_opts);
    EXPECT_TRUE(!off.installed && off.warning.find("reflet font sync") != std::string::npos);

    srv.stop();
    th.join();
    std::error_code ec;
    fs::remove_all(tmp, ec);
#endif
  }

}  // namespace

int main() {
  testEd25519KeygenSignVerify();
  testSharedFpakAndOtaRoundTrip();
  testSharedFmtsBaker();
  testRegistryAndSiblingKitResolution();
  testTomlConfigAndCreate();
  testIconScanner();
  testUnofficialKitAddAndRemove();
  testDeltaAndCompressionPatch();
  testDiffApplyAndStaticCdn();
  testMultiplatformScaffolding();
  testFileTemplatesAndNonDestructiveUpdates();
  testIdentityRenameAndMigration();
  testIconGeneratorAllPlatforms();
  testStaticHttpServer();
  testPlatformConfigSyncAllPlatforms();
  testDevPackageAutoIconsAndSigning();
  testFontParsers();
  testFontRegistryMockServerAndConfigSync();
  testCliBinarySmoke();

  if (g_failures > 0) {
    std::fprintf(stderr, "FAILED: %d check(s) failed.\n", g_failures);
    return 1;
  }
  std::printf("ALL reflet-cli tests passed.\n");
  return 0;
}
