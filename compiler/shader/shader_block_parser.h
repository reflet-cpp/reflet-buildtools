#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::compiler {

  enum class UniformFieldKind : uint8_t {
    Float,
    Int,
    UInt,
    Vec2,
    Vec3,
    Vec4,
    Vec4Array,
    Mat4,
  };

  struct UniformField {
    UniformFieldKind kind{UniformFieldKind::Float};
    std::string name;
    uint32_t array_count{1};
    uint32_t vec4_slot{0};
    uint32_t lane_offset{0};
    uint32_t lane_count{1};
  };

  struct ResourceBinding {
    std::string name;
    uint32_t slot{0};
  };

  struct ParsedShaderBindings {
    bool has_block{false};
    std::string block_name;
    std::string block_inst;
    std::filesystem::path block_file;
    std::size_t block_start{0};
    std::size_t block_end{0};
    uint32_t total_vec4s{0};
    std::vector<UniformField> fields;
    std::vector<ResourceBinding> samplers;
    std::vector<ResourceBinding> buffers;
    std::vector<ResourceBinding> images;
    std::vector<std::filesystem::path> included_files;
  };

  // Normalizes CRLF/CR to LF and strips // and /* */ comments while preserving newlines.
  std::string stripShaderComments(std::string_view text);

  // Returns true for engine/bgfx boilerplate headers ignored during binding analysis.
  bool isSkippedShaderHeader(std::string_view header_name);

  // Resolves a shader #include path relative to base_dir and include_dirs.
  // When is_angle is true, include_dirs are searched before base_dir.
  std::filesystem::path resolveShaderInclude(std::string_view inc_name,
                                             const std::filesystem::path& base_dir,
                                             std::span<const std::filesystem::path> include_dirs,
                                             bool is_angle = false);

  // Parses uniform block layout, integer #defines, samplers, and compute bindings
  // across shader_file and its transitive local #includes.
  bool parseShaderBindings(const std::filesystem::path& shader_file,
                           std::span<const std::filesystem::path> include_dirs,
                           ParsedShaderBindings& out,
                           std::string* err = nullptr);

  // Returns canonical string tag for a UniformFieldKind (matches CMake parser output).
  std::string_view uniformFieldKindName(UniformFieldKind kind) noexcept;

}  // namespace reflet::compiler
