# Features

The full feature list. For the short overview and entry points see [README.md](../README.md); for how the pieces fit together see [ARCHITECTURE.md](../ARCHITECTURE.md).

**Terminal emulation: [coffer](https://github.com/chestso/coffer)** (external VT engine, consumed via pkg-config)

- UAX #11 + UAX #29 grapheme-cluster width, arbitrary-length clusters per cell, working reflow, page-based scrollback ring
- Sixel graphics — DCS sixel decoding, grid anchoring, RLE/RGB/HLS color, transparency, raster attributes; capability advertising (DA1 reports `4`, DECSET 80/1070/8452, XTSMGRAPHICS); animated in-place updates (DECSDM mode 80) with frame swapping via image id + version
- iTerm2 inline images — OSC 1337 (`File=`/`MultipartFile=`) parsing, PNG/JPEG/BMP/GIF/TGA decode plus an uncompressed-TIFF fallback for chafa's output, full 8-bit alpha, cursor-anchored placement; `Capabilities` and `ReportCellSize` queries answered
- Kitty graphics — APC `G` protocol (transmit/display/delete/query/frame/transparency), chunked transfer (`m=1/0`), zlib (`o=z`) payloads, virtual and relative placements, z-index layering
- Lottie animations — APC sequence parsing (`ESC _ … ST`) with eight commands (load, load-chunk, place, play, pause, stop, seek, delete); placement tracking with opacity and layer; ThorVG rasterization
- Windows ConPTY — the pinned OpenConsole bundle passes APC and DCS through, so kitty graphics, Lottie and sixel work natively. When the system conhost is used instead (it strips APC), coffer accepts the same payloads wrapped in OSC 5555 and sends responses via OSC 5556
- OSC-8 hyperlinks — parsing and tracking
- OSC 52 clipboard set — sequence parsing; OSC 52 read queries are refused, while OSC 5522 clipboard reads are answered only per `clipboard_read` (see [Clipboard reads](usage.md#clipboard-reads))
- Dynamic colors (OSC 10/11/12) — set, query and reset the default foreground, background and cursor color (OSC 110/111/112); the configured colors are the seeds, so a reset returns to them
- Cursor style (DECSCUSR) — block, underline or bar, with blink, per xterm's `CSI Ps SP q`; the configured style is what `CSI 7 SP q` and RIS restore
- OSC 4/104 palette overrides — set, query and reset the 256 indexed colors; indexed SGR colors resolve through the live palette, so an override repaints existing text and scrollback
- XTWINOPS (CSI `t`) — reports text-area size in cells (mode 18), pixels (mode 14), and cell size (mode 16)
- XTVERSION (CSI `> q`) — reports `portty` as the terminal name, for TUIs that feature-detect by querying it
- Kitty keyboard protocol — push/pop/set/query plus all five progressive enhancements: Disambiguate, Report event types (press, repeat, release), Report alternate keys, Report-all and Report associated text
- Working-directory tracking — OSC 7 (`file://` URI) and OSC 9;9 (ConEmu protocol)
- Window title — OSC 0/2 parsing
- Damage accumulation — flushed once per frame into a single dirty signal
- Synchronized output (DECSET 2026) — a frame the application brackets is held as one damage union, so the screen never presents a half-drawn state

**Rendering: portty** (SDL3 GPU backend)

- Damage-driven rendering — frame repainted only when terminal content, cursor, selection, or scrollback view changes; idle terminal does no rendering work
- Gamma-correct text rendering — antialiased glyph coverage composited in **linear light** via SDL's GPU renderer (Vulkan on Linux, Direct3D 12 on Windows, Metal on macOS), giving physically-correct weight like kitty. All terminal surfaces go through one render path: the main view, the pager overlay, and notification panels (text and chrome) composite in the same linear pass with a single sRGB encode. Tunable with `text_composition_strategy` config key (luminance-aware fragment shader on GPU renderer)
- Text shaping with HarfBuzz
- Font rasterization with FreeType
- Custom COLR v1 paint graph traversal (gradients, transforms, compositing)
- Bold, italic, and bold-italic font styles (variable font axes, platform-native resolution, synthetic fallback)
- Variable-font support (MM_Var) and axis control
- Dynamic font fallback (up to 24 runtime fallback fonts; multi-codepoint clusters resolve through one memoised route and fall back per cluster, with bold/italic honoured on fallback faces; Fontconfig on Linux, Core Text on macOS, GDI/DirectWrite + FreeType coverage scan on Windows)
- Unicode and emoji support (COLR v1 color fonts)
- Emoji rendering with coverage-aware font routing — the color emoji font is used whenever it carries the glyph, regardless of VS15/VS16; VS15 (U+FE0E) does not force the text font. See [Emoji, symbol and Nerd Font rendering](../ARCHITECTURE.md#emoji-symbol-and-nerd-font-rendering).
- Unified inline image rendering — sixel, iTerm2, and kitty graphics share one image cache and compositing path (`render_images`), drawn in two z-index passes: negative-z kitty placements behind text, non-negative (sixel/iTerm2 + kitty `z>=0`) on top. Kitty placements support source rectangles and z-index layering. Image pixels are **device (physical) pixels**, the kitty/foot/wezterm convention: a 128 px PNG covers 128 device pixels — half the logical extent a points-sized canvas would take on a 2× display — and its pixels map 1:1 onto device pixels (kitty rounds a natural-size placement up to a whole-cell box, or takes `c=`/`r=`; iTerm2 is exact unless given `width=`/`height=` hints). The sizes the terminal reports back (`TIOCGWINSZ` pixel fields, `CSI 14 t`, `CSI 16 t`) are device pixels too, so a client that sizes its raster to the cell grid (chafa) lands sharp and 1:1. Images shown much smaller than their raster are area-filtered on the CPU first (an integer box reduction in linear light), leaving the GPU sampler only a sub-2× residual, so fine detail stays clean instead of aliasing into moiré
- Lottie rendering — coffer supplies JSON, frame selection and placements (`cfr_get_lotties()`, `cfr_get_image_placements()`, `cfr_lottie_present()`); portty rasterizes with ThorVG's CPU canvas, caches textures by stable handle and raster revision, and composites foreground/background layers. Frames are sampled by presentation time and paced to the display refresh (see [ARCHITECTURE.md](../ARCHITECTURE.md#animation-pacing))
- Procedural box drawing and block element rendering (U+2500–U+257F), with float stroke thickness and proportional margins for seamless diagonal tiling
- Text selection with clipboard support (Ctrl+C or Ctrl+Shift+C to copy, Cmd+C/Cmd+V on macOS, right-click copy/paste, middle-click primary paste). In the alternate screen buffer, left-click/drag selection is blocked when no mouse tracking protocol is active — the application owns the display and terminal-level selection can clobber the app's own clipboard operations (OSC 52) and paint visual artifacts over its UI. Hold Shift to override and select anyway. Right-click paste still works in altscreen. When a mouse tracking mode is active (e.g. an app sends `?1002h`), mouse events are forwarded to the application; Shift overrides the grab so you can select text even while the app owns the pointer.
- OSC 52 clipboard write — applications (tmux `set-clipboard`, neovim `clipboard=osc52`, lazygit, helix, etc.) can copy to system clipboard
- Drag and drop — dropping files on the window pastes their paths as shell-quoted words (space-joined, no trailing newline — Enter confirms); dropped text pastes like clipboard text. Both honor bracketed paste, so a TUI's attach/file prompt receives the paths as one paste. Pasted and dropped payloads are stripped of terminal control characters (C0 except tab/CR/LF, DEL and C1), so embedded escape sequences cannot split a paste
- Soft-wrap aware word selection and copy
- Underline styles (single, double, curly, dotted, dashed) with SGR 58/59 color support; SGR 21 selects the double underline
- Overline (SGR 53/55) — a rule along the top of the cell, drawn in the cell's foreground color
- OSC-8 hyperlinks — pointer cursor changes on hover; a full-width hint strip shows the full URI. Ctrl+click opens via system handler. Scheme allow-list (http/https/ftp/ftps/mailto/file) refuses `javascript:`, `data:`, etc.
- Strikethrough rendering (span-based, DPI-aware)
- Reverse video attribute rendering
- Blinking text (SGR 5) is parsed but deliberately not rendered — widely considered an accessibility hazard and visual distraction in modern terminals
- Nerd Fonts v2 to v3 codepoint translation, with icons rendered inline alongside text
- Notification panel — a full-width top panel for notification text (e.g. disallowed-URL-scheme warnings on Ctrl+click) that hides on its own timer; script-created panels can carry a close button and keep their caller-chosen geometry
- Visual bell — BEL shows a notification panel (`Bell` plus the window title) for two seconds; there is no audible bell, and `bell` selects `unfocused` (default), `always`, or `none`
- Resize geometry overlay — while the window is resized, a centered panel reports the grid geometry (cols x rows) and cell size in pixels in centered lines, and lingers for four seconds after the last resize (the short end of the 4–10 s transient-notification guidance in Material 3, Windows and accessibility HIGs)
- Scrollback navigation with mouse wheel and Ctrl+Shift+PageUp/Down (page) / Ctrl+Shift+Up/Down (line)
- Selection drag autoscroll — extending a selection drag past the viewport edge scrolls the view and grows the selection at ~30 Hz
- HiDPI support (pixel density scaling for underlines and UI elements) — moving the window to a display with another scale factor re-rasterizes the fonts for the new DPI and re-derives the grid from the new cell size
- Window title — sets platform window title from coffer-parsed OSC 0/2
- Custom terminfo entry (`TERM=portty-256color`) with direct-color truecolor, cursor style, and bracketed paste (see [Terminfo](usage.md#terminfo))
- Working-directory spawning — `Ctrl+Shift+N` spawns a new terminal in the shell's CWD (from OSC 7/OSC 9;9). On Windows, portty injects a `PROMPT_COMMAND` into bash/zsh to emit OSC 7 automatically (ConPTY children can't be inspected via `ReadProcessMemory`)
- Built-in diagnostics report (`Ctrl+Shift+F6`) — version/build, renderer, GPU + driver (permissively-licensed open-source drivers flagged green), font resolution, effective config, and session state, shown in an internal scrollable pager. The capabilities line lists all three inline image protocols (sixel, iTerm2, kitty graphics) alongside OSC 8, grapheme clusters, and reflow. On Windows it also reports the ConPTY host and pinned package version. It renders in-process (no external `$PAGER`), so its clickable OSC-8 "report issues" link works regardless of which pager you use
- Built-in script harness (`-S FILE`) — drives input, waits for buffer text, asserts, and captures PNG/QOI frames from a plain-text script; the engine lives in coffer and portty adds the UI commands (see [Scripting](scripting.md))
- Terminal reset (`Ctrl+Delete`, `Ctrl+Shift+F8`) — recovers a shell that a program left unable to read a line, and clears the keyboard protocol flags on its own when the program that pushed them is gone (see [Terminal Reset](usage.md#terminal-reset))
- Emacs integration — `data/portty.el` (installed to `$(datadir)/emacs/site-lisp/term`) sets up terminal initialization for Emacs, including automatic `xterm-mouse-mode` so the mouse works in `emacs -nw` (see [GNU Emacs](emacs.md))
- Desktop integration — freedesktop.org `.desktop` entry, hicolor scalable + symbolic icons, and a Windows Start Menu shortcut (installed/uninstalled automatically by `make install`/`make uninstall`)
