# Fonts

`reflet` manages font discovery, downloading, custom JSON font registries, glyph subsetting, and offline MTSDF `.fmts` atlas baking.

## Search fonts

Search across Fontsource, Bunny Fonts, Google Fonts, and any custom JSON sources configured in `reflet.toml` or your user config:

```bash
reflet font search "Inter"
reflet font search "Roboto" --source google --limit 10
reflet font search "Noto" --source fontsource --subset cyrillic
```

## Download and install fonts

Install a family by name into `assets/fonts/` and record it in `reflet.toml`:

```bash
reflet font add "Inter" --weights 400,500,700 --subsets latin,cyrillic --default
reflet font add "JetBrains Mono" --weights 400,600 --italic --source fontsource
```

You can also add a direct `.ttf`, `.otf`, or `.woff2` URL:

```bash
reflet font add "https://example.com/fonts/MyFont-Regular.ttf" --out assets/fonts
```

Manage configured fonts:

```bash
reflet font list
reflet font default "Inter"
reflet font remove "JetBrains Mono" --delete-files
reflet font sync
```

When `reflet.toml` declares no fonts, `reflet font sync` downloads `Lato` as the default fallback font.

## Custom JSON font sources

Add self-hosted or private font catalogs matching `schemas/font-source.schema.json`:

```bash
reflet font sources add company "https://fonts.example.com/catalog.json"
reflet font sources list
reflet font sources remove company
```

A custom catalog may be either a top-level JSON array or an object containing `"fonts": [...]`:

```json
{
  "fonts": [
    {
      "id": "brand-sans",
      "family": "Brand Sans",
      "subsets": ["latin", "cyrillic"],
      "weights": [400, 600, 700],
      "styles": ["normal", "italic"],
      "files": {
        "400-normal": "https://fonts.example.com/BrandSans-Regular.ttf",
        "700-normal": "https://fonts.example.com/BrandSans-Bold.ttf"
      }
    }
  ]
}
```

Or declare sources directly in `reflet.toml`:

```toml
[fonts]
dir = "assets/fonts"
default = "Brand Sans"

[fonts.sources]
company = "https://fonts.example.com/catalog.json"
```

## Subset fonts

Use `reflet assets strip` (backed by `hb-subset`) to shrink text and icon fonts down to the codepoints your app uses:

```bash
reflet assets strip \
  --src app \
  --out build/stripped_fonts \
  --text-font assets/fonts/Inter-Regular.ttf \
  --unicode-ranges U+0020-007E,U+0400-04FF
```

See [Assets and icons](assets-and-icons.md) for icon scanning and `--allow-unstripped` behavior.

## Bake offline MTSDF `.fmts` atlases

Convert `msdf-atlas-gen` output (`.bin` + `.json`) into Reflet's binary `.fmts` v1 format using either `reflet` or `refletc`:

```bash
reflet font bake-fmts \
  build/lato_mtsdf.bin \
  build/lato_mtsdf.json \
  assets/fonts/Lato-Regular.fmts
```

To invoke `msdf-atlas-gen` in the same step and enforce `-charset` coverage:

```bash
refletc font bake-fmts \
  build/lato_mtsdf.bin \
  build/lato_mtsdf.json \
  assets/fonts/Lato-Regular.fmts \
  --generate msdf-atlas-gen \
    -font assets/fonts/Lato-Regular.ttf \
    -type mtsdf -format bin -yorigin bottom \
    -pxrange 4 -dimensions 512 512 -size 40 \
    -coloringstrategy inktrap -nokerning \
    -imageout build/lato_mtsdf.bin \
    -json build/lato_mtsdf.json
```

If `msdf-atlas-gen` is missing, run `reflet setup --tool msdf-atlas-gen` or check `bin/msdf-atlas-gen/<os>/` in `reflet-buildtools`.
