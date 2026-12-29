#include "compiler/driver/compiler_cli.h"

#include "cli/core/version.h"
#include "compiler/embed/file_embedder.h"
#include "compiler/embed/font_embedder.h"
#include "compiler/embed/image_atlas_embedder.h"
#include "compiler/font/fmts_baker.h"
#include "compiler/pack/fpak_packer.h"
#include "compiler/shader/shader_batch_builder.h"
#include "compiler/shader/shader_cache_compiler.h"
#include "compiler/shader/shader_codegen.h"
#include "compiler/shader/shader_lowerer.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    std::string_view hostOsLabel() noexcept {
#if defined(_WIN32)
      return "windows";
#elif defined(__APPLE__)
      return "macos";
#elif defined(__linux__)
      return "linux";
#else
      return "unknown";
#endif
    }

    std::string_view hostArchLabel() noexcept {
#if defined(_M_ARM64) || defined(__aarch64__)
      return "arm64";
#elif defined(_M_X64) || defined(__x86_64__)
      return "x64";
#else
      return "unknown";
#endif
    }

    void printUsage() {
      std::fputs(
          "Usage:\n"
          "  refletc --version\n"
          "  refletc shader lower   --input <sc> --output <out> [--stage <vs|fs|cs>] [-I <dir>...]\n"
          "  refletc shader gen     --header <h> --source <cpp> --include-name <inc> --manifest <txt>\n"
          "                         --sources <txt> --namespace <ns> [--strip-prefix <p>]\n"
          "                         [--legacy-namespace <ns>] [--cpp-embed] [-I <dir>...]\n"
          "  refletc shader embed   --input <bin> --output <cpp> --namespace <ns>\n"
          "  refletc shader compile --shaderc <exe> --input <sc> --output <bin> [--cache-dir <dir>]\n"
          "                         [--varying-def <file>] [--shaderc-hash <hex>] [--preprocess]\n"
          "                         [--auto-lower --stage <vs|fs|cs>] [-I <dir>...] -- <shaderc args...>\n"
          "  refletc shader build   --manifest <json> [--depfile <out.d>] [--jobs <N>] [--compact] [--verbose]\n"
          "  refletc embed file     --input <file> --output <cpp> --namespace <ns> [--var-name <name>]\n"
          "                         [--strip-names] [--compress <none|lz4>]\n"
          "  refletc embed files    --header <h> --source <cpp> --include-name <inc>\n"
          "                         --file-list <txt> --namespace <ns> [--cpp-embed] [--strip-names]\n"
          "                         [--compress <none|lz4>] [--manifest-out <json>]\n"
          "  refletc embed fonts    --header <h> --source <cpp> --include-name <inc>\n"
          "                         --file-list <txt> --namespace <ns> [--cpp-embed] [--strip-names]\n"
          "                         [--compress <none|lz4>] [--manifest-out <json>]\n"
          "  refletc embed images   --header <h> --source <cpp> --include-name <inc>\n"
          "                         --manifest <txt> --namespace <ns> [--max-atlas-size <N>] [--cpp-embed]\n"
          "                         [--strip-names] [--compress <none|lz4>] [--manifest-out <json>]\n"
          "  refletc font bake-fmts <atlas.bin> <atlas.json> <out.fmts> [--generate <cmd...>]\n"
          "  refletc pack           --out <bundle.fpak> [--key <hmac>] [--ed25519-key <key>]\n"
          "                         [--compression <none|lz4|zstd|lzma|auto>] [--no-sign] [--preserve-dirs]\n"
          "                         [--verbose] [--exclude <glob>...] [--shaders <dir>...]\n"
          "                         [--shader-file <f>...] [--fonts <dir>...] [--font-file <f>...]\n"
          "                         [--assets <dir>...] [--file <f>...] [--pipelines <dir>...]\n"
          "                         [--pipeline-file <f>...]\n",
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

    bool tryConsumeInclude(int argc, const char* const* argv, int& idx, std::vector<fs::path>& include_dirs, bool& ok) {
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
        } else if (arg == "--strip-names") {
          opts.strip_names = true;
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

    int runShaderBuild(int argc, const char* const* argv) {
      ShaderBatchBuildOptions opts;
      for (int i = 0; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        std::string val;
        if (arg == "--manifest") {
          if (!consumeValue(argc, argv, i, val, "--manifest")) {
            return 1;
          }
          opts.manifest_json = std::move(val);
        } else if (arg == "--depfile") {
          if (!consumeValue(argc, argv, i, val, "--depfile")) {
            return 1;
          }
          opts.depfile_out = std::move(val);
        } else if (arg == "--jobs" || arg == "-j") {
          if (!consumeValue(argc, argv, i, val, argv[i])) {
            return 1;
          }
          const int parsed = std::atoi(val.c_str());
          if (parsed < 0) {
            std::fputs("--jobs must be non-negative\n", stderr);
            return 1;
          }
          opts.jobs = static_cast<unsigned int>(parsed);
        } else if (arg == "--compact") {
          opts.compact = true;
        } else if (arg == "--verbose" || arg == "-v") {
          opts.verbose = true;
        } else if (arg == "-h" || arg == "--help") {
          printUsage();
          return 0;
        } else {
          std::fprintf(stderr, "Unknown option for 'shader build': %s\n", argv[i]);
          return 1;
        }
      }
      if (opts.manifest_json.empty()) {
        std::fputs("shader build requires --manifest <json>\n", stderr);
        return 1;
      }
      std::string err;
      if (!buildShaderBatch(opts, &err)) {
        printError(err);
        return 1;
      }
      return 0;
    }

    int runEmbedFile(int argc, const char* const* argv) {
      fs::path input;
      fs::path output;
      std::string var_namespace;
      std::string var_name;
      bool strip_names = false;
      std::string compression = "none";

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
        } else if (arg == "--var-name") {
          if (!consumeValue(argc, argv, i, var_name, "--var-name")) {
            return 1;
          }
        } else if (arg == "--strip-names") {
          strip_names = true;
        } else if (arg == "--compress") {
          if (!consumeValue(argc, argv, i, compression, "--compress")) {
            return 1;
          }
        } else if (arg == "-h" || arg == "--help") {
          printUsage();
          return 0;
        } else {
          std::fprintf(stderr, "Unknown option for 'embed file': %s\n", argv[i]);
          return 1;
        }
      }

      if (input.empty() || output.empty() || var_namespace.empty()) {
        std::fputs("embed file requires --input, --output, and --namespace\n", stderr);
        return 1;
      }

      std::string err;
      if (!embedSingleFile(input, output, var_namespace, var_name, &err, strip_names, compression)) {
        printError(err);
        return 1;
      }
      return 0;
    }

    int runEmbedRegistry(int argc, const char* const* argv, bool is_fonts) {
      EmbedRegistryOptions opts;
      for (int i = 0; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        std::string val;
        if (arg == "--header") {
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
        } else if (arg == "--file-list") {
          if (!consumeValue(argc, argv, i, val, "--file-list")) {
            return 1;
          }
          opts.file_list_path = std::move(val);
        } else if (arg == "--namespace") {
          if (!consumeValue(argc, argv, i, opts.var_namespace, "--namespace")) {
            return 1;
          }
        } else if (arg == "--cpp-embed") {
          opts.use_cpp_embed = true;
        } else if (arg == "--strip-names") {
          opts.strip_names = true;
        } else if (arg == "--compress") {
          if (!consumeValue(argc, argv, i, opts.compression, "--compress")) {
            return 1;
          }
        } else if (arg == "--manifest-out") {
          if (!consumeValue(argc, argv, i, val, "--manifest-out")) {
            return 1;
          }
          opts.manifest_out = std::move(val);
        } else if (arg == "-h" || arg == "--help") {
          printUsage();
          return 0;
        } else {
          std::fprintf(stderr, "Unknown option for 'embed %s': %s\n", is_fonts ? "fonts" : "files", argv[i]);
          return 1;
        }
      }

      if (opts.header_path.empty() || opts.source_path.empty() || opts.include_name.empty() ||
          opts.file_list_path.empty() || opts.var_namespace.empty()) {
        std::fprintf(stderr, "embed %s requires --header, --source, --include-name, --file-list, and --namespace\n",
                     is_fonts ? "fonts" : "files");
        return 1;
      }

      std::string err;
      const bool ok = is_fonts ? embedFontRegistry(opts, &err) : embedFileRegistry(opts, &err);
      if (!ok) {
        printError(err);
        return 1;
      }
      return 0;
    }

    int runEmbedImages(int argc, const char* const* argv) {
      EmbedImagesOptions opts;
      for (int i = 0; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        std::string val;
        if (arg == "--header") {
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
        } else if (arg == "--namespace") {
          if (!consumeValue(argc, argv, i, opts.var_namespace, "--namespace")) {
            return 1;
          }
        } else if (arg == "--max-atlas-size") {
          if (!consumeValue(argc, argv, i, val, "--max-atlas-size")) {
            return 1;
          }
          const int parsed = std::atoi(val.c_str());
          if (parsed <= 0) {
            std::fputs("--max-atlas-size must be a positive integer\n", stderr);
            return 1;
          }
          opts.max_atlas_size = static_cast<uint32_t>(parsed);
        } else if (arg == "--cpp-embed") {
          opts.use_cpp_embed = true;
        } else if (arg == "--strip-names") {
          opts.strip_names = true;
        } else if (arg == "--compress") {
          if (!consumeValue(argc, argv, i, opts.compression, "--compress")) {
            return 1;
          }
        } else if (arg == "--manifest-out") {
          if (!consumeValue(argc, argv, i, val, "--manifest-out")) {
            return 1;
          }
          opts.manifest_out = std::move(val);
        } else if (arg == "-h" || arg == "--help") {
          printUsage();
          return 0;
        } else {
          std::fprintf(stderr, "Unknown option for 'embed images': %s\n", argv[i]);
          return 1;
        }
      }

      if (opts.header_path.empty() || opts.source_path.empty() || opts.include_name.empty() ||
          opts.manifest_path.empty() || opts.var_namespace.empty()) {
        std::fputs("embed images requires --header, --source, --include-name, --manifest, and --namespace\n", stderr);
        return 1;
      }

      std::string err;
      if (!embedImageAtlas(opts, &err)) {
        printError(err);
        return 1;
      }
      return 0;
    }

    int runFontBakeFmts(int argc, const char* const* argv) {
      std::vector<std::string> positional;
      std::vector<std::string> gen_cmd;
      bool in_generate = false;

      for (int i = 0; i < argc; ++i) {
        if (in_generate) {
          gen_cmd.emplace_back(argv[i]);
          continue;
        }
        const std::string_view arg(argv[i]);
        if (arg == "--generate") {
          in_generate = true;
        } else if (arg == "-h" || arg == "--help") {
          printUsage();
          return 0;
        } else {
          positional.emplace_back(arg);
        }
      }

      if (positional.size() != 3u) {
        std::fputs("font bake-fmts requires <atlas.bin> <atlas.json> <out.fmts> [--generate <cmd...>]\n", stderr);
        return 1;
      }

      return runFmtsBakeCommand(positional[0], positional[1], positional[2], gen_cmd);
    }

    int runPack(int argc, const char* const* argv) {
      PackOptions opts;
      for (int i = 0; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        std::string val;
        if (arg == "--out") {
          if (!consumeValue(argc, argv, i, opts.out_path, "--out")) {
            return 1;
          }
        } else if (arg == "--key") {
          if (!consumeValue(argc, argv, i, opts.hmac_key, "--key")) {
            return 1;
          }
        } else if (arg == "--ed25519-key") {
          if (!consumeValue(argc, argv, i, opts.ed25519_key, "--ed25519-key")) {
            return 1;
          }
        } else if (arg == "--compression") {
          if (!consumeValue(argc, argv, i, opts.compression, "--compression")) {
            return 1;
          }
        } else if (arg == "--no-sign") {
          opts.no_sign = true;
        } else if (arg == "--preserve-dirs") {
          opts.preserve_dirs = true;
        } else if (arg == "--verbose") {
          opts.verbose = true;
        } else if (arg == "--exclude") {
          if (!consumeValue(argc, argv, i, val, "--exclude")) {
            return 1;
          }
          opts.excludes.push_back(std::move(val));
        } else if (arg == "--shaders") {
          if (!consumeValue(argc, argv, i, val, "--shaders")) {
            return 1;
          }
          opts.shader_dirs.push_back(std::move(val));
        } else if (arg == "--shader-file") {
          if (!consumeValue(argc, argv, i, val, "--shader-file")) {
            return 1;
          }
          opts.shader_files.push_back(std::move(val));
        } else if (arg == "--fonts") {
          if (!consumeValue(argc, argv, i, val, "--fonts")) {
            return 1;
          }
          opts.font_dirs.push_back(std::move(val));
        } else if (arg == "--font-file") {
          if (!consumeValue(argc, argv, i, val, "--font-file")) {
            return 1;
          }
          opts.font_files.push_back(std::move(val));
        } else if (arg == "--assets") {
          if (!consumeValue(argc, argv, i, val, "--assets")) {
            return 1;
          }
          opts.asset_dirs.push_back(std::move(val));
        } else if (arg == "--file") {
          if (!consumeValue(argc, argv, i, val, "--file")) {
            return 1;
          }
          opts.asset_files.push_back(std::move(val));
        } else if (arg == "--pipelines") {
          if (!consumeValue(argc, argv, i, val, "--pipelines")) {
            return 1;
          }
          opts.pipeline_dirs.push_back(std::move(val));
        } else if (arg == "--pipeline-file") {
          if (!consumeValue(argc, argv, i, val, "--pipeline-file")) {
            return 1;
          }
          opts.pipeline_files.push_back(std::move(val));
        } else if (arg == "-h" || arg == "--help") {
          printUsage();
          return 0;
        } else {
          std::fprintf(stderr, "Unknown option for 'pack': %s\n", argv[i]);
          return 1;
        }
      }

      if (opts.out_path.empty()) {
        std::fputs("pack requires --out <bundle.fpak>\n", stderr);
        return 1;
      }
      return runPackCommand(opts);
    }

  }  // namespace

  int runCompilerCommand(int argc, const char* const* argv) {
    if (argc < 2) {
      printUsage();
      return 1;
    }

    const std::string_view cmd(argv[1]);
    if (cmd == "-h" || cmd == "--help") {
      printUsage();
      return 0;
    }
    if (cmd == "-V" || cmd == "--version") {
      const std::string_view ver = reflet::cli::kCliVersion;
      const std::string_view os = hostOsLabel();
      const std::string_view arch = hostArchLabel();
      std::printf("refletc %.*s (%.*s-%.*s)\n", static_cast<int>(ver.size()), ver.data(), static_cast<int>(os.size()),
                  os.data(), static_cast<int>(arch.size()), arch.data());
      return 0;
    }

    if (cmd == "shader") {
      if (argc < 3) {
        std::fputs("Missing subcommand for 'shader' (expected: lower, gen, embed, compile, build)\n", stderr);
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
      if (sub == "build") {
        return runShaderBuild(argc - 3, argv + 3);
      }
      std::fprintf(stderr, "Unknown 'shader' subcommand: %s\n", argv[2]);
      printUsage();
      return 1;
    }

    if (cmd == "embed") {
      if (argc < 3) {
        std::fputs("Missing subcommand for 'embed' (expected: file, files, fonts, images)\n", stderr);
        printUsage();
        return 1;
      }
      const std::string_view sub(argv[2]);
      if (sub == "file") {
        return runEmbedFile(argc - 3, argv + 3);
      }
      if (sub == "files") {
        return runEmbedRegistry(argc - 3, argv + 3, false);
      }
      if (sub == "fonts") {
        return runEmbedRegistry(argc - 3, argv + 3, true);
      }
      if (sub == "images") {
        return runEmbedImages(argc - 3, argv + 3);
      }
      std::fprintf(stderr, "Unknown 'embed' subcommand: %s\n", argv[2]);
      printUsage();
      return 1;
    }

    if (cmd == "font") {
      if (argc >= 3 && std::string_view(argv[2]) == "bake-fmts") {
        return runFontBakeFmts(argc - 3, argv + 3);
      }
      std::fputs("Expected 'font bake-fmts'\n", stderr);
      printUsage();
      return 1;
    }

    if (cmd == "pack") {
      return runPack(argc - 2, argv + 2);
    }

    std::fprintf(stderr, "Unknown command: %s\n", argv[1]);
    printUsage();
    return 1;
  }

}  // namespace reflet::compiler
