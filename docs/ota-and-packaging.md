# OTA Patching & `.fpak` Packaging

## `.fpak` Bundle Format (v1)

- `FpakHeader` (64 bytes, `alignas(8)`): magic `"FPAK"` (`0x4B415046`), version `1`, flags (`SHA-256`, `HMAC-SHA256`, `Ed25519`, `STATIC_RODATA`), entry count, TOC offset (`64`), 16-byte-aligned payload offset, total size, and 32-byte digest over `[toc_offset .. total_size)`. When `Ed25519` (`1 << 3`) is set, a 64-byte RFC 8032 signature over the 64-byte header follows immediately at `[total_size .. total_size + 64)`.
- `FpakEntry` (24 bytes, `alignas(8)`): sorted by 64-bit FNV-1a ID, offset, size, `FpakEntryKind`, flags (`kTombstone`, `kCompressedZstd`, `kCompressedLzma`, `kDeltaZstd`, `kDeltaLzma`), reserved, and IEEE 802.3 CRC-32.

## Compression & Binary Delta

- `reflet pack --compression none|zstd|lzma|auto` defaults to `none` (zero-copy raw mmap/rodata reads).
- `reflet patch create --compression auto|zstd|lzma|none` defaults to `auto` with binary delta encoding against `--base` (`--no-delta` disables delta encoding).
- `reflet patch inspect` displays per-entry tags: `[DELTA-ZSTD]`, `[DELTA-LZMA]`, `[ZSTD]`, `[LZMA]`, `[RAW]`, and `[TOMBSTONE]`.
- `reflet patch verify --base <base.fpak>` decodes every compressed and delta entry against the base bundle.

## Server & GitHub Releases Publishing

- `reflet release publish` uploads base releases to `reflet-ota-server` (`POST /api/v1/apps`, `POST /api/v1/releases`) and optionally attaches the artifact to a GitHub Release (`--github-release owner/repo --tag <tag>`).
- `reflet patch publish` uploads `.rpatch` artifacts (`POST /api/v1/patches`), recording `--rollout`, `--delta`, `--compression`, and optional Ed25519 metadata.
- `reflet patch rollout` (`PATCH /api/v1/patches/:id/rollout`) adjusts rollout percentage (0–100).
- `reflet patch rollback` (`POST /api/v1/patches/:id/rollback`) rolls back a patch.
- Admin auth uses `--token <tok>` or `$REFLET_OTA_TOKEN`.

## `.rpatch` Overlays & W^X Policy

Every `.rpatch` bundle is a standard `.fpak` containing:
- Delta entries (added, modified, or zero-byte tombstones for deleted entries)
- `__reflet_patch_meta`: 64-byte `RefletPatchMeta` (magic `"RPAT"`)
- `__reflet_ota_contract`: 96-byte `OtaContractDescriptor` (magic `"ROTC"`)
- Optional payloads: `__reflet_ota_design` (OTDG), `__reflet_ota_ui` (OTUI), `__reflet_ota_module` (native shared library)

**Platform policy:** Dynamic native-code OTA patches (`--kind native` or `--native-module`) are permitted **only** on `linux` and `windows`. `android`, `wasm`, `macos`, and `any` are rejected at both creation and verification time for W^X and app-store policy compliance.

## Typical Ed25519 Workflow

```bash
reflet patch keygen --out keys
reflet pack --out base.fpak --assets assets_v1 --shaders shaders_v1 --ed25519-key keys/ota_ed25519.key
reflet release create --version 1.0.0 --base-fpak base.fpak --engine-abi 1 --kit-abi 1 --ed25519-key keys/ota_ed25519.key
reflet pack --out new.fpak --assets assets_v2 --shaders shaders_v2 --ed25519-key keys/ota_ed25519.key
reflet patch create --base base.fpak --new new.fpak --out patch1.rpatch \
  --patch-number 1 --platform linux --ed25519-key keys/ota_ed25519.key
reflet patch inspect patch1.rpatch --ed25519-pub keys/ota_ed25519.pub
reflet patch verify patch1.rpatch --base base.fpak --platform linux --engine-abi 1 --ed25519-pub keys/ota_ed25519.pub
```
