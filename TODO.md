# TODO - portty

Candidate work, not commitments. Each item states its value and the questions
that need research or design before implementation.

## 0. Variable Font Axes

Status: only `wght` (bold) and `ital`/`slnt` (italic) are driven; there is no
user axis configuration. A December 2026 survey of 64 variable monospace fonts
found `wdth` on 13, `opsz` on 2 and `GRAD` on none.

- **Value:** `wdth` has the most terminal demand: fit more columns or choose a
  wider/narrower mono without changing families. `opsz` mainly benefits
  proportional/system fonts. A generic axis key exposes `GRAD`, `MONO`, `SPCG`,
  `ROND` and the long tail without dedicated UI.
- **Consider:** `wdth` and other metric-changing axes require cell-size
  recomputation, atlas invalidation and relayout. `opsz=auto` should use the
  configured point size and clamp to the face's `fvar` range. Generic
  `font_axis = TAG VALUE` values also need clamping, unknown-tag logging, and a
  policy for fallback faces. Configured axes must compose with, not be
  overwritten by, bold/italic style handling.
- **Likely order:** generic `font_axis` → `opsz=auto` → `font_width` convenience
  → `bold_weight`/`italic_slant`. Useful local test fonts include Inconsolata
  and Noto Sans Mono (`wdth`), Ans Mono (`opsz`), and Adwaita Sans
  (proportional `opsz`).

## 1. Bidirectional Text (BiDi)

Status: not implemented. There are no bidi levels or visual/logical column
mapping, and shaping runs one cell at a time, so Arabic also lacks joining.

- **Value:** correct Hebrew, Arabic and mixed LTR/RTL display, including
  mirroring and Arabic shaping, while copy, search and application coordinates
  remain logical.
- **Consider:**
  - This spans coffer and portty: coffer should own UAX #9 levels, visual
    order, row caches and logical↔visual mapping; portty consumes them.
  - Dependency choice: in-tree UAX #9 with generated UCD tables, a vendored
    permissive library, or FriBidi (mature, but LGPL and a new coffer/bundle
    dependency).
  - Resolve levels over a soft-wrapped logical line, then reorder each row.
    Decide occupied-extent versus padded-row reordering and the resulting
    alignment; widen damage to every affected wrapped row.
  - Start auto-direction only, or define storage/security policy for marks,
    isolates, embeddings and overrides (Trojan-source spoofing).
  - Define cursor, mouse-report, selection and copy behaviour. Mouse reporting
    currently bypasses the visual/logical conversion seam. Keep text
    extraction and script assertions logical.
  - Decide Arabic joining requirements, cursor break/cell-box semantics,
    alt-screen behaviour, image/Lottie anchors, and RTL test fonts.
- **Likely order:** UAX #9 core and mapping → renderer reorder/mirroring →
  cross-cell run shaping and Arabic. Hebrew/mixed text can precede Arabic.
  Reuse the run-shaping API with ligatures (§6).

## 2. Unimplemented Terminfo Capabilities

These have cell fields but no parser or renderer: SGR 10–19 alternate fonts,
DECDWL double-width lines, and DECDHL double-height lines.

- **Value:** compatibility with software that uses them; currently niche.
- **Consider:** each spans coffer (parse and set attributes) and portty
  (alternate faces, width-scaled runs, or clipped half-line rendering). Pick
  up only with a concrete application or user need.

## 3. Other Unsupported Capabilities

- **DECSCA protected characters (`CSI " q`):** survives erase operations.
  Requires a per-cell protection attribute checked by every erase path.
  Value is application compatibility; priority depends on demand.
- **SGR font selection:** see §2; no separate work item.

## 4. Verify GPU sRGB Textures, Then Remove the Lottie Decode Fallback

Status: only NVIDIA proprietary Vulkan has exercised the preferred GPU sRGB
path. The decode shader and `RGBA16F` fallback remain until other backends are
verified.

- **Value:** simpler Lottie/image upload code and less shader/build surface.
- **Consider:** verify Mesa RADV/ANV, macOS Metal and Windows D3D12. Check
  `portty -v` reports GPU sRGB decode, compare all three upload paths within
  one 8-bit level, and exercise resize, scale changes, multiple animations and
  per-entry texture-creation failure.
- **If verified:** remove the decode shader, `PORTTY_LOTTIE_SHADER`, LUT/test,
  generated shader assets and build rows; update ARCHITECTURE.md. Otherwise
  keep the fallback and record the failing backend details.

## 5. Renderer Follow-ups

- **Mixed-script clusters use one fallback face**, including combining marks.
  Splitting them per codepoint needs HarfBuzz cluster indices; this overlaps
  the run-shaping work in §1/§6.
- **Fallback pool cap is 24 fonts.** Revisit only if real workloads exceed it;
  eviction already preserves glyphs in the atlas.
- **Thai test input is synthetic** (repeated ว+ั). A natural phrase changes the
  ink-loss signal enough to need a better metric or threshold before using
  realistic text.
- **Open boundary question:** should raster image decoding move from coffer to
  portty? Coffer needs synchronous intrinsic sizes and owns placements,
  scrolling, lifetime and replies. Moving it requires a synchronous host
  decoder or an ownership redesign, a headless story, and a decision about
  zlib reuse. Portty's SDL3 PNG needs and FreeType's libpng emoji support are
  independent.

## 6. Programming Ligatures

Status: not implemented. HarfBuzz sees one cell's grapheme at a time, so
sequences such as `->` and `===` stay as separate glyphs. Local Fira Code and
Cascadia Code testing confirms they use `calt`, often as one-cell spacing
fragments whose ink overhangs neighbours; some fonts instead emit one
multi-cell glyph.

- **Value:** expected by users of popular coding fonts, with logical text,
  widths, copy, search and cursor coordinates unchanged. A general
  `font_feature` setting also exposes `zero`, stylistic sets and variants.
  kitty, Ghostty and WezTerm already support this; Ghostty breaks runs under
  the cursor by default.
- **Consider:**
  - Shape cross-cell runs in portty, with no coffer grid change. Share the
    cluster-mapped, feature-aware run API with BiDi/Arabic shaping (§1).
  - Decide `ligatures = on | off | cursor` and its default, alt-screen policy,
    and whether `font_feature` uses HarfBuzz syntax globally or per face.
  - Split runs at wraps, face/style/variation/fallback changes, wide cells,
    emoji, box drawing and complex clusters; decide whether selection, links,
    decoration or background edges split them.
  - Preserve cluster indices, map glyphs back to cells, handle spacing
    fragments and multi-cell glyphs, and reuse shapes between the atlas
    populate and draw passes.
  - Define cursor isolation versus run breakup, block-cursor colouring and
    selection/overhang behaviour. Selection and copy stay per logical cell.
  - Cache by content, face/style/variation, features and cursor state;
    invalidate with damage, font/axis changes, resize and fallback eviction.
  - Use real `calt` fixtures or a bundled OFL test font; verify with headless
    captures on both screens, scrollback, pager/panels and after resize/scale.
- **Likely order:** run-shaping/feature API → row segmentation and cache →
  spacing fragments → multi-cell glyphs → config/docs and capture tests.
