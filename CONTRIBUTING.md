# Contributing to reflet-buildtools

Thank you for contributing to Reflet's developer toolchain (`reflet` CLI, `refletc` compiler, Android runtime AAR, and Gradle plugin).

## Development Setup

- Build compiler only: `cmake --preset compiler-release && cmake --build --preset compiler-release --parallel`
- Build full CLI + tests: `cmake --preset release && cmake --build --preset release --parallel`
- Run tests: `ctest --preset release --output-on-failure`
- Build Android runtime & Gradle plugin: run `gradle publishToMavenLocal packageCentralBundle --no-daemon` inside `android/runtime/` and `android/gradle-plugin/`.

## Guidelines

- Format C++ changes with `.clang-format` (Chromium style, 2 spaces, `NamespaceIndentation: All`).
- Use [Conventional Commits](https://www.conventionalcommits.org/) for commit messages.
- Keep GitHub Actions workflows pinned to full 40-character commit SHAs with minimal top-level `permissions: {}`.
- See [SECURITY.md](SECURITY.md) for reporting vulnerabilities.
