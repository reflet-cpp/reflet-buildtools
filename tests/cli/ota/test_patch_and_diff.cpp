#include "cli/commands/ota/diff_command.h"
#include "cli/commands/ota/patch_command.h"
#include "cli/core/cli_context.h"
#include "cli/github/release/publish_client.h"
#include "cli/ota/patch_format.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"
#include "common/test_helpers.h"
#include "compiler/util/hex.h"

#include <gtest/gtest.h>
#include <cstddef>
#include <cstdint>
#include <fpak/builder.hpp>
#include <fpak/fpak.hpp>
#include <fpak/hash.hpp>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <vector>

namespace {

  namespace fs = std::filesystem;
  namespace cli = reflet::cli;
  namespace compiler = reflet::compiler;
  using json = nlohmann::json;
  using cli::test::TempDir;

  TEST(RefletCliOtaPatchAndDiff, DeltaAndCompressionPatch) {
    TempDir tmp("delta_patch");
    constexpr std::size_t kSize = 256u * 1024u;
    std::vector<uint8_t> base_data(kSize);
    for (std::size_t i = 0; i < kSize; ++i) {
      base_data[i] = static_cast<uint8_t>((i * 131u + 17u) & 0xFFu);
    }
    std::vector<uint8_t> new_data = base_data;
    // Small localized mutation inside a 256 KiB high-entropy asset.
    for (std::size_t i = 4096; i < 4096 + 64; ++i) {
      new_data[i] ^= 0x5Au;
    }

    fpak::Builder base_b;
    base_b.add("assets/blob.bin", base_data, static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    const fs::path base_path = tmp.path / "base.fpak";
    EXPECT_TRUE(cli::writeAllBytes(base_path, base_b.build(fpak::flags::kHasSha256)));

    fpak::Builder new_b;
    new_b.add("assets/blob.bin", new_data, static_cast<uint8_t>(cli::RefletEntryKind::Asset));
    const fs::path new_path = tmp.path / "new.fpak";
    EXPECT_TRUE(cli::writeAllBytes(new_path, new_b.build(fpak::flags::kHasSha256)));

    // 1. Default auto delta compression must shrink 256 KiB by >90%.
    const fs::path auto_patch = tmp.path / "auto.rpatch";
    cli::PatchCreateOptions pc;
    pc.base_path = cli::pathToUtf8(base_path);
    pc.new_path = cli::pathToUtf8(new_path);
    pc.out_path = cli::pathToUtf8(auto_patch);
    pc.patch_number = 1;
    pc.platform = "linux";
    EXPECT_EQ(cli::runPatchCreateCommand(pc), 0);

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
    EXPECT_EQ(cli::runPatchVerifyCommand(pv), 0);

    // 2. --no-delta + --compression lzma
    const fs::path lzma_patch = tmp.path / "lzma_nodelta.rpatch";
    cli::PatchCreateOptions pc_lzma = pc;
    pc_lzma.out_path = cli::pathToUtf8(lzma_patch);
    pc_lzma.compression = "lzma";
    pc_lzma.no_delta = true;
    EXPECT_EQ(cli::runPatchCreateCommand(pc_lzma), 0);

    const auto inspect_lzma = cli::runProcess({REFLET_CLI_BIN_PATH, "patch", "inspect", cli::pathToUtf8(lzma_patch)});
    EXPECT_TRUE(inspect_lzma.launched && inspect_lzma.exit_code == 0);
    EXPECT_EQ(inspect_lzma.stdout_text.find("[DELTA-"), std::string::npos);
    EXPECT_NE(inspect_lzma.stdout_text.find("[LZMA]"), std::string::npos);

    pv.file_path = cli::pathToUtf8(lzma_patch);
    EXPECT_EQ(cli::runPatchVerifyCommand(pv), 0);
  }

  TEST(RefletCliOtaPatchAndDiff, DiffApplyAndStaticCdn) {
    TempDir tmp("diff_static");
    const fs::path keys = tmp.path / "keys";
    EXPECT_EQ(cli::runPatchKeygenCommand(cli::pathToUtf8(keys)), 0);
    std::string kerr;
    const auto pub = compiler::loadKey32(cli::pathToUtf8(keys / "ota_ed25519.pub"), kerr);
    ASSERT_TRUE(pub.has_value()) << kerr;

    // 1. Single 256 KB executable (+x): >95% delta savings, Ed25519 signed, byte-exact & +x preserved.
    constexpr std::size_t kSize = 256u * 1024u;
    std::vector<uint8_t> exe_v1(kSize);
    for (std::size_t i = 0; i < kSize; ++i) {
      exe_v1[i] = static_cast<uint8_t>((i * 197u + 31u) & 0xFFu);
    }
    std::vector<uint8_t> exe_v2 = exe_v1;
    for (std::size_t i = 8192; i < 8192 + 64; ++i) {
      exe_v2[i] ^= 0xA5u;
    }

    const fs::path f_v1 = tmp.path / "app_v1";
    const fs::path f_v2 = tmp.path / "app_v2";
    const fs::path f_target = tmp.path / "app_target";
    const fs::path f_wrong = tmp.path / "app_wrong";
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

    const fs::path fpatch = tmp.path / "app.fpatch";
    cli::DiffOptions dop;
    dop.base_path = cli::pathToUtf8(f_v1);
    dop.new_path = cli::pathToUtf8(f_v2);
    dop.out_path = cli::pathToUtf8(fpatch);
    dop.version = "1.1.0";
    dop.base_version = "1.0.0";
    dop.ed25519_key = cli::pathToUtf8(keys / "ota_ed25519.key");
    EXPECT_EQ(cli::runDiffCommand(dop), 0);
    const auto fpatch_size = fs::file_size(fpatch, ec);
    EXPECT_TRUE(!ec && fpatch_size < (kSize / 20u));  // >95% savings

    // Wrong base must fail and leave target untouched
    cli::ApplyOptions aop;
    aop.patch_path = cli::pathToUtf8(fpatch);
    aop.target_path = cli::pathToUtf8(f_wrong);
    aop.ed25519_pub = cli::pathToUtf8(keys / "ota_ed25519.pub");
    EXPECT_NE(cli::runApplyCommand(aop), 0);
    EXPECT_EQ(cli::readAllBytes(f_wrong), wrong_bytes);

    // Valid apply updates byte-exact and preserves +x
    aop.target_path = cli::pathToUtf8(f_target);
    EXPECT_EQ(cli::runApplyCommand(aop), 0);
    EXPECT_EQ(cli::readAllBytes(f_target), exe_v2);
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
    const fs::path dir_v1 = tmp.path / "dir_v1";
    const fs::path dir_v2 = tmp.path / "dir_v2";
    const fs::path dir_t = tmp.path / "dir_t";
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

    const fs::path dir_patch = tmp.path / "dir.fpatch";
    cli::DiffOptions ddop;
    ddop.base_path = cli::pathToUtf8(dir_v1);
    ddop.new_path = cli::pathToUtf8(dir_v2);
    ddop.out_path = cli::pathToUtf8(dir_patch);
    EXPECT_EQ(cli::runDiffCommand(ddop), 0);

    cli::ApplyOptions daop;
    daop.patch_path = cli::pathToUtf8(dir_patch);
    daop.target_path = cli::pathToUtf8(dir_t);
    EXPECT_EQ(cli::runApplyCommand(daop), 0);
    EXPECT_EQ(cli::readAllText(dir_t / "keep.txt"), "same");
    EXPECT_EQ(cli::readAllText(dir_t / "mod.txt"), "new-content");
    EXPECT_EQ(cli::readAllText(dir_t / "sub" / "add.txt"), "hello");
    EXPECT_FALSE(fs::exists(dir_t / "del.txt"));

    // 3. Static CDN publish (merging 2 platforms + Ed25519 .sig + min_supported_release_version) + rollback
    cli::CliContext ctx;
    const fs::path cdn_dir = tmp.path / "cdn";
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
    EXPECT_EQ(cli::runPatchPublishCommand(ctx, pp), 0);

    cli::PatchPublishOptions pp2 = pp;
    pp2.platform = "windows";
    pp2.patch_number = 2;
    pp2.rollout_pct = 100;
    EXPECT_EQ(cli::runPatchPublishCommand(ctx, pp2), 0);

    const auto man_text = cli::readAllText(cdn_dir / "manifest.json");
    const auto sig_text = cli::readAllText(cdn_dir / "manifest.json.sig");
    ASSERT_TRUE(man_text.has_value() && sig_text.has_value());
    const auto sig_bytes = compiler::fromHex(*sig_text);
    ASSERT_TRUE(sig_bytes.has_value() && sig_bytes->size() == 64u);
    {
      std::span<const uint8_t> mspan(reinterpret_cast<const uint8_t*>(man_text->data()), man_text->size());
      std::span<const uint8_t, 64> sspan(sig_bytes->data(), 64u);
      EXPECT_TRUE(fpak::ed25519::verify(*pub, mspan, sspan));
    }
    const json mj = json::parse(*man_text);
    EXPECT_EQ(mj["schema"], 1);
    EXPECT_EQ(mj["min_supported_release_version"], "0.9.0");
    EXPECT_TRUE(mj["releases"]["1.0.0"].contains("linux/x64") && mj["releases"]["1.0.0"].contains("windows/x64"));
    EXPECT_EQ(mj["releases"]["1.0.0"]["linux/x64"]["patches"][0]["download_url"],
              "patches/1.0.0/linux-x64/patch_1.rpatch");

    cli::PatchRollbackOptions rb;
    rb.static_rollback = true;
    rb.static_out = cli::pathToUtf8(cdn_dir);
    rb.version = "1.0.0";
    rb.platform = "linux";
    rb.arch = "x64";
    rb.patch_number = 1;
    rb.ed25519_key = cli::pathToUtf8(keys / "ota_ed25519.key");
    EXPECT_EQ(cli::runPatchRollbackCommand(ctx, rb), 0);

    const auto man2 = cli::readAllText(cdn_dir / "manifest.json");
    const auto sig2 = cli::readAllText(cdn_dir / "manifest.json.sig");
    ASSERT_TRUE(man2.has_value() && sig2.has_value());
    const json mj2 = json::parse(*man2);
    EXPECT_TRUE(mj2["releases"]["1.0.0"]["linux/x64"]["patches"].empty());
    EXPECT_EQ(mj2["releases"]["1.0.0"]["linux/x64"]["rolled_back_patch_numbers"][0], 1u);
    const auto sig2_bytes = compiler::fromHex(*sig2);
    ASSERT_TRUE(sig2_bytes.has_value() && sig2_bytes->size() == 64u);
    {
      std::span<const uint8_t> mspan(reinterpret_cast<const uint8_t*>(man2->data()), man2->size());
      std::span<const uint8_t, 64> sspan(sig2_bytes->data(), 64u);
      EXPECT_TRUE(fpak::ed25519::verify(*pub, mspan, sspan));
    }
  }

}  // namespace
