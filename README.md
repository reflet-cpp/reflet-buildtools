<p align="right">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/reflet-buildtools-wordmark-dark.svg" />
    <img align="left" src="docs/assets/reflet-buildtools-wordmark-light.svg" width="290" height="44" alt="Reflet Buildtools" />
  </picture>
  <br />
  English, <a href="README.ru.md">Русский</a>
</p>

<br clear="both" />

<div align="right">

[![CI](https://github.com/reflet-cpp/reflet-buildtools/actions/workflows/ci.yml/badge.svg)](https://github.com/reflet-cpp/reflet-buildtools/actions/workflows/ci.yml)
[![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/reflet-cpp/reflet-buildtools/badge)](https://scorecard.dev/viewer/?uri=github.com/reflet-cpp/reflet-buildtools)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-blue.svg)](https://en.cppreference.com/w/cpp/23)
[![CMake](https://img.shields.io/badge/CMake-3.25%2B-064F8C?logo=cmake)](https://cmake.org/)
[![Platforms](https://img.shields.io/badge/Platforms-Linux%20%7C%20Windows%20%7C%20macOS-lightgrey.svg)](#supported-platforms)
[![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)

</div>

**Reflet Buildtools** ships two cross-platform C++23 executables for **Reflet** applications: `reflet`, the developer CLI for scaffolding, font and asset management, kit sync, builds, and OTA patching; and `refletc`, the build-time compiler for shader lowering and batching, binary/font/image embedding, `.fmts` baking, and `.fpak` packaging. Both share the same compiler library with no duplicated logic.

## Quick start

Build and test both `reflet` and `refletc` with the `release` preset:

```bash
git clone --recursive https://github.com/reflet-cpp/reflet-buildtools.git
cd reflet-buildtools

cmake --preset release
cmake --build --preset release --parallel
ctest --preset release --output-on-failure
```

Output binaries: `build/release/bin/reflet` and `build/release/bin/refletc` (`.exe` on Windows).

### Compiler-only build (`refletc`)

Build `refletc` alone without CLI dependencies (`toml++`, `CLI11`, `reflet-ota`, or `PlatformFolders`) using `-DREFLET_BUILD_COMPILER_ONLY=ON` or the `compiler-release` preset:

```bash
cmake --preset compiler-release
cmake --build --preset compiler-release --parallel
ctest --preset compiler-release --output-on-failure
```

Output binary: `build/compiler-release/bin/refletc` (`.exe` on Windows). Matching presets exist for Windows (`compiler-windows-msvc`, `windows-msvc`) and macOS (`compiler-macos-arm64`, `compiler-macos-x64`, `macos-arm64`, `macos-x64`).

## Supported platforms

- **Linux** — `x86_64`, `arm64`
- **Windows** — `x86_64` (MSVC)
- **macOS** — `arm64`, `x86_64`

Prebuilt release archives ship both `reflet` and `refletc` for these targets with SHA-256 checksums.

## Documentation

| Document | Description |
| --- | --- |
| [Docs index](docs/README.md) | Overview of all task guides and references. |
| [Projects and platforms](docs/projects-and-platforms.md) | Environment setup (`doctor`/`setup`), `reflet create`, `reflet.toml`, platforms, `build`, and `run`. |
| [Fonts](docs/fonts.md) | Search and download fonts, custom JSON sources, subsetting, and offline `.fmts` baking. |
| [Assets and icons](docs/assets-and-icons.md) | Upstream asset fetch, lockfiles, icon stripping, cross-platform app icons, and `.fpak` packing. |
| [Kits and registry](docs/kits-and-registry.md) | Connect official and custom kits via `reflet kit add` or CMake, plus upstream tracking. |
| [Shaders and compiler](docs/shaders-and-compiler.md) | `refletc` shader/embed pipeline, `bin/` tool binaries, and CMake integration. |
| [Schemas](docs/schemas.md) | JSON Schemas in `schemas/`, `#:schema` editor setup, and `reflet schema`. |
| [OTA and packaging](docs/ota-and-packaging.md) | `.fpak` bundles, LZ4/Zstd/LZMA compression, `.rpatch` overlays, and Ed25519 signing. |
| [Commands](docs/commands.md) | Full reference of `reflet` and `refletc` subcommands and flags. |
| [Architecture](docs/architecture.md) | Module layout (`compiler/`, `cli/`, `bin/`, `schemas/`, `resources/templates/`) and dependencies. |

## License

Reflet Buildtools is licensed under the [Apache License 2.0](LICENSE). Vendored and resolved dependencies under `third_party/` keep their respective licenses.
