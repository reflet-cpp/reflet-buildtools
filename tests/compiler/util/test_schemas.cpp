#include "compiler/util/schema_registry.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace reflet::compiler {
  namespace {

    using json = nlohmann::json;

    TEST(SchemaRegistryTest, AllEmbeddedSchemasParseAndHaveDraft202012Metadata) {
      const auto schemas = listSchemas();
      ASSERT_GE(schemas.size(), 10u);

      for (const auto& s : schemas) {
        SCOPED_TRACE(std::string(s.name));
        const json doc = json::parse(s.content, nullptr, false);
        ASSERT_FALSE(doc.is_discarded()) << "Invalid JSON schema";
        ASSERT_TRUE(doc.is_object());
        EXPECT_EQ(doc.value("$schema", std::string()), "https://json-schema.org/draft/2020-12/schema");
        EXPECT_FALSE(doc.value("$id", std::string()).empty());
        EXPECT_EQ(doc.value("$id", std::string()), s.id);
        EXPECT_FALSE(doc.value("title", std::string()).empty());
        EXPECT_TRUE(doc.contains("type") || doc.contains("oneOf"));
      }
    }

    TEST(SchemaRegistryTest, CanonicalConstantsMatchSchemaDefinitions) {
      EXPECT_EQ(assetsManifestSchema(), "reflet-assets-v1");
      EXPECT_EQ(assetsLockSchema(), "reflet-assets-lock-v1");
      EXPECT_EQ(kitManifestSchemaVersion(), 1);
      EXPECT_EQ(upstreamSchemaVersion(), 2);
      EXPECT_EQ(cdnManifestSchemaVersion(), 1);
      EXPECT_EQ(fpatchManifestSchemaVersion(), 1);
      EXPECT_EQ(projectTomlSchemaVersion(), 2);
      EXPECT_EQ(lockfileSchemaVersion(), 1);
      EXPECT_EQ(versionsSchemaVersion(), 1);
    }

    TEST(SchemaRegistryTest, LoadByStemAndFilename) {
      const auto by_full = loadSchema("assets-manifest.schema.json");
      const auto by_stem = loadSchema("assets-manifest");
      ASSERT_TRUE(by_full.has_value());
      ASSERT_TRUE(by_stem.has_value());
      EXPECT_EQ(*by_full, *by_stem);
      EXPECT_FALSE(loadSchema("does-not-exist").has_value());
    }

    TEST(SchemaRegistryTest, SampleManifestsMatchRequiredSchemaKeys) {
      auto checkRequiredKeys = [](std::string_view schema_name, const json& sample) {
        const auto text = loadSchema(schema_name);
        ASSERT_TRUE(text.has_value()) << schema_name;
        const json schema = json::parse(*text);
        ASSERT_TRUE(schema.contains("required"));
        for (const auto& req : schema["required"]) {
          const std::string key = req.get<std::string>();
          EXPECT_TRUE(sample.contains(key)) << schema_name << " missing key: " << key;
        }
      };

      checkRequiredKeys("assets-manifest", json{
                                               {"schema", assetsManifestSchema()},
                                               {"kind", "shaders"},
                                               {"namespace", "reflet::shaders"},
                                               {"compression", "lz4"},
                                               {"total_raw_bytes", 100},
                                               {"total_stored_bytes", 60},
                                               {"entries", json::array()},
                                           });

      checkRequiredKeys("assets-lock", json{
                                           {"schema", assetsLockSchema()},
                                           {"total_entries", 0},
                                           {"total_bytes", 0},
                                           {"entries", json::array()},
                                       });

      checkRequiredKeys("release", json{
                                       {"version", "1.0.0"},
                                       {"channel", "stable"},
                                       {"base_fpak", "base.fpak"},
                                       {"base_release_sha256", std::string(64, 'a')},
                                       {"engine_abi", 1},
                                       {"kit_abi", 1},
                                       {"design_schema_hash", 0},
                                       {"ui_schema_hash", 0},
                                       {"host_api_table_hash", 0},
                                       {"channel_hash", 0},
                                       {"created_utc", 0},
                                       {"base_fpak_size", 0},
                                   });

      checkRequiredKeys("cdn-manifest", json{
                                            {"schema", cdnManifestSchemaVersion()},
                                            {"app_id", "com.example.app"},
                                            {"channel", "stable"},
                                            {"updated_at", "2026-01-01T00:00:00Z"},
                                            {"releases", json::object()},
                                        });

      checkRequiredKeys("fpatch-manifest", json{
                                               {"schema", fpatchManifestSchemaVersion()},
                                               {"version", "1.0.1"},
                                               {"base_version", "1.0.0"},
                                               {"files", json::array()},
                                           });

      // Validate sibling reflet-material/upstream.json when available.
      const std::filesystem::path mat_upstream =
          std::filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path().parent_path() /
          "reflet-material" / "upstream.json";
      if (std::filesystem::is_regular_file(mat_upstream)) {
        std::ifstream ifs(mat_upstream);
        std::ostringstream oss;
        oss << ifs.rdbuf();
        const json upstream = json::parse(oss.str(), nullptr, false);
        ASSERT_FALSE(upstream.is_discarded());
        EXPECT_EQ(upstream.value("schema_version", 0), upstreamSchemaVersion());
        checkRequiredKeys("upstream", upstream);
      }
    }

  }  // namespace
}  // namespace reflet::compiler
