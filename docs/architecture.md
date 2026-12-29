# Architecture

`reflet-buildtools` builds two C++23 executables sharing one static compiler library:

- `refletc` (`compiler/main.cpp` + `refletc_base`) — build-time compiler for shaders, asset embedding, `.fmts` baking, and `.fpak` packing. Can be built standalone with `-DREFLET_BUILD_COMPILER_ONLY=ON`.
- `reflet` (`cli/main.cpp` + `reflet_cli_base`) — developer CLI linking `refletc_base` directly without duplicating compiler logic.

```text
bin/                      Prebuilt companion host binaries
  shaderc/{linux,macos,win32}/        bgfx shaderc
  msdf-atlas-gen/{linux,win32}/       Offline MTSDF atlas generator

schemas/                  JSON Schema Draft 2020-12 definitions (embedded via cmake/EmbedSchemas.cmake)
  reflet.toml.schema.json
  reflet-kit.toml.schema.json
  upstream.schema.json
  shader-build-manifest.schema.json
  assets-manifest.schema.json
  assets-lock.schema.json
  font-source.schema.json
  release.schema.json
  cdn-manifest.schema.json
  fpatch-manifest.schema.json

cmake/
  EmbedTemplates.cmake    Pure CMake embedder for resources/templates/**/*.inja
  EmbedSchemas.cmake      Pure CMake embedder and constant generator for schemas/*.schema.json

compiler/                 refletc_base + refletc executable
  main.cpp                Standalone refletc entry point
  driver/
    compiler_cli.{h,cpp}  CLI dispatcher for shader, embed, font bake-fmts, and pack
    process_runner.{h,cpp} Subprocess execution helper for shaderc and generators
  shader/
    shader_block_parser.{h,cpp}  Shader stage and block parser
    shader_lowerer.{h,cpp}       Shader source lowering
    shader_codegen.{h,cpp}       C++ header/source emitter for shaders
    shader_cache_compiler.{h,cpp} shaderc invocation and content-addressed caching
    shader_batch_builder.{h,cpp} Parallel manifest build with depfile and LZ4 output
  embed/
    file_embedder.{h,cpp}        Single and batched binary file embedding
    font_embedder.{h,cpp}        Font list embedding (raw or LZ4 sidecars)
    image_dimensions.{h,cpp}     Image header dimension reader
    image_atlas_embedder.{h,cpp} Image atlas packing and embedding
    stb_impl.cpp                 stb implementation unit
  font/
    fmts_baker.{h,cpp}           MTSDF .bin + .json to .fmts v1 serializer
  pack/
    fpak_packer.{h,cpp}          .fpak builder wrapper (none/lz4/zstd/lzma/auto, HMAC/Ed25519)
  util/
    fs_util.{h,cpp}              File I/O and path utilities
    hex.{h,cpp}                  Hex encoding/decoding, key loading, OS CSPRNG
    schema_registry.{h,cpp}      Embedded schemas and build-time schema constants
    sha256.{h,cpp}               SHA-256 helper
    template_render.{h,cpp}      Inja renderer for embedded resources/templates/compiler/*.inja

cli/                      reflet_cli_base + reflet executable
  main.cpp                CLI11 command tree and option wiring
  base/
    version.h             kCliVersion ("1.0.1")
    cli_context.{h,cpp}   Reflet root discovery and toml++ loader
  ota/
    patch_format.{h,cpp}  .rpatch helpers on shared ota_wire.h and fpak
  platform/
    http_server.{h,cpp}   Local HTTP server helper
    paths.{h,cpp}         OS cache/config directories and executable lookup
    process.{h,cpp}       CreateProcessW / fork+execvp+poll process runner
    terminal.{h,cpp}      Win32 VT + ANSI colors and status badges
  templates/
    scaffold_guard.{h,cpp} Safe file write/update guard for scaffolded projects
    template_engine.{h,cpp} Template loader with override cascade
  github/
    auth/auth.{h,cpp}             Token cascade (env -> gh -> git credential) and redaction
    registry/kit_manifest.{h,cpp} reflet-kit.toml loader, CMake inference, reflet.kits.cmake sync
    registry/registry.{h,cpp}     Dynamic kits.json registry loader, updater, and resolver
    release/publish_client.{h,cpp} reflet-ota-server HTTP and GitHub Releases client
    release/toolchain_versions.{h,cpp} Pinned companion tool version metadata
    release/upstream.{h,cpp}      upstream.json Schema v2 status, verify-map, generate, fetch, clean
  assets/
    fonts/font_registry.{h,cpp}   Fontsource, Bunny, Google, and custom JSON font registry client
    fonts/subsetter.{h,cpp}       hb-subset / pyftsubset wrapper
    icons/icon_generator.{h,cpp}  Cross-platform app icon generator from a master PNG
    icons/icon_scanner.{h,cpp}    MaterialIcon scanner and reflet_used_icons.h emitter
  commands/                       One module per top-level CLI command group (incl. env/schema_command.{h,cpp})
```

## Templates (`resources/templates/`)

All `.inja` templates live under `resources/templates/`:

- `resources/templates/compiler/` — embedded at build time into `embedded_compiler_templates.h` for `refletc` (`embed_file`, `embed_files`, `embed_fonts`, `embed_images`).
- `resources/templates/apps/`, `common/`, `platforms/` — embedded into `embedded_templates.h` for `reflet`.

At runtime, `loadTemplateSource` checks sources in this order:
1. `$REFLET_TEMPLATES_DIR`
2. `<config>/reflet/templates`
3. Adjacent repository directories relative to the executable (`resources/templates`, `templates`, and `share/reflet/templates`, walking up to three parent directories)
4. Compiled-in embedded bundle

## Discovery order

Engine root resolution:
1. `--reflet-root <path>`
2. `$REFLET_ROOT`
3. Upward walk from the current working directory
4. Sibling directory scan matching a Reflet checkout (preferring `reflet`)
5. Upward walk / sibling scan from the executable path

Kit registry (`kits.json`) resolution:
1. `$REFLET_REGISTRY_FILE`
2. `<cache>/registry/kits.json` (populated by `reflet kit update`)
3. Sibling `../reflet-registry/kits.json`

External kits resolve from `kits/<id>` (submodule), sibling `../<sibling_dir>`, or in-tree `<reflet_root>/reflet_kits/<id>`. Unofficial/third-party kits declared in `[[kits.custom]]` (added from a local path or git URL via `reflet kit add`, reading `reflet-kit.toml` or inferring from `CMakeLists.txt`) are emitted into `reflet.kits.cmake` (`REFLET_EXTRA_KITS` and `INTERFACE` target `reflet_project_kits`).

## Dependencies (`third_party/`)

- `fpak` (`WeekAhrin/fpak`) — `.fpak` v1 reader, builder, LZ4/Zstd/LZMA compression and binary delta codec, CRC-32, FNV-1a 64, SHA-256/HMAC, and RFC 8032 Ed25519
- `fmts` (`WeekAhrin/fmts`) — `.fmts` v1 MTSDF font atlas reader and writer
- `reflet_ota_wire` (vendored header, CLI only) — shared `ota_wire.h` metadata and ABI contract definitions (optional override via `REFLET_OTA_DIR`, sibling `../reflet-ota`, or `Reflet::Kit::OtaWire`)
- `cli11` (`CLIUtils/CLI11` `v2.4.2`, BSD-3-Clause, CLI only) — command-line parser
- `inja` (MIT) — template engine used by both `refletc` and `reflet`
- `nlohmann_json` (`nlohmann/json` `v3.11.3`, MIT) — JSON parser and serializer
- `platform_folders` (`sago007/PlatformFolders`, MIT, CLI only) — standard OS cache/config directories
- `stb` (public domain / MIT) — image decoding for atlas embedding and icon generation
- `tomlplusplus` (`marzer/tomlplusplus` `v3.4.0`, MIT, CLI only) — TOML parser
