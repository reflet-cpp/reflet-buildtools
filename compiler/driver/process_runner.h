#pragma once

#include <string>
#include <vector>

namespace reflet::compiler {

  struct ProcessResult {
    int exit_code{-1};
    std::string stdout_text;
    std::string stderr_text;
    std::string launch_error;
  };

  // Executes argv directly without invoking a shell.
  ProcessResult runProcess(const std::vector<std::string>& argv, bool capture_output = true);

}  // namespace reflet::compiler
