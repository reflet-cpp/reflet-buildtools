#include "cli/commands/build/release_command.h"
#include "cli/commands/ota/patch_command.h"
#include "cli/ota/patch_format.h"
#include "cli/platform/paths.h"
#include "common/test_helpers.h"
#include "compiler/util/hex.h"

#include <gtest/gtest.h>
#include <cstdint>
#include <fpak/builder.hpp>
#include <fpak/fpak.hpp>
#include <fpak/hash.hpp>
#include <nlohmann/json.hpp>
#include <string>

namespace {

  namespace fs = std::filesystem;
  namespace cli = reflet::cli;
  namespace compiler = reflet::compiler;
  using json = nlohmann::json;
  using cli::test::asBytes;
  using cli::test::TempDir;

  TEST(RefletCliOtaCryptoAndFpak, Ed25519KeygenSignVerify) {
    TempDir tmp("ed25519");
    const fs::path keys = tmp.path / "keys";
    EXPECT_EQ(cli::runPatchKeygenCommand(cli::pathToUtf8(keys)), 0);
    EXPECT_TRUE(fs::is_regular_file(keys / "ota_ed25519.key"));
    EXPECT_TRUE(fs::is_regular_file(keys / "ota_ed25519.pub"));

    std::string kerr;
    const auto seed = compiler::loadKey32(cli::pathToUtf8(keys / "ota_ed25519.key"), kerr);
    const auto pub = compiler::loadKey32(cli::pathToUtf8(keys / "ota_ed25519.pub"), kerr);
    ASSERT_TRUE(seed.has_value() && pub.has_value()) << kerr;
    EXPECT_EQ(fpak::ed25519::derivePublicKey(*seed), *pub);

    fpak::Builder base_b;
    base_b.add("app/a.txt", asBytes("v1"), static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    const fs::path base_path = tmp.path / "base.fpak";
    EXPECT_TRUE(cli::writeAllBytes(base_path, base_b.buildEd25519(*seed)));

    fpak::Builder new_b;
    new_b.add("app/a.txt", asBytes("v2"), static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    const fs::path new_path = tmp.path / "new.fpak";
    EXPECT_TRUE(cli::writeAllBytes(new_path, new_b.buildEd25519(*seed)));

    const fs::path patch_path = tmp.path / "ed_patch.rpatch";
    cli::PatchCreateOptions pc;
    pc.base_path = cli::pathToUtf8(base_path);
    pc.new_path = cli::pathToUtf8(new_path);
    pc.out_path = cli::pathToUtf8(patch_path);
    pc.patch_number = 1;
    pc.platform = "linux";
    pc.ed25519_key = cli::pathToUtf8(keys / "ota_ed25519.key");
    EXPECT_EQ(cli::runPatchCreateCommand(pc), 0);

    cli::PatchVerifyOptions pv;
    pv.file_path = cli::pathToUtf8(patch_path);
    pv.base_path = cli::pathToUtf8(base_path);
    pv.ed25519_pub = cli::pathToUtf8(keys / "ota_ed25519.pub");
    pv.platform = "linux";
    EXPECT_EQ(cli::runPatchVerifyCommand(pv), 0);

    // Wrong pubkey must fail
    auto wrong_pub = *pub;
    wrong_pub[0] ^= 0xFFu;
    pv.ed25519_pub = compiler::toHex(wrong_pub);
    EXPECT_NE(cli::runPatchVerifyCommand(pv), 0);

    // Tampered payload byte must fail even with right pubkey
    auto raw = cli::readAllBytes(patch_path);
    ASSERT_TRUE(raw.has_value() && raw->size() > 100u);
    (*raw)[80] ^= 0x01u;
    const fs::path bad_path = tmp.path / "tampered.rpatch";
    EXPECT_TRUE(cli::writeAllBytes(bad_path, *raw));
    pv.file_path = cli::pathToUtf8(bad_path);
    pv.ed25519_pub = cli::pathToUtf8(keys / "ota_ed25519.pub");
    EXPECT_NE(cli::runPatchVerifyCommand(pv), 0);
  }

  TEST(RefletCliOtaCryptoAndFpak, SharedFpakAndOtaRoundTrip) {
    static_assert(sizeof(fpak::Header) == 64);
    static_assert(sizeof(fpak::Entry) == 24);
    static_assert(sizeof(cli::RefletPatchMeta) == 64);
    static_assert(sizeof(cli::OtaContractDescriptor) == 96);

    // FIPS 180-4 SHA-256 & RFC 4231 HMAC-SHA256 via shared `fpak::Sha256`
    EXPECT_EQ(compiler::toHex(fpak::Sha256::hash(asBytes(""))),
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(compiler::toHex(fpak::Sha256::hash(asBytes("abc"))),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(compiler::toHex(fpak::Sha256::hmac(asBytes("Jefe"), asBytes("what do ya want for nothing?"))),
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    EXPECT_EQ(fpak::crc32(asBytes("123456789")), 0xCBF43926u);
    EXPECT_EQ(cli::kPatchMetaEntryId, fpak::fnv1a64("__reflet_patch_meta"));
    EXPECT_EQ(cli::kOtaContractEntryId, fpak::fnv1a64("__reflet_ota_contract"));

    TempDir tmp("fpak");
    const std::string key = "super-secret-hmac";

    fpak::Builder base_b;
    base_b.add("app/theme.json", asBytes("{\"v\":1}"), static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    base_b.add("app/old.txt", asBytes("remove me"), static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    const auto base_bytes = base_b.build(fpak::flags::kHasHmacSha256, asBytes(key));
    const fs::path base_path = tmp.path / "base.fpak";
    EXPECT_TRUE(cli::writeAllBytes(base_path, base_bytes));

    fpak::Builder new_b;
    new_b.add("app/theme.json", asBytes("{\"v\":2}"), static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    new_b.add("app/new.bin", asBytes("SPV1"), static_cast<uint8_t>(cli::RefletEntryKind::Shader));
    const auto new_bytes = new_b.build(fpak::flags::kHasHmacSha256, asBytes(key));
    const fs::path new_path = tmp.path / "new.fpak";
    EXPECT_TRUE(cli::writeAllBytes(new_path, new_bytes));

    EXPECT_FALSE(fpak::View::mount(base_bytes, asBytes("wrong-key")).has_value());
    EXPECT_TRUE(fpak::View::mount(base_bytes, asBytes(key)).has_value());

    const fs::path design_path = tmp.path / "design.bin";
    const fs::path ui_path = tmp.path / "ui.bin";
    EXPECT_TRUE(cli::writeAllText(design_path, "OTDG"));
    EXPECT_TRUE(cli::writeAllText(ui_path, "OTUI"));

    const fs::path patch_path = tmp.path / "patch1.rpatch";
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
    EXPECT_EQ(cli::runPatchCreateCommand(pc), 0);

    const auto patch_bytes = cli::readAllBytes(patch_path);
    ASSERT_TRUE(patch_bytes.has_value());
    const auto mounted = fpak::View::mount(*patch_bytes, asBytes(key));
    ASSERT_TRUE(mounted.has_value());
    const auto meta = cli::extractPatchMeta(*mounted);
    ASSERT_TRUE(meta.has_value());
    EXPECT_EQ(meta->patch_number, 1u);
    const auto contract = cli::extractOtaContract(*mounted);
    ASSERT_TRUE(contract.has_value());
    EXPECT_EQ(contract->engine_abi, 2u);
    EXPECT_EQ(contract->kit_abi, 3u);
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
    EXPECT_EQ(cli::runPatchVerifyCommand(pv), 0);

    pv.engine_abi = 99;
    EXPECT_NE(cli::runPatchVerifyCommand(pv), 0);

    for (const char* blocked : {"android", "wasm", "macos", "any"}) {
      cli::PatchCreateOptions bad = pc;
      bad.out_path = cli::pathToUtf8(tmp.path / "blocked.rpatch");
      bad.platform = blocked;
      bad.kind = "native";
      EXPECT_NE(cli::runPatchCreateCommand(bad), 0);
    }

    cli::ReleaseCreateOptions rc;
    rc.version = "1.2.3";
    rc.base_fpak = cli::pathToUtf8(base_path);
    rc.out_dir = cli::pathToUtf8(tmp.path / "releases");
    rc.design_schema = "0x1234";
    rc.ui_schema = "0x5678";
    EXPECT_EQ(cli::runReleaseCreateCommand(rc), 0);
    const auto rel_json = cli::readAllText(tmp.path / "releases" / "1.2.3" / "release.json");
    ASSERT_TRUE(rel_json.has_value());
    EXPECT_EQ(json::parse(*rel_json)["design_schema_hash"].get<uint64_t>(), 0x1234u);
  }

}  // namespace
