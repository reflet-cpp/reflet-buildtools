#pragma once

/// @file schema_registry.h
/// @brief Access to embedded JSON Schemas and canonical schema constants derived from `schemas/*.schema.json`.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::compiler {

  struct SchemaDescriptor {
    std::string_view name;
    std::string_view id;
    std::string_view content;
  };

  /// @brief Canonical schema string/version constants extracted at build time from `schemas/*.schema.json`.
  [[nodiscard]] std::string_view assetsManifestSchema() noexcept;
  [[nodiscard]] std::string_view assetsLockSchema() noexcept;
  [[nodiscard]] int kitManifestSchemaVersion() noexcept;
  [[nodiscard]] int upstreamSchemaVersion() noexcept;
  [[nodiscard]] int cdnManifestSchemaVersion() noexcept;
  [[nodiscard]] int fpatchManifestSchemaVersion() noexcept;
  [[nodiscard]] int projectTomlSchemaVersion() noexcept;
  [[nodiscard]] int lockfileSchemaVersion() noexcept;
  [[nodiscard]] int versionsSchemaVersion() noexcept;

  /// @brief Lists all embedded JSON Schema definitions sorted by filename.
  [[nodiscard]] std::vector<SchemaDescriptor> listSchemas();

  /// @brief Loads a schema by filename (or stem without `.schema.json`).
  ///        Checks `$REFLET_SCHEMAS_DIR`, then embedded bundle compiled from `schemas/*.schema.json`.
  [[nodiscard]] std::optional<std::string> loadSchema(std::string_view name, std::string* id_out = nullptr);

  /// @brief Returns metadata descriptor for a built-in schema by filename or stem.
  [[nodiscard]] std::optional<SchemaDescriptor> findSchemaDescriptor(std::string_view name) noexcept;

}  // namespace reflet::compiler
