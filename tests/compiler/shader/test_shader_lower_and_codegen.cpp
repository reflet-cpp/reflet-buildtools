#include "common/test_helpers.h"
#include "compiler/shader/shader_cache_compiler.h"
#include "compiler/shader/shader_codegen.h"
#include "compiler/shader/shader_lowerer.h"

#include <gtest/gtest.h>
#include <chrono>
#include <string>

namespace {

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

  TEST(RefletToolShaderLowerAndCodegen, Lowering) {
    TempDir tmp("lower");
    std::string err;

    // Vertex shader: u_vp, mtxFromCols4, indexed mat4, nested array bracket.
    const fs::path vs_in = tmp.path / "vs_mesh.sc";
    const fs::path vs_out = tmp.path / "out/vs_mesh.sc";
    ASSERT_TRUE(writeTextFile(vs_in,
                              "uniform VsParams {\n"
                              "  vec4 radii[4];\n"
                              "  mat4 xform;\n"
                              "  float scale;\n"
                              "} u;\n"
                              "void main() {\n"
                              "  vec4 r = u.radii[idx[i]].xyzw;\n"
                              "  vec4 c = u.xform[2];\n"
                              "  vec4 p = mul(u.xform, vec4(a_position * u.scale, 1.0));\n"
                              "}\n"));
    EXPECT_TRUE(tool::lowerShaderFile(vs_in, vs_out, "vs", {}, &err));
    const std::string vs_lowered = readTextChecked(vs_out);
    EXPECT_TRUE(contains(vs_lowered, "uniform vec4 u_vp[9];"));
    EXPECT_TRUE(contains(vs_lowered, "u_vp[(idx[i])].xyzw"));
    EXPECT_TRUE(contains(vs_lowered, "u_vp[4 + (2)]"));
    EXPECT_TRUE(contains(vs_lowered, "mtxFromCols4(u_vp[4], u_vp[5], u_vp[6], u_vp[7])"));
    EXPECT_TRUE(contains(vs_lowered, "u_vp[8].x"));

    // Fragment shader: u_p, all 4 sampler types, preprocessor directive skipped.
    const fs::path fs_in = tmp.path / "fs_all_samplers.sc";
    const fs::path fs_out = tmp.path / "out/fs_all_samplers.sc";
    ASSERT_TRUE(writeTextFile(fs_in,
                              "#define KEEP_NAME tex2d\n"
                              "uniform FsParams {\n"
                              "  int count;\n"
                              "  uint mask;\n"
                              "  vec2 uvScale;\n"
                              "  vec3 tint;\n"
                              "} p;\n"
                              "SAMPLER2D(tex2d, 0);\n"
                              "SAMPLER2DARRAY(texArr, 1u);\n"
                              "SAMPLER3D(texVol, 2);\n"
                              "SAMPLERCUBE(texCube, 3);\n"
                              "void main() {\n"
                              "  vec4 a = texture2D(tex2d, v_uv * p.uvScale);\n"
                              "  vec4 b = texture2DArray(texArr, vec3(v_uv, float(p.count)));\n"
                              "  vec4 c = texture3D(texVol, vec3(v_uv, float(p.mask)));\n"
                              "  vec4 d = textureCube(texCube, p.tint);\n"
                              "}\n"));
    EXPECT_TRUE(tool::lowerShaderFile(fs_in, fs_out, "fs", {}, &err));
    const std::string fs_lowered = readTextChecked(fs_out);
    EXPECT_TRUE(contains(fs_lowered, "#define KEEP_NAME tex2d"));
    EXPECT_TRUE(contains(fs_lowered, "uniform vec4 u_p[2];"));
    EXPECT_TRUE(contains(fs_lowered, "SAMPLER2D(s_0, 0);"));
    EXPECT_TRUE(contains(fs_lowered, "SAMPLER2DARRAY(s_1, 1);"));
    EXPECT_TRUE(contains(fs_lowered, "SAMPLER3D(s_2, 2);"));
    EXPECT_TRUE(contains(fs_lowered, "SAMPLERCUBE(s_3, 3);"));
    EXPECT_TRUE(contains(fs_lowered, "texture2D(s_0, v_uv * u_p[0].zw)"));
    EXPECT_TRUE(contains(fs_lowered, "int(floatBitsToUint(u_p[0].x))"));
    EXPECT_TRUE(contains(fs_lowered, "floatBitsToUint(u_p[0].y)"));
    EXPECT_TRUE(contains(fs_lowered, "textureCube(s_3, u_p[1].xyz)"));

    // Compute shader: u_p.
    const fs::path cs_in = tmp.path / "cs_filter.sc";
    const fs::path cs_out = tmp.path / "out/cs_filter.sc";
    ASSERT_TRUE(writeTextFile(cs_in,
                              "uniform CsParams {\n"
                              "  vec4 cfg;\n"
                              "} c;\n"
                              "void main() { float x = c.cfg.x; }\n"));
    EXPECT_TRUE(tool::lowerShaderFile(cs_in, cs_out, "cs", {}, &err));
    const std::string cs_lowered = readTextChecked(cs_out);
    EXPECT_TRUE(contains(cs_lowered, "uniform vec4 u_p[1];"));
    EXPECT_TRUE(contains(cs_lowered, "u_p[0].x"));

    // Legacy passthrough: exact verbatim copy.
    const fs::path leg_in = tmp.path / "fs_legacy.sc";
    const fs::path leg_out = tmp.path / "out/fs_legacy.sc";
    const std::string leg_text = "uniform vec4 u_old;\nvoid main() { gl_FragColor = u_old; }\n";
    ASSERT_TRUE(writeTextFile(leg_in, leg_text));
    EXPECT_TRUE(tool::lowerShaderFile(leg_in, leg_out, "", {}, &err));
    EXPECT_EQ(readTextChecked(leg_out), leg_text);
  }

  TEST(RefletToolShaderLowerAndCodegen, CodegenAndWriteIfChanged) {
    TempDir tmp("codegen");
    const fs::path bin_vk = tmp.path / "fs_app_demo.vk.bin";
    const fs::path bin_gl = tmp.path / "fs_app_demo.gl.bin";
    const fs::path bin_empty = tmp.path / "empty.bin";
    ASSERT_TRUE(writeTextFile(bin_vk, std::string("\xde\xad\xbe\xef", 4)));
    ASSERT_TRUE(writeTextFile(bin_gl, std::string("\x01\x02", 2)));
    ASSERT_TRUE(writeTextFile(bin_empty, ""));

    const fs::path src_fs = tmp.path / "fs_app_demo.sc";
    const fs::path src_cs = tmp.path / "cs_app_sim.sc";
    ASSERT_TRUE(writeTextFile(src_fs,
                              "uniform DemoParams {\n"
                              "  vec3 rgb;\n"
                              "  float alpha;\n"
                              "  vec2 size;\n"
                              "} u;\n"
                              "SAMPLER2D(albedo, 0);\n"
                              "SAMPLER2D(lut, 3);\n"));
    ASSERT_TRUE(writeTextFile(src_cs,
                              "BUFFER_RO(inputBuf, vec4, 0);\n"
                              "IMAGE2D_WO(outputImg, rgba8, 1);\n"));

    const fs::path manifest = tmp.path / "manifest.txt";
    ASSERT_TRUE(writeTextFile(manifest, "fs|demo|fs_app_demo|Vulkan|Standard|" + bin_vk.string() + "\n" +
                                            "fs|demo|fs_app_demo|OpenGL|Baseline|" + bin_gl.string() + "\n" +
                                            "cs|sim|cs_app_sim|NONE|NONE|\n"));

    const fs::path sources = tmp.path / "sources.txt";
    ASSERT_TRUE(writeTextFile(sources, src_fs.string() + "\n" + src_cs.string() + "\n"));

    tool::ShaderGenOptions opts;
    opts.header_path = tmp.path / "out/demo_shaders.h";
    opts.source_path = tmp.path / "out/embedded_shaders0.cpp";
    opts.include_name = "demo_shaders.h";
    opts.manifest_path = manifest;
    opts.sources_path = sources;
    opts.var_namespace = "reflet::shaders::demo";
    opts.strip_prefix = "app_";
    opts.legacy_namespace = "demo_legacy";

    std::string err;
    EXPECT_TRUE(tool::generateShaderHeader(opts, &err));
    EXPECT_TRUE(tool::generateShaderLookup(opts, &err));

    const std::string hdr = readTextChecked(opts.header_path);
    EXPECT_TRUE(contains(hdr, "struct alignas(16) DemoParams {"));
    EXPECT_TRUE(contains(hdr, "static constexpr uint16_t kVec4Count = 2u;"));
    EXPECT_TRUE(contains(hdr, "::reflet::gpu::Vec3f rgb{};"));
    EXPECT_TRUE(contains(hdr, "float alpha{0.0f};"));
    EXPECT_TRUE(contains(hdr, "::reflet::gpu::Vec2f size{};"));
    EXPECT_TRUE(contains(hdr, "float _pad_1_2{0.0f};"));
    EXPECT_TRUE(contains(hdr, "float _pad_1_3{0.0f};"));
    EXPECT_TRUE(contains(hdr, "static_assert(sizeof(DemoParams) == 2u * 16u);"));
    EXPECT_TRUE(contains(hdr, "static_assert(offsetof(DemoParams, alpha) == 12u);"));
    EXPECT_TRUE(contains(hdr, "enum class DemoSampler : uint8_t {"));
    EXPECT_TRUE(contains(hdr, "static constexpr std::size_t kCount = 4u;"));
    EXPECT_TRUE(contains(hdr, "enum class SimBuffer : uint8_t {"));
    EXPECT_TRUE(contains(hdr, "enum class SimImage : uint8_t {"));
    EXPECT_TRUE(contains(hdr, "extern const ::reflet::gpu::FragmentShaderModule demo;"));
    EXPECT_TRUE(contains(hdr, "extern const ::reflet::gpu::ComputeShaderModule sim;"));
    EXPECT_TRUE(contains(hdr, "namespace demo_legacy {"));

    const std::string src = readTextChecked(opts.source_path);
    EXPECT_TRUE(contains(src, "#include \"demo_shaders.h\""));
    EXPECT_TRUE(contains(src, "extern const unsigned char fs_app_demo_vk_bin_tmp[];"));
    EXPECT_TRUE(contains(src, "REFLET_EMBED_VULKAN"));
    EXPECT_TRUE(contains(src, "REFLET_EMBED_OPENGL"));
    EXPECT_TRUE(contains(src, "::reflet::gpu::makeShaderVariant(fs_app_demo_vk_bin_tmp, 4u"));
    EXPECT_TRUE(contains(src, "extern const ::reflet::gpu::ComputeShaderModule sim = { nullptr, 0u };"));

    // Embed parity: non-empty & empty.
    const fs::path embed_cpp = tmp.path / "out/fs_app_demo.vk.bin.cpp";
    const fs::path embed_empty_cpp = tmp.path / "out/empty.bin.cpp";
    EXPECT_TRUE(tool::embedShaderFile(bin_vk, embed_cpp, "reflet::shaders::demo", &err));
    EXPECT_TRUE(tool::embedShaderFile(bin_empty, embed_empty_cpp, "reflet::shaders::demo", &err));
    EXPECT_TRUE(contains(readTextChecked(embed_cpp),
                         "extern const unsigned char fs_app_demo_vk_bin_tmp[] = { 0xde,0xad,0xbe,0xef, };"));
    EXPECT_TRUE(contains(readTextChecked(embed_empty_cpp), "extern const unsigned char empty_bin_tmp[1] = { 0 };"));

    // --cpp-embed mode.
    opts.use_cpp_embed = true;
    opts.source_path = tmp.path / "out/embedded_shaders0_cppembed.cpp";
    EXPECT_TRUE(tool::generateShaderLookup(opts, &err));
    EXPECT_TRUE(contains(readTextChecked(opts.source_path), "#embed \""));

    // writeFileIfChanged preserves mtime when content is unchanged.
    const fs::path mtime_file = tmp.path / "stable.txt";
    EXPECT_TRUE(tool::writeFileIfChanged(mtime_file, "hello", &err));
    const auto old_time = fs::last_write_time(mtime_file) - std::chrono::seconds(10);
    fs::last_write_time(mtime_file, old_time);
    EXPECT_TRUE(tool::writeFileIfChanged(mtime_file, "hello", &err));
    EXPECT_EQ(fs::last_write_time(mtime_file), old_time);
    EXPECT_TRUE(tool::writeFileIfChanged(mtime_file, "world", &err));
    EXPECT_NE(fs::last_write_time(mtime_file), old_time);
  }

}  // namespace
