# TODO - portty

---

## 0. Variable Font Axes

`cache_mm_var()` caches every axis in the face's `fvar` table (tag, min,
default, max, current), and `ft_set_variation_axis()` /
`ft_set_variation_axes()` apply coordinates to FreeType and refresh
HarfBuzz. The application drives only `wght` for bold and `ital`/`slnt` for
italic rendering; no config key or UI sets an axis value. Every other axis
stays at the font's default.

### Axis survey (December 2026)

Counts are from Fontsource's API (3,227 families, 856 variable, 64 of them
variable monospace); Google Fonts metadata (1,961 families, 567 variable)
gives the same picture. The local system has 58 variable faces (55 `wght`,
2 `opsz`, 1 `wdth`). "Variable monos" means Fontsource's `monospace`
category; commercial and system fonts were checked separately.

Supported today: `wght` is on 827/856 variable fonts and 61/64 variable
monos; `slnt` is on 37/856 and 5/64 (`ital` is usually a separate style or
file and is not in Fontsource's axis list). Both are only used as style
switches, not as configurable values.

Unsupported axes, in rough order of terminal relevance:

| Axis                  | Kind       | All variable |     Variable monos | Value for portty                                                           |
| --------------------- | ---------- | -----------: | -----------------: | -------------------------------------------------------------------------- |
| `wdth`                | registered |  139 (16.2%) |         13 (20.3%) | **Highest.** One in five variable monos has it. Changes cell advance.      |
| `opsz`                | registered |    73 (8.5%) |           2 (3.1%) | Low for free monos, high for system/proportional fonts; automatic by spec. |
| `GRAD`                | foundry    |    11 (1.3%) |                  0 | No variable mono has it in Fontsource or Google Fonts. No metric change.   |
| `MONO`                | foundry    |     2 (0.2%) |           1 (1.6%) | Niche: makes a proportional VF monospaced.                                 |
| `SPCG`                | foundry    |     3 (0.4%) |           2 (3.1%) | iA Writer letter-spacing axis; changes metrics.                            |
| `ROND`                | foundry    |    13 (1.5%) |           1 (1.6%) | Aesthetic; Kode Mono is the only mono.                                     |
| `YTDE`                | foundry    |     3 (0.4%) |           1 (1.6%) | Descender depth; vertical metrics.                                         |
| `CASL`, `CRSV`        | foundry    |        1, 14 |                  0 | Recursive and Bitcount; stylistic.                                         |
| 65 other foundry tags | foundry    |    1–19 each | 2 (`SCRL`, `DANC`) | Display, modular and parametric long tail.                                 |

The variable monos that carry each unsupported axis are:

- `wdth`: Datatype (50–150), Inconsolata (50–200), Kode Mono (75–125),
  League Mono (50–200), M PLUS Code Latin / M PLUS CodeLIG Latin (100–125),
  Martian Mono (75–112.5), Monaspace Argon/Krypton/Neon/Xenon (100–125),
  Noto Sans Mono (62.5–100), Proxy Mono (100–150).
- `opsz`: Ans Mono (8–144, default 8) and Ans Mono Scroll (also `SCRL`
  −8..8). Commercial monos with `opsz` are Pangea Mono, Gimlet Sans Mono and
  the 00 Hypertext / 00 Quatorze variable fonts (see below).
- `SPCG`: iA Writer Duo and iA Writer Mono. `ROND`: Kode Mono. `MONO`:
  Sono (default 1). `YTDE`: Sudo. `SCRL`: Ans Mono Scroll. `DANC`:
  Dancing Peoples Mono.

There are 72 distinct foundry-defined tags in Fontsource's variable fonts;
38 appear in a single family. The long tail covers the remaining 65: Roboto
Flex's parametric `XTRA`, `XOPQ`, `YOPQ`, `YTLC`, `YTUC`, `YTAS`, `YTFI`;
Kerberos's `YTLC`; Bitcount's `ELSH`, `ELXP`, `SZP1`/`SZP2`, `XPN1`/`XPN2`,
`YPN1`/`YPN2`; PocketGull's 13 custom axes; and one-off display/effect axes
such as `BLED`, `SCAN`, `FILL`, `FLAR`, `SOFT`, `WONK`, `SHRP`, `MORF`,
`BLUR`, `XROT`, `YROT`, `YEAR`, `SHLN`, `EDPT`, `EHLT`, `INFM`, `BNCE`,
`SPAC`, `NEGA`, `ENLA`, `GEOM`, `CTRS`.

### Width (`wdth`)

Registered axis. Values are a percentage of normal width (100 is required
for the "Regular" instance; valid values are > 0), so it changes glyph
proportions **and the advance width**: the terminal cell width and column
count must be recomputed after changing it.

Highest relevance among the unset axes: 13/64 variable monos carry it, plus
system/proportional faces such as Bahnschrift (Windows) and SF Pro (macOS).
A `wdth` setting (or `font_width = 90` convenience key) would let a user fit
more columns or pick a wider mono without switching fonts. Start with a
startup-time value; if it is made runtime-changeable, invalidate the glyph
atlas and re-layout the grid after the new cell width is known.

Local test fonts: Inconsolata (`wdth` 50–200) and Noto Sans Mono (`wdth`
62.5–100).

### Optical Size (`opsz`)

Registered axis. The scale is text size in typographic points (> 0); the
spec recommends a regular value in the range 10–16 and says automatic
selection should use the displayed point size at 100% zoom, clamp to the
font's own min/max, and remain overridable. There is no universal 6–144
range: Adwaita Sans is 14–32, Inter 14–32, DM Sans 9–40, Roboto Flex 8–144,
Ans Mono 8–144, Playfair 5–1200, Segoe UI Variable 8–36, Sitka 6–27.5,
SF Pro 17–96, New York 12–256, SF Arabic 17–80.

For monospace fonts the value is limited: only Ans Mono / Ans Mono Scroll
are free monos with `opsz`; the commercial ones found are:

- Pangea Mono / Pangea Mono Text (Fontwerk, November 2026): `wght` + `opsz`;
  `opsz` carries the split between the 560-unit Mono and 600-unit Mono Text
  advances, so it changes cell width.
- Gimlet Sans Mono (Beta) (DJR, October 2025): the Gimlet Sans optical axis
  (8–48) with all optical sizes monospaced.
- 00 Hypertext Variable / 00 Quatorze Variable (D0UBLE ZER0): `MONO` 0–1
  plus `opsz` 6–24; only monospaced when `MONO=1`.

For proportional fonts it is common (73/856 variable fonts overall) and
includes local Adwaita Sans, the Windows 11 system fonts Segoe UI Variable
and Sitka, and Apple's SF Pro, New York and SF Arabic. A small auto rule
would therefore benefit a user who sets a system proportional face, even if
it does nothing for the typical coding mono. Test with Ans Mono (free mono)
and local Adwaita Sans (proportional).

### Grade (`GRAD`)

Foundry-defined axis (not in the OpenType registry). It changes typographic
color without changing advances, line breaks or layout, so it is an
accessibility/dark-mode control that needs no relayout. The Google axis
registry's general scale is −1000..1000 with default 0, but real ranges are
font-specific: Roboto Flex −200..150, Roboto Serif −50..100, Google Sans
−50..200, Material Symbols −50..200, Kerberos −50..100, Elstob 0..1, Signika
−30..0, Sutasoma −100..0. Treat the value as a float and read the range from
`fvar`; do not hard-code −200..200.

Prevalence is 11/856 variable fonts (1.3%) and **0/64 variable monos** in
Fontsource; Google Fonts has four (`GRAD` appears in Google Sans, Roboto
Flex, Roboto Serif and Signika). None of the usual terminal monos has it, so
it does little for portty's default font today. It is cheap to support and
fits a generic axis key; a dedicated `grade =` key is optional until a mono
with `GRAD` appears.

### Monospace (`MONO`)

Foundry-defined toggle: 0 is proportional, 1 is monospaced. Seen in Recursive
and Sono (Fontsource), Google Sans Code (Google Fonts) and the commercial 00
Hypertext / 00 Quatorze variable fonts. Only Sono is a mono by default
(default 1); the others let one file cover both. For a terminal, whose font
is already monospace, the value is low; it only avoids needing a separate
mono sibling if someone wants a proportional family's fixed-width forms.
Setting it changes advances, so use the same metric refresh as `wdth`; a
generic axis key is enough.

### Custom and parametric axes

The remaining tags are stylistic or low-level controls specific to one or a
few families:

- `SPCG` (iA Writer Duo/Mono/Quattro): spacing axis; the only mono-specific
  spacing control found. Changes advances.
- `ROND` (Allo, Doto, Google Sans Flex, Inrond, Kode Mono, Material
  Symbols): roundness; only Kode Mono is monospaced.
- `YTDE` (Sudo, Sudo UI, Roboto Flex): descender depth; changes vertical
  metrics. `YTLC` (Kerberos, Nunito Sans, Roboto Flex) and Roboto Flex's
  other parametric axes (`XTRA`, `XOPQ`, `YOPQ`, `YTUC`, `YTAS`, `YTFI`)
  similarly control stroke, counter and vertical metrics.
- `CASL`, `CRSV` (Recursive; `CRSV` also in Bitcount): casual and cursive
  style switches.
- `SCRL` (Ans Mono Scroll) and `DANC` (Dancing Peoples Mono): experimental
  mono effects.

Individually these are not worth a dedicated config key or UI. A generic
tag/value setting covers them all, and any axis that changes advances or
vertical metrics (`SPCG`, `MONO`, `YTLC`, `YTDE`, etc.) must trigger the
same metric/atlas refresh as `wdth` and `opsz`.

### Configuration Interface

Font axis settings extend the existing `portty.conf` config file (parsed by
`portty_conf.h/c`). Prefer one generic, repeatable key plus convenience
names for the two axes with real terminal demand:

```ini
font = Cascadia Code-14

# Generic axis setting: repeatable; unknown tags in a face are ignored.
font_axis = wdth 90
font_axis = GRAD 40

# Registered-axis conveniences
optical_size = auto      # auto | off | <number>; clamp to the face's fvar range
font_width = 100         # wdth percentage

# Per-style overrides
bold_weight = 700
italic_slant = -12
```

`optical_size = auto` should use the configured point size when the face has
`opsz`, clamp to the cached min/max, and leave the axis at its default when
`off` or absent. Generic `font_axis` values should be clamped to the cached
range as well and applied to every loaded style face that has the tag.

Implementation notes:

- `ft_set_variation_axis()` currently does not clamp values or distinguish an
  unknown tag from a failed set; add a clamp against the cached
  `min_value`/`max_value` and a vlog for missing tags. `ft_set_variation_axes()`
  takes positional coordinates and is not enough for tag-based config.
- Style emphasis currently overwrites `wght` (bold) and `ital`/`slnt`
  (italic) on load and on `set_style_emphasis()`; configured values
  (`bold_weight`, `italic_slant`, generic `font_axis`) must be merged after
  or with those paths rather than being reset.
- Cache invalidation: after any axis change, refresh cached `FontMetrics`
  (cell width/height, ascent/descent), the glyph atlas and layout when the
  axis can change advances or vertical metrics; do not assume variations only
  change outlines.
- Fallback faces have their own `fvar` ranges and may lack a configured tag;
  decide and document whether `font_axis` applies to fallback faces or only
  to the primary styles.

### Priority

1. Generic `font_axis = TAG VALUE` with clamping and metric invalidation.
   This covers `GRAD`, `MONO`, `ROND`, `SPCG` and the long tail, and makes
   `wdth` and `opsz` trivial to add on top.
2. `opsz` with `auto` selection and override. Small and spec-defined; test
   with Ans Mono and Adwaita Sans, and watch metric-changing monos.
3. `wdth` (`font_width`) as a named convenience; the highest mono demand,
   but it requires cell-width recomputation and relayout.
4. `bold_weight` and `italic_slant` overrides, merged with the existing
   bold/italic style paths.
5. No dedicated UI for `GRAD`, `MONO` or stylistic axes until a terminal
   font makes the case; the generic key already exposes them.

---

## 1. Bidirectional Text (BiDi) Support

### Goals

- Full Unicode BiDi Algorithm (UAX #9)
- Mixed LTR/RTL text on same line
- Proper cursor movement in RTL text

### Technical Design

#### BiDi Resolution with FriBidi

```c
#include <fribidi.h>

typedef struct BiDiRun {
    int start;
    int length;
    hb_direction_t dir;
    uint8_t level;
} BiDiRun;

BiDiRun *analyze_bidi(uint32_t *codepoints, int count, int *num_runs) {
    FriBidiCharType *types = malloc(count * sizeof(FriBidiCharType));
    FriBidiLevel *levels = malloc(count * sizeof(FriBidiLevel));

    fribidi_get_bidi_types(codepoints, count, types);

    FriBidiLevel base_level = FRIBIDI_TYPE_LTR;
    fribidi_get_par_embedding_levels(types, count, &base_level, levels);

    BiDiRun *runs = malloc(count * sizeof(BiDiRun));
    int run_count = 0;

    int run_start = 0;
    FriBidiLevel current_level = levels[0];

    for (int i = 1; i <= count; i++) {
        if (i == count || levels[i] != current_level) {
            runs[run_count].start = run_start;
            runs[run_count].length = i - run_start;
            runs[run_count].level = current_level;
            runs[run_count].dir = (current_level % 2) ? HB_DIRECTION_RTL : HB_DIRECTION_LTR;
            run_count++;

            if (i < count) {
                run_start = i;
                current_level = levels[i];
            }
        }
    }

    free(types);
    free(levels);

    *num_runs = run_count;
    return runs;
}
```

#### Rendering BiDi Text

```c
void render_bidi_line(Renderer *rend, uint32_t *codepoints, int count,
                      int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    int num_runs;
    BiDiRun *runs = analyze_bidi(codepoints, count, &num_runs);

    for (int i = 0; i < num_runs; i++) {
        BiDiRun *run = &runs[i];

        ShapedGlyphRun *shaped = shape_text(
            ft_data,
            &codepoints[run->start],
            run->length,
            run->dir
        );

        renderer_draw_shaped_text(rend, shaped, ft_data, x, y, r, g, b);
        x += shaped->total_advance;

        free_shaped_run(shaped);
    }

    free(runs);
}
```

#### Cursor Movement in BiDi

```c
int cursor_move_visual(BiDiContext *ctx, int current_pos, int direction) {
    int *visual_to_logical = malloc(ctx->length * sizeof(int));
    fribidi_reorder_line(ctx->levels, ctx->length, 0, ctx->base_dir,
                         NULL, NULL, NULL, visual_to_logical);

    int visual_pos = -1;
    for (int i = 0; i < ctx->length; i++) {
        if (visual_to_logical[i] == current_pos) {
            visual_pos = i;
            break;
        }
    }

    int new_visual_pos = visual_pos + direction;
    if (new_visual_pos < 0 || new_visual_pos >= ctx->length) {
        free(visual_to_logical);
        return current_pos;
    }

    int new_logical_pos = visual_to_logical[new_visual_pos];
    free(visual_to_logical);

    return new_logical_pos;
}
```

### External Dependencies

- **GNU FriBidi:** BiDi algorithm implementation
- **HarfBuzz:** Already supports RTL shaping
- **FreeType:** No changes needed

### Implementation Plan

1. Add FriBidi dependency to build system
2. Implement BiDi analysis function
3. Modify renderer to handle multiple runs per line
4. Add cursor movement logic
5. Test with Arabic/Hebrew test files

---

## 2. Unimplemented Terminfo Capabilities

These capabilities reach portty through `coffer-256color` (which is
`use=xterm-256color`), but they have no implementation anywhere in the
pipeline: the cell fields exist, nothing sets them, and nothing reads them.

- **font (SGR 10–19)** — `CfrCell.font` is bridged to `TerminalCellAttr.font:4`
  and printed by `dump.c`, but no code assigns it: coffer does not parse
  SGR 10–19, and portty loads no alternative faces.
- **dwl (DECDWL, `ESC # 6`)** — `CFR_ATTR_DWL` is bridged to
  `TerminalCellAttr.dwl:1` and dumped, but nothing raises the bit: coffer does
  not handle `ESC #`, and the renderer never reads it.
- **dhl (DECDHL, `ESC # 3` / `ESC # 4`)** — the same for
  `CFR_ATTR_DHL_TOP` / `CFR_ATTR_DHL_BOTTOM` → `TerminalCellAttr.dhl:2`.

Implementing any of these spans both repositories: coffer must parse the
sequence and raise the attribute, and the renderer must act on it — width-scaled
glyph runs for DWL, a clipped top or bottom half for DHL, and alternate faces
from the font resolver for font select.

---

## 3. Popular Unsupported Capabilities

None of these is implemented. Some are inherited from `xterm-256color` as
accepted-but-ignored SGR codes, the rest are absent from the terminfo entry
entirely; all are commonly expected by modern TUIs. (The dynamic colors —
OSC 10/11/12 set/query/reset and DECSCUSR cursor style — used to live here;
they are implemented now, see the README's config keys `foreground`,
`background`, `cursor`, `cursor_blink`, `cursor_color`.)

### DECSCA (Select Character Protection, CSI " q)

Not in terminfo, not implemented. Used for protected characters that survive
erase operations. Would require a per-cell protection attribute and
modification of all erase operations to check it.

### SGR font selection (10-19)

The cell fields exist but neither end of the pipeline uses them — see §2.

---

## 4. Verify GPU sRGB textures on other backends, then remove the Lottie decode shader

Lottie frames prefer an `R8G8B8A8_UNORM_SRGB` GPU texture (`UPLOAD_SRGB8_GPU`)
wrapped by an `RGBA32` / `SRGB_LINEAR` SDL texture, the same upload path native
images use, so the sampler decodes every texel to linear light. Where the GPU
format is unsupported or creation fails for an entry, Lottie falls back to an
8-bit sRGB upload decoded at draw time by `src/shaders/srgb8_decode.frag.glsl`
(`UPLOAD_SRGB8_DECODE`, `rend_decode_shader_*`, disabled with
`PORTTY_LOTTIE_SHADER=0`), and then to an `RGBA16F` CPU-linearised staging
upload.

Only NVIDIA's proprietary Vulkan driver (620.70.06 on an RTX 4060) has been
exercised. The decode shader, its lookup table and `PORTTY_LOTTIE_SHADER` stay
as the fallback until the GPU sRGB path is confirmed elsewhere.

### Verification still to do

- Run on Mesa Vulkan (RADV and ANV), macOS Metal and Windows Direct3D 12.
- `portty -v` should report `Image upload: 8-bit sRGB, GPU sRGB decode`. If it
  reports `8-bit sRGB, RGBA16F fallback`, record the GPU, driver and renderer
  and why `SDL_GPUTextureSupportsFormat` rejected
  `R8G8B8A8_UNORM_SRGB` for sampling.
- Compare an animated Lottie on the GPU sRGB path against the draw-time shader
  path and the `UPLOAD_LINEAR16F` staging path (force `gpu_srgb_decode` false;
  add `PORTTY_LOTTIE_SHADER=0` to reach 16-bit): captures should match within
  one 8-bit level.
- Exercise resize, display-scale changes, two animated Lotties and an entry
  whose GPU texture creation fails, so the per-entry `gpu_failed` fallback and
  mixed-format cache are covered.

### Removal once verified

- Drop `UPLOAD_SRGB8_DECODE` from `src/rend_sdl3.h` and its handling in
  `upload_texture_create`, `lottie_upload_mode`, `lottie_texture_for`,
  `lottie_sink_begin` and `render_lottie_layer`; `lottie_upload_mode` then
  falls straight from `UPLOAD_SRGB8_GPU` to `UPLOAD_LINEAR16F`.
- Drop `RendDecodeShader` and `rend_decode_shader_*` from
  `src/rend_sdl3_shader.{c,h}`, the `lottie_decode` field with its creation and
  destruction in `src/rend_sdl3.c`, the `PORTTY_LOTTIE_SHADER` handling and
  `rend_linear_upload_lut` (plus its test in `tests/test_rend_common.c`).
- Drop `src/shaders/srgb8_decode.frag.glsl`, the generated
  `src/shaders/srgb8_decode_frag_spv.h`, their rules in `src/Makefile.am`, the
  header-generator mention in `build-aux/descriptions.tsv`, and `sRGB8 decode`
  in the `src/rend_sdl3_shader.c` description there.
- Update the Lottie upload paragraph in `ARCHITECTURE.md`.

---

## 5. Renderer follow-ups

Smaller items noticed while building the cluster route and the image pipeline.
None blocks anything; pick one up if it matters to a workload you care about.

### Mixed clusters draw from a single face

A HarfBuzz cluster that mixes codepoints covered by different fallback fonts is
drawn from the single best face for the whole cluster, including its combining
marks. Splitting it into per-codepoint runs needs the cluster indices from
shaping, but `ft_render_shaped` in `src/font_ft.c` drops them before the
renderer can split the cluster.

### Fallback font pool size

`REND_MAX_LOADED_FALLBACKS` in `src/rend_common.h` is 24, so a session keeps at
most 24 distinct fallback font files loaded (eviction drops the oldest; glyphs
already in the atlas stay). One mixed-script measurement touched 18 distinct
files, each loading once. Revisit the cap if a workload resolves many more
scripts than that.

### Thai cluster test input

`tests/test-thai-clusters.sh` uses repeated ว+ั clusters rather than a natural
Thai phrase. With a phrase, a vanished cluster removes only about 7% of the
marks' ink, below the test's 0.75 threshold, so the threshold or the phrase
needs rethinking before the test can use realistic text.

### Should raster image decoding move from coffer to portty?

Open question, no decision yet.

Coffer currently decodes sixel, iTerm2 and kitty raster payloads (stb_image
plus a hand-written TIFF fallback), retains the RGBA pixels in its image store
and exposes them through `CfrImage`. Portty consumes the decoded pixels for
texture upload and minification. Lottie rasterization is host-side because it
depends on device resolution and presentation time.

Points to settle before changing the boundary:

- Coffer needs intrinsic dimensions synchronously during parsing: kitty `f=100`
  carries its size in the PNG, and iTerm2 scaling uses the native size. Decoded
  images also take part in cursor advance, placements, scrolling, alt-screen
  lifetime, eviction and protocol replies.
- Moving decoding into the host needs either a synchronous host decoder callback
  during parsing or a redesign of image ownership. A headless coffer host must
  still decode or explicitly decline.
- Coffer uses the same library for kitty `o=z` inflate and has no other
  external codec dependencies today.
- Portty's own PNG needs (embedded icon, screendump, COLR debug dumps) are
  separate from terminal image protocols; SDL3 3.4 provides PNG load/save
  without libpng.
- FreeType's libpng-backed PNG support is needed for sbix/CBDT colour emoji and
  is independent of this boundary.
