#pragma once

namespace reflet::compiler {

  /// @brief Dispatches standalone `refletc` build-time compiler subcommands:
  ///   shader lower|gen|embed|compile
  ///   embed  file|files|fonts|images
  ///   font   bake-fmts
  ///   pack   --out <bundle.fpak> [...]
  int runCompilerCommand(int argc, const char* const* argv);

}  // namespace reflet::compiler
