# reflet-cli

[![CI](https://github.com/reflet-cpp/reflet-cli/actions/workflows/ci.yml/badge.svg)](https://github.com/reflet-cpp/reflet-cli/actions/workflows/ci.yml) [![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/reflet-cpp/reflet-cli/badge)](https://scorecard.dev/viewer/?uri=github.com/reflet-cpp/reflet-cli) [![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)

Standalone C++23 toolchain for creating, configuring, packaging, subsetting, and OTA-patching **Reflet** applications. Zero Python required, zero GPU/bgfx dependencies, and cross-platform (Linux, Windows, macOS).

## Architecture

- Shared pure format libraries (4-tier cascade: explicit override → `third_party/<name>` submodule → sibling `../<name>` → `find_package` / `FetchContent` from `REFLET_GIT_ORG=reflet-cpp`):
  - `fpak::fpak` (`Header` 64B, `Entry` 24B, FNV-1a 64-bit, IEEE CRC-32, FIPS 180-4 SHA-256, HMAC-SHA256, and RFC 8032 Ed25519)
  - `fmts::fmts` (`Header` 40B, `GlyphMetric` 40B, `.fmts` v1 MTSDF font atlas format)
- Single-source-of-truth OTA wire contract consumed directly from `reflet-ota` (`reflet_kits/ota/ota_wire.h`, `Reflet::Kit::OtaWire`)
- Dynamic kit catalog loaded from `reflet-registry` (`kits.json` Schema v1) — zero hardcoded kit list
- Vendored single-header libraries in `third_party/`:
  - [`nlohmann/json`](https://github.com/nlohmann/json) `v3.11.3` (MIT)
  - [`marzer/tomlplusplus`](https://github.com/marzer/tomlplusplus) `v3.4.0` (MIT)
  - [`CLIUtils/CLI11`](https://github.com/CLIUtils/CLI11) `v2.4.2` (BSD-3-Clause)

## Quick Build

```bash
cmake --preset release
cmake --build --preset release --parallel
ctest --preset release --output-on-failure
```

Output binary: `build/release/bin/reflet` (or `reflet.exe` on Windows).

## Common Commands

```bash
reflet doctor [-v] [--json]
reflet setup [--tool hb-subset|shaderc|msdf-atlas-gen|all] [--check]
reflet create my-app --template material --kit-source submodule|github|local --ota --strip-fonts
reflet config sync [--file reflet.toml] [--out reflet.config.cmake]
reflet pack --out app.fpak --assets assets --ed25519-key ota_ed25519.key
reflet font bake-fmts atlas.bin atlas.json font.fmts [--generate ...]
reflet assets <fetch|strip|pack|clean>
reflet kit <list|update|add|status|check|generate|plan|verify-map|history>
reflet release create --version 1.0.0 --base-fpak base.fpak --ed25519-key ota_ed25519.key
reflet patch <keygen|create|inspect|verify>
reflet build [--preset release] [--strip] [--pack]
```

## Documentation

- [docs/architecture.md](docs/architecture.md)
- [docs/commands.md](docs/commands.md)
- [docs/ota-and-packaging.md](docs/ota-and-packaging.md)

## License

Apache License 2.0 — see [LICENSE](LICENSE).
