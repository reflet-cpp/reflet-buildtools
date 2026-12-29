#pragma once

/// @file schema_migration.h
/// @brief `reflet.toml` schema versioning, deprecated-key diagnostics, and automated `v1 -> v2` migration.

#include <filesystem>
#include <string>
#include <string_view>
#include <toml++/toml.hpp>
#include <vector>

namespace reflet::cli {

  inline constexpr int kCurrentProjectSchemaVersion = 2;

  enum class SchemaDiagnosticSeverity {
    Info,
    Deprecated,
    Removed,
    OutdatedSchema,
  };

  struct DeprecatedKeyRule {
    std::string_view key_path;
    int deprecated_in;
    int removed_in;  ///< 0 if still accepted with warning.
    std::string_view replacement;
    std::string_view note;
  };

  struct SchemaDiagnostic {
    SchemaDiagnosticSeverity severity{SchemaDiagnosticSeverity::Info};
    std::string key_path{};
    std::string replacement{};
    std::string message{};
  };

  struct SchemaInspectionReport {
    int detected_version{1};
    int target_version{kCurrentProjectSchemaVersion};
    std::vector<SchemaDiagnostic> diagnostics{};

    [[nodiscard]] bool needsMigration() const noexcept {
      if (detected_version < target_version) {
        return true;
      }
      for (const auto& d : diagnostics) {
        if (d.severity == SchemaDiagnosticSeverity::Deprecated || d.severity == SchemaDiagnosticSeverity::Removed ||
            d.severity == SchemaDiagnosticSeverity::OutdatedSchema) {
          return true;
        }
      }
      return false;
    }
  };

  struct MigrationResult {
    int from_version{1};
    int to_version{kCurrentProjectSchemaVersion};
    bool changed{false};
    std::vector<std::string> actions{};
    std::string rendered_toml{};
  };

  /// @brief Returns the canonical deprecated/removed key rules table for `reflet.toml`.
  [[nodiscard]] const std::vector<DeprecatedKeyRule>& deprecatedKeyRules() noexcept;

  /// @brief Inspects a parsed `reflet.toml` document for outdated schema version and deprecated/removed keys.
  [[nodiscard]] SchemaInspectionReport inspectProjectSchema(const toml::table& doc,
                                                            const std::filesystem::path& project_dir = {});

  /// @brief Prints concise `[DEPRECATED]` / `[SCHEMA]` diagnostics to stderr.
  void emitSchemaWarnings(const toml::table& doc, const std::filesystem::path& project_dir = {});

  /// @brief Migrates `reflet.toml` from older schema versions to @p target_version.
  [[nodiscard]] bool migrateProjectToml(const std::filesystem::path& toml_path,
                                        bool dry_run,
                                        int target_version,
                                        MigrationResult& out_result,
                                        std::string& err_out);

}  // namespace reflet::cli
