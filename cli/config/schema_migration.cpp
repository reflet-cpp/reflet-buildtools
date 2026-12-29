#include "cli/config/schema_migration.h"

#include "cli/base/cli_context.h"
#include "cli/platform/paths.h"

#include <algorithm>
#include <cstdio>
#include <sstream>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    void copyMissingTableEntries(toml::table& dst, const toml::table& src) {
      for (const auto& [k, v] : src) {
        if (dst.contains(k.str())) {
          if (auto* dst_sub = dst[k.str()].as_table(); dst_sub && v.is_table()) {
            copyMissingTableEntries(*dst_sub, *v.as_table());
          }
          continue;
        }
        v.visit([&](const auto& node) { dst.insert(k.str(), node); });
      }
    }

    std::string serializeWithSchemaHeader(const std::string& original_text, const toml::table& doc) {
      std::string schema_comment;
      if (original_text.starts_with("#:schema ")) {
        const std::size_t nl = original_text.find('\n');
        schema_comment = (nl == std::string::npos) ? original_text : original_text.substr(0, nl);
        while (!schema_comment.empty() && schema_comment.back() == '\r') {
          schema_comment.pop_back();
        }
      }

      std::ostringstream oss;
      oss << toml::toml_formatter(doc);
      std::string body = oss.str();
      if (!body.empty() && body.back() != '\n') {
        body.push_back('\n');
      }

      // Ensure `schema_version` appears right at the top after `#:schema`.
      std::string out;
      if (!schema_comment.empty()) {
        out += schema_comment + "\n";
      }
      if (auto sv = doc["schema_version"].value<int64_t>()) {
        out += "schema_version = " + std::to_string(*sv) + "\n";
        // Strip duplicate top-level schema_version line emitted by toml_formatter.
        const std::string prefix = "schema_version = " + std::to_string(*sv);
        std::istringstream iss(body);
        std::string line;
        bool skipped = false;
        while (std::getline(iss, line)) {
          if (!skipped && line == prefix) {
            skipped = true;
            continue;
          }
          out += line + "\n";
        }
        return out;
      }
      return out + body;
    }

  }  // namespace

  const std::vector<DeprecatedKeyRule>& deprecatedKeyRules() noexcept {
    static const std::vector<DeprecatedKeyRule> kRules = {
        {
            "engine.demo",
            2,
            2,
            "engine.shader_auto_prune",
            "Legacy demo flag was removed in schema v2; use `engine.shader_auto_prune` for ubershader pruning.",
        },
        {
            "assets_mode",
            2,
            0,
            "assets.mode",
            "Top-level `assets_mode` is deprecated; move it to `[assets] mode = \"...\"`.",
        },
        {
            "fpak",
            2,
            0,
            "assets.fpak",
            "Top-level `[fpak]` table is deprecated; move it to `[assets.fpak]`.",
        },
        {
            "msdf",
            2,
            0,
            "assets.msdf",
            "Top-level `[msdf]` table is deprecated; move it to `[assets.msdf]`.",
        },
    };
    return kRules;
  }

  SchemaInspectionReport inspectProjectSchema(const toml::table& doc, const fs::path& project_dir) {
    SchemaInspectionReport report;
    report.target_version = kCurrentProjectSchemaVersion;

    if (const auto sv = doc["schema_version"].value<int64_t>()) {
      report.detected_version = static_cast<int>(*sv);
    } else {
      report.detected_version = 1;
      report.diagnostics.push_back({
          SchemaDiagnosticSeverity::OutdatedSchema,
          "schema_version",
          "schema_version = 2",
          "Missing `schema_version` in reflet.toml (assumed v1). Run `reflet migrate` to upgrade to schema v2.",
      });
    }

    if (report.detected_version < kCurrentProjectSchemaVersion && doc.contains("schema_version")) {
      report.diagnostics.push_back({
          SchemaDiagnosticSeverity::OutdatedSchema,
          "schema_version",
          "schema_version = 2",
          "reflet.toml uses schema v" + std::to_string(report.detected_version) + " (current: v" +
              std::to_string(kCurrentProjectSchemaVersion) + "). Run `reflet migrate` to upgrade.",
      });
    }

    for (const auto& rule : deprecatedKeyRules()) {
      if (doc.at_path(rule.key_path)) {
        const bool removed = (rule.removed_in > 0 && rule.removed_in <= kCurrentProjectSchemaVersion);
        report.diagnostics.push_back({
            removed ? SchemaDiagnosticSeverity::Removed : SchemaDiagnosticSeverity::Deprecated,
            std::string(rule.key_path),
            std::string(rule.replacement),
            std::string(rule.note),
        });
      }
    }

    if (!project_dir.empty()) {
      const std::string src = toLowerAscii(doc.at_path("kits.source").value_or(std::string()));
      if (src == "local") {
        std::error_code ec;
        const fs::path sibling_reflet = project_dir / ".." / "reflet";
        const fs::path sibling_forma = project_dir / ".." / "forma";
        const bool has_local_env = !getEnvVar("REFLET_ROOT").empty();
        if (!has_local_env && !fs::is_directory(sibling_reflet, ec) && !fs::is_directory(sibling_forma, ec)) {
          report.diagnostics.push_back({
              SchemaDiagnosticSeverity::Info,
              "kits.source",
              "kits.source = \"github\"",
              "`kits.source = \"local\"` is set, but no local Reflet checkout was detected at ../reflet or "
              "$REFLET_ROOT.",
          });
        }
      }
    }

    return report;
  }

  void emitSchemaWarnings(const toml::table& doc, const fs::path& project_dir) {
    const SchemaInspectionReport report = inspectProjectSchema(doc, project_dir);
    for (const auto& d : report.diagnostics) {
      switch (d.severity) {
        case SchemaDiagnosticSeverity::Removed:
          std::fprintf(stderr, "[REMOVED] %s: %s (replacement: %s)\n", d.key_path.c_str(), d.message.c_str(),
                       d.replacement.c_str());
          break;
        case SchemaDiagnosticSeverity::Deprecated:
          std::fprintf(stderr, "[DEPRECATED] %s: %s (replacement: %s)\n", d.key_path.c_str(), d.message.c_str(),
                       d.replacement.c_str());
          break;
        case SchemaDiagnosticSeverity::OutdatedSchema:
          std::fprintf(stderr, "[SCHEMA] %s\n", d.message.c_str());
          break;
        case SchemaDiagnosticSeverity::Info:
          break;
      }
    }
  }

  bool migrateProjectToml(const fs::path& toml_path,
                          bool dry_run,
                          int target_version,
                          MigrationResult& out_result,
                          std::string& err_out) {
    out_result = MigrationResult{};
    if (target_version <= 0) {
      target_version = kCurrentProjectSchemaVersion;
    }
    if (target_version > kCurrentProjectSchemaVersion) {
      err_out = "Unsupported target schema version: " + std::to_string(target_version) + " (latest is " +
                std::to_string(kCurrentProjectSchemaVersion) + ")";
      return false;
    }

    const auto orig_text = readAllText(toml_path);
    if (!orig_text) {
      err_out = "Cannot read " + pathToUtf8(toml_path);
      return false;
    }

    toml::table doc;
    if (!parseTomlText(*orig_text, doc, err_out)) {
      return false;
    }

    out_result.from_version = static_cast<int>(doc["schema_version"].value_or(int64_t{1}));
    out_result.to_version = target_version;

    if (out_result.from_version < target_version || !doc.contains("schema_version")) {
      doc.insert_or_assign("schema_version", static_cast<int64_t>(target_version));
      out_result.actions.push_back("Set schema_version = " + std::to_string(target_version));
      out_result.changed = true;
    }

    // 1. engine.demo -> removed (map to shader_auto_prune only if absent and demo was true).
    if (auto* engine_tbl = doc["engine"].as_table(); engine_tbl && engine_tbl->contains("demo")) {
      const bool demo_val = (*engine_tbl)["demo"].value_or(false);
      engine_tbl->erase("demo");
      if (demo_val && !engine_tbl->contains("shader_auto_prune")) {
        engine_tbl->insert("shader_auto_prune", false);
      }
      out_result.actions.push_back("Removed deprecated key `engine.demo` (use `engine.shader_auto_prune`)");
      out_result.changed = true;
    }

    // 2. Top-level assets_mode -> [assets].mode
    if (doc.contains("assets_mode")) {
      const std::string mode_val = doc["assets_mode"].value_or(std::string());
      if (!doc.contains("assets")) {
        doc.insert("assets", toml::table{});
      }
      if (auto* assets_tbl = doc["assets"].as_table();
          assets_tbl && !mode_val.empty() && !assets_tbl->contains("mode")) {
        assets_tbl->insert("mode", mode_val);
      }
      doc.erase("assets_mode");
      out_result.actions.push_back("Moved deprecated `assets_mode` to `[assets].mode`");
      out_result.changed = true;
    }

    // 3. Top-level [fpak] -> [assets.fpak]
    if (auto* fpak_tbl = doc["fpak"].as_table()) {
      const toml::table copy = *fpak_tbl;
      if (!doc.contains("assets")) {
        doc.insert("assets", toml::table{});
      }
      if (auto* assets_tbl = doc["assets"].as_table()) {
        if (!assets_tbl->contains("fpak")) {
          assets_tbl->insert("fpak", toml::table{});
        }
        if (auto* dst = (*assets_tbl)["fpak"].as_table()) {
          copyMissingTableEntries(*dst, copy);
        }
      }
      doc.erase("fpak");
      out_result.actions.push_back("Moved deprecated `[fpak]` table to `[assets.fpak]`");
      out_result.changed = true;
    }

    // 4. Top-level [msdf] -> [assets.msdf]
    if (auto* msdf_tbl = doc["msdf"].as_table()) {
      const toml::table copy = *msdf_tbl;
      if (!doc.contains("assets")) {
        doc.insert("assets", toml::table{});
      }
      if (auto* assets_tbl = doc["assets"].as_table()) {
        if (!assets_tbl->contains("msdf")) {
          assets_tbl->insert("msdf", toml::table{});
        }
        if (auto* dst = (*assets_tbl)["msdf"].as_table()) {
          copyMissingTableEntries(*dst, copy);
        }
      }
      doc.erase("msdf");
      out_result.actions.push_back("Moved deprecated `[msdf]` table to `[assets.msdf]`");
      out_result.changed = true;
    }

    if (!out_result.changed) {
      out_result.rendered_toml = *orig_text;
      return true;
    }

    out_result.rendered_toml = serializeWithSchemaHeader(*orig_text, doc);
    if (!dry_run) {
      if (!writeAllText(toml_path, out_result.rendered_toml)) {
        err_out = "Failed writing migrated file: " + pathToUtf8(toml_path);
        return false;
      }
    }
    return true;
  }

}  // namespace reflet::cli
