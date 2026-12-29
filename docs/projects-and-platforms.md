# Projects and platforms

This guide walks from a fresh machine to a running cross-platform Reflet app using `reflet`.

If you are embedding Reflet into an existing CMake project and only need the lightweight `refletc` compiler (`-DREFLET_BUILD_COMPILER_ONLY=ON`), see the [Reflet get started guide](https://github.com/reflet-cpp/reflet/blob/main/reflet_docs/guides/en/getting-started/get-started.md).

## 1. Check your environment

Inspect compilers, Android SDK/NDK, GPU tools, companion binaries (`shaderc`, `msdf-atlas-gen`, `hb-subset`), and GitHub authentication:

```bash
reflet doctor
reflet doctor -v
reflet doctor --json
```

Install or check companion tools and SDK toolchains:

```bash
# Check without downloading
reflet setup --check

# Download missing companion binaries into the OS cache dir
reflet setup --tool shaderc
reflet setup --tool msdf-atlas-gen
reflet setup --tool hb-subset

# Install optional platform toolchains
reflet setup --tool gradle
reflet setup --tool emsdk
reflet setup --tool android
```

Cached binaries live in:

- Linux: `$XDG_CACHE_HOME/reflet/bin/` (default `~/.cache/reflet/bin/`)
- macOS: `~/Library/Caches/reflet/bin/`
- Windows: `%LOCALAPPDATA%\reflet\bin\`

Override the root cache directory with `REFLET_CACHE_DIR`.

## 2. Create a project

Scaffold a project with `reflet.toml`, flag-free `reflet.config.cmake`, `reflet.kits.cmake`, `CMakeLists.txt`, `CMakePresets.json`, `app/main.cpp`, default Mid Gray Duo Reflet app icons, and only the enabled platform directories:

```bash
reflet create my_app \
  --template app \
  --kits standard,vfx \
  --kit-source github \
  --platforms desktop \
  --org com.example
```

Common options:

- `--template`: `app`, `material`, `cupertino`, or `embedded`
- `--kit-source`: `local`, `submodule`, or `github`
- `--assets`: `embedded`, `fpak`, or `directory`
- `--platforms`: comma-separated list of `linux`, `windows`, `macos`, `android`, `web`, or aliases `desktop`, `mobile`, `all`
- `--strip-fonts`: adds `[assets.strip]` and `[assets.msdf]` sections to `reflet.toml`
- `--no-default-font`: skips downloading the default Lato font into `assets/fonts/`
- `--ota`: enables `[patch]` and adds the `ota` kit

The generated `reflet.toml` starts with a `#:schema` directive pointing at `schemas/reflet.toml.schema.json` for editor validation and autocomplete.

## 3. Sync configuration

After editing `reflet.toml`, regenerate `reflet.config.cmake` and `reflet.kits.cmake`:

```bash
reflet config sync
```

Custom paths can be passed with `--file <path/to/reflet.toml>` and `--out <path/to/reflet.config.cmake>`.

## 4. Manage target platforms

List, add, or remove platform scaffolding (`android/`, `macos/`, `windows/`, `linux/`, `web/`) while keeping `reflet.toml` synchronized:

```bash
reflet platform list
reflet platform add android
reflet platform add web
reflet platform remove macos --delete
```

## 5. Build and run

`reflet build` automatically runs `reflet config sync` when `reflet.toml` is present:

```bash
reflet build --preset release
reflet build --platform android --strip --pack
reflet run --preset release -- --help
```

To package distributable bundles (`aab`, `apk`, `appimage`, `deb`, `tar`, `nsis`, `zip`, `dmg`, `web`):

```bash
reflet package --platform linux --format appimage
reflet package --platform android --format aab
```
