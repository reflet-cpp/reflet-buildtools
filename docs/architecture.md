# Architecture

`reflet-cli` is a standalone, Flutter-inspired C++23 CLI organized into clear layers inside `reflet_cli_base`:

```text
src/
  main.cpp                  CLI11 command tree & option wiring
  base/
    version.h               kCliVersion ("1.0.0")
    cli_context.{h,cpp}     Reflet root discovery & toml++ loader
    hex.{h,cpp}             Lowercase hex encoding utility
  ota/
    patch_format.{h,cpp}    RefletEntryKind, RefletPatchMeta (64B), OtaContractDescriptor (96B) on pure `fpak`
  platform/
    process.{h,cpp}         CreateProcessW / fork+execvp+poll (zero shell injection)
    paths.{h,cpp}           OS cache/config dirs & executable lookup
    terminal.{h,cpp}        Win32 VT + ANSI colors & status badges
  github/
    auth.{h,cpp}            Token cascade (env -> gh -> git credential) + redaction
    registry.{h,cpp}        Dynamic kits.json registry loader, updater & sibling kit resolver
    upstream.{h,cpp}        Native upstream.json Schema v2 status/verify-map/generate/plan/fetch/clean
  assets/
    fmts_baker.{h,cpp}      MTSDF .bin + .json -> .fmts v1 serializer on pure `fmts`
    icon_scanner.{h,cpp}    MaterialIcon scanner & reflet_used_icons.h emitter
    subsetter.{h,cpp}       hb-subset -> pyftsubset wrapper
  commands/                 One module per top-level CLI command
```

## Reflet Root & Registry Discovery

Engine root resolution order:
1. `--reflet-root <path>`
2. `$REFLET_ROOT`
3. Upward walk from the current working directory
4. Sibling directory scan matching a Reflet checkout signature (preferring `reflet`)
5. Upward walk / sibling scan from the executable path

Kit registry (`kits.json`) resolution order:
1. `$REFLET_REGISTRY_FILE`
2. `<cache>/registry/kits.json` (populated by `reflet kit update`)
3. Sibling `../reflet-registry/kits.json`

External kits resolve from sibling `../<sibling_dir>` (e.g. `../reflet-material`) before falling back to in-tree `<reflet_root>/reflet_kits/<id>`.

## External Format Libraries

- `fpak::fpak` (`../fpak`): zero-allocation `.fpak` v1 reader, builder, CRC-32, FNV-1a 64, and FIPS 180-4 SHA-256 / HMAC-SHA256.
- `fmts::fmts` (`../fmts`): zero-allocation `.fmts` v1 MTSDF font atlas reader and writer.
