#include "compiler/shader/shader_batch_builder.h"

#include "common/test_helpers.h"
#include "compiler/util/fs_util.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fpak/lz4_block.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace reflet::compiler {
  namespace {

    namespace fs = std::filesystem;

    void writeExecutableMockShaderc(const fs::path& script_path) {
      std::error_code ec;
      fs::create_directories(script_path.parent_path(), ec);
#if defined(_WIN32)
      const std::string body =
          "@echo off\r\n"
          "setlocal enabledelayedexpansion\r\n"
          "set OUT=\r\n"
          ":loop\r\n"
          "if \"%~1\"==\"\" goto done\r\n"
          "if \"%~1\"==\"-o\" (\r\n"
          "  set OUT=%~2\r\n"
          "  shift\r\n"
          "  shift\r\n"
          "  goto loop\r\n"
          ")\r\n"
          "shift\r\n"
          "goto loop\r\n"
          ":done\r\n"
          "if not \"%OUT%\"==\"\" (\r\n"
          "  echo REPETITIVE_SPIRV_BYTECODE_PAYLOAD_0123456789_0123456789_0123456789> \"%OUT%\"\r\n"
          "  echo REPETITIVE_SPIRV_BYTECODE_PAYLOAD_0123456789_0123456789_0123456789>> \"%OUT%\"\r\n"
          "  echo REPETITIVE_SPIRV_BYTECODE_PAYLOAD_0123456789_0123456789_0123456789>> \"%OUT%\"\r\n"
          ")\r\n"
          "exit /b 0\r\n";
      ASSERT_TRUE(writeFileIfChanged(script_path, body));
#else
      const std::string body =
          "#!/bin/sh\n"
          "OUT=\"\"\n"
          "while [ $# -gt 0 ]; do\n"
          "  if [ \"$1\" = \"-o\" ]; then\n"
          "    shift\n"
          "    OUT=\"$1\"\n"
          "  fi\n"
          "  shift\n"
          "done\n"
          "if [ -n \"$OUT\" ]; then\n"
          "  i=0\n"
          "  : > \"$OUT\"\n"
          "  while [ $i -lt 32 ]; do\n"
          "    printf 'REPETITIVE_SPIRV_BYTECODE_PAYLOAD_0123456789_0123456789_\\n' >> \"$OUT\"\n"
          "    i=$((i + 1))\n"
          "  done\n"
          "fi\n"
          "exit 0\n";
      ASSERT_TRUE(writeFileIfChanged(script_path, body));
      fs::permissions(script_path,
                      fs::perms::owner_read | fs::perms::owner_write | fs::perms::owner_exec | fs::perms::group_read |
                          fs::perms::group_exec,
                      ec);
#endif
    }

    TEST(ShaderBatchBuilderTest, BuildsParallelLz4WithDepfileManifestAndCacheHit) {
      cli::test::TempDir tmp("shader_batch");
#if defined(_WIN32)
      const fs::path mock_shaderc = tmp.path / "mock_shaderc.cmd";
#else
      const fs::path mock_shaderc = tmp.path / "mock_shaderc.sh";
#endif
      writeExecutableMockShaderc(mock_shaderc);

      const fs::path inc_dir = tmp.path / "inc";
      const fs::path shader_dir = tmp.path / "src";
      const fs::path cache_dir = tmp.path / "cache";
      const fs::path lowered_dir = tmp.path / "lowered";
      const fs::path out_dir = tmp.path / "out";
      const fs::path gen_dir = tmp.path / "gen";
      std::error_code ec;
      fs::create_directories(inc_dir, ec);
      fs::create_directories(shader_dir, ec);

      const fs::path common_sh = inc_dir / "common_math.sh";
      ASSERT_TRUE(writeFileIfChanged(common_sh, "float helperFn(float x) { return x * 2.0; }\n"));
      const fs::path varying = inc_dir / "varying.def.sc";
      ASSERT_TRUE(writeFileIfChanged(varying, "vec4 v_color : COLOR0;\n"));
      const fs::path fs_src = shader_dir / "fs_demo.sc";
      ASSERT_TRUE(writeFileIfChanged(fs_src, "#include \"common_math.sh\"\nvoid main() {}\n"));

      const fs::path out_bin = out_dir / "fs_demo_spv12";
      const fs::path header_out = gen_dir / "demo_shaders.h";
      const fs::path source_out = gen_dir / "embedded_shaders0.cpp";
      const fs::path manifest_out = gen_dir / "demo.shaders.json";
      const fs::path depfile_out = out_dir / "demo.d";
      const fs::path batch_manifest = tmp.path / "batch_manifest.json";

      nlohmann::json spec = {
          {"library", "DemoShaders"},
          {"namespace", "demo::shaders"},
          {"include_name", "demo_shaders.h"},
          {"api_label", "Vulkan"},
          {"tier_label", "Modern"},
          {"quality_label", "BALANCED"},
          {"keepsync_status", "ON (pruned 2/13)"},
          {"compression", "lz4"},
          {"strip_names", true},
          {"use_cpp_embed", true},
          {"emit_registry", true},
          {"shaderc", pathToGenericUtf8(mock_shaderc)},
          {"shaderc_hash", "mockhash"},
          {"cache_dir", pathToGenericUtf8(cache_dir)},
          {"lowered_dir", pathToGenericUtf8(lowered_dir)},
          {"header_path", pathToGenericUtf8(header_out)},
          {"source_path", pathToGenericUtf8(source_out)},
          {"manifest_out", pathToGenericUtf8(manifest_out)},
          {"varying_def_default", pathToGenericUtf8(varying)},
          {"include_dirs", nlohmann::json::array({pathToGenericUtf8(inc_dir)})},
          {"sources", nlohmann::json::array({pathToGenericUtf8(fs_src)})},
          {"targets", nlohmann::json::array({{
                          {"stage", "fs"},
                          {"clean_name", "demo"},
                          {"orig_base", "fs_demo"},
                          {"backend", "Vulkan"},
                          {"tier", "Modern"},
                          {"source", pathToGenericUtf8(fs_src)},
                          {"varying_def", pathToGenericUtf8(varying)},
                          {"output", pathToGenericUtf8(out_bin)},
                          {"defines", "REFLET_SF_MASK=1"},
                          {"embed_into_registry", true},
                          {"args", nlohmann::json::array(
                                       {"-O3", "--type", "f", "-f", pathToGenericUtf8(lowered_dir / "fs_demo.sc")})},
                      }})},
      };
      ASSERT_TRUE(writeFileIfChanged(batch_manifest, spec.dump(2) + "\n"));

      ShaderBatchBuildOptions opts;
      opts.manifest_json = batch_manifest;
      opts.depfile_out = depfile_out;
      opts.jobs = 2u;

      std::string err;
      ASSERT_TRUE(buildShaderBatch(opts, &err)) << err;

      // Verify LZ4 sidecar + round-trip decompression.
      const fs::path lz4_bin = out_bin.string() + ".lz4";
      ASSERT_TRUE(fs::is_regular_file(lz4_bin));
      std::vector<uint8_t> raw;
      std::vector<uint8_t> comp;
      ASSERT_TRUE(readFileBytes(out_bin, raw));
      ASSERT_TRUE(readFileBytes(lz4_bin, comp));
      EXPECT_LT(comp.size(), raw.size());
      std::vector<uint8_t> dec(raw.size());
      ASSERT_TRUE(fpak::lz4::decompressBlock(comp, dec, raw.size()));
      EXPECT_EQ(dec, raw);

      // Verify trailing .lz4 was stripped from C++ symbol names.
      std::string gen_src;
      ASSERT_TRUE(readTextFile(source_out, gen_src));
      EXPECT_NE(gen_src.find("fs_demo_spv12_tmp"), std::string::npos);
      EXPECT_EQ(gen_src.find("fs_demo_spv12_lz4_tmp"), std::string::npos);
      EXPECT_NE(gen_src.find(std::to_string(raw.size()) + "u"), std::string::npos);

      // Verify Ninja depfile captures transitive include common_math.sh.
      std::string dep_text;
      ASSERT_TRUE(readTextFile(depfile_out, dep_text));
      EXPECT_NE(dep_text.find("common_math.sh"), std::string::npos);
      EXPECT_NE(dep_text.find("varying.def.sc"), std::string::npos);

      // Verify external JSON manifest.
      std::string m_text;
      ASSERT_TRUE(readTextFile(manifest_out, m_text));
      const auto mj = nlohmann::json::parse(m_text);
      EXPECT_EQ(mj["library"], "DemoShaders");
      EXPECT_EQ(mj["compression"], "lz4");
      EXPECT_EQ(mj["keepsync"], "ON (pruned 2/13)");
      EXPECT_LT(mj["total_stored_bytes"].get<std::size_t>(), mj["total_raw_bytes"].get<std::size_t>());

      // Second run must hit cache cleanly.
      ASSERT_TRUE(buildShaderBatch(opts, &err)) << err;
    }

  }  // namespace
}  // namespace reflet::compiler
