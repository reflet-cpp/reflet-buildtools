#include "compiler/driver/compiler_cli.h"

int main(int argc, char** argv) {
  return reflet::compiler::runCompilerCommand(argc, argv);
}
