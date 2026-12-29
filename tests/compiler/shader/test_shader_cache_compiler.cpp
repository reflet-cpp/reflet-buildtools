#include "common/test_helpers.h"
#include "compiler/driver/process_runner.h"
#include "compiler/shader/shader_cache_compiler.h"
#include "compiler/shader/shader_lowerer.h"

#include <gtest/gtest.h>
#include <string>

namespace {

#if !defined(_WIN32)
  namespace fs = std::filesystem;
  namespace tool = reflet::compiler;
  using reflet::cli::test::contains;
  using reflet::cli::test::TempDir;
  using reflet::cli::test::writeTextFile;

  std::string readTextChecked(const fs::path& p) {
    std::string out;
    EXPECT_TRUE(tool::readTextFile(p, out, nullptr));
    return out;
  }

  TEST(RefletToolShaderCacheCompiler, TransitiveInvalidationCorruptRecoveryAndCli) {
    TempDir tmp("cache");
    const fs::path inc_a = tmp.path / "inc_a";
    const fs::path inc_b = tmp.path / "inc_b";
    const fs::path cache_dir = tmp.path / "cache";
    const fs::path count_file = tmp.path / "compile_count.txt";
    const fs::path mock_sc = tmp.path / "mock_shaderc.sh";

    ASSERT_TRUE(writeTextFile(mock_sc,
                              "#!/bin/sh\n"
                              "out=\"\"\n"
                              "in=\"\"\n"
                              "while [ $# -gt 0 ]; do\n"
                              "  case \"$1\" in\n"
                              "    -o) out=\"$2\"; shift 2 ;;\n"
                              "    -f) in=\"$2\"; shift 2 ;;\n"
                              "    *) shift ;;\n"
                              "  esac\n"
                              "done\n"
                              "c=0\n"
                              "if [ -f \"" +
                                  count_file.string() + "\" ]; then c=$(cat \"" + count_file.string() +
                                  "\"); fi\n"
                                  "c=$((c + 1))\n"
                                  "echo \"$c\" > \"" +
                                  count_file.string() +
                                  "\"\n"
                                  "cat \"$in\" > \"$out\"\n"
                                  "echo \"COMPILED:$c\" >> \"$out\"\n"));
    std::error_code ec;
    fs::permissions(mock_sc, fs::perms::owner_exec | fs::perms::owner_read | fs::perms::owner_write, ec);

    // Cycle-safe transitive includes: shader -> cyc_a -> cyc_b -> cyc_a.
    // Angle include resolves from inc_a before local dir.
    ASSERT_TRUE(writeTextFile(tmp.path / "angle.sh", "LOCAL_VERSION\n"));
    ASSERT_TRUE(writeTextFile(inc_a / "angle.sh", "ANGLE_VERSION_1\n"));
    ASSERT_TRUE(writeTextFile(inc_a / "cyc_a.sh", "#include \"cyc_b.sh\"\n"));
    ASSERT_TRUE(writeTextFile(inc_b / "cyc_b.sh", "#include \"cyc_a.sh\"\n#include <angle.sh>\n"));

    const fs::path shader = tmp.path / "fs_cached.sc";
    const fs::path out_bin = tmp.path / "out/fs_cached.bin";
    ASSERT_TRUE(writeTextFile(shader,
                              "#include \"cyc_a.sh\"\n"
                              "uniform CacheU {\n"
                              "  float val;\n"
                              "} u;\n"
                              "void main() { float v = u.val; }\n"));

    tool::ShaderCompileOptions opts;
    opts.shaderc = mock_sc;
    opts.input = shader;
    opts.output = out_bin;
    opts.cache_dir = cache_dir;
    opts.include_dirs = {inc_a, inc_b};
    opts.auto_lower = true;
    opts.stage = "fs";
    opts.shaderc_args = {"-f", shader.string()};

    std::string err;
    // Miss #1.
    ASSERT_TRUE(tool::compileShaderCached(opts, &err)) << err;
    EXPECT_EQ(readTextChecked(count_file), "1\n");
    const std::string out1 = readTextChecked(out_bin);
    EXPECT_TRUE(contains(out1, "uniform vec4 u_p[1];"));
    EXPECT_TRUE(contains(out1, "COMPILED:1"));

    // Hit (count stays 1).
    ASSERT_TRUE(tool::compileShaderCached(opts, &err)) << err;
    EXPECT_EQ(readTextChecked(count_file), "1\n");

    // Invalidate via angle-included header in inc_a.
    ASSERT_TRUE(writeTextFile(inc_a / "angle.sh", "ANGLE_VERSION_2\n"));
    ASSERT_TRUE(tool::compileShaderCached(opts, &err)) << err;
    EXPECT_EQ(readTextChecked(count_file), "2\n");

    // Corrupt 0-byte cache entries are ignored and replaced.
    for (const auto& entry : fs::directory_iterator(cache_dir)) {
      if (entry.path().extension() == ".bin") {
        ASSERT_TRUE(writeTextFile(entry.path(), ""));
      }
    }
    ASSERT_TRUE(tool::compileShaderCached(opts, &err)) << err;
    EXPECT_EQ(readTextChecked(count_file), "3\n");

    // CLI binary smoke test: `refletc shader lower`.
#ifdef REFLETC_BIN_PATH
    const fs::path cli_out = tmp.path / "out/cli_lowered.sc";
    const auto cli_res =
        tool::runProcess({REFLETC_BIN_PATH, "shader", "lower", "--input", shader.string(), "--output", cli_out.string(),
                          "--stage", "fs", "-I", inc_a.string(), "-I", inc_b.string()});
    EXPECT_EQ(cli_res.exit_code, 0);
    EXPECT_TRUE(contains(readTextChecked(cli_out), "uniform vec4 u_p[1];"));
#endif
  }
#endif

}  // namespace
