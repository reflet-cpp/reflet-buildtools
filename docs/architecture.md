# Architecture

`reflet-cli` is a C++23 CLI organized into focused modules inside `reflet_cli_base`:

```text
src/
  main.cpp                  CLI11 command tree and option wiring
  base/
    version.h               kCliVersion ("1.0.0")
    cli_context.{h,cpp}     Reflet root discovery and toml++ loader
    hex.{h,cpp}             Hex encoding/decoding, key loading, OS CSPRNG
  ota/
    patch_format.{h,cpp}    .rpatch helpers on shared ota_wire.h and fpak
  platform/
    process.{h,cpp}         CreateProcessW / fork+execvp+poll process runner
    paths.{h,cpp}           OS cache/config directories and executable lookup
    terminal.{h,cpp}        Win32 VT + ANSI colors and status badges
  github/
    auth.{h,cpp}            Token cascade (env -> gh -> git credential) and redaction
    kit_manifest.{h,cpp}    reflet-kit.toml loader, CMake inference, [[kits.custom]] & reflet.kits.cmake sync
    publish_client.{h,cpp}  reflet-ota-server HTTP & GitHub Releases publishing client (curl / gh)
    registry.{h,cpp}        Dynamic kits.json registry loader, updater, and kit resolver
    upstream.{h,cpp}        upstream.json Schema v2 status, verify-map, generate, plan, fetch, clean
  assets/
    fmts_baker.{h,cpp}      MTSDF .bin + .json to .fmts v1 serializer
    icon_scanner.{h,cpp}    MaterialIcon scanner and reflet_used_icons.h emitter
    subsetter.{h,cpp}       hb-subset / pyftsubset wrapper
  commands/                 One module per top-level CLI command
```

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

## Submodules (`third_party/`)

- `fpak` (`reflet-cpp/fpak`) — `.fpak` v1 reader, builder, Zstd/LZMA compression & binary delta codec, CRC-32, FNV-1a 64, SHA-256/HMAC, and RFC 8032 Ed25519 (OpenSSL 3 EVP)
- `fmts` (`reflet-cpp/fmts`) — `.fmts` v1 MTSDF font atlas reader and writer
- `reflet-ota` (`reflet-cpp/reflet-ota`) — shared `ota_wire.h` metadata and ABI contract definitions
- `cli11` (`CLIUtils/CLI11` `v2.4.2`, BSD-3-Clause) — command-line parser
- `nlohmann_json` (`nlohmann/json` `v3.11.3`, MIT) — JSON parser and serializer
- `tomlplusplus` (`marzer/tomlplusplus` `v3.4.0`, MIT) — TOML parser
