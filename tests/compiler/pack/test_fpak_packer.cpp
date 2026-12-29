#include <gtest/gtest.h>

#include "common/test_helpers.h"
#include "compiler/pack/fpak_packer.h"
#include "compiler/util/fs_util.h"
#include "compiler/util/hex.h"

#include <fpak/ed25519.hpp>
#include <fpak/fpak.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace reflet::compiler {
  namespace {

    namespace fs = std::filesystem;

    TEST(FpakPackerTest, PacksUnsignedHmacAndEd25519Bundles) {
      cli::test::TempDir tmp("fpak_packer");
      const fs::path shaders = tmp.path / "shaders";
      const fs::path fonts = tmp.path / "fonts";
      const fs::path assets = tmp.path / "assets";
      std::string err;
      ASSERT_TRUE(writeFileAtomic(shaders / "cs_blur_spv12", std::vector<uint8_t>{1, 2, 3, 4}, &err));
      ASSERT_TRUE(writeFileAtomic(fonts / "ui.fmts", std::vector<uint8_t>{5, 6, 7}, &err));
      ASSERT_TRUE(writeFileAtomic(assets / "cfg.json", std::vector<uint8_t>{'{', '}'}, &err));
      ASSERT_TRUE(writeFileAtomic(assets / "skip.tmp", std::vector<uint8_t>{9}, &err));

      // Unsigned
      PackOptions opts;
      opts.out_path = pathToUtf8(tmp.path / "unsigned.fpak");
      opts.no_sign = true;
      opts.shader_dirs = {pathToUtf8(shaders)};
      opts.font_dirs = {pathToUtf8(fonts)};
      opts.asset_dirs = {pathToUtf8(assets)};
      opts.excludes = {"*.tmp"};
      ASSERT_EQ(runPackCommand(opts), 0);

      std::vector<uint8_t> raw;
      ASSERT_TRUE(readFileBytes(opts.out_path, raw));
      fpak::Status status = fpak::Status::InvalidHeader;
      const auto view = fpak::View::mount(raw, {}, &status);
      ASSERT_TRUE(view.has_value()) << static_cast<int>(status);
      EXPECT_EQ(view->entryCount(), 3u);
      const auto cs = view->findEntry("cs_blur_spv12");
      ASSERT_TRUE(cs.has_value());
      EXPECT_EQ(cs->kind, static_cast<uint8_t>(RefletEntryKind::ComputeShader));
      EXPECT_FALSE(view->findEntry("skip.tmp").has_value());

      // Ed25519 signed
      std::array<uint8_t, 32> seed{};
      ASSERT_TRUE(generateCsprngBytes32(seed));
      const auto pub = fpak::ed25519::derivePublicKey(seed);

      opts.no_sign = false;
      opts.compression = "zstd";
      opts.ed25519_key = toHex(seed);
      opts.out_path = pathToUtf8(tmp.path / "signed.fpak");
      ASSERT_EQ(runPackCommand(opts), 0);

      ASSERT_TRUE(readFileBytes(opts.out_path, raw));
      const auto sview = fpak::View::mountEd25519(raw, pub, &status);
      ASSERT_TRUE(sview.has_value()) << static_cast<int>(status);
      EXPECT_EQ(sview->entryCount(), 3u);
    }

    TEST(FpakPackerTest, PacksLz4CompressedBundle) {
      cli::test::TempDir tmp("fpak_lz4_pack");
      const fs::path asset = tmp.path / "repetitive.txt";
      std::string data;
      for (int i = 0; i < 200; ++i) {
        data += "reflet-lz4-payload-line-0123456789\n";
      }
      ASSERT_TRUE(writeFileIfChanged(asset, data));

      const fs::path out_fpak = tmp.path / "lz4.fpak";
      PackOptions opts;
      opts.out_path = pathToUtf8(out_fpak);
      opts.compression = "lz4";
      opts.asset_files = {pathToUtf8(asset)};
      ASSERT_EQ(runPackCommand(opts), 0);

      std::vector<uint8_t> bundle;
      ASSERT_TRUE(readFileBytes(out_fpak, bundle));
      EXPECT_LT(bundle.size(), data.size());

      const auto view = fpak::View::mount(bundle);
      ASSERT_TRUE(view.has_value());
      const auto entry = view->findEntry(fpak::fnv1a64("repetitive.txt"));
      ASSERT_TRUE(entry.has_value());
      EXPECT_NE(entry->flags & fpak::entry_flags::kCompressedLz4, 0u);
      const auto payload = view->payloadFor(*entry);
      ASSERT_TRUE(payload.has_value());
      std::vector<uint8_t> decoded;
      ASSERT_TRUE(fpak::codec::decode(entry->flags, *payload, {}, false, decoded));
      EXPECT_EQ(std::string(decoded.begin(), decoded.end()), data);
    }

  }  // namespace
}  // namespace reflet::compiler
