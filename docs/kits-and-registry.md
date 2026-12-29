# Kits and registry

Reflet splits optional UI widgets, design systems, VFX, media codecs, and OTA support into external kit repositories. You can connect kits with `reflet` or directly with CMake.

## Official kits

| ID | Repository | CMake target |
| --- | --- | --- |
| `standard` | `reflet-cpp/reflet-standard` | `Reflet::Kit::Standard` |
| `vfx` | `reflet-cpp/reflet-vfx` | `Reflet::Kit::Vfx` |
| `media` | `reflet-cpp/reflet-media` | `Reflet::Kit::Media` |
| `material` | `reflet-cpp/reflet-material` | `Reflet::Kit::Material` |
| `cupertino` | `reflet-cpp/reflet-cupertino` | `Reflet::Kit::Cupertino` |
| `ota` | `reflet-cpp/reflet-ota` | `Reflet::Kit::Ota` |

Built-in engine kits (`foundation`, `interaction`, `diagnostics`, `compute`) ship inside the `reflet` repository.

## Refresh and list the registry

```bash
reflet kit update
reflet kit list
```

`reflet kit update` fetches `kits.json` from `reflet-cpp/reflet-registry` and stores it in `<cache>/registry/kits.json`. Override the file location with `$REFLET_REGISTRY_FILE`.

## Connect an official kit with `reflet`

Run inside a project directory containing `reflet.toml`:

```bash
# Resolve from a sibling checkout (default: ../reflet-<id>)
reflet kit add vfx

# Fetch via CMake FetchContent from GitHub
reflet kit add material --source github

# Vendor as a Git submodule under kits/<id>
reflet kit add cupertino --source submodule
```

This updates `[kits]` in `reflet.toml` and regenerates `reflet.config.cmake` and `reflet.kits.cmake`:

```toml
[kits]
source = "github"
enabled = ["standard", "vfx"]
```

Then link the target in `CMakeLists.txt`:

```cmake
target_link_libraries(my_app PRIVATE Reflet::Kit::Standard Reflet::Kit::Vfx)
```

## Connect a custom or third-party kit

Add a kit from a local directory or any Git URL. `reflet` reads `reflet-kit.toml` (schema: `schemas/reflet-kit.toml.schema.json`) or infers the CMake target from `CMakeLists.txt`, then writes `[[kits.custom]]` into `reflet.toml` and exports `reflet_project_kits` in `reflet.kits.cmake`:

```bash
# Local checkout
reflet kit add ../my-reflet-kit

# Git repository pinned to a tag or commit
reflet kit add https://github.com/org/my-reflet-kit.git --ref v0.3.0 --id my_kit --target Reflet::Kit::MyKit
```

Example `reflet-kit.toml` at the root of a custom kit repository:

```toml
schema = 1
id = "my_kit"
name = "My Reflet Kit"
version = "0.1.0"
kind = "external"
cmake_target = "Reflet::Kit::MyKit"
min_reflet_abi = 1
```

Remove any official or custom kit:

```bash
reflet kit remove my_kit
reflet kit remove my_kit --delete
```

## Connect kits directly with CMake

Without `reflet.toml`, enable kits in `reflet_configure(...)` or via `-DREFLET_KITS=...`:

```cmake
reflet_configure(
  KITS STANDARD VFX MATERIAL
)
target_link_libraries(my_app PRIVATE Reflet::Kit::Standard Reflet::Kit::Vfx Reflet::Kit::Material)
```

Resolution order for each external kit:

1. Explicit `-DREFLET_KIT_<ID>_DIR=/path/to/kit`
2. In-tree submodule `reflet_kits/<id>/`
3. Sibling checkout `../reflet-<id>`
4. Installed CMake package (`CMAKE_PREFIX_PATH`)
5. GitHub fetch when `REFLET_OFFLINE=OFF`

## Maintainer upstream tracking

For kits that carry an `upstream.json` (schema v2, `schemas/upstream.schema.json`), `reflet kit` (aliased as `reflet upstream`) tracks pinned upstream commits and regenerates `*_upstream.h`:

```bash
reflet kit status material
reflet kit check material
reflet kit plan material --json
reflet kit generate material --check
reflet kit verify-map material
reflet kit history material
```
