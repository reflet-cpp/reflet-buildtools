# Assets and icons

This guide covers downloading upstream assets, generating lockfiles, stripping unused Material icons, generating cross-platform app icons, and packing `.fpak` bundles.

## Fetch upstream assets

For kits that define `assets[]` tracks in `upstream.json`, download pinned files into the project or kit directory:

```bash
reflet assets fetch --kit material
reflet assets fetch --kit material --out assets/upstream --force
```

`reflet assets fetch` records installed files in `.reflet_assets.lock.json`. Remove stale lockfile-tracked assets no longer listed in `upstream.json`:

```bash
reflet assets clean --dir assets/upstream
```

## Project asset lockfile

Generate a human-readable `reflet.assets.lock` manifest mapping FNV-1a 64-bit IDs to project asset paths (schema: `schemas/assets-lock.schema.json`):

```bash
reflet assets sync
reflet assets sync --project . --out reflet.assets.lock
```

## Scan and strip Material icons

Scan C++ sources for `MaterialIcon::*` and `materialIconFromName("...")` references, emit `reflet_used_icons.h`, and subset icon/text fonts with `hb-subset`:

```bash
reflet assets strip \
  --src src \
  --out build/stripped_assets \
  --emit-header src/generated/reflet_used_icons.h \
  --icons-font assets/fonts/MaterialSymbolsRounded.ttf \
  --text-font assets/fonts/Inter-Regular.ttf
```

To allow copying full fonts when `hb-subset` is unavailable during local prototyping, pass `--allow-unstripped`. Install `hb-subset` for production builds with `reflet setup --tool hb-subset`.

## Generate cross-platform app icons

Generate icons for Android (including adaptive/monochrome layers), macOS, Windows, Linux, and Web from a single master PNG:

```bash
reflet assets icons \
  --source assets/icon.png \
  --monochrome assets/icon-mono.png \
  --background "#0A84FF" \
  --platforms all \
  --project .
```

Limit output to specific platforms with `--platforms android,linux,windows`.

## Pack `.fpak` bundles

Bundle shaders, fonts, assets, and pipeline caches into a single `.fpak` v1 archive:

```bash
# Fast LZ4 compression for runtime/embedded apps
reflet pack \
  --out dist/app.fpak \
  --assets assets \
  --shaders build/shaders \
  --fonts build/fonts \
  --compression lz4

# Signed bundle for OTA base releases
reflet pack \
  --out dist/base.fpak \
  --assets assets \
  --compression auto \
  --ed25519-key keys/ota_ed25519.key
```

`reflet assets pack` provides a shorthand for a single directory and asset kind:

```bash
reflet assets pack --in assets/images --kind asset --out dist/images.fpak --compression lz4
```

See [OTA and packaging](ota-and-packaging.md) for `.fpak` binary layout, compression choices, and `.rpatch` delta updates.
