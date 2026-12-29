#pragma once

namespace reflet::tool {

  // Dispatches zero-dependency `reflet-tool` subcommands:
  //   shader lower   --input <sc> --output <out> [--stage <vs|fs|cs>] [-I <dir>...]
  //   shader gen     --header <h> --source <cpp> --include-name <inc> --manifest <txt>
  //                  --sources <txt> --namespace <ns> [--strip-prefix <p>]
  //                  [--legacy-namespace <ns>] [--cpp-embed] [-I <dir>...]
  //   shader embed   --input <bin> --output <cpp> --namespace <ns>
  //   shader compile --shaderc <exe> --input <sc> --output <bin> [--cache-dir <dir>]
  //                  [--varying-def <file>] [--shaderc-hash <hex>] [--preprocess]
  //                  [--auto-lower --stage <vs|fs|cs>] [-I <dir>...] -- <shaderc args...>
  int runToolCommand(int argc, const char* const* argv);

}  // namespace reflet::tool
