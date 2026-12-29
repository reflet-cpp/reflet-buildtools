#include "compiler/shader/shader_codegen.h"

#include "compiler/shader/shader_block_parser.h"
#include "compiler/shader/shader_lowerer.h"

#include <algorithm>
#include <map>
#include <set>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    char toUpperAscii(char c) noexcept {
      return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
    }

    std::string snakeToPascal(std::string_view name) {
      std::string out;
      out.reserve(name.size());
      std::size_t pos = 0;
      while (pos < name.size()) {
        std::size_t us = name.find('_', pos);
        if (us == std::string_view::npos) {
          us = name.size();
        }
        if (us > pos) {
          out.push_back(toUpperAscii(name[pos]));
          out.append(name.data() + pos + 1u, us - pos - 1u);
        }
        pos = us + 1u;
      }
      return out;
    }

    struct CleanName {
      std::string stage;
      std::string name;
    };

    CleanName computeCleanName(std::string_view orig_base, std::string_view strip_prefix) {
      CleanName result;
      std::string_view stage_stripped;
      if (orig_base.starts_with("vs_") && orig_base.size() > 3u) {
        result.stage = "vs";
        stage_stripped = orig_base.substr(3u);
      } else if (orig_base.starts_with("fs_") && orig_base.size() > 3u) {
        result.stage = "fs";
        stage_stripped = orig_base.substr(3u);
      } else if (orig_base.starts_with("cs_") && orig_base.size() > 3u) {
        result.stage = "cs";
        stage_stripped = orig_base.substr(3u);
      } else {
        return result;
      }

      std::string_view clean = stage_stripped;
      if (!strip_prefix.empty() && clean.size() > strip_prefix.size() && clean.starts_with(strip_prefix)) {
        clean.remove_prefix(strip_prefix.size());
      }
      result.name = makeCIdentifier(clean);
      if (result.name.empty()) {
        result.name = makeCIdentifier(stage_stripped);
      }
      return result;
    }

    std::vector<std::string> splitLines(std::string_view text) {
      std::vector<std::string> lines;
      std::size_t pos = 0;
      while (pos <= text.size()) {
        std::size_t nl = text.find('\n', pos);
        const bool has_nl = (nl != std::string_view::npos);
        const std::size_t end = has_nl ? nl : text.size();
        std::string_view line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') {
          line.remove_suffix(1u);
        }
        lines.emplace_back(line);
        if (!has_nl) {
          break;
        }
        pos = nl + 1u;
      }
      return lines;
    }

    std::vector<std::string> splitPipe(std::string_view line) {
      std::vector<std::string> parts;
      std::size_t pos = 0;
      for (;;) {
        const std::size_t sep = line.find('|', pos);
        if (sep == std::string_view::npos) {
          parts.emplace_back(line.substr(pos));
          break;
        }
        parts.emplace_back(line.substr(pos, sep - pos));
        pos = sep + 1u;
      }
      return parts;
    }

    std::string buildBlockSignature(const ParsedShaderBindings& parsed) {
      std::string sig = std::to_string(parsed.total_vec4s);
      sig.push_back('|');
      for (std::size_t i = 0; i < parsed.fields.size(); ++i) {
        if (i > 0u) {
          sig.push_back(';');
        }
        const auto& f = parsed.fields[i];
        sig.append(uniformFieldKindName(f.kind));
        sig.push_back('|');
        sig.append(f.name);
        sig.push_back('|');
        sig.append(std::to_string(f.array_count));
        sig.push_back('|');
        sig.append(std::to_string(f.vec4_slot));
        sig.push_back('|');
        sig.append(std::to_string(f.lane_offset));
        sig.push_back('|');
        sig.append(std::to_string(f.lane_count));
      }
      return sig;
    }

    std::string_view stageModuleType(std::string_view stage) noexcept {
      if (stage == "vs") {
        return "VertexShaderModule";
      }
      if (stage == "fs") {
        return "FragmentShaderModule";
      }
      if (stage == "cs") {
        return "ComputeShaderModule";
      }
      return {};
    }

    std::string_view backendMacro(std::string_view backend) noexcept {
      if (backend == "Vulkan") {
        return "REFLET_EMBED_VULKAN";
      }
      if (backend == "OpenGL") {
        return "REFLET_EMBED_OPENGL";
      }
      if (backend == "OpenGLES") {
        return "REFLET_EMBED_OPENGLES";
      }
      if (backend == "Direct3D") {
        return "REFLET_EMBED_DIRECTX";
      }
      if (backend == "Metal") {
        return "REFLET_EMBED_METAL";
      }
      return "0";
    }

    std::string_view tierValue(std::string_view tier) noexcept {
      if (tier == "Baseline") {
        return "1";
      }
      if (tier == "Standard") {
        return "2";
      }
      return "3";
    }

  }  // namespace

  bool generateShaderHeader(const ShaderGenOptions& opts, std::string* err) {
    std::string manifest_text;
    if (!readTextFile(opts.manifest_path, manifest_text, err)) {
      return false;
    }

    std::vector<std::string> vs_names;
    std::vector<std::string> fs_names;
    std::vector<std::string> cs_names;
    std::set<std::string> seen_keys;

    for (const auto& line : splitLines(manifest_text)) {
      if (line.empty()) {
        continue;
      }
      const auto parts = splitPipe(line);
      if (parts.size() < 5u) {
        if (err) {
          *err = "Reflet: Invalid shader manifest line: '" + line + "'";
        }
        return false;
      }
      const std::string& stage = parts[0];
      const std::string& clean_name = parts[1];
      const std::string key = stage + "::" + clean_name;
      if (!seen_keys.insert(key).second) {
        continue;
      }
      if (stage == "vs") {
        vs_names.push_back(clean_name);
      } else if (stage == "fs") {
        fs_names.push_back(clean_name);
      } else if (stage == "cs") {
        cs_names.push_back(clean_name);
      } else {
        if (err) {
          *err = "Reflet: Unknown shader stage '" + stage + "' in manifest line: '" + line + "'";
        }
        return false;
      }
    }

    std::string block_defs;
    std::map<std::string, std::string> block_sigs;
    std::string enum_defs;
    std::set<std::string> seen_enums;
    std::string sampler_traits_defs;

    std::error_code ec;
    if (!opts.sources_path.empty() && fs::exists(opts.sources_path, ec) && !ec) {
      std::string sources_text;
      if (!readTextFile(opts.sources_path, sources_text, err)) {
        return false;
      }
      for (const auto& src_line : splitLines(sources_text)) {
        if (src_line.empty()) {
          continue;
        }
        const fs::path src_path(src_line);
        if (!fs::exists(src_path, ec) || ec) {
          ec.clear();
          continue;
        }
        const fs::path src_abs = fs::absolute(src_path, ec).lexically_normal();
        const CleanName cn = computeCleanName(src_abs.stem().string(), opts.strip_prefix);
        if (cn.stage.empty()) {
          continue;
        }
        const std::string pascal = snakeToPascal(cn.name);

        ParsedShaderBindings parsed;
        if (!parseShaderBindings(src_abs, opts.include_dirs, parsed, err)) {
          return false;
        }

        if (parsed.has_block) {
          const std::string sig = buildBlockSignature(parsed);
          auto it = block_sigs.find(parsed.block_name);
          if (it == block_sigs.end()) {
            block_sigs.emplace(parsed.block_name, sig);
            block_defs.append("\n  struct alignas(16) ");
            block_defs.append(parsed.block_name);
            block_defs.append(" {\n");
            block_defs.append("    static constexpr uint16_t kVec4Count = ");
            block_defs.append(std::to_string(parsed.total_vec4s));
            block_defs.append("u;\n");

            std::string offset_asserts;
            uint32_t cur_byte = 0;

            for (const auto& f : parsed.fields) {
              const uint32_t target_byte = f.vec4_slot * 16u + f.lane_offset * 4u;
              while (cur_byte < target_byte) {
                const uint32_t pad_slot = cur_byte / 16u;
                const uint32_t pad_lane = (cur_byte % 16u) / 4u;
                block_defs.append("    float _pad_");
                block_defs.append(std::to_string(pad_slot));
                block_defs.push_back('_');
                block_defs.append(std::to_string(pad_lane));
                block_defs.append("{0.0f};\n");
                cur_byte += 4u;
              }

              uint32_t field_bytes = 0;
              switch (f.kind) {
                case UniformFieldKind::Float:
                  block_defs.append("    float " + f.name + "{0.0f};\n");
                  field_bytes = 4u;
                  break;
                case UniformFieldKind::Int:
                  block_defs.append("    int32_t " + f.name + "{0};\n");
                  field_bytes = 4u;
                  break;
                case UniformFieldKind::UInt:
                  block_defs.append("    uint32_t " + f.name + "{0u};\n");
                  field_bytes = 4u;
                  break;
                case UniformFieldKind::Vec2:
                  block_defs.append("    ::reflet::gpu::Vec2f " + f.name + "{};\n");
                  field_bytes = 8u;
                  break;
                case UniformFieldKind::Vec3:
                  block_defs.append("    ::reflet::gpu::Vec3f " + f.name + "{};\n");
                  field_bytes = 12u;
                  break;
                case UniformFieldKind::Vec4:
                  block_defs.append("    ::reflet::gpu::Vec4f " + f.name + "{};\n");
                  field_bytes = 16u;
                  break;
                case UniformFieldKind::Vec4Array:
                  block_defs.append("    std::array<::reflet::gpu::Vec4f, " + std::to_string(f.array_count) + "u> " +
                                    f.name + "{};\n");
                  field_bytes = f.array_count * 16u;
                  break;
                case UniformFieldKind::Mat4:
                  block_defs.append("    std::array<::reflet::gpu::Vec4f, 4u> " + f.name + "{};\n");
                  field_bytes = 64u;
                  break;
              }

              offset_asserts.append("  static_assert(offsetof(" + parsed.block_name + ", " + f.name +
                                    ") == " + std::to_string(target_byte) + "u);\n");
              cur_byte += field_bytes;
            }

            const uint32_t total_bytes = parsed.total_vec4s * 16u;
            while (cur_byte < total_bytes) {
              const uint32_t pad_slot = cur_byte / 16u;
              const uint32_t pad_lane = (cur_byte % 16u) / 4u;
              block_defs.append("    float _pad_");
              block_defs.append(std::to_string(pad_slot));
              block_defs.push_back('_');
              block_defs.append(std::to_string(pad_lane));
              block_defs.append("{0.0f};\n");
              cur_byte += 4u;
            }

            block_defs.append("  };\n");
            block_defs.append("  static_assert(sizeof(" + parsed.block_name +
                              ") == " + std::to_string(parsed.total_vec4s) + "u * 16u);\n");
            block_defs.append("  static_assert(alignof(" + parsed.block_name + ") == 16u);\n");
            block_defs.append("  static_assert(std::is_trivially_copyable_v<" + parsed.block_name + ">);\n");
            block_defs.append("  static_assert(std::is_standard_layout_v<" + parsed.block_name + ">);\n");
            block_defs.append(offset_asserts);
          } else if (it->second != sig) {
            if (err) {
              *err = "Reflet: Conflicting definition of uniform block '" + parsed.block_name + "' in '" +
                     src_abs.string() + "'";
            }
            return false;
          }
        }

        if (!parsed.samplers.empty()) {
          const std::string enum_name = pascal + "Sampler";
          if (seen_enums.insert(enum_name).second) {
            uint32_t max_slot = 0;
            enum_defs.append("\n  enum class " + enum_name + " : uint8_t {\n");
            for (const auto& s : parsed.samplers) {
              enum_defs.append("    " + s.name + " = " + std::to_string(s.slot) + "u,\n");
              if (s.slot > max_slot) {
                max_slot = s.slot;
              }
            }
            enum_defs.append("  };\n");
            sampler_traits_defs.append("  template <>\n");
            sampler_traits_defs.append("  struct SamplerTraits<::" + opts.var_namespace + "::" + enum_name + "> {\n");
            sampler_traits_defs.append("    static constexpr std::size_t kCount = " + std::to_string(max_slot + 1u) +
                                       "u;\n");
            sampler_traits_defs.append("  };\n");
          }
        }

        if (!parsed.buffers.empty()) {
          const std::string enum_name = pascal + "Buffer";
          if (seen_enums.insert(enum_name).second) {
            enum_defs.append("\n  enum class " + enum_name + " : uint8_t {\n");
            for (const auto& b : parsed.buffers) {
              enum_defs.append("    " + b.name + " = " + std::to_string(b.slot) + "u,\n");
            }
            enum_defs.append("  };\n");
          }
        }

        if (!parsed.images.empty()) {
          const std::string enum_name = pascal + "Image";
          if (seen_enums.insert(enum_name).second) {
            enum_defs.append("\n  enum class " + enum_name + " : uint8_t {\n");
            for (const auto& img : parsed.images) {
              enum_defs.append("    " + img.name + " = " + std::to_string(img.slot) + "u,\n");
            }
            enum_defs.append("  };\n");
          }
        }
      }
    }

    std::string out;
    out.reserve(2048u + block_defs.size() + enum_defs.size());
    out.append("// Generated file, do not edit\n");
    out.append("#pragma once\n\n");
    out.append("#include <array>\n");
    out.append("#include <cstddef>\n");
    out.append("#include <cstdint>\n");
    out.append("#include <type_traits>\n");
    out.append("#include <reflet_graphics/rendering/gpu/shader_module.h>\n");
    out.append("#include <reflet_graphics/rendering/gpu/shader_types.h>\n");
    out.append("#include <reflet_graphics/rendering/gpu/vec4f.h>\n\n");
    out.append("#if defined(REFLET_ENABLE_DYNAMIC_SHADER_LOOKUP) && REFLET_ENABLE_DYNAMIC_SHADER_LOOKUP\n");
    out.append("#include \"embedded_file.h\"\n");
    out.append("#include <string_view>\n");
    out.append("#endif\n\n");
    out.append("namespace " + opts.var_namespace + " {\n\n");
    out.append("#if defined(REFLET_ENABLE_DYNAMIC_SHADER_LOOKUP) && REFLET_ENABLE_DYNAMIC_SHADER_LOOKUP\n");
    out.append("  ::reflet::EmbeddedFile getFileByName(std::string_view filename) noexcept;\n");
    out.append("#endif\n");
    out.append(block_defs);
    out.append(enum_defs);

    if (!vs_names.empty()) {
      out.append("\n  namespace vs {\n");
      for (const auto& name : vs_names) {
        out.append("    extern const ::reflet::gpu::VertexShaderModule " + name + ";\n");
      }
      out.append("  }  // namespace vs\n");
    }
    if (!fs_names.empty()) {
      out.append("\n  namespace fs {\n");
      for (const auto& name : fs_names) {
        out.append("    extern const ::reflet::gpu::FragmentShaderModule " + name + ";\n");
      }
      out.append("  }  // namespace fs\n");
    }
    if (!cs_names.empty()) {
      out.append("\n  namespace cs {\n");
      for (const auto& name : cs_names) {
        out.append("    extern const ::reflet::gpu::ComputeShaderModule " + name + ";\n");
      }
      out.append("  }  // namespace cs\n");
    }

    out.append("\n}  // namespace " + opts.var_namespace + "\n");

    if (!sampler_traits_defs.empty()) {
      out.append("\nnamespace reflet::gpu {\n");
      out.append(sampler_traits_defs);
      out.append("}  // namespace reflet::gpu\n");
    }

    if (!opts.legacy_namespace.empty() && opts.legacy_namespace != opts.var_namespace) {
      out.append("\nnamespace " + opts.legacy_namespace + " {\n");
      out.append("  using namespace ::" + opts.var_namespace + ";\n");
      out.append("}  // namespace " + opts.legacy_namespace + "\n");
    }

    return writeFileIfChanged(opts.header_path, out, err);
  }

  bool generateShaderLookup(const ShaderGenOptions& opts, std::string* err) {
    std::string manifest_text;
    if (!readTextFile(opts.manifest_path, manifest_text, err)) {
      return false;
    }

    struct VariantEntry {
      std::string sym;
      std::string size_expr;
      std::string backend;
      std::string tier;
      uint32_t uncompressed_size{0u};
    };

    struct ModuleEntry {
      std::string key;
      std::string stage;
      std::string clean_name;
      std::vector<VariantEntry> variants;
    };

    std::vector<ModuleEntry> modules;
    std::map<std::string, std::size_t> module_index;
    std::set<std::string> seen_bins;
    std::string embed_defs;
    std::string dyn_file_defs;
    std::string dyn_entries;
    std::size_t bin_count = 0;

    for (const auto& line : splitLines(manifest_text)) {
      if (line.empty()) {
        continue;
      }
      const auto parts = splitPipe(line);
      if (parts.size() < 5u) {
        if (err) {
          *err = "Reflet: Invalid shader manifest line: '" + line + "'";
        }
        return false;
      }
      const std::string& stage = parts[0];
      const std::string& clean_name = parts[1];
      const std::string& backend = parts[3];
      const std::string& tier = parts[4];
      const std::string bin_path = parts.size() > 5u ? parts[5] : std::string{};
      const uint32_t uncompressed_size = (parts.size() > 6u && !parts[6].empty())
                                             ? static_cast<uint32_t>(std::strtoul(parts[6].c_str(), nullptr, 10))
                                             : 0u;

      const std::string key = stage + "__" + clean_name;
      std::size_t idx = 0;
      auto it = module_index.find(key);
      if (it == module_index.end()) {
        idx = modules.size();
        module_index.emplace(key, idx);
        modules.push_back({key, stage, clean_name, {}});
      } else {
        idx = it->second;
      }

      if (backend == "NONE" || tier == "NONE" || bin_path.empty()) {
        continue;
      }

      std::error_code ec;
      const uintmax_t file_sz = fs::file_size(fs::path(bin_path), ec);
      if (ec) {
        if (err) {
          *err = "Reflet: Failed to stat shader binary '" + bin_path + "': " + ec.message();
        }
        return false;
      }

      std::string bin_filename = fs::path(bin_path).filename().string();
      if (bin_filename.size() > 4u && bin_filename.ends_with(".lz4")) {
        bin_filename.resize(bin_filename.size() - 4u);
      }
      const std::string bin_name = makeCIdentifier(bin_filename);
      std::string size_expr;
      if (seen_bins.insert(bin_name).second) {
        if (opts.use_cpp_embed) {
          std::string embed_path = bin_path;
          std::replace(embed_path.begin(), embed_path.end(), '\\', '/');
          if (file_sz == 0u) {
            embed_defs.append("  static const unsigned char " + bin_name + "_tmp[1] = { 0 };\n");
            size_expr = "0u";
          } else {
            embed_defs.append("  static const unsigned char " + bin_name + "_tmp[] = {\n#embed \"" + embed_path +
                              "\"\n  };\n");
            size_expr = "static_cast<uint32_t>(sizeof(" + bin_name + "_tmp))";
          }
        } else {
          embed_defs.append("  extern const unsigned char " + bin_name + "_tmp[];\n");
          embed_defs.append("  extern const uint32_t " + bin_name + "_size;\n");
          size_expr = std::to_string(file_sz) + "u";
        }
        dyn_file_defs.append("  static const char " + bin_name + "_name[] = \"" + bin_name + "\";\n");
        dyn_file_defs.append("  static const ::reflet::EmbeddedFile " + bin_name + "_file = { " + bin_name + "_name, " +
                             bin_name + "_tmp, " + size_expr +
                             (uncompressed_size > 0u ? (", " + std::to_string(uncompressed_size) + "u") : "") +
                             " };\n");
        dyn_entries.append("    { fnv1aHash(\"" + bin_name + "\"), \"" + bin_name + "\", &" + bin_name + "_file },\n");
        ++bin_count;
      } else {
        if (opts.use_cpp_embed && file_sz != 0u) {
          size_expr = "static_cast<uint32_t>(sizeof(" + bin_name + "_tmp))";
        } else {
          size_expr = std::to_string(file_sz) + "u";
        }
      }

      modules[idx].variants.push_back({bin_name + "_tmp", size_expr, backend, tier, uncompressed_size});
    }

    std::string single_module_defs;
    std::string multi_module_defs;

    for (const auto& mod : modules) {
      const std::string_view mod_type = stageModuleType(mod.stage);
      if (mod_type.empty()) {
        if (err) {
          *err = "Reflet: Unknown shader stage '" + mod.stage + "'";
        }
        return false;
      }

      if (mod.variants.empty()) {
        single_module_defs.append("  namespace " + mod.stage + " {\n");
        single_module_defs.append("    extern const ::reflet::gpu::" + std::string(mod_type) + " " + mod.clean_name +
                                  " = { nullptr, 0u };\n");
        single_module_defs.append("  }  // namespace " + mod.stage + "\n");
        multi_module_defs.append("  namespace " + mod.stage + " {\n");
        multi_module_defs.append("    extern const ::reflet::gpu::" + std::string(mod_type) + " " + mod.clean_name +
                                 " = { nullptr, 0u };\n");
        multi_module_defs.append("  }  // namespace " + mod.stage + "\n");
        continue;
      }

      if (mod.variants.size() == 1u) {
        const auto& v = mod.variants[0];
        const std::string raw_arg = v.uncompressed_size > 0u ? (", " + std::to_string(v.uncompressed_size) + "u") : "";
        single_module_defs.append("  namespace " + mod.stage + " {\n");
        single_module_defs.append("    extern const ::reflet::gpu::" + std::string(mod_type) + " " + mod.clean_name +
                                  " = { " + v.sym + ", " + v.size_expr + raw_arg + " };\n");
        single_module_defs.append("  }  // namespace " + mod.stage + "\n");
      } else {
        single_module_defs.append("  namespace " + mod.stage + " {\n");
        for (std::size_t i = 0; i < mod.variants.size(); ++i) {
          const auto& v = mod.variants[i];
          const std::string_view macro = backendMacro(v.backend);
          const std::string_view tr = tierValue(v.tier);
          const std::string raw_arg =
              v.uncompressed_size > 0u ? (", " + std::to_string(v.uncompressed_size) + "u") : "";
          single_module_defs.append(i == 0u ? "#if" : "#elif");
          single_module_defs.append(" defined(" + std::string(macro) + ") && " + std::string(macro) +
                                    " && (!defined(REFLET_COMPILED_SHADER_TIER) || REFLET_COMPILED_SHADER_TIER == " +
                                    std::string(tr) + ")\n");
          single_module_defs.append("    extern const ::reflet::gpu::" + std::string(mod_type) + " " + mod.clean_name +
                                    " = { " + v.sym + ", " + v.size_expr + raw_arg + " };\n");
        }
        const auto& fb = mod.variants[0];
        const std::string fb_raw_arg =
            fb.uncompressed_size > 0u ? (", " + std::to_string(fb.uncompressed_size) + "u") : "";
        single_module_defs.append("#else\n");
        single_module_defs.append("    extern const ::reflet::gpu::" + std::string(mod_type) + " " + mod.clean_name +
                                  " = { " + fb.sym + ", " + fb.size_expr + fb_raw_arg + " };\n");
        single_module_defs.append("#endif\n");
        single_module_defs.append("  }  // namespace " + mod.stage + "\n");
      }

      const std::string arr_name = mod.stage + "_" + mod.clean_name + "_variants";
      multi_module_defs.append("  static const ::reflet::gpu::ShaderVariant " + arr_name + "[] = {\n");
      for (const auto& v : mod.variants) {
        const std::string raw_arg = v.uncompressed_size > 0u ? (", " + std::to_string(v.uncompressed_size) + "u") : "";
        multi_module_defs.append("    ::reflet::gpu::makeShaderVariant(" + v.sym + ", " + v.size_expr +
                                 ", ::reflet::gpu::ShaderBackend::" + v.backend + ", ::reflet::ShaderTier::" + v.tier +
                                 raw_arg + "),\n");
      }
      multi_module_defs.append("  };\n");
      multi_module_defs.append("  namespace " + mod.stage + " {\n");
      multi_module_defs.append("    extern const ::reflet::gpu::" + std::string(mod_type) + " " + mod.clean_name +
                               " = {\n");
      multi_module_defs.append("      " + arr_name + ",\n");
      multi_module_defs.append("      static_cast<uint32_t>(sizeof(" + arr_name +
                               ") / sizeof(::reflet::gpu::ShaderVariant))\n");
      multi_module_defs.append("    };\n");
      multi_module_defs.append("  }  // namespace " + mod.stage + "\n");
    }

    std::string out;
    out.reserve(4096u + embed_defs.size() + single_module_defs.size() + multi_module_defs.size());
    out.append("// Generated file, do not edit\n");
    out.append("#include \"" + opts.include_name + "\"\n");
    out.append("#include <cstddef>\n");
    out.append("#include <cstdint>\n\n");
    out.append("#if defined(REFLET_ENABLE_DYNAMIC_SHADER_LOOKUP) && REFLET_ENABLE_DYNAMIC_SHADER_LOOKUP\n");
    out.append("#include <algorithm>\n");
    out.append("#include <array>\n\n");
    out.append("namespace {\n");
    out.append("  inline constexpr uint64_t kFnv1aOffsetBasis = 14695981039346656037ULL;\n");
    out.append("  inline constexpr uint64_t kFnv1aPrime = 1099511628211ULL;\n\n");
    out.append("  [[nodiscard]] constexpr uint64_t fnv1aHash(std::string_view sv) noexcept {\n");
    out.append("    uint64_t hash = kFnv1aOffsetBasis;\n");
    out.append("    for (const char c : sv) {\n");
    out.append("      hash ^= static_cast<uint64_t>(static_cast<unsigned char>(c));\n");
    out.append("      hash *= kFnv1aPrime;\n");
    out.append("    }\n");
    out.append("    return hash;\n");
    out.append("  }\n\n");
    out.append("  struct EmbeddedFileEntry {\n");
    out.append("    uint64_t hash;\n");
    out.append("    std::string_view name;\n");
    out.append("    const ::reflet::EmbeddedFile* file;\n");
    out.append("  };\n\n");
    out.append("  template <std::size_t N>\n");
    out.append("  [[nodiscard]] consteval std::array<EmbeddedFileEntry, N> makeSortedLookup(\n");
    out.append("      std::array<EmbeddedFileEntry, N> entries) noexcept {\n");
    out.append("    std::sort(entries.begin(), entries.end(),\n");
    out.append("              [](const EmbeddedFileEntry& a, const EmbeddedFileEntry& b) noexcept {\n");
    out.append("                if (a.hash != b.hash) return a.hash < b.hash;\n");
    out.append("                return a.name < b.name;\n");
    out.append("              });\n");
    out.append("    return entries;\n");
    out.append("  }\n");
    out.append("}  // namespace\n");
    out.append("#endif\n\n");
    out.append("namespace " + opts.var_namespace + " {\n");
    if (opts.use_cpp_embed) {
      out.append("#if defined(__clang__)\n");
      out.append("#pragma clang diagnostic push\n");
      out.append("#pragma clang diagnostic ignored \"-Wc23-extensions\"\n");
      out.append("#endif\n");
      out.append(embed_defs);
      out.append("#if defined(__clang__)\n");
      out.append("#pragma clang diagnostic pop\n");
      out.append("#endif\n\n");
    } else {
      out.append(embed_defs);
      out.push_back('\n');
    }
    out.append("#if defined(REFLET_SINGLE_GPU_BACKEND) && REFLET_SINGLE_GPU_BACKEND && \\\n");
    out.append("    defined(REFLET_SINGLE_SHADER_TIER) && REFLET_SINGLE_SHADER_TIER\n");
    out.append(single_module_defs);
    out.append("#else\n");
    out.append(multi_module_defs);
    out.append("#endif\n\n");
    out.append("#if defined(REFLET_ENABLE_DYNAMIC_SHADER_LOOKUP) && REFLET_ENABLE_DYNAMIC_SHADER_LOOKUP\n");
    out.append(dyn_file_defs);
    if (bin_count == 0u) {
      out.append("  inline constexpr std::array<EmbeddedFileEntry, 0> kSortedEmbeddedFiles{};\n\n");
    } else {
      out.append("  inline constexpr auto kSortedEmbeddedFiles = makeSortedLookup(\n");
      out.append("      std::array<EmbeddedFileEntry, " + std::to_string(bin_count) + ">{{\n");
      out.append(dyn_entries);
      out.append("      }});\n\n");
    }
    out.append("  ::reflet::EmbeddedFile getFileByName(std::string_view filename) noexcept {\n");
    out.append("    if (filename.empty()) [[unlikely]] {\n");
    out.append("      return { nullptr, nullptr, 0 };\n");
    out.append("    }\n");
    out.append("    if constexpr (kSortedEmbeddedFiles.empty()) {\n");
    out.append("      return { nullptr, nullptr, 0 };\n");
    out.append("    } else {\n");
    out.append("      const uint64_t target_hash = fnv1aHash(filename);\n");
    out.append(
        "      auto it = std::lower_bound(kSortedEmbeddedFiles.begin(), kSortedEmbeddedFiles.end(), target_hash,\n");
    out.append("                                 [](const EmbeddedFileEntry& entry, uint64_t h) noexcept {\n");
    out.append("                                   return entry.hash < h;\n");
    out.append("                                 });\n");
    out.append("      for (; it != kSortedEmbeddedFiles.end() && it->hash == target_hash; ++it) {\n");
    out.append("        if (it->name == filename) [[likely]] {\n");
    out.append("          return *it->file;\n");
    out.append("        }\n");
    out.append("      }\n");
    out.append("      return { nullptr, nullptr, 0 };\n");
    out.append("    }\n");
    out.append("  }\n");
    out.append("#endif\n");
    out.append("}  // namespace " + opts.var_namespace + "\n");

    return writeFileIfChanged(opts.source_path, out, err);
  }

  bool embedShaderFile(const fs::path& input_bin,
                       const fs::path& output_cpp,
                       std::string_view var_namespace,
                       std::string* err) {
    std::vector<uint8_t> bytes;
    if (!readFileBytes(input_bin, bytes, err)) {
      return false;
    }
    std::string bin_filename = input_bin.filename().string();
    if (bin_filename.size() > 4u && bin_filename.ends_with(".lz4")) {
      bin_filename.resize(bin_filename.size() - 4u);
    }
    const std::string var_name = makeCIdentifier(bin_filename);

    std::string out;
    if (bytes.empty()) {
      out.append("// Generated file, do not edit\n");
      out.append("#include <cstdint>\n\n");
      out.append("namespace " + std::string(var_namespace) + " {\n");
      out.append("  extern const unsigned char " + var_name + "_tmp[1] = { 0 };\n");
      out.append("  extern const uint32_t " + var_name + "_size = 0u;\n");
      out.append("}  // namespace " + std::string(var_namespace) + "\n");
      return writeFileIfChanged(output_cpp, out, err);
    }

    static constexpr char kHex[] = "0123456789abcdef";
    out.reserve(256u + bytes.size() * 5u);
    out.append("// Generated file, do not edit\n");
    out.append("#include <cstdint>\n\n");
    out.append("namespace " + std::string(var_namespace) + " {\n");
    out.append("  extern const unsigned char " + var_name + "_tmp[] = { ");
    for (uint8_t b : bytes) {
      out.push_back('0');
      out.push_back('x');
      out.push_back(kHex[b >> 4u]);
      out.push_back(kHex[b & 0x0fu]);
      out.push_back(',');
    }
    out.append(" };\n");
    out.append("  extern const uint32_t " + var_name + "_size = static_cast<uint32_t>(sizeof(" + var_name +
               "_tmp));\n");
    out.append("}  // namespace " + std::string(var_namespace) + "\n");
    return writeFileIfChanged(output_cpp, out, err);
  }

}  // namespace reflet::compiler
