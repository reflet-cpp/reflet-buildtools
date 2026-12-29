# Command reference

`reflet-buildtools` provides two binaries: `reflet` (developer CLI) and `refletc` (build-time compiler). For task-focused guides, see [docs/README.md](README.md).

## `refletc` (build-time compiler)

Built in both `release` and `compiler-release` (`-DREFLET_BUILD_COMPILER_ONLY=ON`) presets.

| Command | Purpose |
| --- | --- |
| `refletc --version` | Print compiler version and host target. |
| `refletc shader lower --input <sc> --output <out> [--stage <vs\|fs\|cs>] [-I <dir>...]` | Lower shader source to backend-ready shader code. |
| `refletc shader gen --header <h> --source <cpp> --include-name <inc> --manifest <txt> --sources <txt> --namespace <ns> [--strip-prefix <p>] [--legacy-namespace <ns>] [--cpp-embed] [-I <dir>...]` | Generate C++ shader registration header and source from manifest and shader lists. |
| `refletc shader embed --input <bin> --output <cpp> --namespace <ns>` | Embed a compiled shader binary into a C++ translation unit. |
| `refletc shader compile --shaderc <exe> --input <sc> --output <bin> [--cache-dir <dir>] [--varying-def <file>] [--shaderc-hash <hex>] [--preprocess] [--auto-lower --stage <vs\|fs\|cs>] [-I <dir>...] -- <shaderc args...>` | Compile a single shader through `shaderc` with content-addressed caching. |
| `refletc shader build --manifest <json> [--depfile <out.d>] [--jobs <N>] [--compact] [--verbose]` | Build a shader manifest in parallel with depfile emission and optional LZ4 output. |
| `refletc embed file --input <file> --output <cpp> --namespace <ns> [--var-name <name>] [--strip-names] [--compress <none\|lz4>]` | Embed one binary file as C++ data (optional LZ4 compression). |
| `refletc embed files --header <h> --source <cpp> --include-name <inc> --file-list <txt> --namespace <ns> [--cpp-embed] [--strip-names] [--compress <none\|lz4>] [--manifest-out <json>]` | Embed a list of arbitrary files with optional LZ4 sidecars and JSON manifest output. |
| `refletc embed fonts --header <h> --source <cpp> --include-name <inc> --file-list <txt> --namespace <ns> [--cpp-embed] [--strip-names] [--compress <none\|lz4>] [--manifest-out <json>]` | Embed a list of font files with optional LZ4 sidecars and JSON manifest output. |
| `refletc embed images --header <h> --source <cpp> --include-name <inc> --manifest <txt> --namespace <ns> [--max-atlas-size <N>] [--cpp-embed] [--strip-names] [--compress <none\|lz4>] [--manifest-out <json>]` | Pack and embed images into atlases with optional LZ4 sidecars and JSON manifest output. |
| `refletc font bake-fmts <atlas.bin> <atlas.json> <out.fmts> [--generate <cmd...>]` | Convert `msdf-atlas-gen` output to `.fmts` v1; optional `--generate <cmd...>` enforces `-charset` coverage. |
| `refletc pack --out <bundle.fpak> [--key <hmac>] [--ed25519-key <key>] [--compression <none\|lz4\|zstd\|lzma\|auto>] [--no-sign] [--preserve-dirs] [--verbose] [--exclude <glob>...] [--shaders <dir>...] [--shader-file <f>...] [--fonts <dir>...] [--font-file <f>...] [--assets <dir>...] [--file <f>...] [--pipelines <dir>...] [--pipeline-file <f>...]` | Pack shaders, fonts, assets, and pipelines into a `.fpak` bundle. |

## `reflet` (developer CLI)

Global options:
- `--reflet-root <path>` — explicitly point to a Reflet engine checkout
- `-v, --verbose` — enable verbose logging
- `-V, --version` — print version and host target (`reflet 1.0.0 (<os>-<arch>)`)
- `-h, --help` — auto-generated CLI11 help on any command or subcommand

| Command | Purpose |
| --- | --- |
| `reflet doctor [-v] [--json]` | Grouped diagnostics for toolchain, Android SDK/NDK, GPU, shaders/assets, and GitHub auth. |
| `reflet setup [--tool <t>] [--check]` | Verify companion tools (`hb-subset`, `shaderc`, `msdf-atlas-gen`, `all`), download missing binaries into the cache dir (read-only with `--check`), and print OS install hints. |
| `reflet schema <list\|print> [name] [--json]` | List or print embedded JSON Schemas from `schemas/*.schema.json`. See [Schemas](schemas.md). |
| `reflet create <name> [opts]` | Scaffold a project with `reflet.toml`, flag-free `reflet.config.cmake`, `reflet.kits.cmake`, `CMakeLists.txt` (`--kit-source local\|submodule\|github`, `--platforms <list>` with aliases `desktop`/`mobile`/`all`, `--org <reverse-dns>`), `CMakePresets.json`, `app/main.cpp`, default Reflet app icons, and only the enabled platform folders (`android/`, `macos/`, `windows/`, `linux/`, `web/`). |
| `reflet platform <list\|add\|remove>` | Inspect enabled platforms, scaffold new platform folders (`android`, `macos`, `windows`, `linux`, `web`, `all`), or remove them (`--delete`) while keeping `reflet.toml` in sync. |
| `reflet config sync [--file] [--out]` | Parse `reflet.toml` using `toml++` and regenerate `reflet.config.cmake` and `reflet.kits.cmake`. |
| `reflet pack --out <file.fpak> [...]` | Pack assets, shaders (`cs_*` auto-typed as compute), `.fmts` fonts, and pipeline blobs (`--compression none\|lz4\|zstd\|lzma\|auto`, `--key` HMAC, or `--ed25519-key`). Delegates to `refletc_base`. |
| `reflet font search <query> [--source all\|fontsource\|bunny\|google\|<custom>] [--subset <name>] [--limit <N>] [--file <toml>]` | Search font families across Fontsource, Bunny, Google, and custom JSON font sources. |
| `reflet font add <family_or_url> [--weights <list>] [--italic] [--subsets <list>] [--source <p>] [--default] [--out <dir>] [--file <toml>]` | Download and install a font family or direct `.ttf`/`.otf`/`.woff2` URL into the project. |
| `reflet font list [--file <toml>]` | List fonts configured in `reflet.toml`. |
| `reflet font remove <family> [--delete-files] [--file <toml>]` | Remove a font family from `reflet.toml` (and optionally delete installed files). |
| `reflet font default <family> [--file <toml>]` | Set `[fonts].default` in `reflet.toml`. |
| `reflet font sync [--out <dir>] [--file <toml>]` | Install fonts declared in `reflet.toml` (or fetch Lato when none are declared). |
| `reflet font sources <list\|add\|remove>` | Manage custom JSON font registry sources (`add <name> <url>`, `remove <name>`, `list [--file <toml>]`). |
| `reflet font bake-fmts <bin> <json> <out> [--generate <cmd...>]` | Convert `msdf-atlas-gen` output to `.fmts` v1; delegates to `refletc_base`. |
| `reflet assets fetch` | Download pinned track assets from `upstream.json` and maintain `.reflet_assets.lock.json`. |
| `reflet assets strip` | Scan C++ sources for `MaterialIcon::*` and `materialIconFromName("...")`, emit `reflet_used_icons.h`, and subset fonts. |
| `reflet assets pack` | Shorthand wrapper around `reflet pack` supporting `--in <dir> --kind <kind>` and `--compression none\|lz4\|zstd\|lzma\|auto`. |
| `reflet assets clean --dir <dir>` | Prune stale lockfile-tracked assets no longer listed in `upstream.json`. |
| `reflet assets icons` / `reflet icons generate` | Generate cross-platform app icons from `.svg`, `.png`, `.jpg`, or the built-in default Mid Gray Duo Reflet icon (`--source`, `--foreground`, `--monochrome`, `--background`, `--theme-color`, `--no-adaptive`, `--platforms`, `--project`, `--config`). |
| `reflet assets sync [--project <dir>] [--out <path>]` | Generate a human-readable `reflet.assets.lock` manifest in the project root (default: `reflet.assets.lock`). |
| `reflet kit <list\|update\|add\|remove\|status\|check\|generate\|plan\|verify-map\|history>` | Registry and third-party (`reflet-kit.toml`, git URL, local path) kit management, `[[kits.custom]]` / `reflet.kits.cmake` sync, `--source local\|submodule\|git\|github`, `--ref`/`--id`/`--target`, removal (`--delete`), header generation (`--check`), native sync plans (`--json`), and upstream parity (`reflet upstream` alias). |
| `reflet release create` | Snapshot a base `.fpak` bundle and write `release.json` with SHA-256, optional Ed25519 signature (`--ed25519-key`), and contract metadata. |
| `reflet release publish` | Publish a base release to `reflet-ota-server` (`--server`, `--token` or `$REFLET_OTA_TOKEN`, `--app-id`, `--app-name`, `--channel`, `--version`, `--platform`, `--arch`, `--file`, `--ed25519-pub`) and/or GitHub Releases (`--github-release owner/repo --tag <tag>`). |
| `reflet patch <keygen\|create\|inspect\|verify>` | Generate Ed25519 keypairs, author binary-delta `.rpatch` overlays (`--compression auto\|zstd\|lzma\|none`, `--no-delta`) with tombstones and `OtaContractDescriptor`, inspect TOCs (`[DELTA-ZSTD]`, `[DELTA-LZMA]`, `[ZSTD]`, `[LZMA]`, `[RAW]`, `[TOMBSTONE]`), and verify integrity/decoding/signatures/policy (`--base`, `--ed25519-key`, `--ed25519-pub`). |
| `reflet patch publish` | Publish a `.rpatch` bundle to `reflet-ota-server`, GitHub Releases (`--github-release owner/repo --tag <tag>`), or a static CDN directory (`--static-out <dir>` generating `manifest.json` + Ed25519 `manifest.json.sig` with `--ed25519-key`), plus version policy (`--min-supported-version`, `--force-update-url`). |
| `reflet patch rollout` | Update rollout percentage (`--server`, `--token`, `--id`, `--pct <0-100>`). |
| `reflet patch rollback` | Roll back a published patch on `reflet-ota-server` (`--server`, `--token`, `--id`) or inside a static CDN manifest (`--static-rollback --static-out <dir> --version <v> --platform <p> --arch <a> --patch-number <n> [--ed25519-key <seed>]`). |
| `reflet diff` | Create a signed binary-delta `.fpatch` between two files or directories (`--base`, `--new`, `--out`, `--version`, `--base-version`, `--compression auto\|zstd\|lzma\|none`, `--no-delta`, `--ed25519-key`, `--key`). |
| `reflet apply` | Idempotently verify signature/hashes and atomically apply a `.fpatch` to a file or directory (`--patch`, `--target`, `--ed25519-pub`, `--key`, `--backup-dir`, `--dry-run`) with skip detection (`skipped=<N>`), full rollback on error, and POSIX `+x` preservation. |
| `reflet build [--preset] [--platform] [--strip] [--pack]` | Sync `reflet.config.cmake` and `reflet.kits.cmake`, optionally strip/pack assets, and build for `host\|linux\|windows\|macos\|android\|web`. |
| `reflet run [--preset] [--strip] [--pack] [-- <args>]` | Build if needed and launch the built project executable, forwarding trailing arguments. |
