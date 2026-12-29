#include "cli/assets/icons/icon_scanner.h"

#include "cli/platform/paths.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    bool isScanExtension(std::string_view ext) noexcept {
      return ext == ".h" || ext == ".hpp" || ext == ".hh" || ext == ".inl" || ext == ".cpp" || ext == ".cc" ||
             ext == ".cxx";
    }

    bool isIdentStart(char c) noexcept {
      return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
    }

    bool isIdentChar(char c) noexcept {
      return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    }

  }  // namespace

  std::string snakeToPascal(std::string_view name) {
    std::string out;
    bool cap = true;
    for (const char c : name) {
      if (c == '_') {
        cap = true;
      } else if (cap) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        cap = false;
      } else {
        out.push_back(c);
      }
    }
    return out;
  }

  void loadMaterialIconTables(const fs::path& header_path, const fs::path& codepoints_path, IconTables& tables) {
    if (!header_path.empty()) {
      if (const auto text_opt = readAllText(header_path)) {
        const std::string_view text = *text_opt;

        std::vector<std::string> enum_names;
        const std::size_t enum_pos = text.find("enum class MaterialIcon");
        if (enum_pos != std::string_view::npos) {
          const std::size_t lbrace = text.find('{', enum_pos);
          const std::size_t rbrace = lbrace != std::string_view::npos ? text.find('}', lbrace) : std::string_view::npos;
          if (lbrace != std::string_view::npos && rbrace != std::string_view::npos) {
            const std::string_view body = text.substr(lbrace + 1u, rbrace - lbrace - 1u);
            std::size_t pos = 0;
            while (pos < body.size()) {
              const std::size_t nl = body.find('\n', pos);
              const std::size_t len = (nl == std::string_view::npos) ? (body.size() - pos) : (nl - pos);
              std::string_view line = body.substr(pos, len);
              if (const std::size_t cmt = line.find("//"); cmt != std::string_view::npos) {
                line = line.substr(0u, cmt);
              }
              std::size_t cpos = 0;
              while (cpos < line.size()) {
                const std::size_t comma = line.find(',', cpos);
                const std::size_t clen = (comma == std::string_view::npos) ? (line.size() - cpos) : (comma - cpos);
                std::string_view item = line.substr(cpos, clen);
                if (const std::size_t eq = item.find('='); eq != std::string_view::npos) {
                  item = item.substr(0u, eq);
                }
                item = trimView(item);
                if (!item.empty() && isIdentStart(item.front())) {
                  enum_names.emplace_back(item);
                }
                if (comma == std::string_view::npos) {
                  break;
                }
                cpos = comma + 1u;
              }
              if (nl == std::string_view::npos) {
                break;
              }
              pos = nl + 1u;
            }
          }
        }

        std::size_t idx = 0;
        std::size_t pos = 0;
        while ((pos = text.find("{0x", pos)) != std::string_view::npos) {
          std::size_t p = pos + 3u;
          const std::size_t hex_start = p;
          while (p < text.size() && std::isxdigit(static_cast<unsigned char>(text[p])) != 0) {
            ++p;
          }
          if (p == hex_start) {
            pos += 3u;
            continue;
          }
          const std::string hex_str(text.substr(hex_start, p - hex_start));
          if (p < text.size() && (text[p] == 'u' || text[p] == 'U')) {
            ++p;
          }
          while (p < text.size() && (text[p] == ' ' || text[p] == '\t')) {
            ++p;
          }
          if (p >= text.size() || text[p] != ',') {
            pos += 3u;
            continue;
          }
          ++p;
          while (p < text.size() && (text[p] == ' ' || text[p] == '\t')) {
            ++p;
          }
          if (p >= text.size() || text[p] != '"') {
            pos += 3u;
            continue;
          }
          ++p;
          const std::size_t name_start = p;
          while (p < text.size() && (std::isalnum(static_cast<unsigned char>(text[p])) != 0 || text[p] == '_')) {
            ++p;
          }
          if (p < text.size() && text[p] == '"' && p > name_start) {
            const std::string snake(text.substr(name_start, p - name_start));
            const uint32_t cp = static_cast<uint32_t>(std::strtoul(hex_str.c_str(), nullptr, 16));
            const std::string enum_name = (idx < enum_names.size()) ? enum_names[idx] : snakeToPascal(snake);
            tables.snake_to_cp[snake] = cp;
            tables.enum_to_cp[enum_name] = cp;
            tables.snake_to_enum[snake] = enum_name;
            ++idx;
          }
          pos = p;
        }
      }
    }

    if (!codepoints_path.empty()) {
      if (const auto cp_text = readAllText(codepoints_path)) {
        std::size_t pos = 0;
        while (pos < cp_text->size()) {
          const std::size_t nl = cp_text->find('\n', pos);
          const std::size_t len = (nl == std::string::npos) ? (cp_text->size() - pos) : (nl - pos);
          const std::string_view line = trimView(std::string_view(cp_text->data() + pos, len));
          const std::size_t sp = line.find_first_of(" \t");
          if (sp != std::string_view::npos) {
            const std::string snake(line.substr(0u, sp));
            const std::string hex(trimView(line.substr(sp + 1u)));
            char* end = nullptr;
            const unsigned long cp = std::strtoul(hex.c_str(), &end, 16);
            if (!snake.empty() && !hex.empty() && end == hex.c_str() + hex.size()) {
              tables.snake_to_cp[snake] = static_cast<uint32_t>(cp);
              const std::string en = snakeToPascal(snake);
              tables.enum_to_cp.emplace(en, static_cast<uint32_t>(cp));
              tables.snake_to_enum.emplace(snake, en);
            }
          }
          if (nl == std::string::npos) {
            break;
          }
          pos = nl + 1u;
        }
      }
    }
  }

  void scanSourceForIcons(std::string_view text, const IconTables& tables, IconScanResult& result) {
    constexpr std::string_view kEnumPrefix = "MaterialIcon::";
    std::size_t pos = 0;
    while ((pos = text.find(kEnumPrefix, pos)) != std::string_view::npos) {
      std::size_t p = pos + kEnumPrefix.size();
      const std::size_t start = p;
      if (p < text.size() && isIdentStart(text[p])) {
        ++p;
        while (p < text.size() && isIdentChar(text[p])) {
          ++p;
        }
        const std::string name(text.substr(start, p - start));
        if (const auto it = tables.enum_to_cp.find(name); it != tables.enum_to_cp.end()) {
          result.used[name] = it->second;
        } else {
          result.unresolved.insert("MaterialIcon::" + name);
        }
      }
      pos = p;
    }

    constexpr std::string_view kFnPrefix = "materialIconFromName(";
    pos = 0;
    while ((pos = text.find(kFnPrefix, pos)) != std::string_view::npos) {
      std::size_t p = pos + kFnPrefix.size();
      while (p < text.size() && std::isspace(static_cast<unsigned char>(text[p])) != 0) {
        ++p;
      }
      if (p < text.size() && text[p] == '"') {
        ++p;
        const std::size_t start = p;
        while (p < text.size() && (std::isalnum(static_cast<unsigned char>(text[p])) != 0 || text[p] == '_')) {
          ++p;
        }
        if (p < text.size() && text[p] == '"' && p > start) {
          const std::string snake(text.substr(start, p - start));
          if (const auto it = tables.snake_to_cp.find(snake); it != tables.snake_to_cp.end()) {
            const auto eit = tables.snake_to_enum.find(snake);
            result.used[eit != tables.snake_to_enum.end() ? eit->second : snakeToPascal(snake)] = it->second;
          } else {
            result.unresolved.insert("\"" + snake + "\"");
          }
        }
      }
      pos += kFnPrefix.size();
    }
  }

  IconScanResult scanPathsForIcons(const std::vector<std::string>& src_paths,
                                   const IconTables& tables,
                                   std::string_view extra_icons_csv) {
    IconScanResult result;
    for (const auto& s : src_paths) {
      const fs::path sp(s);
      std::error_code sec;
      if (fs::is_regular_file(sp, sec) && !sec) {
        if (const auto text = readAllText(sp)) {
          scanSourceForIcons(*text, tables, result);
        }
      } else if (fs::is_directory(sp, sec) && !sec) {
        std::vector<fs::path> files;
        for (const auto& e : fs::recursive_directory_iterator(sp, sec)) {
          if (sec) {
            break;
          }
          std::error_code fec;
          if (e.is_regular_file(fec) && !fec && isScanExtension(pathToUtf8(e.path().extension()))) {
            files.push_back(e.path());
          }
        }
        std::sort(files.begin(), files.end());
        for (const auto& fp : files) {
          if (const auto text = readAllText(fp)) {
            scanSourceForIcons(*text, tables, result);
          }
        }
      }
    }

    std::size_t pos = 0;
    while (pos <= extra_icons_csv.size()) {
      const std::size_t comma = extra_icons_csv.find(',', pos);
      const std::size_t len = (comma == std::string_view::npos) ? (extra_icons_csv.size() - pos) : (comma - pos);
      const std::string tok(trimView(extra_icons_csv.substr(pos, len)));
      if (!tok.empty()) {
        if (const auto it = tables.enum_to_cp.find(tok); it != tables.enum_to_cp.end()) {
          result.used[tok] = it->second;
        } else if (const auto sit = tables.snake_to_cp.find(tok); sit != tables.snake_to_cp.end()) {
          const auto eit = tables.snake_to_enum.find(tok);
          result.used[eit != tables.snake_to_enum.end() ? eit->second : snakeToPascal(tok)] = sit->second;
        } else {
          result.unresolved.insert(tok);
        }
      }
      if (comma == std::string_view::npos) {
        break;
      }
      pos = comma + 1u;
    }

    return result;
  }

  bool parseUnicodeRanges(std::string_view spec, std::string& out_csv, std::string& err_out) {
    out_csv.clear();
    auto stripPrefix = [](std::string_view s) noexcept -> std::string_view {
      s = trimView(s);
      if (s.size() >= 2u && (s[0] == 'U' || s[0] == 'u') && s[1] == '+') {
        s.remove_prefix(2u);
      } else if (s.size() >= 2u && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s.remove_prefix(2u);
      }
      return s;
    };
    auto isHex = [](std::string_view s) noexcept -> bool {
      if (s.empty()) {
        return false;
      }
      for (const char c : s) {
        if (std::isxdigit(static_cast<unsigned char>(c)) == 0) {
          return false;
        }
      }
      return true;
    };

    std::size_t pos = 0;
    while (pos <= spec.size()) {
      const std::size_t comma = spec.find(',', pos);
      const std::size_t len = (comma == std::string_view::npos) ? (spec.size() - pos) : (comma - pos);
      const std::string_view part = trimView(spec.substr(pos, len));
      if (!part.empty()) {
        std::string norm;
        if (const std::size_t dash = part.find('-'); dash != std::string_view::npos) {
          const std::string_view lo = stripPrefix(part.substr(0u, dash));
          const std::string_view hi = stripPrefix(part.substr(dash + 1u));
          if (!isHex(lo) || !isHex(hi)) {
            err_out = "Invalid Unicode range token: " + std::string(part);
            return false;
          }
          norm = toUpperAscii(lo) + "-" + toUpperAscii(hi);
        } else {
          const std::string_view single = stripPrefix(part);
          if (!isHex(single)) {
            err_out = "Invalid Unicode codepoint token: " + std::string(part);
            return false;
          }
          norm = toUpperAscii(single);
        }
        if (!out_csv.empty()) {
          out_csv.push_back(',');
        }
        out_csv += norm;
      }
      if (comma == std::string_view::npos) {
        break;
      }
      pos = comma + 1u;
    }
    return true;
  }

  bool emitUsedIconsHeader(const fs::path& out_path, const std::map<std::string, uint32_t>& used) {
    std::string out;
    out += "#pragma once\n\n";
    out += "// Generated by `reflet assets strip --emit-header`. Do not edit by hand.\n\n";
    out += "#include <reflet_kits/material/icons/material_icons.h>\n\n";
    out += "#include <array>\n#include <cstddef>\n\n";
    out += "namespace reflet::kit::material {\n\n";
    out += "  inline constexpr std::size_t kUsedMaterialIconCount = " + std::to_string(used.size()) + "u;\n\n";
    out += "  inline constexpr std::array<MaterialIcon, kUsedMaterialIconCount> kUsedMaterialIcons{{\n";
    for (const auto& [name, _] : used) {
      out += "      MaterialIcon::" + name + ",\n";
    }
    out += "  }};\n\n";
    out += "  inline constexpr std::array<char32_t, kUsedMaterialIconCount> kUsedMaterialIconCodepoints{{\n";
    for (const auto& [name, cp] : used) {
      char buf[32];
      std::snprintf(buf, sizeof(buf), "0x%04Xu", static_cast<unsigned>(cp));
      out += "      " + std::string(buf) + ",  // " + name + "\n";
    }
    out += "  }};\n\n";
    out += "  [[nodiscard]] constexpr bool isMaterialIconUsed(MaterialIcon icon) noexcept {\n";
    out += "    for (const MaterialIcon entry : kUsedMaterialIcons) {\n";
    out += "      if (entry == icon) {\n";
    out += "        return true;\n";
    out += "      }\n";
    out += "    }\n";
    out += "    return false;\n";
    out += "  }\n\n";
    out += "}  // namespace reflet::kit::material\n";
    return writeAllText(out_path, out);
  }

}  // namespace reflet::cli
