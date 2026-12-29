# reflet-cli

[![CI](https://github.com/reflet-cpp/reflet-cli/actions/workflows/ci.yml/badge.svg)](https://github.com/reflet-cpp/reflet-cli/actions/workflows/ci.yml) [![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/reflet-cpp/reflet-cli/badge)](https://scorecard.dev/viewer/?uri=github.com/reflet-cpp/reflet-cli) [![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)

Cross-platform C++23 CLI for creating, configuring, packaging, subsetting, and OTA-patching **Reflet** applications on Linux, Windows, and macOS.

## Commands

```bash
reflet doctor [-v] [--json]
reflet setup [--tool hb-subset|shaderc|msdf-atlas-gen|all] [--check]
reflet create my-app --template material --platforms android,linux,macos,windows,web --org dev.reflet --ota
reflet platform <list|add|remove>
reflet config sync [--file reflet.toml] [--out reflet.config.cmake]
reflet pack --out app.fpak --assets assets --compression zstd --ed25519-key ota_ed25519.key
reflet font bake-fmts atlas.bin atlas.json font.fmts [--generate ...]
reflet assets <fetch|strip|pack|clean>
reflet kit <list|update|add|remove|status|check|generate|plan|verify-map|history>
reflet release <create|publish>
reflet patch <keygen|create|inspect|verify|publish|rollout|rollback>
reflet diff --base v1 --new v2 --out update.fpatch --ed25519-key ota_ed25519.key
reflet apply --patch update.fpatch --target app --ed25519-pub ota_ed25519.pub
reflet build [--preset release] [--strip] [--pack]
reflet run [--preset release] [-- <app-args>]
```

## Quick start

```bash
git clone --recursive https://github.com/reflet-cpp/reflet-cli.git
cd reflet-cli
cmake --preset release
cmake --build --preset release --parallel
ctest --preset release --output-on-failure
```

Output binary: `build/release/bin/reflet` (`reflet.exe` on Windows).

### Lite build (`reflet-tool`)

For shader lowering, codegen, and cache compilation with zero external dependencies (no submodules, OpenSSL, zstd, or lzma required), build only `reflet-tool` with `-DREFLET_CLI_LITE_ONLY=ON`:

```bash
git clone https://github.com/reflet-cpp/reflet-cli.git
cd reflet-cli
cmake --preset lite-release
cmake --build --preset lite-release --parallel
ctest --preset lite-release --output-on-failure
```

Platform presets: `lite-release` (Linux/POSIX), `lite-windows-msvc` (Windows MSVC), and `lite-macos-arm64` (macOS arm64). Output binary: `build/lite-release/bin/reflet-tool` (`reflet-tool.exe` on Windows).

Prebuilt release archives ship both the full `reflet` CLI and the zero-dependency `reflet-tool` binary for `linux-x64`, `linux-arm64`, `windows-x64`, and `macos-arm64`.

## Documentation

- [docs/commands.md](docs/commands.md) — command reference and flags
- [docs/architecture.md](docs/architecture.md) — modules, discovery order, and submodules
- [docs/ota-and-packaging.md](docs/ota-and-packaging.md) — `.fpak`, `.rpatch`, and Ed25519 signing

## License

Apache License 2.0. See [LICENSE](LICENSE).
