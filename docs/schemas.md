# Schemas

All configuration, manifest, and lockfile schemas live in [`schemas/`](../schemas/) as JSON Schema Draft 2020-12 documents. During the CMake build, `cmake/EmbedSchemas.cmake` embeds every `*.schema.json` file and exports canonical schema string/version constants into `refletc_base`, so C++ code never hardcodes duplicate schema literals.

## Catalog

| File | Describes |
| --- | --- |
| `reflet.toml.schema.json` | Project configuration (`reflet.toml`) parsed by `reflet config sync`, `font`, `assets`, `kit`, and `platform`. |
| `reflet-kit.toml.schema.json` | Custom/external kit manifest (`reflet-kit.toml`, schema `1`). |
| `upstream.schema.json` | Kit upstream tracking manifest (`upstream.json`, schema `2`). |
| `shader-build-manifest.schema.json` | Input manifest passed to `refletc shader build --manifest`. |
| `assets-manifest.schema.json` | Output manifest emitted by `refletc embed` and `refletc shader build` (`reflet-assets-v1`). |
| `assets-lock.schema.json` | Project lockfile emitted by `reflet assets sync` (`reflet-assets-lock-v1`). |
| `font-source.schema.json` | Custom JSON font catalog used by `reflet font sources add`. |
| `release.schema.json` | Base release metadata (`release.json`) written by `reflet release create`. |
| `cdn-manifest.schema.json` | Static CDN OTA manifest (`manifest.json`, schema `1`). |
| `fpatch-manifest.schema.json` | Internal manifest stored inside `.fpatch` archives (`schema: 1`). |

Registry and toolchain catalog schemas (`kits.schema.json` and `toolchains.schema.json`) live in `reflet-cpp/reflet-registry/schema/`.

## Inspect schemas from the CLI

```bash
reflet schema list
reflet schema list --json
reflet schema print reflet.toml
reflet schema print assets-manifest > assets-manifest.schema.json
```

Override embedded schemas at runtime by setting `REFLET_SCHEMAS_DIR` to a directory containing `*.schema.json` files.

## Editor autocomplete for `reflet.toml`

Projects created by `reflet create` include the `#:schema` directive on the first line of `reflet.toml` (supported by Taplo / Even Better TOML):

```toml
#:schema https://raw.githubusercontent.com/reflet-cpp/reflet-buildtools/main/schemas/reflet.toml.schema.json
```

For local validation without network access, dump the schema with `reflet schema print reflet.toml > .reflet/reflet.toml.schema.json` and point `#:schema` at the local file.
