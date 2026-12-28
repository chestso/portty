# TODO - portty

---

## 0. Variable Font Axes

The variation axis infrastructure is fully implemented: `cache_mm_var()` caches axis
metadata, `ft_set_variation_axis()` / `ft_set_variation_axes()` set values, and
`apply_font_variations()` applies per-style overrides. The `wght` axis is used for bold,
and `ital`/`slnt` axes are used for italic rendering. Remaining work is to wire up
additional axes at the application level.

### Optical Size (opsz)

**Range:** 6pt to 144pt
**Use Case:** Optimize rendering for different font sizes. Small terminals get more open spacing, large terminals get finer details.

```c
void set_optical_size(FtFontData *ft_data, float font_size_pt) {
    ft_set_axis_value(ft_data, "opsz", font_size_pt);
}
```

### Grade (GRAD)

**Range:** -200 to 200
**Use Case:** Adjust weight without changing metrics (for accessibility). User preference for "high contrast mode" without changing cell sizes.

```c
void adjust_for_readability(FtFontData *ft_data, int grade) {
    ft_set_axis_value(ft_data, "GRAD", (float)grade);
}
```

### Custom Axes

Support for font-specific axes (e.g., "ROND" for roundness, "SOFT" for softness).

```c
bool ft_set_custom_axis(FtFontData *ft_data, uint32_t tag, float value) {
    for (int i = 0; i < ft_data->num_axes; i++) {
        if (ft_data->axes[i].tag == tag) {
            if (value < ft_data->axes[i].min_value ||
                value > ft_data->axes[i].max_value) {
                return false;
            }

            ft_data->axes[i].current_value = value;

            FT_Fixed *coords = build_coordinate_array(ft_data);
            FT_Set_Var_Design_Coordinates(ft_data->ft_face, ft_data->num_axes, coords);
            hb_ft_font_changed(ft_data->hb_font);
            free(coords);

            return true;
        }
    }
    return false;
}
```

### Configuration Interface

Font axis settings would extend the existing `portty.conf` config file (parsed by
`portty_conf.h/c`). Example additions:

```ini
font = Cascadia Code-14
optical_size = auto
grade = 0

# Per-style overrides
bold_weight = 700
italic_slant = -12
```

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
