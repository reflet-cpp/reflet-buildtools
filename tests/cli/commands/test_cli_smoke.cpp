#include "cli/base/version.h"
#include "cli/platform/process.h"

#include <gtest/gtest.h>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

  namespace cli = reflet::cli;
  using json = nlohmann::json;

  TEST(RefletCliSmoke, CliBinarySmoke) {
    const std::string bin = REFLET_CLI_BIN_PATH;
    const auto ver = cli::runProcess({bin, "--version"});
    EXPECT_TRUE(ver.launched && ver.exit_code == 0 && ver.stdout_text.find(cli::kCliVersion) != std::string::npos);

    const auto doc = cli::runProcess({bin, "doctor", "--json"});
    EXPECT_TRUE(doc.launched);
    const json j = json::parse(doc.stdout_text);
    EXPECT_TRUE(j.is_object() && j.contains("checks") && j["checks"].is_array() && !j["checks"].empty());

    const auto klist = cli::runProcess({bin, "kit", "list"});
    EXPECT_TRUE(klist.launched && klist.exit_code == 0 && klist.stdout_text.find("material") != std::string::npos);

    if (std::filesystem::is_regular_file(std::filesystem::current_path().parent_path() / "reflet-material" /
                                         "upstream.json")) {
      const auto kver = cli::runProcess({bin, "kit", "verify-map", "--kit", "material"});
      EXPECT_TRUE(kver.launched && kver.exit_code == 0 && kver.stdout_text.find("100.0%") != std::string::npos);
    }

    // Help / flag parsing smoke tests for Wave 2 subcommands
    for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{
             {bin, "release", "publish", "--help"},
             {bin, "patch", "publish", "--help"},
             {bin, "patch", "rollout", "--help"},
             {bin, "patch", "rollback", "--help"},
             {bin, "run", "--help"},
             {bin, "kit", "remove", "--help"},
             {bin, "icons", "generate", "--help"},
         }) {
      const auto h = cli::runProcess(args);
      EXPECT_TRUE(h.launched && h.exit_code == 0 && !h.stdout_text.empty());
    }

    const auto rel_h = cli::runProcess({bin, "release", "publish", "--help"});
    EXPECT_TRUE(rel_h.stdout_text.find("--server") != std::string::npos &&
                rel_h.stdout_text.find("--github-release") != std::string::npos &&
                rel_h.stdout_text.find("--app-id") != std::string::npos);
    const auto pat_h = cli::runProcess({bin, "patch", "publish", "--help"});
    EXPECT_TRUE(pat_h.stdout_text.find("--rollout") != std::string::npos &&
                pat_h.stdout_text.find("--delta") != std::string::npos &&
                pat_h.stdout_text.find("--compression") != std::string::npos);
  }

}  // namespace
