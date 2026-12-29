#include "common/test_helpers.h"
#include "compiler/util/sha256.h"

#include <gtest/gtest.h>
#include <string>
#include <string_view>

namespace {

  namespace fs = std::filesystem;
  namespace tool = reflet::compiler;
  using reflet::cli::test::TempDir;
  using reflet::cli::test::writeTextFile;

  TEST(RefletToolSha256, VectorsAndFileHashing) {
    EXPECT_EQ(tool::sha256Hex(std::string_view("")),
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(tool::sha256Hex(std::string_view("abc")),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    // Exact 56-byte boundary (triggers extra padding block).
    const std::string multi_56 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    EXPECT_EQ(multi_56.size(), 56u);
    EXPECT_EQ(tool::sha256Hex(std::string_view(multi_56)),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    // Larger multi-block input (112 bytes).
    const std::string multi_112 =
        "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
        "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
    EXPECT_EQ(tool::sha256Hex(std::string_view(multi_112)),
              "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");

    TempDir tmp("sha256");
    const fs::path f = tmp.path / "sample.bin";
    ASSERT_TRUE(writeTextFile(f, multi_112));
    std::string hex;
    std::string err;
    EXPECT_TRUE(tool::sha256File(f, hex, &err));
    EXPECT_EQ(hex, "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
    EXPECT_FALSE(tool::sha256File(tmp.path / "missing.bin", hex, &err));
  }

}  // namespace
