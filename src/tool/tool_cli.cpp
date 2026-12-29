#include "tool/tool_cli.h"

#include "tool/shader_cache_compiler.h"
#include "tool/shader_codegen.h"
#include "tool/shader_lowerer.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::tool {

  namespace {

    namespace fs = std::filesystem;

    void printUsage() {
      std::fputs(
          "Usage:\n"
          "  reflet-tool shader lower   --input <sc> --output <out> [--stage <vs|fs|cs>] [-I <dir>...]\n"
          "  reflet-tool shader gen     --header <h> --source <cpp> --include-name <inc> --manifest <txt>\n"
          "                             --sources <txt> --namespace <ns> [--strip-prefix <p>]\n"
          "                             [--legacy-namespace <ns>] [--cpp-embed] [-I <dir>...]\n"
          "  reflet-tool shader embed   --input <bin> --output <cpp> --namespace <ns>\n"
          "  reflet-tool shader compile --shaderc <exe> --input <sc> --output <bin> [--cache-dir <dir>]\n"
          "                             [--varying-def <file>] [--shaderc-hash <hex>] [--preprocess]\n"
          "                             [--auto-lower --stage <vs|fs|cs>] [-I <dir>...] -- <shaderc args...>\n",
          stderr);
    }

    bool consumeValue(int argc, const char* const* argv, int& idx, std::string& out, const char* flag) {
      if (idx + 1 >= argc) {
        std::fprintf(stderr, "Missing value for %s\n", flag);
        return false;
      }
      out = argv[++idx];
      return true;
    }

    bool tryConsumeInclude(int argc,
                           const char* const* argv,
                           int& idx,
                           std::vector<fs::path>& include_dirs,
                           bool& ok) {
      const std::string_view arg(argv[idx]);
      if (arg == "-I" || arg == "--include-dir") {
        std::string val;
        if (!consumeValue(argc, argv, idx, val, argv[idx])) {
          ok = false;
          return true;
        }
        include_dirs.emplace_back(std::move(val));
        return true;
      }
      if (arg.starts_with("-I") && arg.size() > 2u) {
        include_dirs.emplace_back(std::string(arg.substr(2u)));
        return true;
      }
      return false;
    }

    void printError(const std::string& err) {
      if (!err.empty()) {
        std::fprintf(stderr, "%s\n", err.c_str());
      }
    }

    int runShaderLower(int argc, const char* const* argv) {
      fs::path input;
      fs::path output;
      std::string stage;
      std::vector<fs::path> include_dirs;

      for (int i = 0; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        std::string val;
        bool ok = true;
        if (tryConsumeInclude(argc, argv, i, include_dirs, ok)) {
          if (!ok) {
            return 1;
          }
        } else if (arg == "--input") {
          if (!consumeValue(argc, argv, i, val, "--input")) {
            return 1;
          }
          input = std::move(val);
        } else if (arg == "--output") {
          if (!consumeValue(argc, argv, i, val, "--output")) {
            return 1;
          }
          output = std::move(val);
        } else if (arg == "--stage") {
          if (!consumeValue(argc, argv, i, stage, "--stage")) {
            return 1;
          }
        } else if (arg == "-h" || arg == "--help") {
          printUsage();
          return 0;
        } else {
          std::fprintf(stderr, "Unknown option for 'shader lower': %s\n", argv[i]);
          return 1;
        }
      }

      if (input.empty() || output.empty()) {
        std::fputs("shader lower requires --input and --output\n", stderr);
        return 1;
      }

      std::string err;
      if (!lowerShaderFile(input, output, stage, include_dirs, &err)) {
        printError(err);
        return 1;
      }
      return 0;
    }

    int runShaderGen(int argc, const char* const* argv) {
      ShaderGenOptions opts;

      for (int i = 0; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        std::string val;
        bool ok = true;
        if (tryConsumeInclude(argc, argv, i, opts.include_dirs, ok)) {
          if (!ok) {
            return 1;
          }
        } else if (arg == "--header") {
          if (!consumeValue(argc, argv, i, val, "--header")) {
            return 1;
          }
          opts.header_path = std::move(val);
        } else if (arg == "--source") {
          if (!consumeValue(argc, argv, i, val, "--source")) {
            return 1;
          }
          opts.source_path = std::move(val);
        } else if (arg == "--include-name") {
          if (!consumeValue(argc, argv, i, opts.include_name, "--include-name")) {
            return 1;
          }
        } else if (arg == "--manifest") {
          if (!consumeValue(argc, argv, i, val, "--manifest")) {
            return 1;
          }
          opts.manifest_path = std::move(val);
        } else if (arg == "--sources") {
          if (!consumeValue(argc, argv, i, val, "--sources")) {
            return 1;
          }
          opts.sources_path = std::move(val);
        } else if (arg == "--namespace") {
          if (!consumeValue(argc, argv, i, opts.var_namespace, "--namespace")) {
            return 1;
          }
        } else if (arg == "--strip-prefix") {
          if (!consumeValue(argc, argv, i, opts.strip_prefix, "--strip-prefix")) {
            return 1;
          }
        } else if (arg == "--legacy-namespace") {
          if (!consumeValue(argc, argv, i, opts.legacy_namespace, "--legacy-namespace")) {
            return 1;
          }
        } else if (arg == "--cpp-embed") {
          opts.use_cpp_embed = true;
        } else if (arg == "-h" || arg == "--help") {
          printUsage();
          return 0;
        } else {
          std::fprintf(stderr, "Unknown option for 'shader gen': %s\n", argv[i]);
          return 1;
        }
      }

      if (opts.header_path.empty() || opts.source_path.empty() || opts.include_name.empty() ||
          opts.manifest_path.empty() || opts.sources_path.empty() || opts.var_namespace.empty()) {
        std::fputs("shader gen requires --header, --source, --include-name, --manifest, --sources, and --namespace\n",
                   stderr);
        return 1;
      }

      std::string err;
      if (!generateShaderHeader(opts, &err)) {
        printError(err);
        return 1;
      }
      if (!generateShaderLookup(opts, &err)) {
        printError(err);
        return 1;
      }
      return 0;
    }

    int runShaderEmbed(int argc, const char* const* argv) {
      fs::path input;
      fs::path output;
      std::string var_namespace;

      for (int i = 0; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        std::string val;
        if (arg == "--input") {
          if (!consumeValue(argc, argv, i, val, "--input")) {
            return 1;
          }
          input = std::move(val);
        } else if (arg == "--output") {
          if (!consumeValue(argc, argv, i, val, "--output")) {
            return 1;
          }
          output = std::move(val);
        } else if (arg == "--namespace") {
          if (!consumeValue(argc, argv, i, var_namespace, "--namespace")) {
            return 1;
          }
        } else if (arg == "-h" || arg == "--help") {
          printUsage();
          return 0;
        } else {
          std::fprintf(stderr, "Unknown option for 'shader embed': %s\n", argv[i]);
          return 1;
        }
      }

      if (input.empty() || output.empty() || var_namespace.empty()) {
        std::fputs("shader embed requires --input, --output, and --namespace\n", stderr);
        return 1;
      }

      std::string err;
      if (!embedShaderFile(input, output, var_namespace, &err)) {
        printError(err);
        return 1;
      }
      return 0;
    }

    int runShaderCompile(int argc, const char* const* argv) {
      ShaderCompileOptions opts;
      bool after_dashdash = false;

      for (int i = 0; i < argc; ++i) {
        if (after_dashdash) {
          opts.shaderc_args.emplace_back(argv[i]);
          continue;
        }
        const std::string_view arg(argv[i]);
        std::string val;
        bool ok = true;
        if (arg == "--") {
          after_dashdash = true;
        } else if (tryConsumeInclude(argc, argv, i, opts.include_dirs, ok)) {
          if (!ok) {
            return 1;
          }
        } else if (arg == "--shaderc") {
          if (!consumeValue(argc, argv, i, val, "--shaderc")) {
            return 1;
          }
          opts.shaderc = std::move(val);
        } else if (arg == "--input") {
          if (!consumeValue(argc, argv, i, val, "--input")) {
            return 1;
          }
          opts.input = std::move(val);
        } else if (arg == "--output") {
          if (!consumeValue(argc, argv, i, val, "--output")) {
            return 1;
          }
          opts.output = std::move(val);
        } else if (arg == "--cache-dir") {
          if (!consumeValue(argc, argv, i, val, "--cache-dir")) {
            return 1;
          }
          opts.cache_dir = std::move(val);
        } else if (arg == "--varying-def") {
          if (!consumeValue(argc, argv, i, val, "--varying-def")) {
            return 1;
          }
          opts.varying_def = std::move(val);
        } else if (arg == "--shaderc-hash") {
          if (!consumeValue(argc, argv, i, opts.shaderc_hash, "--shaderc-hash")) {
            return 1;
          }
        } else if (arg == "--preprocess") {
          opts.preprocess = true;
        } else if (arg == "--auto-lower") {
          opts.auto_lower = true;
        } else if (arg == "--stage") {
          if (!consumeValue(argc, argv, i, opts.stage, "--stage")) {
            return 1;
          }
        } else if (arg == "-h" || arg == "--help") {
          printUsage();
          return 0;
        } else {
          std::fprintf(stderr, "Unknown option for 'shader compile': %s\n", argv[i]);
          return 1;
        }
      }

      if (opts.shaderc.empty() || opts.input.empty() || opts.output.empty()) {
        std::fputs("shader compile requires --shaderc, --input, and --output\n", stderr);
        return 1;
      }

      std::string err;
      if (!compileShaderCached(opts, &err)) {
        printError(err);
        return 1;
      }
      return 0;
    }

  }  // namespace

  int runToolCommand(int argc, const char* const* argv) {
    if (argc < 2) {
      printUsage();
      return 1;
    }

    const std::string_view cmd(argv[1]);
    if (cmd == "-h" || cmd == "--help") {
      printUsage();
      return 0;
    }
    if (cmd != "shader") {
      std::fprintf(stderr, "Unknown command: %s\n", argv[1]);
      printUsage();
      return 1;
    }
    if (argc < 3) {
      std::fputs("Missing subcommand for 'shader' (expected: lower, gen, embed, compile)\n", stderr);
      printUsage();
      return 1;
    }

    const std::string_view sub(argv[2]);
    if (sub == "lower") {
      return runShaderLower(argc - 3, argv + 3);
    }
    if (sub == "gen") {
      return runShaderGen(argc - 3, argv + 3);
    }
    if (sub == "embed") {
      return runShaderEmbed(argc - 3, argv + 3);
    }
    if (sub == "compile") {
      return runShaderCompile(argc - 3, argv + 3);
    }
    if (sub == "-h" || sub == "--help") {
      printUsage();
      return 0;
    }

    std::fprintf(stderr, "Unknown 'shader' subcommand: %s\n", argv[2]);
    printUsage();
    return 1;
  }

}  // namespace reflet::tool
