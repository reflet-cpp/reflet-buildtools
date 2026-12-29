#include "compiler/font/fmts_baker.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <fmts/fmts.hpp>
#include <string>
#include <vector>

namespace {

  namespace compiler = reflet::compiler;

  TEST(RefletCompilerFmts, SharedFmtsBaker) {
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
    compiler::FmtsBuildStats stats{};
    std::string err;
    ASSERT_TRUE(compiler::encodeFmtsFromMemory(rgba, meta, bytes, stats, err)) << err;
    const auto view = fmts::View::parse(bytes);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->header().magic, fmts::kMagic);
    EXPECT_EQ(view->header().version, fmts::kVersion);
    EXPECT_EQ(view->glyphCount(), 1u);
    const auto g = view->findGlyph(65);
    ASSERT_TRUE(g.has_value());
    EXPECT_EQ(g->code_point, 65u);
    const auto px = view->rgba8Pixels();
    ASSERT_EQ(px.size(), 16u);
    EXPECT_EQ(px[0], 9u);
    EXPECT_EQ(px[1], 10u);
    EXPECT_EQ(px[2], 11u);
    EXPECT_EQ(px[3], 12u);

    EXPECT_TRUE(compiler::generatorOutputHasMissingGlyphs("Loaded geometry of 90 out of 95 glyphs"));
    EXPECT_FALSE(compiler::generatorOutputHasMissingGlyphs("Loaded geometry of 95 out of 95 glyphs"));
    EXPECT_TRUE(compiler::generatorOutputHasMissingGlyphs("Warning: missing 3 codepoints"));
    EXPECT_FALSE(compiler::generatorOutputHasMissingGlyphs("Missing 0 codepoints"));
  }

}  // namespace
