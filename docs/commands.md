# Command Reference

Global options:
- `--reflet-root <path>` — explicitly point to a Reflet engine checkout
- `-v, --verbose` — enable verbose logging
- `-V, --version` — print version and host target (`reflet 1.0.0 (<os>-<arch>)`)
- `-h, --help` — auto-generated CLI11 help on any command or subcommand

| Command | Purpose |
| --- | --- |
| `reflet doctor [-v] [--json]` | Grouped diagnostics for toolchain, Android SDK/NDK, GPU, shaders/assets, and GitHub auth. |
| `reflet setup [--tool <t>] [--check]` | Verify companion tools (`hb-subset`, `shaderc`, `msdf-atlas-gen`, `all`), download missing binaries from `reflet-cpp/reflet` releases into cache dir (read-only with `--check`), and print OS install hints. |
| `reflet create <name> [opts]` | Scaffold a project with `reflet.toml`, flag-free `reflet.config.cmake`, `CMakeLists.txt` (`--kit-source local\|submodule\|github`), `CMakePresets.json`, and `src/main.cpp`. |
| `reflet config sync [--file] [--out]` | Parse `reflet.toml` using `toml++` and regenerate `reflet.config.cmake`. |
| `reflet pack --out <file.fpak> [...]` | Pack assets, shaders (`cs_*` auto-typed as compute), `.fmts` fonts, and pipeline blobs (`--key` HMAC or `--ed25519-key`). |
| `reflet font bake-fmts <bin> <json> <out>` | Convert `msdf-atlas-gen` output to `.fmts` v1; optional `--generate <cmd...>` enforces `-charset` coverage. |
| `reflet assets fetch` | Download pinned track assets from `upstream.json` and maintain `.reflet_assets.lock.json`. |
| `reflet assets strip` | Scan C++ sources for `MaterialIcon::*` and `materialIconFromName("...")`, emit `reflet_used_icons.h`, and subset fonts. |
| `reflet assets pack` | Shorthand wrapper around `reflet pack` supporting `--in <dir> --kind <kind>`. |
| `reflet assets clean --dir <dir>` | Prune stale lockfile-tracked assets no longer listed in `upstream.json`. |
| `reflet kit <list\|update\|add\|status\|check\|generate\|plan\|verify-map\|history>` | Dynamic registry listing/updates, `--source submodule` git submodule wiring, header generation (`--check`), native sync plans (`--json`), and upstream parity (`reflet upstream` alias). |
| `reflet release create` | Snapshot a base `.fpak` bundle and write `release.json` with SHA-256, optional Ed25519 signature (`--ed25519-key`), and contract metadata. |
| `reflet patch <keygen\|create\|inspect\|verify>` | Generate Ed25519 keypairs, author delta `.rpatch` overlays with tombstones and `OtaContractDescriptor`, inspect TOCs, and verify integrity/signatures/policy (`--ed25519-key`, `--ed25519-pub`). |
| `reflet build [--preset] [--strip] [--pack]` | Sync `reflet.config.cmake`, optionally strip/pack assets, then configure & build via CMake. |
