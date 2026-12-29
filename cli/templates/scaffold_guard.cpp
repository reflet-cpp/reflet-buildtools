#include "cli/templates/scaffold_guard.h"

#include "cli/platform/paths.h"
#include "compiler/util/hex.h"

#include <cstdio>
#include <filesystem>
#include <fpak/hash.hpp>
#include <nlohmann/json.hpp>
#include <span>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    struct MarkerSpan {
      std::string begin_marker{};
      std::string end_marker{};
      std::size_t start{0};
      std::size_t end{0};  ///< Exclusive end right after end_marker line (including trailing '\n' if present).
    };

    std::vector<MarkerSpan> findManagedSpans(std::string_view text) {
      std::vector<MarkerSpan> spans;
      std::size_t pos = 0;
      while (pos < text.size()) {
        std::size_t line_end = text.find('\n', pos);
        const std::size_t next_pos = (line_end == std::string_view::npos) ? text.size() : (line_end + 1u);
        const std::string_view line =
            (line_end == std::string_view::npos) ? text.substr(pos) : text.substr(pos, line_end - pos);
        const std::string_view trimmed = trimView(line);

        std::string_view prefix;
        std::string_view suffix;
        if (trimmed.starts_with("// >>> reflet:managed:")) {
          prefix = "//";
        } else if (trimmed.starts_with("# >>> reflet:managed:")) {
          prefix = "#";
        } else if (trimmed.starts_with("<!-- >>> reflet:managed:")) {
          prefix = "<!--";
          suffix = " -->";
        }

        if (!prefix.empty()) {
          const std::string_view after_tag = trimmed.substr(prefix.size() + 20u);  // len(" >>> reflet:managed:")
          const std::size_t close_pos = after_tag.find(" >>>");
          if (close_pos != std::string_view::npos) {
            const std::string_view name = trimView(after_tag.substr(0, close_pos));
            if (!name.empty()) {
              const std::string end_tok =
                  std::string(prefix) + " <<< reflet:managed:" + std::string(name) + " <<<" + std::string(suffix);
              std::size_t search = next_pos;
              while (search < text.size()) {
                const std::size_t el_end = text.find('\n', search);
                const std::size_t el_next = (el_end == std::string_view::npos) ? text.size() : (el_end + 1u);
                const std::string_view el =
                    (el_end == std::string_view::npos) ? text.substr(search) : text.substr(search, el_end - search);
                if (trimView(el) == end_tok) {
                  spans.push_back({std::string(trimmed), end_tok, pos, el_next});
                  pos = el_next;
                  goto next_outer;
                }
                search = el_next;
              }
            }
          }
        }
        pos = next_pos;
      next_outer:
        continue;
      }
      return spans;
    }

  }  // namespace

  void ScaffoldReport::record(std::string_view rel_path, ScaffoldAction action) {
    const std::string p(rel_path);
    switch (action) {
      case ScaffoldAction::Created:
        created.push_back(p);
        break;
      case ScaffoldAction::Updated:
        updated.push_back(p);
        break;
      case ScaffoldAction::PatchedManaged:
        patched.push_back(p);
        break;
      case ScaffoldAction::Unchanged:
        unchanged.push_back(p);
        break;
      case ScaffoldAction::SkippedUserModified:
        skipped.push_back(p);
        break;
    }
  }

  void ScaffoldReport::printSummary() const {
    for (const auto& f : created) {
      std::printf("  + %s\n", f.c_str());
    }
    for (const auto& f : patched) {
      std::printf("  ~ %s (patched managed regions)\n", f.c_str());
    }
    for (const auto& f : updated) {
      std::printf("  ~ %s (updated)\n", f.c_str());
    }
    for (const auto& f : skipped) {
      std::printf("  [skip] %s (modified by user; pass --force to overwrite)\n", f.c_str());
    }
  }

  std::string ScaffoldLock::sha256Hex(std::string_view content) {
    const auto* ptr = reinterpret_cast<const uint8_t*>(content.data());
    const fpak::Hash256 digest = fpak::Sha256::hash(std::span<const uint8_t>(ptr, content.size()));
    return reflet::compiler::toHex(digest);
  }

  void ScaffoldLock::load(const fs::path& project_dir) {
    hashes_.clear();
    const auto text = readAllText(project_dir / kLockRelPath);
    if (!text.has_value()) {
      return;
    }
    const json doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
      return;
    }
    if (!doc.contains("files") || !doc["files"].is_object()) {
      return;
    }
    for (auto it = doc["files"].begin(); it != doc["files"].end(); ++it) {
      if (it.value().is_string()) {
        hashes_[it.key()] = it.value().get<std::string>();
      }
    }
  }

  bool ScaffoldLock::save(const fs::path& project_dir, std::string& err_out) const {
    json files = json::object();
    for (const auto& [path, hash] : hashes_) {
      files[path] = hash;
    }
    json doc;
    doc["schema"] = 1;
    doc["files"] = std::move(files);
    const fs::path out_path = project_dir / kLockRelPath;
    std::error_code ec;
    fs::create_directories(out_path.parent_path(), ec);
    if (ec) {
      err_out = "Failed to create .reflet directory: " + ec.message();
      return false;
    }
    if (!writeAllText(out_path, doc.dump(2) + "\n")) {
      err_out = "Failed to write scaffold lockfile: " + pathToUtf8(out_path);
      return false;
    }
    return true;
  }

  std::string ScaffoldLock::recordedHash(std::string_view rel_path) const {
    const auto it = hashes_.find(std::string(rel_path));
    return (it == hashes_.end()) ? std::string{} : it->second;
  }

  void ScaffoldLock::recordHash(std::string_view rel_path, std::string_view content) {
    hashes_[std::string(rel_path)] = sha256Hex(content);
  }

  void ScaffoldLock::removeEntry(std::string_view rel_path) {
    hashes_.erase(std::string(rel_path));
  }

  bool spliceManagedRegions(std::string_view existing, std::string_view rendered, std::string& out_spliced) {
    const auto new_spans = findManagedSpans(rendered);
    if (new_spans.empty()) {
      return false;
    }
    std::string result(existing);
    bool matched_any = false;

    for (const auto& ns : new_spans) {
      const auto old_spans = findManagedSpans(result);
      for (const auto& os : old_spans) {
        if (os.begin_marker == ns.begin_marker && os.end_marker == ns.end_marker) {
          const std::string_view replacement = rendered.substr(ns.start, ns.end - ns.start);
          result.replace(os.start, os.end - os.start, replacement);
          matched_any = true;
          break;
        }
      }
    }

    if (matched_any) {
      out_spliced = std::move(result);
    }
    return matched_any;
  }

  bool writeScaffoldFile(const fs::path& project_dir,
                         std::string_view rel_path,
                         std::string_view rendered_content,
                         ScaffoldPolicy policy,
                         ScaffoldLock& lock,
                         const ScaffoldWriteOptions& opts,
                         ScaffoldAction& out_action,
                         std::string& err_out) {
    const fs::path full_path = project_dir / rel_path;
    std::error_code ec;
    const bool exists = fs::is_regular_file(full_path, ec) && !ec;

    auto commitWrite = [&](std::string_view content, ScaffoldAction action) -> bool {
      if (!opts.dry_run) {
        if (full_path.has_parent_path()) {
          fs::create_directories(full_path.parent_path(), ec);
          if (ec) {
            err_out = "Failed to create directory: " + pathToUtf8(full_path.parent_path());
            return false;
          }
        }
        if (!writeAllText(full_path, content)) {
          err_out = "Failed to write file: " + pathToUtf8(full_path);
          return false;
        }
        lock.recordHash(rel_path, content);
      }
      out_action = action;
      return true;
    };

    if (!exists) {
      return commitWrite(rendered_content, ScaffoldAction::Created);
    }

    const auto existing_opt = readAllText(full_path);
    if (!existing_opt.has_value()) {
      err_out = "Failed to read existing file: " + pathToUtf8(full_path);
      return false;
    }
    const std::string& existing = *existing_opt;

    if (opts.force || policy == ScaffoldPolicy::Generated) {
      if (existing == rendered_content) {
        if (!opts.dry_run) {
          lock.recordHash(rel_path, existing);
        }
        out_action = ScaffoldAction::Unchanged;
        return true;
      }
      return commitWrite(rendered_content, ScaffoldAction::Updated);
    }

    if (policy == ScaffoldPolicy::ManagedRegions) {
      std::string spliced;
      if (spliceManagedRegions(existing, rendered_content, spliced)) {
        if (spliced == existing) {
          if (!opts.dry_run) {
            lock.recordHash(rel_path, existing);
          }
          out_action = ScaffoldAction::Unchanged;
          return true;
        }
        return commitWrite(spliced, ScaffoldAction::PatchedManaged);
      }
      // Fall back to untouched-hash check when markers were removed or came from legacy scaffold.
      const std::string recorded = lock.recordedHash(rel_path);
      if (!recorded.empty() && ScaffoldLock::sha256Hex(existing) == recorded) {
        if (existing == rendered_content) {
          out_action = ScaffoldAction::Unchanged;
          return true;
        }
        return commitWrite(rendered_content, ScaffoldAction::Updated);
      }
      out_action = ScaffoldAction::SkippedUserModified;
      return true;
    }

    // ScaffoldPolicy::UserOwned
    if (opts.is_update) {
      const std::string recorded = lock.recordedHash(rel_path);
      if (!recorded.empty() && ScaffoldLock::sha256Hex(existing) == recorded) {
        if (existing == rendered_content) {
          out_action = ScaffoldAction::Unchanged;
          return true;
        }
        return commitWrite(rendered_content, ScaffoldAction::Updated);
      }
    }
    out_action = ScaffoldAction::SkippedUserModified;
    return true;
  }

  bool migrateAndroidMainActivity(const fs::path& project_dir,
                                  std::string_view new_pkg,
                                  std::string_view new_lib_name,
                                  ScaffoldLock& lock,
                                  const ScaffoldWriteOptions& opts,
                                  ScaffoldReport& report,
                                  std::string& err_out) {
    const fs::path java_root = project_dir / "android" / "app" / "src" / "main" / "java";
    std::error_code ec;
    if (!fs::is_directory(java_root, ec) || ec) {
      return true;
    }

    std::string pkg_rel(new_pkg);
    std::replace(pkg_rel.begin(), pkg_rel.end(), '.', '/');
    const fs::path target_file = java_root / pkg_rel / "MainActivity.kt";

    fs::path found_old;
    for (const auto& entry : fs::recursive_directory_iterator(java_root, ec)) {
      if (ec) {
        ec.clear();
        continue;
      }
      if (!entry.is_regular_file(ec) || ec) {
        ec.clear();
        continue;
      }
      const fs::path p = entry.path();
      if (p.filename() != "MainActivity.kt") {
        continue;
      }
      const std::string rel = pathToUtf8(fs::relative(p, java_root, ec));
      if (rel.starts_with("dev/reflet/runtime/")) {
        continue;
      }
      if (fs::weakly_canonical(p, ec) != fs::weakly_canonical(target_file, ec)) {
        found_old = p;
        break;
      }
    }

    if (found_old.empty()) {
      return true;
    }

    const auto existing = readAllText(found_old);
    if (!existing.has_value()) {
      err_out = "Failed reading existing MainActivity.kt for package migration: " + pathToUtf8(found_old);
      return false;
    }

    // Rewrite only the `package ...` line and `override val nativeLibraryName: String = "..."` line.
    std::string updated;
    updated.reserve(existing->size() + 64u);
    std::size_t pos = 0;
    bool replaced_pkg = false;
    while (pos <= existing->size()) {
      const std::size_t nl = existing->find('\n', pos);
      const std::size_t end = (nl == std::string::npos) ? existing->size() : nl;
      std::string line = existing->substr(pos, end - pos);
      const std::string_view trimmed = trimView(line);
      if (!replaced_pkg && trimmed.starts_with("package ")) {
        line = "package " + std::string(new_pkg);
        replaced_pkg = true;
      } else if (trimmed.starts_with("override val nativeLibraryName") && line.find('"') != std::string::npos) {
        const std::size_t q1 = line.find('"');
        const std::size_t q2 = line.find('"', q1 + 1);
        if (q2 != std::string::npos) {
          line.replace(q1 + 1, q2 - q1 - 1, new_lib_name);
        }
      }
      updated += line;
      if (nl != std::string::npos) {
        updated.push_back('\n');
        pos = nl + 1u;
      } else {
        break;
      }
    }

    const std::string target_rel = pathToUtf8(fs::relative(target_file, project_dir, ec));
    const std::string old_rel = pathToUtf8(fs::relative(found_old, project_dir, ec));
    if (!opts.dry_run) {
      fs::create_directories(target_file.parent_path(), ec);
      if (ec || !writeAllText(target_file, updated)) {
        err_out = "Failed writing migrated MainActivity.kt: " + pathToUtf8(target_file);
        return false;
      }
      fs::remove(found_old, ec);
      // Prune empty parent directories up to `java_root`.
      fs::path dir = found_old.parent_path();
      while (!dir.empty() && fs::weakly_canonical(dir, ec) != fs::weakly_canonical(java_root, ec)) {
        std::error_code dec;
        if (fs::is_empty(dir, dec) && !dec) {
          fs::remove(dir, dec);
          dir = dir.parent_path();
        } else {
          break;
        }
      }
      lock.removeEntry(old_rel);
      lock.recordHash(target_rel, updated);
    }
    report.record(target_rel, ScaffoldAction::Updated);
    return true;
  }

}  // namespace reflet::cli
