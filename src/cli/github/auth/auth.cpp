#include "cli/github/auth/auth.h"

#include "cli/platform/paths.h"
#include "cli/platform/process.h"

namespace reflet::cli {

  std::string redactToken(std::string_view token) {
    if (token.empty()) {
      return "(none)";
    }
    if (token.size() <= 8u) {
      return "****";
    }
    std::string out(token.substr(0u, 4u));
    out += "...****";
    return out;
  }

  GitHubAuthInfo resolveGitHubToken() noexcept {
    GitHubAuthInfo info;

    if (std::string t = std::string(trimView(getEnvVar("GITHUB_TOKEN"))); !t.empty()) {
      info.token = std::move(t);
      info.source = "GITHUB_TOKEN";
      return info;
    }
    if (std::string t = std::string(trimView(getEnvVar("GH_TOKEN"))); !t.empty()) {
      info.token = std::move(t);
      info.source = "GH_TOKEN";
      return info;
    }

    if (const auto gh = findExecutable("gh")) {
      const ProcessResult res = runProcess({pathToUtf8(*gh), "auth", "token"});
      if (res.launched && res.exit_code == 0) {
        const std::string line = firstLine(res.stdout_text);
        if (!line.empty()) {
          info.token = line;
          info.source = "gh auth token";
          return info;
        }
      }
    }

    if (const auto git = findExecutable("git")) {
      ProcessOptions opts;
      opts.stdin_data = "protocol=https\nhost=github.com\n\n";
      opts.env_overrides.emplace_back("GIT_TERMINAL_PROMPT", "0");
      const ProcessResult res = runProcess({pathToUtf8(*git), "credential", "fill"}, opts);
      if (res.launched && res.exit_code == 0) {
        std::size_t pos = 0;
        while (pos < res.stdout_text.size()) {
          const std::size_t nl = res.stdout_text.find('\n', pos);
          const std::size_t len = (nl == std::string::npos) ? (res.stdout_text.size() - pos) : (nl - pos);
          std::string_view line = trimView(std::string_view(res.stdout_text.data() + pos, len));
          if (line.rfind("password=", 0) == 0) {
            line.remove_prefix(9u);
            if (!line.empty()) {
              info.token = std::string(line);
              info.source = "git credential";
              return info;
            }
          }
          if (nl == std::string::npos) {
            break;
          }
          pos = nl + 1u;
        }
      }
    }

    info.source = "none";
    info.hint =
        "Unauthenticated. To raise GitHub API limits or access private repos, run `gh auth login`, configure "
        "`git credential`, or export GITHUB_TOKEN.";
    return info;
  }

}  // namespace reflet::cli
