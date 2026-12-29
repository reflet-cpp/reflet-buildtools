# Shaders and compiler (`refletc`)

`refletc` is the standalone build-time compiler invoked by Reflet's CMake modules (`RefletCompiler.cmake`, `RefletFonts.cmake`, `RefletPack.cmake`, and `reflet_graphics/embedded.cmake`). Build it without CLI dependencies using `-DREFLET_BUILD_COMPILER_ONLY=ON`.

## Prebuilt host binaries (`bin/`)

`reflet-buildtools` owns the prebuilt companion binaries outside the core engine repository:

- `bin/shaderc/{linux,macos,win32}/shaderc[.exe]` — bgfx shader compiler (minimum `1.18.129` for compute image shaders)
- `bin/msdf-atlas-gen/{linux,win32}/msdf-atlas-gen[.exe]` — offline MTSDF font atlas generator

On `v*` release tags, `release.yml` bundles these binaries next to `refletc` and also publishes standalone `shaderc-<plat>[.exe]` and `msdf-atlas-gen-<plat>[.exe]` assets with SHA-256 checksums.

## Shader workflow

Lower a `.sc` shader source to backend-ready code:

```bash
refletc shader lower \
  --input shaders/fs_card.sc \
  --output build/lowered/fs_card.sc \
  --stage fs \
  -I include
```

Compile one shader through `shaderc` with content-addressed caching:

```bash
refletc shader compile \
  --shaderc bin/shaderc/linux/shaderc \
  --input build/lowered/fs_card.sc \
  --output build/shaders/fs_card.bin \
  --cache-dir ~/.cache/reflet/shaderc \
  --varying-def shaders/varying.def.sc \
  -- --type f --platform linux -p spirv15-120
```

Build a full shader manifest in parallel with Ninja depfile emission, compact lowercase log output, optional LZ4 compression, and zero-string name stripping (manifest schema: `schemas/shader-build-manifest.schema.json`):

```bash
refletc shader build \
  --manifest build/shaders/manifest.json \
  --depfile build/shaders/shaders.d \
  --compact
```

## Embed files, fonts, and image atlases

```bash
# Arbitrary files with LZ4 compression and stripped names
refletc embed files \
  --header build/gen/files.h \
  --source build/gen/files.cpp \
  --include-name files.h \
  --file-list build/files.txt \
  --namespace app::files \
  --compress lz4 \
  --strip-names \
  --manifest-out build/gen/files.manifest.json

# Fonts
refletc embed fonts \
  --header build/gen/fonts.h \
  --source build/gen/fonts.cpp \
  --include-name fonts.h \
  --file-list build/fonts.txt \
  --namespace app::fonts \
  --compress lz4 \
  --strip-names \
  --manifest-out build/gen/fonts.manifest.json

# Image sprite atlases
refletc embed images \
  --header build/gen/images.h \
  --source build/gen/images.cpp \
  --include-name images.h \
  --manifest build/images.txt \
  --namespace app::images \
  --max-atlas-size 2048 \
  --compress lz4 \
  --strip-names \
  --manifest-out build/gen/images.manifest.json
```

When `--compress lz4` is enabled, payloads are compressed with LZ4-HC and fall back to raw bytes if the compressed output is at least 95% of the raw size. With `--strip-names`, string paths and shader names are omitted from the generated C++ tables and written only to the external JSON manifest (`schemas/assets-manifest.schema.json`).

## CMake integration

In the `reflet` repository, `CMake/RefletCompiler.cmake` resolves `refletc` in order:

1. `-DREFLETC_EXECUTABLE=<path>`
2. `${REFLET_CACHE_TOOLS_DIR}/refletc/<version>/<platform>/refletc[.exe]`
3. `PATH`
4. Prebuilt release download (when `REFLET_OFFLINE=OFF`)
5. Auto-build fallback from sibling `../reflet-buildtools` with `-DREFLET_BUILD_COMPILER_ONLY=ON`

`CMake/RefletCache.cmake` (`reflet_find_host_tool`) resolves `shaderc` and `msdf-atlas-gen` from explicit overrides (`-DREFLET_SHADERC_EXECUTABLE`, `-DMSDF_ATLAS_GEN`), alongside `refletc`, the shared cache, `../reflet-buildtools/bin/<tool>/<os>/`, `PATH`, or release downloads.
