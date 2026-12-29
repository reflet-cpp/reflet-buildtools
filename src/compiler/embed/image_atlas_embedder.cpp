#include "compiler/embed/image_atlas_embedder.h"

#include "compiler/embed/image_dimensions.h"
#include "compiler/util/fs_util.h"
#include "compiler/util/template_render.h"

#include <stb_rect_pack.h>

#include <algorithm>
#include <array>
#include <nlohmann/json.hpp>
#include <vector>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    struct ImageItem {
      fs::path abs_path;
      std::string rel_path;
      std::string var_name;
      std::string folder;
      std::string fname;
      std::string fname_we;  // Matches CMake NAME_WE (strip from first '.')
      std::string lookup_path;
      uint32_t width{24};
      uint32_t height{24};
      uint32_t atlas_x{0};
      uint32_t atlas_y{0};
      uint32_t atlas_id{0};
      bool is_empty{false};
    };

    std::string cmakeNameWe(std::string_view filename) {
      const std::size_t dot = filename.find('.');
      if (dot == std::string_view::npos) {
        return std::string(filename);
      }
      return std::string(filename.substr(0u, dot));
    }

    bool parseManifest(const fs::path& manifest_path, std::vector<ImageItem>& out, std::string* err) {
      std::string content;
      if (!readTextFile(manifest_path, content, err)) {
        return false;
      }
      std::size_t pos = 0;
      while (pos <= content.size()) {
        std::size_t nl = content.find('\n', pos);
        const bool has_nl = (nl != std::string::npos);
        const std::size_t end = has_nl ? nl : content.size();
        std::string_view line(content.data() + pos, end - pos);
        if (!line.empty() && line.back() == '\r') {
          line.remove_suffix(1u);
        }
        if (!line.empty()) {
          const std::size_t sep = line.find('|');
          if (sep == std::string_view::npos) {
            if (err) {
              *err = "Malformed image manifest line (expected 'abs_path|rel_path'): " + std::string(line);
            }
            return false;
          }
          ImageItem item;
          item.abs_path = fs::path(line.substr(0u, sep));
          item.rel_path = std::string(line.substr(sep + 1u));
          item.var_name = makeImageVarName(item.rel_path);
          const fs::path rel_p(item.rel_path);
          item.fname = pathToUtf8(item.abs_path.filename());
          item.fname_we = cmakeNameWe(item.fname);
          const std::string parent = pathToGenericUtf8(rel_p.parent_path());
          if (parent.empty() || parent == ".") {
            item.folder.clear();
            item.lookup_path = item.fname_we;
          } else {
            item.folder = parent;
            item.lookup_path = item.folder + "/" + item.fname_we;
          }
          out.push_back(std::move(item));
        }
        if (!has_nl) {
          break;
        }
        pos = nl + 1u;
      }
      return true;
    }

    // Attempts to pack `remaining` indices into one atlas page using stb_rect_pack (Skyline).
    bool tryPackSinglePage(std::vector<ImageItem>& items,
                           const std::vector<std::size_t>& remaining,
                           uint32_t page_size,
                           uint32_t padding,
                           uint32_t atlas_id,
                           std::vector<std::size_t>& next_remaining) {
      std::vector<stbrp_node> nodes(page_size);
      stbrp_context ctx{};
      stbrp_init_target(&ctx, static_cast<int>(page_size), static_cast<int>(page_size), nodes.data(),
                        static_cast<int>(nodes.size()));

      std::vector<stbrp_rect> rects(remaining.size());
      for (std::size_t i = 0; i < remaining.size(); ++i) {
        const auto& item = items[remaining[i]];
        rects[i].id = static_cast<int>(i);
        rects[i].w = static_cast<stbrp_coord>(item.width + padding);
        rects[i].h = static_cast<stbrp_coord>(item.height + padding);
      }

      const int all_packed = stbrp_pack_rects(&ctx, rects.data(), static_cast<int>(rects.size()));
      next_remaining.clear();
      for (std::size_t i = 0; i < remaining.size(); ++i) {
        if (rects[i].was_packed != 0) {
          auto& item = items[remaining[i]];
          item.atlas_x = static_cast<uint32_t>(rects[i].x);
          item.atlas_y = static_cast<uint32_t>(rects[i].y);
          item.atlas_id = atlas_id;
        } else {
          next_remaining.push_back(remaining[i]);
        }
      }
      return all_packed != 0;
    }

  }  // namespace

  bool embedImageAtlas(const EmbedImagesOptions& opts, std::string* err) {
    std::vector<ImageItem> items;
    if (!parseManifest(opts.manifest_path, items, err)) {
      return false;
    }

    constexpr uint32_t kPadding = 2u;
    uint32_t max_item_w = 0;
    uint32_t max_item_h = 0;
    for (auto& item : items) {
      const auto dims = extractImageDimensions(item.abs_path);
      item.width = dims.width;
      item.height = dims.height;
      max_item_w = std::max(max_item_w, item.width + kPadding);
      max_item_h = std::max(max_item_h, item.height + kPadding);
      if (opts.use_cpp_embed) {
        std::error_code ec;
        const auto sz = fs::file_size(item.abs_path, ec);
        if (ec) {
          if (err) {
            *err = "Failed to stat image file for #embed: " + pathToUtf8(item.abs_path);
          }
          return false;
        }
        item.is_empty = (sz == 0);
      }
    }

    uint32_t max_atlas = std::max<uint32_t>(1u, opts.max_atlas_size);
    while (max_atlas < max_item_w || max_atlas < max_item_h) {
      max_atlas *= 2u;
    }

    uint32_t atlas_size = 0;
    uint32_t atlas_count = 0;
    if (!items.empty()) {
      std::vector<std::size_t> all_indices(items.size());
      for (std::size_t i = 0; i < items.size(); ++i) {
        all_indices[i] = i;
      }

      // Pick the smallest POT dimension that fits everything into a single atlas page via stb_rect_pack.
      constexpr std::array<uint32_t, 8> kPotSizes{64u, 128u, 256u, 512u, 1024u, 2048u, 4096u, 8192u};
      atlas_size = max_atlas;
      bool single_page_fit = false;
      std::vector<std::size_t> leftover;
      for (const uint32_t s : kPotSizes) {
        if (s < max_item_w || s < max_item_h) {
          continue;
        }
        if (s > max_atlas) {
          break;
        }
        if (tryPackSinglePage(items, all_indices, s, kPadding, 0u, leftover)) {
          atlas_size = s;
          atlas_count = 1u;
          single_page_fit = true;
          break;
        }
      }

      if (!single_page_fit) {
        // Multi-page packing at max_atlas using stb_rect_pack Skyline per page.
        std::vector<std::size_t> remaining = std::move(all_indices);
        uint32_t page = 0;
        while (!remaining.empty()) {
          leftover.clear();
          const bool packed_all = tryPackSinglePage(items, remaining, max_atlas, kPadding, page, leftover);
          if (leftover.size() == remaining.size()) {
            if (err) {
              *err = "Image item exceeds max_atlas_size during stb_rect_pack";
            }
            return false;
          }
          ++page;
          if (packed_all) {
            break;
          }
          remaining = std::move(leftover);
        }
        atlas_size = max_atlas;
        atlas_count = page;
      }
    }

    nlohmann::json json_items = nlohmann::json::array();
    for (const auto& item : items) {
      json_items.push_back({
          {"lookup_path", item.lookup_path},
          {"folder", item.folder},
          {"name", item.fname_we},
          {"filename", item.fname},
          {"var_name", item.var_name},
          {"embed_path", pathToGenericUtf8(item.abs_path)},
          {"is_empty", item.is_empty},
          {"width", item.width},
          {"height", item.height},
          {"atlas_x", item.atlas_x},
          {"atlas_y", item.atlas_y},
          {"atlas_id", item.atlas_id},
      });
    }

    nlohmann::json ctx = {
        {"namespace", opts.var_namespace},
        {"include_name", opts.include_name},
        {"use_cpp_embed", opts.use_cpp_embed},
        {"emit_reflet_aliases", opts.var_namespace == "reflet::images"},
        {"atlas_width", atlas_size},
        {"atlas_height", atlas_size},
        {"atlas_count", atlas_count},
        {"max_atlas_size", max_atlas},
        {"count", items.size()},
        {"items", std::move(json_items)},
    };

    std::string hdr;
    std::string src;
    if (!renderCompilerTemplate("embed_images.h.inja", ctx, hdr, err) ||
        !renderCompilerTemplate("embed_images.cpp.inja", ctx, src, err)) {
      return false;
    }
    return writeFileIfChanged(opts.header_path, hdr, err) && writeFileIfChanged(opts.source_path, src, err);
  }

}  // namespace reflet::compiler
