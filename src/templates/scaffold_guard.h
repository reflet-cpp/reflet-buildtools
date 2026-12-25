#pragma once

/// @file scaffold_guard.h
/// @brief Non-destructive file writer with SHA-256 lock tracking and managed-region splicing.

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::cli {

  enum class ScaffoldPolicy {
    UserOwned,       ///< Never overwrite user-edited files unless `--force` is passed.
    ManagedRegions,  ///< Splice only `reflet:managed:<name>` marker blocks when the file already exists.
    Generated,       ///< Fully owned by Reflet CLI (`cmake/reflet_bootstrap.cmake`, etc.).
  };

  enum class ScaffoldAction {
    Created,
    Updated,
    PatchedManaged,
    Unchanged,
    SkippedUserModified,
  };

  struct ScaffoldWriteOptions {
    bool is_update{false};
    bool force{false};
    bool dry_run{false};
  };

  struct ScaffoldReport {
    std::vector<std::string> created{};
    std::vector<std::string> updated{};
    std::vector<std::string> patched{};
    std::vector<std::string> unchanged{};
    std::vector<std::string> skipped{};

    void record(std::string_view rel_path, ScaffoldAction action);
    void printSummary() const;
  };

  /// @brief Tracks SHA-256 digests of generated scaffold files in `<project_dir>/.reflet/scaffold-lock.json`.
  class ScaffoldLock {
   public:
    static constexpr const char* kLockRelPath = ".reflet/scaffold-lock.json";

    void load(const std::filesystem::path& project_dir);
    [[nodiscard]] bool save(const std::filesystem::path& project_dir, std::string& err_out) const;

    [[nodiscard]] std::string recordedHash(std::string_view rel_path) const;
    void recordHash(std::string_view rel_path, std::string_view content);
    void removeEntry(std::string_view rel_path);

    [[nodiscard]] static std::string sha256Hex(std::string_view content);

   private:
    std::map<std::string, std::string> hashes_{};
  };

  /// @brief Replaces matching `reflet:managed:<name>` marker spans in `existing` with spans from `rendered`.
  /// Supports `//`, `#`, and XML `<!-- ... -->` managed-region markers.
  /// @return true if at least one managed region in `rendered` matched a region in `existing`.
  [[nodiscard]] bool spliceManagedRegions(std::string_view existing,
                                          std::string_view rendered,
                                          std::string& out_spliced);

  /// @brief Migrates an existing `MainActivity.kt` when the Android package name changes.
  /// Preserves all custom Kotlin code outside the `package` statement and `nativeLibraryName`,
  /// removes the old file, prunes empty parent package folders, and updates `lock`.
  [[nodiscard]] bool migrateAndroidMainActivity(const std::filesystem::path& project_dir,
                                                std::string_view new_pkg,
                                                std::string_view new_lib_name,
                                                ScaffoldLock& lock,
                                                const ScaffoldWriteOptions& opts,
                                                ScaffoldReport& report,
                                                std::string& err_out);

  /// @brief Writes a scaffolded file according to its ownership policy, lockfile state, and write options.
  [[nodiscard]] bool writeScaffoldFile(const std::filesystem::path& project_dir,
                                       std::string_view rel_path,
                                       std::string_view rendered_content,
                                       ScaffoldPolicy policy,
                                       ScaffoldLock& lock,
                                       const ScaffoldWriteOptions& opts,
                                       ScaffoldAction& out_action,
                                       std::string& err_out);

}  // namespace reflet::cli
