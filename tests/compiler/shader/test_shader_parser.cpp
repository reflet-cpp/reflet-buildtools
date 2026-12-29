#include "common/test_helpers.h"
#include "compiler/shader/shader_block_parser.h"

#include <gtest/gtest.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

  namespace fs = std::filesystem;
  namespace tool = reflet::compiler;
  using reflet::cli::test::contains;
  using reflet::cli::test::TempDir;
  using reflet::cli::test::writeTextFile;

  TEST(RefletToolShaderParser, CommentsDefinesAndPacking) {
    TempDir tmp("parser");
    const fs::path inc_dir = tmp.path / "inc";
    ASSERT_TRUE(writeTextFile(inc_dir / "defs_leaf.sh",
                              "// leaf define\r\n"
                              "#define MAX_TAPS 3u\r\n"));
    ASSERT_TRUE(writeTextFile(inc_dir / "defs_mid.sh",
                              "/* multi\n"
                              "   line\n"
                              "   comment */\n"
                              "#include \"defs_leaf.sh\"\n"));

    const std::string stripped = tool::stripShaderComments("a // line\r\n/* b\n c */d\re");
    EXPECT_EQ(stripped, "a \n\nd\ne");

    const fs::path shader = tmp.path / "fs_pack.sc";
    ASSERT_TRUE(writeTextFile(shader,
                              "#include \"defs_mid.sh\"\n"
                              "#include <bgfx_shader.sh>\n"
                              "uniform PackParams {\n"
                              "  float f0; // slot 0 lane 0\n"
                              "  vec2 v2a; /* jumps to slot 0 lane 2 */\n"
                              "  int i0;   // slot 1 lane 0\n"
                              "  uint u0;  // slot 1 lane 1\n"
                              "  vec3 v3;  // slot 2 lane 0..2\n"
                              "  float f1; // packs into slot 2 lane 3 (.w)\n"
                              "  vec4 v4;  // slot 3\n"
                              "  vec4 taps[MAX_TAPS]; // slots 4..6\n"
                              "  mat4 mtx; // slots 7..10\n"
                              "} u;\n"
                              "SAMPLER2D(u_tex, 0);\n"
                              "SAMPLER2D(u_tex, 0);\n"
                              "SAMPLERCUBE(u_env, 2u);\n"));

    std::vector<fs::path> inc_dirs = {inc_dir};
    tool::ParsedShaderBindings parsed;
    std::string err;
    ASSERT_TRUE(tool::parseShaderBindings(shader, inc_dirs, parsed, &err)) << err;
    EXPECT_TRUE(parsed.has_block);
    EXPECT_EQ(parsed.block_name, "PackParams");
    EXPECT_EQ(parsed.block_inst, "u");
    EXPECT_EQ(parsed.total_vec4s, 11u);
    ASSERT_EQ(parsed.fields.size(), 9u);

    auto expectField = [&](std::size_t idx, tool::UniformFieldKind kind, std::string_view name, uint32_t count,
                           uint32_t slot, uint32_t lane, uint32_t lane_count) {
      ASSERT_LT(idx, parsed.fields.size());
      const auto& f = parsed.fields[idx];
      EXPECT_EQ(f.kind, kind);
      EXPECT_EQ(f.name, name);
      EXPECT_EQ(f.array_count, count);
      EXPECT_EQ(f.vec4_slot, slot);
      EXPECT_EQ(f.lane_offset, lane);
      EXPECT_EQ(f.lane_count, lane_count);
    };

    expectField(0, tool::UniformFieldKind::Float, "f0", 1u, 0u, 0u, 1u);
    expectField(1, tool::UniformFieldKind::Vec2, "v2a", 1u, 0u, 2u, 2u);
    expectField(2, tool::UniformFieldKind::Int, "i0", 1u, 1u, 0u, 1u);
    expectField(3, tool::UniformFieldKind::UInt, "u0", 1u, 1u, 1u, 1u);
    expectField(4, tool::UniformFieldKind::Vec3, "v3", 1u, 2u, 0u, 3u);
    expectField(5, tool::UniformFieldKind::Float, "f1", 1u, 2u, 3u, 1u);
    expectField(6, tool::UniformFieldKind::Vec4, "v4", 1u, 3u, 0u, 4u);
    expectField(7, tool::UniformFieldKind::Vec4Array, "taps", 3u, 4u, 0u, 4u);
    expectField(8, tool::UniformFieldKind::Mat4, "mtx", 4u, 7u, 0u, 4u);

    ASSERT_EQ(parsed.samplers.size(), 2u);
    EXPECT_EQ(parsed.samplers[0].name, "u_tex");
    EXPECT_EQ(parsed.samplers[0].slot, 0u);
    EXPECT_EQ(parsed.samplers[1].name, "u_env");
    EXPECT_EQ(parsed.samplers[1].slot, 2u);

    // Legacy shader without uniform block must NOT collect samplers.
    const fs::path legacy = tmp.path / "fs_legacy.sc";
    ASSERT_TRUE(writeTextFile(legacy, "uniform vec4 u_color;\nSAMPLER2D(u_albedo, 0);\n"));
    tool::ParsedShaderBindings legacy_parsed;
    EXPECT_TRUE(tool::parseShaderBindings(legacy, {}, legacy_parsed, &err));
    EXPECT_FALSE(legacy_parsed.has_block);
    EXPECT_TRUE(legacy_parsed.samplers.empty());

    // Compute shader extracts BUFFER_* and IMAGE2D_* even without uniform block.
    const fs::path compute = tmp.path / "cs_blur.sc";
    ASSERT_TRUE(writeTextFile(compute,
                              "BUFFER_RO(inBuf, vec4, 0);\n"
                              "BUFFER_RW(outBuf, vec4, 1);\n"
                              "IMAGE2D_WO(dstImg, rgba8, 2);\n"));
    tool::ParsedShaderBindings cs_parsed;
    EXPECT_TRUE(tool::parseShaderBindings(compute, {}, cs_parsed, &err));
    EXPECT_FALSE(cs_parsed.has_block);
    EXPECT_EQ(cs_parsed.buffers.size(), 2u);
    ASSERT_EQ(cs_parsed.images.size(), 1u);
    EXPECT_EQ(cs_parsed.images[0].name, "dstImg");
    EXPECT_EQ(cs_parsed.images[0].slot, 2u);
  }

  TEST(RefletToolShaderParser, ReportsErrorsWithLineNumbers) {
    TempDir tmp("parser_err");
    std::string err;
    tool::ParsedShaderBindings parsed;

    // Empty block
    const fs::path empty = tmp.path / "fs_empty.sc";
    ASSERT_TRUE(writeTextFile(empty, "\n\nuniform Empty {\n  // nothing here\n} u;\n"));
    err.clear();
    EXPECT_FALSE(tool::parseShaderBindings(empty, {}, parsed, &err));
    EXPECT_TRUE(contains(err, ":3:"));
    EXPECT_TRUE(contains(err, "at least one field"));

    // Unsupported syntax
    const fs::path bad_type = tmp.path / "fs_bad_type.sc";
    ASSERT_TRUE(writeTextFile(bad_type, "uniform Bad {\n  float ok;\n  mat3 nope;\n} u;\n"));
    err.clear();
    EXPECT_FALSE(tool::parseShaderBindings(bad_type, {}, parsed, &err));
    EXPECT_TRUE(contains(err, ":3:"));
    EXPECT_TRUE(contains(err, "Unsupported field syntax"));

    // Missing semicolon
    const fs::path missing_semi = tmp.path / "fs_missing_semi.sc";
    ASSERT_TRUE(writeTextFile(missing_semi, "uniform Semi {\n  float ok\n} u;\n"));
    err.clear();
    EXPECT_FALSE(tool::parseShaderBindings(missing_semi, {}, parsed, &err));
    EXPECT_TRUE(contains(err, ":2:"));
    EXPECT_TRUE(contains(err, "Missing ';'"));

    // Unresolved array size
    const fs::path bad_len = tmp.path / "fs_bad_len.sc";
    ASSERT_TRUE(writeTextFile(bad_len, "uniform Arr {\n  vec4 items[UNKNOWN_SIZE];\n} u;\n"));
    err.clear();
    EXPECT_FALSE(tool::parseShaderBindings(bad_len, {}, parsed, &err));
    EXPECT_TRUE(contains(err, "Cannot resolve array length"));

    // Zero array size
    const fs::path zero_len = tmp.path / "fs_zero_len.sc";
    ASSERT_TRUE(writeTextFile(zero_len, "uniform Zero {\n  vec4 items[0];\n} u;\n"));
    err.clear();
    EXPECT_FALSE(tool::parseShaderBindings(zero_len, {}, parsed, &err));
    EXPECT_TRUE(contains(err, "must be > 0"));
  }

}  // namespace
