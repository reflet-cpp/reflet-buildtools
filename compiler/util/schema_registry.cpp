#include "compiler/util/schema_registry.h"

#include "compiler/util/fs_util.h"
#include "embedded_schemas.h"

#include <cstdlib>
#include <filesystem>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    std::string normalizeSchemaName(std::string_view name) {
      std::string out(trimView(name));
      if (out.empty()) {
        return out;
      }
      if (!out.ends_with(".schema.json")) {
        if (out.ends_with(".json")) {
          out.resize(out.size() - 5u);
        }
        out += ".schema.json";
      }
      return out;
    }

  }  // namespace

  std::string_view assetsManifestSchema() noexcept {
    return embedded_schemas::kAssetsManifestSchema;
  }

  std::string_view assetsLockSchema() noexcept {
    return embedded_schemas::kAssetsLockSchema;
  }

  int kitManifestSchemaVersion() noexcept {
    return embedded_schemas::kKitManifestSchemaVersion;
  }

  int upstreamSchemaVersion() noexcept {
    return embedded_schemas::kUpstreamSchemaVersion;
  }

  int cdnManifestSchemaVersion() noexcept {
    return embedded_schemas::kCdnManifestSchemaVersion;
  }

  int fpatchManifestSchemaVersion() noexcept {
    return embedded_schemas::kFpatchManifestSchemaVersion;
  }

  int projectTomlSchemaVersion() noexcept {
    return embedded_schemas::kProjectTomlSchemaVersion;
  }

  int lockfileSchemaVersion() noexcept {
    return embedded_schemas::kLockfileSchemaVersion;
  }

  int versionsSchemaVersion() noexcept {
    return embedded_schemas::kVersionsSchemaVersion;
  }

  std::vector<SchemaDescriptor> listSchemas() {
    std::vector<SchemaDescriptor> out;
    const auto entries = embedded_schemas::all();
    out.reserve(entries.size());
    for (const auto& entry : entries) {
      out.push_back({entry.name, entry.id, entry.content});
    }
    return out;
  }

  std::optional<SchemaDescriptor> findSchemaDescriptor(std::string_view name) noexcept {
    const std::string normalized = normalizeSchemaName(name);
    if (const auto* entry = embedded_schemas::find(normalized)) {
      return SchemaDescriptor{entry->name, entry->id, entry->content};
    }
    return std::nullopt;
  }

  std::optional<std::string> loadSchema(std::string_view name, std::string* id_out) {
    const std::string normalized = normalizeSchemaName(name);
    if (normalized.empty()) {
      return std::nullopt;
    }

    if (const char* env_dir = std::getenv("REFLET_SCHEMAS_DIR"); env_dir != nullptr && env_dir[0] != '\0') {
      const fs::path candidate = fs::path(env_dir) / normalized;
      std::string text;
      if (readTextFile(candidate, text, nullptr)) {
        if (id_out != nullptr) {
          if (const auto desc = findSchemaDescriptor(normalized)) {
            *id_out = std::string(desc->id);
          } else {
            id_out->clear();
          }
        }
        return text;
      }
    }

    if (const auto desc = findSchemaDescriptor(normalized)) {
      if (id_out != nullptr) {
        *id_out = std::string(desc->id);
      }
      return std::string(desc->content);
    }
    return std::nullopt;
  }

}  // namespace reflet::compiler
