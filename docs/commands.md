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
| `reflet create <name> [opts]` | Scaffold a project with `reflet.toml`, flag-free `reflet.config.cmake`, `reflet.kits.cmake`, `CMakeLists.txt` (`--kit-source local\|submodule\|github`, `--platforms <list>` with aliases `desktop`/`mobile`/`all`, `--org <reverse-dns>`), `CMakePresets.json`, `src/main.cpp`, and only the enabled platform folders (`android/`, `macos/`, `windows/`, `linux/`, `web/`). |
| `reflet platform <list\|add\|remove>` | Inspect enabled platforms, scaffold new platform folders (`android`, `macos`, `windows`, `linux`, `web`, `all`), or remove them (`--delete`) while keeping `reflet.toml` in sync. |
| `reflet config sync [--file] [--out]` | Parse `reflet.toml` using `toml++` and regenerate `reflet.config.cmake` and `reflet.kits.cmake`. |
| `reflet pack --out <file.fpak> [...]` | Pack assets, shaders (`cs_*` auto-typed as compute), `.fmts` fonts, and pipeline blobs (`--compression none\|zstd\|lzma\|auto`, `--key` HMAC, or `--ed25519-key`). |
| `reflet font bake-fmts <bin> <json> <out>` | Convert `msdf-atlas-gen` output to `.fmts` v1; optional `--generate <cmd...>` enforces `-charset` coverage. |
| `reflet assets fetch` | Download pinned track assets from `upstream.json` and maintain `.reflet_assets.lock.json`. |
| `reflet assets strip` | Scan C++ sources for `MaterialIcon::*` and `materialIconFromName("...")`, emit `reflet_used_icons.h`, and subset fonts. |
| `reflet assets pack` | Shorthand wrapper around `reflet pack` supporting `--in <dir> --kind <kind>`. |
| `reflet assets clean --dir <dir>` | Prune stale lockfile-tracked assets no longer listed in `upstream.json`. |
| `reflet kit <list\|update\|add\|remove\|status\|check\|generate\|plan\|verify-map\|history>` | Registry + third-party (`reflet-kit.toml`, git URL, local path) kit management, `[[kits.custom]]` / `reflet.kits.cmake` sync, `--source local\|submodule\|git\|github`, `--ref`/`--id`/`--target`, removal (`--delete`), header generation (`--check`), native sync plans (`--json`), and upstream parity (`reflet upstream` alias). |
| `reflet release create` | Snapshot a base `.fpak` bundle and write `release.json` with SHA-256, optional Ed25519 signature (`--ed25519-key`), and contract metadata. |
| `reflet release publish` | Publish a base release to `reflet-ota-server` (`--server`, `--token` or `$REFLET_OTA_TOKEN`, `--app-id`, `--app-name`, `--channel`, `--version`, `--platform`, `--arch`, `--file`, `--ed25519-pub`) and/or GitHub Releases (`--github-release owner/repo --tag <tag>`). |
| `reflet patch <keygen\|create\|inspect\|verify>` | Generate Ed25519 keypairs, author Zstd/LZMA binary-delta `.rpatch` overlays (`--compression auto\|zstd\|lzma\|none`, `--no-delta`) with tombstones and `OtaContractDescriptor`, inspect TOCs (`[DELTA-ZSTD]`, `[DELTA-LZMA]`, `[ZSTD]`, `[LZMA]`, `[RAW]`, `[TOMBSTONE]`), and verify integrity/decoding/signatures/policy (`--base`, `--ed25519-key`, `--ed25519-pub`). |
| `reflet patch publish` | Publish a `.rpatch` bundle to `reflet-ota-server`, GitHub Releases (`--github-release owner/repo --tag <tag>`), or a static CDN directory (`--static-out <dir>` generating `manifest.json` + Ed25519 `manifest.json.sig` with `--ed25519-key`), plus version policy (`--min-supported-version`, `--force-update-url`). |
| `reflet patch rollout` | Update rollout percentage (`--server`, `--token`, `--id`, `--pct <0-100>`). |
| `reflet patch rollback` | Roll back a published patch on `reflet-ota-server` (`--server`, `--token`, `--id`) or inside a static CDN manifest (`--static-rollback --static-out <dir> --version <v> --platform <p> --arch <a> --patch-number <n> [--ed25519-key <seed>]`). |
| `reflet diff` | Create a signed binary-delta `.fpatch` between two files or directories (`--base`, `--new`, `--out`, `--version`, `--base-version`, `--compression auto\|zstd\|lzma\|none`, `--no-delta`, `--ed25519-key`, `--key`). |
| `reflet apply` | Idempotently verify signature/hashes and atomically apply a `.fpatch` to a file or directory (`--patch`, `--target`, `--ed25519-pub`, `--key`, `--backup-dir`, `--dry-run`) with skip detection (`skipped=<N>`), full rollback on error, and POSIX `+x` preservation. |
| `reflet build [--preset] [--platform] [--strip] [--pack]` | Sync `reflet.config.cmake` and `reflet.kits.cmake`, optionally strip/pack assets, and build for `host\|linux\|windows\|macos\|android\|web`. |
| `reflet run [--preset] [--strip] [--pack] [-- <args>]` | Build if needed and launch the built project executable, forwarding trailing arguments. |
