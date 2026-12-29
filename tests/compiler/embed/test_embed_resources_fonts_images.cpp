#include <gtest/gtest.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include "common/test_helpers.h"
#include "compiler/embed/file_embedder.h"
#include "compiler/embed/font_embedder.h"
#include "compiler/embed/image_atlas_embedder.h"
#include "compiler/embed/image_dimensions.h"
#include "compiler/util/fs_util.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace reflet::compiler {
  namespace {

    namespace fs = std::filesystem;

    void writeBinary(const fs::path& p, const std::vector<uint8_t>& bytes) {
      std::string err;
      ASSERT_TRUE(writeFileAtomic(p, bytes, &err)) << err;
    }

    void writeText(const fs::path& p, std::string_view text) {
      std::string err;
      ASSERT_TRUE(writeFileIfChanged(p, text, &err)) << err;
    }

    TEST(EmbedTest, SingleFileEmptyAndNonEmpty) {
      cli::test::TempDir tmp("embed_single");
      const fs::path empty_file = tmp.path / "empty.bin";
      const fs::path data_file = tmp.path / "hello-world.bin";
      writeBinary(empty_file, {});
      writeBinary(data_file, {0xDE, 0xAD, 0xBE, 0xEF});

      const fs::path empty_cpp = tmp.path / "empty.cpp";
      const fs::path data_cpp = tmp.path / "data.cpp";
      std::string err;
      ASSERT_TRUE(embedSingleFile(empty_file, empty_cpp, "reflet::test_res", {}, &err)) << err;
      ASSERT_TRUE(embedSingleFile(data_file, data_cpp, "reflet::test_res", "custom_var", &err)) << err;

      std::string empty_text;
      std::string data_text;
      ASSERT_TRUE(readTextFile(empty_cpp, empty_text));
      ASSERT_TRUE(readTextFile(data_cpp, data_text));
      EXPECT_NE(empty_text.find("empty_bin_tmp[1] = { 0 };"), std::string::npos);
      EXPECT_NE(empty_text.find("empty_bin_tmp, 0"), std::string::npos);
      EXPECT_NE(data_text.find("custom_var_tmp[] = { 0xde,0xad,0xbe,0xef, };"), std::string::npos);
      EXPECT_NE(data_text.find("sizeof(custom_var_tmp)"), std::string::npos);
    }

    TEST(EmbedTest, FileRegistryEmptyAndCppEmbed) {
      cli::test::TempDir tmp("embed_files");
      const fs::path f1 = tmp.path / "alpha.txt";
      writeText(f1, "abc");

      const fs::path list_empty = tmp.path / "empty.txt";
      const fs::path list_one = tmp.path / "one.txt";
      writeText(list_empty, "");
      writeText(list_one, pathToGenericUtf8(f1) + "\n");

      std::string err;
      EmbedRegistryOptions empty_opts;
      empty_opts.header_path = tmp.path / "empty.h";
      empty_opts.source_path = tmp.path / "empty.cpp";
      empty_opts.include_name = "empty.h";
      empty_opts.file_list_path = list_empty;
      empty_opts.var_namespace = "reflet::files";
      ASSERT_TRUE(embedFileRegistry(empty_opts, &err)) << err;

      std::string empty_src;
      ASSERT_TRUE(readTextFile(empty_opts.source_path, empty_src));
      EXPECT_NE(empty_src.find("std::array<EmbeddedFileEntry, 0>{ {"), std::string::npos);

      EmbedRegistryOptions embed_opts;
      embed_opts.header_path = tmp.path / "one.h";
      embed_opts.source_path = tmp.path / "one.cpp";
      embed_opts.include_name = "one.h";
      embed_opts.file_list_path = list_one;
      embed_opts.var_namespace = "reflet::files";
      embed_opts.use_cpp_embed = true;
      ASSERT_TRUE(embedFileRegistry(embed_opts, &err)) << err;

      std::string one_hdr;
      std::string one_src;
      ASSERT_TRUE(readTextFile(embed_opts.header_path, one_hdr));
      ASSERT_TRUE(readTextFile(embed_opts.source_path, one_src));
      EXPECT_NE(one_hdr.find("extern ::reflet::EmbeddedFile alpha_txt;"), std::string::npos);
      EXPECT_NE(one_src.find("#embed \""), std::string::npos);
      EXPECT_NE(one_src.find("fnv1aHash(\"alpha_txt\")"), std::string::npos);
    }

    TEST(EmbedTest, FontRegistryUsesNameWleAndHandlesEmpty) {
      cli::test::TempDir tmp("embed_fonts");
      const fs::path f1 = tmp.path / "Lato.Regular.fmts";
      writeBinary(f1, {1, 2, 3});
      const fs::path list = tmp.path / "fonts.txt";
      writeText(list, pathToGenericUtf8(f1) + "\n");

      EmbedRegistryOptions opts;
      opts.header_path = tmp.path / "fonts.h";
      opts.source_path = tmp.path / "fonts.cpp";
      opts.include_name = "fonts.h";
      opts.file_list_path = list;
      opts.var_namespace = "reflet::resources";
      opts.use_cpp_embed = true;
      std::string err;
      ASSERT_TRUE(embedFontRegistry(opts, &err)) << err;

      std::string hdr;
      ASSERT_TRUE(readTextFile(opts.header_path, hdr));
      // NAME_WLE strips only the last extension (.fmts), preserving Lato.Regular.
      EXPECT_NE(hdr.find("{ \"Lato.Regular\", \"Lato.Regular.fmts\", &::reflet::resources::Lato_Regular_fmts }"),
                std::string::npos);

      const fs::path empty_list = tmp.path / "empty_fonts.txt";
      writeText(empty_list, "\n");
      opts.file_list_path = empty_list;
      opts.header_path = tmp.path / "empty_fonts.h";
      opts.source_path = tmp.path / "empty_fonts.cpp";
      ASSERT_TRUE(embedFontRegistry(opts, &err)) << err;
      std::string empty_hdr;
      ASSERT_TRUE(readTextFile(opts.header_path, empty_hdr));
      EXPECT_NE(empty_hdr.find("std::array<FontEntry, 0> kAll{ {"), std::string::npos);
    }

    TEST(EmbedTest, Lz4CompressionStripNamesAndManifestOut) {
      cli::test::TempDir tmp("embed_lz4_strip");
      const fs::path compressible = tmp.path / "shader_like.bin";
      std::string rep;
      rep.reserve(4096u);
      for (int i = 0; i < 64; ++i) {
        rep += "uniform vec4 u_p[16]; void main() { gl_FragColor = u_p[0]; }\n";
      }
      writeText(compressible, rep);

      const fs::path list = tmp.path / "files.txt";
      writeText(list, pathToGenericUtf8(compressible) + "\n");

      const fs::path manifest_out = tmp.path / "manifest.json";
      EmbedRegistryOptions opts;
      opts.header_path = tmp.path / "lz4_files.h";
      opts.source_path = tmp.path / "lz4_files.cpp";
      opts.include_name = "lz4_files.h";
      opts.file_list_path = list;
      opts.var_namespace = "reflet::assets";
      opts.use_cpp_embed = true;
      opts.strip_names = true;
      opts.compression = "lz4";
      opts.manifest_out = manifest_out;
      std::string err;
      ASSERT_TRUE(embedFileRegistry(opts, &err)) << err;

      std::string hdr;
      std::string src;
      std::string manifest_text;
      ASSERT_TRUE(readTextFile(opts.header_path, hdr));
      ASSERT_TRUE(readTextFile(opts.source_path, src));
      ASSERT_TRUE(readTextFile(manifest_out, manifest_text));

      EXPECT_NE(hdr.find("namespace ids {"), std::string::npos);
      EXPECT_NE(hdr.find("REFLET_HAS_ASSET_NAMES"), std::string::npos);
      EXPECT_NE(src.find("nullptr"), std::string::npos);
      EXPECT_EQ(src.find("static const char shader_like_bin_name[]"), std::string::npos);
      EXPECT_NE(manifest_text.find("\"codec\": \"lz4\""), std::string::npos);
      EXPECT_NE(src.find(std::to_string(rep.size()) + "u"), std::string::npos);

      const fs::path sidecar = tmp.path / "_lz4" / "shader_like_bin.lz4";
      ASSERT_TRUE(fs::is_regular_file(sidecar));
      EXPECT_LT(fs::file_size(sidecar), rep.size());
    }

    TEST(EmbedTest, ImageDimensionsAllFormats) {
      cli::test::TempDir tmp("embed_dims");

      // SVG viewBox
      const fs::path svg_vb = tmp.path / "a.svg";
      writeText(svg_vb, "<svg viewBox=\"0 0 48 32\"></svg>");
      const auto d_svg = extractImageDimensions(svg_vb);
      EXPECT_EQ(d_svg.width, 48u);
      EXPECT_EQ(d_svg.height, 32u);

      // SVG width/height fallback
      const fs::path svg_wh = tmp.path / "b.svg";
      writeText(svg_wh, "<svg width=\"96px\" height=\"64px\"></svg>");
      const auto d_svg_wh = extractImageDimensions(svg_wh);
      EXPECT_EQ(d_svg_wh.width, 96u);
      EXPECT_EQ(d_svg_wh.height, 64u);

      // PNG 120x80 (real encoded PNG for stbi_info_from_memory)
      const fs::path png = tmp.path / "c.png";
      std::vector<uint8_t> pixels_png(120u * 80u * 4u, 255u);
      ASSERT_NE(stbi_write_png(pathToGenericUtf8(png).c_str(), 120, 80, 4, pixels_png.data(), 120 * 4), 0);
      const auto d_png = extractImageDimensions(png);
      EXPECT_EQ(d_png.width, 120u);
      EXPECT_EQ(d_png.height, 80u);

      // GIF89a 40x25
      const fs::path gif = tmp.path / "d.gif";
      writeBinary(gif, {'G', 'I', 'F', '8', '9', 'a', 40, 0, 25, 0, 0, 0, 0, 0, 0, 0});
      const auto d_gif = extractImageDimensions(gif);
      EXPECT_EQ(d_gif.width, 40u);
      EXPECT_EQ(d_gif.height, 25u);

      // BMP 60x30 (real encoded BMP for stbi_info_from_memory)
      const fs::path bmp = tmp.path / "e.bmp";
      std::vector<uint8_t> pixels_bmp(60u * 30u * 3u, 128u);
      ASSERT_NE(stbi_write_bmp(pathToGenericUtf8(bmp).c_str(), 60, 30, 3, pixels_bmp.data()), 0);
      const auto d_bmp = extractImageDimensions(bmp);
      EXPECT_EQ(d_bmp.width, 60u);
      EXPECT_EQ(d_bmp.height, 30u);

      // WebP VP8X 320x240 (stored minus 1)
      const fs::path webp = tmp.path / "f.webp";
      writeBinary(webp, {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'E', 'B', 'P', 'V', 'P', '8', 'X',
                         10,  0,   0,   0,   0, 0, 0, 0, 63,  1,   0,   239, 0,   0,   0,   0});
      const auto d_webp = extractImageDimensions(webp);
      EXPECT_EQ(d_webp.width, 320u);
      EXPECT_EQ(d_webp.height, 240u);

      // JPEG 160x90 (real encoded JPEG for stbi_info_from_memory)
      const fs::path jpg = tmp.path / "g.jpg";
      std::vector<uint8_t> pixels_jpg(160u * 90u * 3u, 64u);
      ASSERT_NE(stbi_write_jpg(pathToGenericUtf8(jpg).c_str(), 160, 90, 3, pixels_jpg.data(), 80), 0);
      const auto d_jpg = extractImageDimensions(jpg);
      EXPECT_EQ(d_jpg.width, 160u);
      EXPECT_EQ(d_jpg.height, 90u);
    }

    TEST(EmbedTest, ImageAtlasMultiPageAndRefletImagesAlias) {
      cli::test::TempDir tmp("embed_atlas");
      const fs::path icons_dir = tmp.path / "icons";
      const fs::path p1 = icons_dir / "play.v1.svg";
      const fs::path p2 = icons_dir / "pause.svg";
      writeText(p1, "<svg viewBox=\"0 0 40 40\"></svg>");
      writeText(p2, "<svg viewBox=\"0 0 40 40\"></svg>");

      const fs::path manifest = tmp.path / "images.manifest";
      writeText(manifest,
                pathToGenericUtf8(p1) + "|icons/play.v1.svg\n" + pathToGenericUtf8(p2) + "|icons/pause.svg\n");

      EmbedImagesOptions opts;
      opts.header_path = tmp.path / "images.h";
      opts.source_path = tmp.path / "images.cpp";
      opts.include_name = "images.h";
      opts.manifest_path = manifest;
      opts.var_namespace = "reflet::images";
      opts.max_atlas_size = 64u;
      opts.use_cpp_embed = true;

      std::string err;
      ASSERT_TRUE(embedImageAtlas(opts, &err)) << err;
      std::string hdr;
      std::string src;
      ASSERT_TRUE(readTextFile(opts.header_path, hdr));
      ASSERT_TRUE(readTextFile(opts.source_path, src));

      // Two 40+2=42px items cannot fit side-by-side or stacked in 64x64 -> 2 atlases.
      EXPECT_NE(hdr.find("inline constexpr uint32_t kAtlasCount = 2u;"), std::string::npos);
      // NAME_WE strips from first '.' -> play.
      EXPECT_NE(hdr.find("{ \"icons/play\", \"icons\", \"play\", \"play.v1.svg\""), std::string::npos);
      EXPECT_NE(hdr.find("using images::ImageRegistry;"), std::string::npos);
      EXPECT_NE(src.find("icons_play_v1_svg_name[]"), std::string::npos);
      EXPECT_NE(src.find("#embed \""), std::string::npos);
    }

  }  // namespace
}  // namespace reflet::compiler
