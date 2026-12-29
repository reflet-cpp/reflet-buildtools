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

Build `refletc` alone without CLI dependencies (`toml++`, `CLI11`, `PlatformFolders`, or the vendored `ota_wire.h` contract) using `-DREFLET_BUILD_COMPILER_ONLY=ON` or the `compiler-release` preset:

```bash
cmake --preset compiler-release
cmake --build --preset compiler-release --parallel
ctest --preset compiler-release --output-on-failure
```

Output binary: `build/compiler-release/bin/refletc` (`.exe` on Windows). Matching presets exist for Windows (`compiler-windows-msvc`, `windows-msvc`) and macOS (`compiler-macos-arm64`, `compiler-macos-x64`, `macos-arm64`, `macos-x64`).

## Android runtime & Gradle plugin

The Android platform integration ships from `android/` and publishes to Maven Central under `io.github.reflet-cpp`:

- **`android/runtime`** — `io.github.reflet-cpp:reflet-android` (Kotlin AAR containing `RefletActivity` and platform bridges, bundling `consumer-rules.pro`).
- **`android/gradle-plugin`** — `io.github.reflet-cpp:reflet-gradle-plugin` and plugin marker `io.github.reflet-cpp.android` (pure Java 17 Gradle plugin integrating KeepSync post-link JNI/R8 pruning and hermetic cache wiring).

## Project tooling & hermetic cache

`reflet` supports schema migrations (`reflet migrate`), companion tool and project upgrades (`reflet upgrade`), declarative dependency locking (`[[dependencies]]` and `reflet.lock`), and project-local hermetic tool storage via `--local-cache` or `[toolchain] storage = "project"`.

## Supported platforms

- **Linux** — `x86_64`, `arm64`
- **Windows** — `x86_64` (MSVC)
- **macOS** — `arm64`, `x86_64`

Prebuilt release archives ship both `reflet` and `refletc` for these targets with SHA-256 checksums.

## Documentation

See the [docs index](docs/README.md) for all guides.

- **Start & reference:** [projects & platforms](docs/projects-and-platforms.md), [commands](docs/commands.md), and [architecture](docs/architecture.md).
- **Fonts & assets:** [fonts](docs/fonts.md) and [assets & icons](docs/assets-and-icons.md).
- **Kits, shaders & schemas:** [kits & registry](docs/kits-and-registry.md), [shaders & compiler](docs/shaders-and-compiler.md), and [schemas](docs/schemas.md).
- **Distribution:** [OTA & packaging](docs/ota-and-packaging.md).

## License

Reflet Buildtools is licensed under the [Apache License 2.0](LICENSE). Vendored and resolved dependencies under `third_party/` keep their respective licenses.
