# Documentation

Guides are organized by task so you can find setup, font, asset, kit, compiler, and schema workflows directly.

## Start and build

| Guide | Topic |
| --- | --- |
| [Projects and platforms](projects-and-platforms.md) | Install `reflet` and `refletc`, run `doctor`/`setup`, scaffold projects, edit `reflet.toml`, add platforms, build, and run. |
| [Commands](commands.md) | Reference table of `refletc` and `reflet` subcommands and flags. |

## Fonts, assets, and icons

| Guide | Topic |
| --- | --- |
| [Fonts](fonts.md) | Search and download fonts from Fontsource, Bunny, Google, or custom JSON servers; subset glyphs; bake offline `.fmts` MTSDF atlases. |
| [Assets and icons](assets-and-icons.md) | Fetch pinned upstream assets, generate lockfiles, scan and strip Material icons, generate app icons for every platform, and pack `.fpak` bundles. |

## Kits, shaders, and schemas

| Guide | Topic |
| --- | --- |
| [Kits and registry](kits-and-registry.md) | Connect official and custom/third-party kits via `reflet kit add` or CMake, sync `reflet.kits.cmake`, and manage upstream tracking. |
| [Shaders and compiler](shaders-and-compiler.md) | Use `refletc` for shader lowering, batch compilation, depfiles, LZ4 compression, name stripping, and `bin/` tool layout. |
| [Schemas](schemas.md) | Browse JSON Schemas in `schemas/`, wire editor autocomplete with `#:schema`, and query them via `reflet schema`. |

## Packaging and internals

| Guide | Topic |
| --- | --- |
| [OTA and packaging](ota-and-packaging.md) | `.fpak` v1 binary format, LZ4/Zstd/LZMA compression, `.rpatch` overlays, W^X policy, and Ed25519 signing. |
| [Architecture](architecture.md) | Repository layout (`compiler/`, `cli/`, `bin/`, `schemas/`, `resources/templates/`), discovery order, and dependencies. |
