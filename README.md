# portty

**Homepage:** <https://chest.so/portty/>

A terminal emulator with pluggable backends for terminal emulation, rendering, platform windowing, and fonts.

Currently ships with coffer (terminal), SDL3 (renderer/platform), FreeType/HarfBuzz (fonts). Builds natively on Windows (MSYS2/UCRT64: bundled pinned OpenConsole ConPTY, native GDI/DirectWrite font resolver, DWM styling) and macOS (Core Text font resolver).

## Documentation

- [ARCHITECTURE.md](ARCHITECTURE.md) — how portty is put together: threads and the event loop, event-driven timers, the render pipeline, and animation frame pacing
- [inline-image-architecture.md](docs/inline-image-architecture.md) — how sixel, iTerm2 inline, and kitty graphics are decoded and composited

## Features

**Terminal emulation: [coffer](https://github.com/chestso/coffer)** (external VT engine, consumed via pkg-config)

- UAX #11 + UAX #29 grapheme-cluster width, arbitrary-length clusters per cell, working reflow, page-based scrollback ring
- Sixel graphics — DCS sixel decoding, grid anchoring, RLE/RGB/HLS color, transparency, raster attributes; capability advertising (DA1 reports `4`, DECSET 80/1070/8452, XTSMGRAPHICS); animated in-place updates (DECSDM mode 80) with frame swapping via image id + version
- iTerm2 inline images — OSC 1337 (`File=`/`MultipartFile=`) parsing, PNG/JPEG/BMP/GIF/TGA decode plus an uncompressed-TIFF fallback for chafa's output, full 8-bit alpha, cursor-anchored placement; `Capabilities` and `ReportCellSize` queries answered
- Kitty graphics — APC `G` protocol (transmit/display/delete/query/frame/transparency), chunked transfer (`m=1/0`), zlib (`o=z`) payloads, virtual and relative placements, z-index layering
- Lottie animations — APC sequence parsing (`ESC _ … ST`) with eight commands (load, load-chunk, place, play, pause, stop, seek, delete); placement tracking with opacity and layer; ThorVG rasterization
- Windows ConPTY — the pinned OpenConsole bundle passes APC and DCS through, so kitty graphics, Lottie and sixel work natively. When the system conhost is used instead (it strips APC), coffer accepts the same payloads wrapped in OSC 5555 and sends responses via OSC 5556
- OSC-8 hyperlinks — parsing and tracking
- OSC 52 clipboard set — sequence parsing; OSC 52 read queries are refused, while OSC 5522 clipboard reads are answered only per `clipboard_read` (see [Clipboard reads](#clipboard-reads))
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
- Emoji rendering with coverage-aware font routing — the color emoji font is used whenever it carries the glyph, regardless of VS15/VS16; VS15 (U+FE0E) does not force the text font. See "Emoji Rendering Paradigm" below.
- Unified inline image rendering — sixel, iTerm2, and kitty graphics share one image cache and compositing path (`render_images`), drawn in two z-index passes: negative-z kitty placements behind text, non-negative (sixel/iTerm2 + kitty `z>=0`) on top. Kitty placements support source rectangles and z-index layering. Image pixels are **device (physical) pixels**, the kitty/foot/wezterm convention: a 128 px PNG covers 128 device pixels — half the logical extent a points-sized canvas would take on a 2× display — and its pixels map 1:1 onto device pixels (kitty rounds a natural-size placement up to a whole-cell box, or takes `c=`/`r=`; iTerm2 is exact unless given `width=`/`height=` hints). The sizes the terminal reports back (`TIOCGWINSZ` pixel fields, `CSI 14 t`, `CSI 16 t`) are device pixels too, so a client that sizes its raster to the cell grid (chafa) lands sharp and 1:1. Images shown much smaller than their raster are area-filtered on the CPU first (an integer box reduction in linear light), leaving the GPU sampler only a sub-2× residual, so fine detail stays clean instead of aliasing into moiré
- Lottie rendering — coffer supplies JSON, frame selection and placements (`cfr_get_lotties()`, `cfr_get_image_placements()`, `cfr_lottie_present()`); portty rasterizes with ThorVG's CPU canvas, caches textures by stable handle and raster revision, and composites foreground/background layers. Frames are sampled by presentation time and paced to the display refresh (see [ARCHITECTURE.md](ARCHITECTURE.md#animation-pacing))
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
- Custom terminfo entry (`TERM=portty-vty-256color`) with truecolor, cursor style, and bracketed paste
- Working-directory spawning — `Ctrl+Shift+N` spawns a new terminal in the shell's CWD (from OSC 7/OSC 9;9). On Windows, portty injects a `PROMPT_COMMAND` into bash/zsh to emit OSC 7 automatically (ConPTY children can't be inspected via `ReadProcessMemory`)
- Built-in diagnostics report (`Ctrl+Shift+F6`) — version/build, renderer, GPU + driver (permissively-licensed open-source drivers flagged green), font resolution, effective config, and session state, shown in an internal scrollable pager. The capabilities line lists all three inline image protocols (sixel, iTerm2, kitty graphics) alongside OSC 8, grapheme clusters, and reflow. On Windows it also reports the ConPTY host and pinned package version. It renders in-process (no external `$PAGER`), so its clickable OSC-8 "report issues" link works regardless of which pager you use
- Built-in script harness (`-S FILE`) — drives input, waits for buffer text, asserts, and captures PNG/QOI frames from a plain-text script; the engine lives in coffer and portty adds the UI commands (see [Scripting](#scripting))
- Terminal reset (`Ctrl+Delete`, `Ctrl+Shift+F8`) — recovers a shell that a program left unable to read a line, and clears the keyboard protocol flags on its own when the program that pushed them is gone
- Emacs integration — `data/portty.el` (installed to `$(datadir)/emacs/site-lisp/term`) sets up terminal initialization for Emacs, including automatic `xterm-mouse-mode` so the mouse works in `emacs -nw`
- Desktop integration — freedesktop.org `.desktop` entry, hicolor scalable + symbolic icons, and a Windows Start Menu shortcut (installed/uninstalled automatically by `make install`/`make uninstall`)

## Known Issues

See [BUGS.md](BUGS.md).

## Building and Hacking

See [CONTRIBUTING.md](CONTRIBUTING.md) for build instructions, architecture notes, and how to run the tests.

## Usage

```bash
# Run the terminal emulator
build/src/portty

# Run with verbose output (useful to debug font/COLR/emoji handling)
build/src/portty -v

# Run a specific command instead of the default shell
build/src/portty -- htop

# Display text without spawning a shell (for testing)
build/src/portty --demo "Hello, world!"
```

On Windows the distribution ships two binaries: `portty.exe` is the console-subsystem application (so `portty -V | grep` and pipelines behave), and `porttyw.exe` is a GUI-subsystem launcher that starts it without a console window. Explorer, the Start Menu shortcut and the ZIP's `portty.cmd` point at `porttyw.exe`; shells and scripts call `portty.exe` directly.

### CLI Flags

| Flag                        | Description                                                     |
| --------------------------- | --------------------------------------------------------------- |
| `-h`                        | Show help message                                               |
| `-v`                        | Verbose output (font resolution, COLR, atlas events)            |
| `-f PATTERN`                | Font family and size (e.g. `-f "Cascadia Code-14"`)             |
| `-g COLSxROWS`              | Initial terminal size (default: 80x24)                          |
| `--dpi-scale SCALE`         | Multiply detected DPI scale (default: 1.0)                      |
| `-L` / `--list-fonts`       | List available monospace fonts and exit                         |
| `-H S` / `--ft-hinting S`   | FreeType hinting: none/light/normal/mono (default: light)       |
| `-d TEXT` / `--demo TEXT`   | Display TEXT in terminal without spawning a shell (for testing) |
| `-V` / `--version`          | Print version and exit                                          |
| `-s N` / `--scrollback N`   | Scrollback history lines (default: 1000, 0 to disable)          |
| `-S FILE` / `--script FILE` | Run script FILE (see [Scripting](#scripting))                   |
| `-W` / `--ambiguous-wide`   | Render ambiguous-width chars as 2 cells                         |
| `-B` / `--borderless`       | Disable window decorations (title bar and borders)              |

### Keyboard Shortcuts

| Shortcut                 | Action                                                                            |
| ------------------------ | --------------------------------------------------------------------------------- |
| `Ctrl+C`                 | Copy selection to clipboard (sends SIGINT otherwise)                              |
| `Ctrl+Shift+C`           | Copy selection to clipboard                                                       |
| `Ctrl+Shift+V`           | Paste from clipboard                                                              |
| `Cmd+C` (macOS)          | Copy selection to clipboard                                                       |
| `Cmd+V` (macOS)          | Paste from clipboard                                                              |
| `Ctrl+Shift+PageUp/Down` | Scroll through scrollback buffer (one page)                                       |
| `Ctrl+Shift+Up/Down`     | Scroll one line through scrollback buffer                                         |
| `Shift+drag`             | Override: select text when app owns the pointer (mouse mode) or in altscreen      |
| Right-click              | Copy selection if active, otherwise paste (works in altscreen too)                |
| Middle-click             | Paste the primary selection (when the child does not own the pointer)             |
| File drop                | Paste the dropped files' paths as shell-quoted words; dropped text pastes as text |
| `Ctrl+click` on link     | Open OSC-8 URL via the system handler                                             |
| `Ctrl+Shift+F6`          | Open the diagnostics report (built-in pager)                                      |
| `Ctrl+Shift+F7`          | Dump the full terminal state to a JSON file (path shown in a notification panel)  |
| `Ctrl+Shift+N`           | Spawn a new terminal window in the shell's CWD                                    |
| `Ctrl+Delete`            | Reset the terminal's input protocol (see below)                                   |
| `Ctrl+Shift+F8`          | Full terminal reset — clears the screen and the scrollback (see below)            |

### Terminal Reset

A program can leave the terminal in a mode the shell cannot talk to: the usual case is a TUI that enables the [kitty keyboard protocol](https://sw.kovidgoyal.net/kitty/keyboard-protocol/) (`CSI > flags u`) and dies without popping it. Every `Ctrl`+key is then sent as `CSI 97;5u` instead of a control byte, `Enter` stops submitting the line, and the shell looks like it is echoing escape codes.

`Ctrl+Delete` (the same chord as kitty's `kitty_mod+delete` "reset terminal") clears that state: the kitty keyboard flags, xterm `modifyOtherKeys`, application cursor keys (`DECCKM`), application keypad, mouse reporting and focus reporting all go back to their defaults. The screen and the scrollback are left alone. A notification panel names what was stuck.

`Ctrl+Shift+F8` does the full reset — the same thing the shell command `reset` does: the screen, the scrollback and every mode go back to their initial state, and the terminal line discipline is restored so a program that died in raw mode does not leave the shell without echo.

portty also pops the kitty keyboard flags on its own when the program that pushed them is gone (detected on POSIX from the terminal's foreground process group), so a crashed TUI normally cannot leave the shell unusable in the first place.

### Notification Panels

Notification text appears in a full-width panel at the top of the grid and disappears on its own: the destination of a `Ctrl+Shift+F7` state dump (or the reason it failed), failures to open an OSC-8 link, the keyboard-protocol reset notice, and the visual bell. The text is left-aligned in the panel; the accent stripe is coloured by severity — blue for information, yellow for warnings, red for errors.

### Clipboard reads

portty answers the read side of kitty's clipboard protocol (OSC 5522). When a program enables paste events (`CSI ? 5522 h`), portty's paste action — Ctrl+Shift+V or right-click paste — does not paste text: it sends the program a paste event carrying the clipboard's type list and a one-time password. The program then asks for one type with that password.

The paste keypress is the consent. portty issues the password only when you paste; it is 128 bits from the OS random source, valid for 30 seconds, compared in constant time, and consumed by the first successful data request (a wrong or empty password does not use it up). The `clipboard_read` config key selects the policy:

- `paste` (default) — type-list requests are always answered; a data request needs the one-time password from a paste keypress.
- `always` — any program on the pty may read the clipboard, with or without a password (this lets anything on the pty read your clipboard).
- `off` — the feature is not installed at all: capability probes (`CSI ? 5522 $ p`) answer 0 and read requests get no reply.

OSC 52 read queries stay refused. Clipboard reads travel in-band through the terminal, so over SSH the paste key reads the clipboard of the machine you are sitting at (where the terminal runs), not the remote machine's — a job the external helper commands cannot do.

When the clipboard holds no text but carries a file manager copy (`text/uri-list`, with `x-special/gnome-copied-files` as fallback), the paste action pastes the local files' paths as shell-quoted words, exactly like a file drop.

When the clipboard holds no text but advertises an `image/*` type, the paste action sends an empty bracketed paste (`CSI 200~` immediately followed by `CSI 201~`) if the child enabled bracketed paste, so a TUI can tell that the clipboard holds an image; with bracketed paste off it sends nothing.

### Diagnostics Report

`Ctrl+Shift+F6` opens a built-in diagnostics report — version/build, renderer + GPU/driver, font resolution, effective config, and session state — in an internal scrollable pager (not an external `$PAGER`), so its clickable OSC-8 "report issues" link works regardless of your pager. Permissively-licensed open-source GPU drivers (Mesa) are shown green.

While the pager is open:

| Key / action                     | Effect                    |
| -------------------------------- | ------------------------- |
| `q` / `Esc`                      | Close                     |
| `↑`/`↓`, `j`/`k`                 | Scroll one line           |
| `PageUp`/`PageDown`, `Space`/`b` | Scroll one page           |
| `g`/`Home`, `G`/`End`            | Jump to top / bottom      |
| Mouse wheel                      | Scroll                    |
| Drag, double-click, triple-click | Select text / word / line |
| `Ctrl+C` or `Ctrl+Shift+C`       | Copy selection            |
| `Ctrl+click` on a link           | Open URL                  |

## Scripting

portty includes a built-in scripting harness for automated debugging and regression testing. Scripts are plain-text files loaded via the `-S` / `--script` CLI flag. The runner executes one command per event-loop pass, so you can drive the terminal, inspect its state, and capture screenshots at precise points; a `wait`, `wait-for` or `await-exit` arms an event timer instead of polling, so the loop keeps servicing output while the script waits.

The script engine and its core vocabulary live in coffer (`include/coffer/script.h`, also used by the `coffer` CLI; design notes in [script-engine-design.md](https://github.com/chestso/coffer/blob/master/docs/script-engine-design.md)). portty registers the UI commands listed below.

```bash
portty --script debug.txt -- my-shell
```

### Script File Format

One command per line. Lines starting with `#` and blank lines are ignored. The `send`, `sendln`, `emit` and `wait-for` commands expand `\n`, `\r`, `\t`, `\e` (ESC), `\xNN`, and `\\`; `\033` is deliberately left alone so it reaches a `printf` argument intact. `assert-contains`/`assert-not-contains` take their text literally. Surrounding quotes — double or single — are stripped.

### Commands

#### Core commands (shared with coffer)

| Command                                | Description                                                                                                                                                                 |
| -------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `wait <seconds>`                       | Drain for N seconds (decimals accepted)                                                                                                                                     |
| `wait-for <text> [timeout] [line-end]` | Wait until `<text>` appears in the unified buffer (scrollback + visible rows); `line-end` matches only rows that end with the text; a timeout (default 600 s) fails the run |
| `send <text>`                          | Write text to the child's stdin (no newline appended)                                                                                                                       |
| `sendln <text>`                        | `send` plus CR LF, as if Return was pressed                                                                                                                                 |
| `emit <text>`                          | Feed text straight into the VT parser, bypassing the child                                                                                                                  |
| `raw <hex...>`                         | Write raw bytes to the child's stdin (e.g. `raw 1b 5b 6d` = `ESC [ m`)                                                                                                      |
| `emit-raw <hex...>`                    | Feed raw bytes straight into the VT parser                                                                                                                                  |
| `assert-contains <text>`               | Fail unless the unified buffer contains `<text>`                                                                                                                            |
| `assert-not-contains <text>`           | Fail if the unified buffer contains `<text>`                                                                                                                                |
| `await-exit [timeout]`                 | Drain until the child exits (default 10 s; a timeout fails the run) and record its status                                                                                   |
| `assert-exit <status>`                 | Fail unless `await-exit` recorded `<status>`                                                                                                                                |
| `resize <cols> <rows>`                 | Resize the PTY and the grid (shows the resize overlay)                                                                                                                      |
| `render [visible\|scrollback\|all]`    | Print the grid as text, one `ROW\|TEXT` line per row (default: visible; scrollback rows are negative)                                                                       |
| `render cells <row> [c0 c1]`           | Per-cell dump: codepoint, width, attributes, fg/bg/underline color, hyperlink key                                                                                           |
| `render styles <row>`                  | Dump the cells that carry anything beyond the default style                                                                                                                 |
| `cursor`                               | Print cursor state (row, col, visible, blink, shape)                                                                                                                        |
| `dump-sixel`                           | Print live images and placements                                                                                                                                            |
| `dump-kbd`                             | Print the kitty keyboard-protocol flags and stack depth                                                                                                                     |
| `quit`                                 | End the run early; the app quits and the run succeeds                                                                                                                       |

#### portty UI commands

| Command                                                               | Description                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| --------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `screendump <path>`                                                   | Save the presented framebuffer as PNG (reads the backbuffer after the frame is presented)                                                                                                                                                                                                                                                                                                                                                                                                        |
| `renderdump <path>`                                                   | Render the terminal scene offscreen to PNG: fresh render pass, trimmed to content bounds, no panels/cursor; while the pager is open, its content                                                                                                                                                                                                                                                                                                                                                 |
| `dumpstate [path]`                                                    | Write the full terminal state as JSON (default location, or `path`; `-` = stdout)                                                                                                                                                                                                                                                                                                                                                                                                                |
| `present-held`                                                        | Re-present the cached scene with one blit; fails when no scene is cached                                                                                                                                                                                                                                                                                                                                                                                                                         |
| `diag`                                                                | Open the diagnostics report in the internal pager                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| `record-start <dir> [fps]`                                            | Start frame recording to directory at the target FPS (default 30), QOI format                                                                                                                                                                                                                                                                                                                                                                                                                    |
| `record-stop`                                                         | Stop frame recording and close the manifest                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| `panel <id> <col> <row> <cols> <rows> "title" "body" [level] [flags]` | Show a panel at a grid position (level: 0 info / 1 warning / 2 error; flags: 1 = no accent, 2 = no close button)                                                                                                                                                                                                                                                                                                                                                                                 |
| `panel_hide <id>`                                                     | Hide the panel with that ID                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| `mousemove <x> <y>`                                                   | Move the synthetic pointer to physical pixel coordinates                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| `mousedown <x> <y> [button] [clicks]`                                 | Press a mouse button (default left, 1 click). Pair with `mousemove` to drag                                                                                                                                                                                                                                                                                                                                                                                                                      |
| `mouseup <x> <y> [button] [clicks]`                                   | Release a mouse button                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| `sdl-key <down\|up\|repeat> <key> [mods...]`                          | Post a real SDL key event, so the backend's own key path runs; `repeat` sets SDL's autorepeat flag: `a`–`z`, `0`–`9`, `left`/`right`/`up`/`down`, `home`/`end`, `insert`/`delete`, `pageup`/`pagedown`, `f1`–`f12`, `enter`/`tab`/`escape`/`backspace`, `lshift`/`rshift`/`lctrl`/`rctrl`/`lalt`/`ralt`/`lsuper`/`rsuper`, `capslock`/`numlock`/`scrolllock`. Optional modifier names set the held modifiers: `shift`, `ctrl`, `alt`, `super`, `caps`, `num` (e.g. `sdl-key down up ctrl shift`) |
| `sdl-text <text>`                                                     | Post a real SDL text-input event, so the backend's own text path runs: how a script reproduces a compose or IME commit, which is text with no key event behind it. The text may be quoted and supports `\xNN` escapes (e.g. `sdl-text "\xc3\xa6"`)                                                                                                                                                                                                                                               |
| `drop <path> [path...]`                                               | Simulate a file drop: the paths paste as shell-quoted words; double-quote paths containing spaces                                                                                                                                                                                                                                                                                                                                                                                                |
| `drop-text <text>`                                                    | Simulate a text drop: pastes like clipboard text                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| `clipboard-set <text>`                                                | Put text on the system clipboard (`text/plain;charset=utf-8`; escapes expanded like `drop-text`)                                                                                                                                                                                                                                                                                                                                                                                                 |
| `clipboard-image <file>`                                              | Put a file on the clipboard as `image/png` (up to 16 MiB; the bytes are not decoded)                                                                                                                                                                                                                                                                                                                                                                                                             |
| `clipboard-clear`                                                     | Clear the system clipboard                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| `paste`                                                               | Run the paste action, exactly as Ctrl+Shift+V does                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| `winsize <width> <height>`                                            | Set the window pixel size (goes through the compositor resize path)                                                                                                                                                                                                                                                                                                                                                                                                                              |
| `display-scale <scale>`                                               | Simulate a display migration: fonts are re-rasterized for the new DPI and the grid is re-derived from the new cell size                                                                                                                                                                                                                                                                                                                                                                          |
| `assert-hover`                                                        | Fail unless an OSC-8 hyperlink is hovered                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| `assert-no-hover`                                                     | Fail if an OSC-8 hyperlink is hovered                                                                                                                                                                                                                                                                                                                                                                                                                                                            |

Dumps (`render`, `cursor`, `dump-sixel`, `dump-kbd`) go to stdout; the command log — including `FAIL` and `TIMEOUT` lines — goes to stderr, so `portty -S s.txt > out.txt` captures the dumps alone.

### Exit status

`portty -S FILE` exits 1 when the script fails to load or a command fails the
run (`assert-*`, a `wait-for`/`await-exit` timeout, or an extension command
error). It exits 0 on `quit` or normal end of file. The child's own exit
status is not propagated — assert it with `await-exit` + `assert-exit`. With
no `-S` flag, portty's exit status is unaffected.

While a script is running, the child exiting does not end the session: the
PTY close/exit is delivered to the script, so `await-exit`/`assert-exit` and
any later commands run. Once the script finishes, the app quits as it would
have without one.

### `send` vs `emit`

There are two separate input paths for scripts:

- **`send` / `sendln` / `raw`** write to the **PTY input** (the child process's stdin). Use these when you want to simulate a user typing into the shell. The shell must output escape sequences on stdout before coffer sees them.
- **`emit` / `emit-raw`** write directly to **coffer's terminal emulator**, bypassing the child. Use these when you want to feed VT sequences straight to the terminal without involving the shell.

For `send`, append `\r` or use `sendln` when you want the shell to execute the line:

```
# Simulate the user typing "echo hello" and pressing Return
sendln echo hello
wait 0.5
assert-contains hello
```

`send` with `printf` is the right way to make the shell emit terminal escape sequences:

```
# Correct: printf outputs the ESC bytes on stdout, coffer parses them
send printf '\\033[4mSingle\\033[0m'\r
wait 0.5
assert-contains Single
```

`emit` is useful when you want to bypass the shell entirely. Escape sequences are expanded by the script parser and fed straight to the VT engine:

```
emit \e[2J\e[H
emit \e[4mSingle\e[0m \e[4:2mDouble\e[0m\r\n
wait 0.5
assert-contains Single
assert-contains Double
```

Key points:

- Use `send`/`sendln` to simulate user input to the shell; use `emit` to drive the terminal directly.
- Inside `printf` arguments for `send`, use `\033` (not `\e`).
- `emit` supports `\e` and `\xNN` for arbitrary bytes; `send` does too, but those bytes go to the child stdin.
- `raw` / `emit-raw` are useful for binary input (e.g. `raw 03` for Ctrl-C, `raw 1a` for Ctrl-Z).

When a script is generated from a shell, the shell expands escapes before portty ever sees them. `printf 'send ls\n' > s.txt` writes a real newline and splits the line, so the send loses its newline and the run sits at a prompt forever. Write scripts with a quoted heredoc instead, where every backslash stays literal until portty reads it:

```bash
cat > /tmp/s.txt <<'EOF'
sendln echo hi
wait-for hi
screendump /tmp/out.png
quit
EOF
portty -S /tmp/s.txt
```

A capture needs a redraw. Rendering only runs when the terminal is dirty, so a `screendump` taken without a change re-captures the previous frame; identical PNGs between steps usually mean no redraw happened, not a frozen render.

### Example Scripts

Drive the terminal directly with `emit`:

```
# Run with: portty -S emit_demo.script
wait 0.5
emit \e[2J\e[H
emit \e[4mSingle underline\e[0m\r\n
emit \e[4:2mDouble underline\e[0m\r\n
emit \e[9mStrikethrough\e[0m\r\n
wait 0.5
assert-contains Single
assert-contains Strikethrough
screendump /tmp/portty-emit.png
wait 5.0
quit
```

Simulate a user typing commands with `send`/`sendln`:

```
# Run with: portty -S send_demo.script
wait 0.5
sendln clear
wait 0.5
send printf '\\033[4mSingle\\033[0m\r\n'\r
wait 0.5
send printf '\\033[9mStrikethrough\\033[0m\r\n'\r
wait 0.5
assert-contains Single
assert-contains Strikethrough
screendump /tmp/portty-send.png
wait 5.0
quit
```

### Waiting for output

`wait-for <text> [timeout-seconds]` suspends script execution until the given text appears in the unified buffer — scrollback plus the visible grid — checked on each event-loop pass as a case-sensitive substring, with the same matching as `assert-contains`. It's the tool for driving long-running interactive sessions (LLM agent loops, test suites, build pipelines) where you want to react the moment an application announces completion instead of hard-coding a duration. If the text never appears, the command fails the run after the timeout (default 600s):

```
# Run with: portty -S waitfor_demo.script
wait 0.5
sendln make -j16
wait-for "Build finished" 300
record-stop
quit
```

Use quotes around text containing spaces: `wait-for "END OF DEMO" 900`. The success message reports the row where the text matched (`found at row 12 after 87.3s`; a match in history reads `found at scrollback row -3 ...`).

Add the `line-end` anchor to match only rows that _end_ with the text (after trailing-space trim). This is the tool for completion markers in LLM/agent sessions: instructions and reasoning streams can mention the marker mid-line, but the real completion line ends with it:

```
wait-for "DEMO-COMPLETE-OVER" 900 line-end
```

Follow a `wait-for` with `render` to see exactly what the application printed when the wait completed:

```
wait-for "Build finished" 300
render
```

`render` prints every row padded to its width and prefixed with its unified row number (scrollback rows are negative); `render scrollback` and `render all` include history.

### Mouse and hover commands

`mousemove` simulates a mouse move to the given **physical** pixel coordinates. This is useful for testing hover states (such as OSC-8 hyperlink previews) without a real mouse or window server. Coordinates are in the same physical pixel space the app uses for cell math, so scale them by the content scale if testing on HiDPI displays.

The synthetic mouse starts at (0,0). If the link occupies the top-left of the grid, a single move onto it may be a no-op state transition — move off the target first, then onto it.

`mousedown` and `mouseup` simulate button presses at the same physical pixel coordinates. Holding the left button while moving (`mousedown` → `mousemove` → `mouseup`) drives the text-selection drag, which is otherwise hard to exercise headlessly:

```
# Run with: portty -S select_demo.script
wait 1.0
sendln echo select this text please
wait 0.5
mousedown 20 40
mousemove 200 40
mousemove 200 60
mouseup 200 60
dumpstate /tmp/portty-selection.json
quit
```

Hover an OSC-8 hyperlink to capture the hover preview:

```
# Run with: portty -S hover_demo.script
wait 0.5
emit \e[2J\e[H
emit \e]8;;https://example.com/some-long-url-path\e\\Hover me\e]8;;\e\\\r\n
wait 0.5
# Hover over the "Hover me" link (adjust x/y to match your layout)
mousemove 200 40
wait 1.0
assert-hover
screendump /tmp/portty-hover.png
wait 5.0
quit
```

`assert-hover` and `assert-no-hover` check whether an OSC-8 hyperlink is currently hovered, printing PASS or FAIL. These are useful for regression testing hover state management.

### Display-scale changes

`display-scale <scale>` simulates the window moving to a display with another scale factor. The compositor scale changes, the fonts are re-rasterized for the new DPI, the cell size moves, and the grid is derived from it again — the same path a real display migration takes:

```
# Run with: portty -S display_scale.script
wait 0.5
screendump /tmp/portty-1x.png
display-scale 2.0
wait 0.5
screendump /tmp/portty-2x.png
quit
```

### Frame Recording

`record-start` captures the framebuffer after each render at a target frame rate (default 30 FPS). Frames are written as QOI files (`frame_000001.qoi`, `frame_000002.qoi`, ...) — QOI encodes 15-33x faster than PNG with only ~20-40% larger files, enabling real-time capture at full frame rate.

A recording owns its directory: `record-start` requires a directory that does not exist or is empty, and always numbers frames from 1. Starting into a directory that already holds files fails with an error and leaves it untouched — use a fresh directory per recording (one per segment when recording several), and empty a directory before re-using it. The manifest is created exclusively and never deleted, so two portty instances cannot record into one directory at once: the second fails immediately.

A `frames.csv` manifest is written alongside the images with per-frame timestamps:

```csv
index,timestamp,filename
1,0.033,frame_000001.qoi
2,0.066,frame_000002.qoi
```

The timestamp is captured before each frame write, so gaps in timestamps indicate dropped frames. To detect drops:

```bash
awk -F, 'NR>1 {print $2}' frames.csv | \
  awk 'NR>1 {diff=$1-prev; if(diff>0.05) print "drop before frame "NR": "diff" sec gap"; prev=$1} NR==1{prev=$1}'
```

Example recording script:

```
record-start /tmp/frames 30
wait 5.0
record-stop
quit
```

## Configuration

portty can be configured with an INI-style config file called `portty.conf`. CLI flags always take precedence over config file values.

### File Locations

The first file found is used:

1. `./portty.conf` (project-level, current working directory)
2. `$XDG_CONFIG_HOME/portty/portty.conf` (defaults to `~/.config/portty/portty.conf`; on Windows, checked before APPDATA if set)
3. `%APPDATA%\portty\portty.conf` (Windows only)

### Example

```ini
# portty.conf
font = Cascadia Code-14
geometry = 120x40
hinting = light
verbose = false
word_chars = abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.:/?#[]@!$&'()*+,;=%~
scrollback = 1000
shell = /bin/bash
text_composition_strategy = kitty
dim_opacity = 0.6
bell = unfocused
ambiguous_wide = false
borderless = false
foreground = #f8f8f2
background = #282a36
cursor = bar
cursor_blink = true
cursor_color = #bd93f9
cursor_text_color = #282a36
```

### Available Keys

All keys are optional. Keys appear directly at the top level. Color values
take the XParseColor RGB forms: `#RGB`, `#RRGGBB`, `#RRRRRGGGGGGBBBBBB`, or
`rgb:R[/G[/B]]` (1–4 hex digits per component) — the same grammar the OSC
10/11/12 sequences use. Configured colors are the _seeds_: an application
can still recolor the terminal at runtime (OSC 10/11/12), and `OSC 110/111/112`/
RIS return to the configured values.

| Key                         | Values                                                | Default                        | Description                                                                                                                                                                                                                                             |
| --------------------------- | ----------------------------------------------------- | ------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `font`                      | Font family and size                                  | system default (`monospace`)   | Font family and size (e.g. `monospace-16`; a Fontconfig pattern on Linux). Windows uses the console's configured face when it is not set                                                                                                                |
| `geometry`                  | `COLSxROWS`                                           | `80x24`                        | Initial terminal dimensions                                                                                                                                                                                                                             |
| `hinting`                   | `none`, `light`, `normal`, `mono`                     | `light`                        | FreeType hinting mode                                                                                                                                                                                                                                   |
| `verbose`                   | `true`/`false`                                        | `false`                        | Debug output                                                                                                                                                                                                                                            |
| `word_chars`                | Character string                                      | `A-Za-z0-9_-./~`               | Characters treated as word for double-click                                                                                                                                                                                                             |
| `scrollback`                | Non-negative integer                                  | `1000`                         | Scrollback history lines (0 disables)                                                                                                                                                                                                                   |
| `shell`                     | Shell path (optionally with args)                     | `$SHELL`/`COMSPEC`             | Default shell when no `--` args given (e.g. `/bin/bash --norc`); falls back to `$SHELL` then `/bin/sh` on Unix, `$COMSPEC` then `cmd.exe` on Windows                                                                                                    |
| `text_composition_strategy` | `kitty`, `neutral`/`correct`, or `<gamma> <contrast>` | `neutral`                      | Glyph-weight curve on top of linear-light blending, luminance-aware on the GPU renderer (`kitty` = gamma 1.7 / contrast 30)                                                                                                                             |
| `dim_opacity`               | Number `0.0`–`1.0`                                    | `0.6`                          | Opacity of SGR 2 (dim/faint) foreground text: `0` blends fully into the cell background, `1` leaves dim text at full intensity                                                                                                                          |
| `bell`                      | `always`, `unfocused`, `none`                         | `unfocused`                    | When BEL shows the visual bell: on every beep, only while the window lacks focus, or never                                                                                                                                                              |
| `clipboard_read`            | `off`, `paste`, `always`                              | `paste`                        | How OSC 5522 clipboard reads are answered: `off` does not install the feature; `paste` answers type lists always and data only with the paste keypress's one-time password (single use, 30 s); `always` lets any program on the pty read your clipboard |
| `ambiguous_wide`            | `true`/`false`                                        | `false`                        | Render East Asian Ambiguous-width characters as 2 cells (opt-in; matches xterm `cjk` locale behavior)                                                                                                                                                   |
| `borderless`                | `true`/`false`                                        | `false`                        | Disable window decorations (title bar and borders) at startup (equivalent to `--borderless`)                                                                                                                                                            |
| `dump_dir`                  | Directory path                                        | `$XDG_STATE_HOME/portty/dumps` | Directory for `Ctrl+Shift+F7` terminal-state dumps (Windows: `%LOCALAPPDATA%\portty\dumps`; also `$PORTTY_DUMP_DIR`)                                                                                                                                    |
| `foreground`                | Color                                                 | `#f8f8f2`                      | Default foreground color — what `SGR 39` text and `OSC 10;?` resolve to                                                                                                                                                                                 |
| `background`                | Color                                                 | `#000000`                      | Default background color — the window clear color, `SGR 49` text, `OSC 11;?`                                                                                                                                                                            |
| `cursor`                    | `block`, `underline`, `bar` (aliases `hbar`, `vbar`)  | `block`                        | Cursor shape; also what DECSCUSR `CSI 7 SP q` and RIS restore to                                                                                                                                                                                        |
| `cursor_blink`              | `true`/`false`                                        | `true`                         | Cursor blinking; apps can still change it at runtime (DECSCUSR, `CSI ?12`)                                                                                                                                                                              |
| `cursor_color`              | Color                                                 | `#bd93f9`                      | Cursor fill color; also what `OSC 112` resets to                                                                                                                                                                                                        |
| `cursor_text_color`         | Color                                                 | unset (drawn normally)         | Glyph color under a block cursor (portty-only — no OSC sequence changes it)                                                                                                                                                                             |

Boolean values accept `true`/`false`, `yes`/`no`, or `1`/`0`. Lines starting with `#` or `;` are comments.

### Colors

The default 16-color ANSI palette is [Dracula](https://draculatheme.com) (per the [official spec](https://draculatheme.com/spec)), provided by coffer. The default terminal background is pitch-black (`#000000`), separate from the palette's AnsiBlack. An application can override any indexed entry at run time with OSC 4 (and restore it with OSC 104); the built-in values are what coffer's `cfr_default_palette_rgb()` reports.

`foreground`, `background` and `cursor_color` set the non-indexed default colors; every other entry comes from the palette above.

## Emoji Rendering Paradigm

portty uses [coffer](https://github.com/chestso/coffer) for terminal emulation and cell management, including UAX #11 + UAX #29 grapheme-cluster width computation. See coffer's README for details on width handling, continuation cells, and grapheme storage.

**The width contract is declared to child processes.** Every child portty spawns gets `PORTTY=1` (the identity marker) and `PORTTY_WIDTH=uts51` (the cell-width contract) in its environment. `uts51` means VS15 takes one cell where UTS #51 defines a text glyph for the base, and VS16 forces two — the rules the grid actually applies. A TUI can read the variable instead of maintaining a list of terminal names, and a change to the width engine moves the declaration with it. `TERM` still names the terminal, and `TERM_PROGRAM=ghostty` is unrelated: it exists so third-party keyboard-protocol allowlists opt in.

portty's renderer deliberately breaks the Unicode rule that VS15 (text presentation selector) forces text-only rendering. The guiding principle is **beauty over spec**: if the color emoji font has a glyph for a codepoint, portty prefers it — even when VS15 is present. VS15 only narrows the cell width to 1 column; it does not block access to the color emoji font. This is the same treatment already given to ambiguous-width symbols: they route to the color emoji font (if it carries the glyph) at 1-cell width. VS15 is just the explicit form of that.

**Coverage-aware emoji selection.** A codepoint routes to the color emoji font whenever the emoji font carries the glyph, regardless of VS15. Regional indicators are always emoji. When VS15 (U+FE0E) is present, the cell width is 1 column whenever UTS #51 defines a text glyph for the base (coffer's `CFR_TEXT_PRES` table — ⚡ U+26A1 narrows, a CJK ideograph or 😀 U+1F600 does not, having no narrow form), and routing to the color emoji font still happens if the glyph is available. Plain text-default emoji codepoints (Dingbats, Misc Symbols) without VS16 stay on the text font when the emoji font lacks the glyph — they are not silently downgraded to a missing-emoji glyph or routed through the emoji path only to fall back after shaping fails.

**Symbol-class glyphs preserve font design.** Dingbats, Misc Symbols, Misc Technical, Geometric Shapes, Supplemental Arrows-B, and Misc Symbols & Arrows rendered through a text font keep their natural design width and are centered horizontally in the cell (FreeType's left bearing is intentionally discarded because mono fonts often calibrate it to an oversized advance — e.g. Noto Sans Mono ✶ has advance 1.2×em with the ink centered in that wider advance). They sit on the typographic baseline vertically. No downscale is applied: portty never resamples non-emoji glyphs, which would visibly destroy crispness. Horizontal overhang into neighbor cells is allowed and handled cleanly by the two-pass row draw (backgrounds first, then glyphs).

**ZWJ sequences the font can't compose.** A cluster that shapes to more than one glyph — an emoji ZWJ sequence the emoji font has no ligature for, such as 🐦‍⬛ on a font predating Emoji 15.0 — has its components laid out across the cells the cluster occupies instead of being drawn glyph-on-glyph. Each component gets an advance-proportional slot and a whole-cell raster budget, and the ZWJ's own zero-advance placeholder is dropped. Composed sequences (one glyph) and baseline-anchored text runs are untouched: the latter already honor HarfBuzz's own x positions. See `rend_layout_shaped_run`.

**Nerd Fonts render inline as icon-class text glyphs.** NF codepoints live in the BMP Private Use Area and Supplementary PUA (U+E000–U+F8FF, U+F0000–U+FFFFD, U+100000–U+10FFFD). NF glyphs are sized like text — the font's outline data renders them at native cap-height, the same as a letter `A`. They take the plain text rendering path: no downscale, no min-fit clamp, FreeType's `bitmap_left` honored on the typographic baseline, horizontal overhang into neighbor cells absorbed by the two-pass row draw. Nerd Fonts v2 codepoints in U+F900–U+FAFF are translated to their v3 SPUA equivalents before shaping. Note the cell-width difference: coffer classifies the v2 range U+F900–U+FAFF as double-width (CJK Compatibility Ideographs), so a v2 codepoint occupies 2 cells in the grid, while the v3 SPUA range is ambiguous-width and occupies 1 cell by default (2 only with `ambiguous_wide`). The translation happens in the renderer after coffer has already assigned the cell width, so a v2 codepoint keeps its 2-cell slot even though the translated v3 glyph renders at 1-cell metrics. The icons are color-modulated by the foreground SGR color (NF glyphs are plain outlines, not COLR color emoji), unlike pre-modulated emoji.

**Renderer policy lives in `rend_common`.** The decisions above (emoji coverage routing, downscale gating, NF v2→v3, symbol-class horizontal centering) are factored into shared helpers — `rend_resolve_cell_style`, `rend_plan_glyph`, `rend_apply_glyph_layout`, `rend_layout_shaped_run`, plus `rend_downscale_bitmap`. The renderer (`rend_sdl3.c`) uses these and diverges from them only in atlas insertion and final placement. The invariant these helpers enforce: only the color-emoji pipeline ever resamples; everything else renders at FreeType's native metrics so crispness is preserved.

## Terminfo

portty ships a single terminfo entry under three aliases — `portty-vty-256color`, `portty-256color`, and `portty`. The default `TERM` is `portty-vty-256color`; the alternate names exist for users who prefer to set them.

The capability definitions live in coffer (`data/coffer.ti`, installed as `coffer-vty-256color`). portty's `data/portty.ti` is a two-line shim that `use=`s `coffer-vty-256color` and only contributes the portty aliases. coffer is the VT engine that emits and parses these sequences, so capabilities are defined once there and inherited by portty — no duplicate entry to drift out of sync. coffer installs its terminfo into the same `$(datadir)/terminfo` under the shared install prefix, and coffer must be installed before portty builds at all (it is portty's pkg-config dependency), so `tic` resolves the `use=` at install time.

`setaf`/`setab` are inherited unchanged from `xterm-256color` (via `coffer.ti`'s own `use=xterm-256color`), so the entry's capability strings stay within the restricted operator subset that Haskell `vty-unix`'s terminfo parser accepts. Truecolor is signalled via the `Tc` flag (which emacs, tmux, vte, alacritty, kitty, ghostty, and most modern TUIs honor) and via `COLORTERM=truecolor` for apps that read the env var directly. Extension caps added on top of `xterm-256color`: `Tc` (truecolor), `hs`/`tsl`/`fsl`/`dsl` (status line / window title), `Smulx` (extended underline styles), `Setulc` (underline color), `Sync` (synchronized output, DEC mode 2026).

The `RGB` flag is deliberately **not** advertised: its ncurses contract is "feed packed 24-bit ints to `setaf` and it'll DTRT," which would require a custom `setaf` outside the vty-unix parser subset. Truecolor consumers are expected to use `Tc` or `COLORTERM`.

On Linux and macOS, the entry is compiled and installed automatically by `make install` via `tic` (the Windows install does the same, warning instead of failing when ncurses is missing), so there is no separate install step. The child shell's `TERMINFO_DIRS` includes `$(datadir)/terminfo` (for the default prefix, `~/.local/share/terminfo`) and `~/.terminfo`, so user-installed entries are found without system-wide installation.

If you SSH to a remote host that lacks the entry, the remote shell will fall back to a generic terminal type. You can copy the compiled entry to the remote host:

```bash
infocmp portty-vty-256color | ssh remote-host 'tic -x -'
```

## GNU Emacs

portty ships `data/portty.el`, installed by `make install` to `$(datadir)/emacs/site-lisp/term/portty.el` (typically `~/.local/share/emacs/site-lisp/term/portty.el`). For the default prefix that directory is on Emacs's default `load-path`, and on POSIX portty also prepends `$(datadir)/emacs/site-lisp` to the child's `EMACSLOADPATH`, so `portty.el` loads without configuration. Between the gamma-correct rendering, working mouse, and the fixes below, `emacs -nw` in portty can look better than GUI Emacs 😜

### Automatic loading

Emacs loads terminal-specific initialization files at startup via `tty-run-terminal-initialization`. It searches for `term/<TERM>.el` in `load-path`, stripping hyphenated suffixes until it finds a match. With `TERM=portty-vty-256color`:

1. Looks for `term/portty-vty-256color.el` — not found
2. Strips `-vty-256color`, looks for `term/portty.el` — **found**

So `portty.el` loads automatically. No user configuration or `init.el` changes are needed. When loaded, it:

1. Loads Emacs's built-in `term/xterm.el` — reuses the entire xterm terminal initialization (keymaps, 256-color support, bracketed paste, focus tracking)
2. Explicitly enables `modifyOtherKeys` and `setSelection` via `xterm-extra-capabilities` — this avoids xterm version detection (which would not trigger for portty's `TERM`) and directly activates both features
3. Enables `xterm-mouse-mode` so the mouse works in `emacs -nw`

### Mouse support in `emacs -nw`

`portty.el` turns on `xterm-mouse-mode` during terminal initialization, so Emacs sends `DECSET 1000` (`?1000h`), `DECSET 1003` (`?1003h`), and the SGR mouse extension `DECSET 1006` (`?1006h`) on startup. portty parses those modes via coffer and forwards mouse events (including motion) to Emacs. No user configuration is required.

This is needed because Emacs does not enable xterm mouse tracking just because `TERM` is xterm-compatible. Emacs 31+ auto-enables `xterm-mouse-mode` only for a hardcoded allowlist of terminal names after querying XTVERSION (`Konsole`, `VTE`, `WezTerm`, `iTerm2`, `kitty`, `foot`), and portty isn't in that list. Emacs 30 has no XTVERSION-based auto-enable path at all. The terminal init file is the supported hook that works across both, and it runs for any Emacs version that loads `term/portty.el`.

On Emacs 31+, `portty.el` honors an explicit opt-out: if `xterm-mouse-mode` has already been called (for example `(xterm-mouse-mode -1)` in your init file), the auto-enable is skipped. On Emacs 30 that variable does not exist, so the mode is enabled unconditionally. Emacs 30 users who want mouse events to stay with the terminal instead of Emacs can opt out with:

```elisp
(add-hook 'tty-setup-hook (lambda () (xterm-mouse-mode -1)))
```

#### Verifying it loaded

To confirm the terminal init ran, check that `xterm-extra-capabilities` is bound (it's defined by `term/xterm.el`, which `portty.el` loads):

```elisp
(boundp 'xterm-extra-capabilities)  ; => t
```

### Emoji / VS16 width in `emacs -nw`

In `emacs -nw`, Emacs's `char-width-table` follows the baseline Unicode East-Asian-Width tables, which treat U+FE0F (Variation Selector-16, the emoji-presentation selector) as width 0 and most dual text/emoji base characters (e.g. U+2328 ⌨) as width 1. A compliant terminal such as portty renders base+VS16 as a 2-column wide glyph, so on Emacs ≤ 31 Emacs's idea of the cursor position can drift away from the terminal's, garbling the display on movement/redisplay. `portty.el` does not change Emacs's width tables; if you hit this, apply the workaround yourself:

```elisp
(set-char-table-range char-width-table #xFE0F 1)
(setq-default auto-composition-mode nil)
```

- **Emacs ≥ 32**: no workaround is needed. `tty-display-emoji-force-wide` (default `t`) makes `produce_composite_glyph` emit a padding glyph for recognized emoji sequences (base + VS16/modifier/ZWJ), so Emacs and the terminal agree on 2 columns. This needs `auto-composition-mode` ON, so don't apply the snippet above on Emacs 32+.

Reference: `etc/NEWS` under "Improved Emoji support on text-only terminals" (Emacs 32.1); `src/term.c` `composite_glyph_is_emoji_sequence` and `produce_composite_glyph`.

### Ctrl + non-letter keys

The legacy terminal encoding maps Ctrl + a traditional key to a C0 control byte: `Ctrl+A` is `0x01`, `Ctrl+[` is ESC, `Ctrl+Space` is NUL, `Ctrl+Backspace` is `0x08`, and so on. portty (via coffer) follows the kitty keyboard protocol's legacy tables exactly:

- a key with no entry in the Ctrl table is sent **untouched** by Ctrl, so `Ctrl+;` is `;` and `Ctrl+,` is `,` — the modifier is lost, which is the legacy encoding's documented limit;
- **Ctrl+Shift on a non-letter** folds the shifted form into the key and maps it through the Ctrl table, which is what kitty's reference encoder does: `Ctrl+Shift+_` (the minus/underscore key) is the `0x1f` byte readline binds as undo, `Ctrl+Shift+3` is `#`, and `Ctrl+Shift+;` is `:`. A **letter** under Ctrl+Shift keeps the CSI-u form with the unshifted codepoint and both modifier bits (`Ctrl+Shift+A` is `ESC[97;6u`), Shift folds into the key for Shift and Shift+Alt (`Alt+Shift+3` is `ESC #`), and `Ctrl+Shift+Space` stays the traditional NUL.

An application that needs every modifier combination unambiguously enables _Disambiguate_ (`ESC[>1u`): every Ctrl/Alt key, and bare `Escape`, then arrives as a CSI-u escape code, with the unshifted codepoint in the first parameter and the modifier bits (`1 + shift(1) + alt(2) + ctrl(4) + super(8)`) in the second. Emacs's `term/xterm.el` already installs `input-decode-map` entries for CSI-u sequences across Shift, Ctrl and Alt; because `portty.el` loads `term/xterm.el`, they are active by default.

### Kitty keyboard protocol

portty implements the protocol's five progressive enhancements — _Disambiguate_ (`ESC[>1u`), _Report event types_ (`ESC[>2u`), _Report alternate keys_ (`ESC[>4u`), _Report all keys as escape codes_ (`ESC[>8u`) and _Report associated text_ (`ESC[>16u`) — over the flag stack (`ESC[= flags ; mode u` to set, `ESC[> flags u` to push, `ESC[< n u` to pop, `ESC[? u` to query). The flag stack belongs to coffer; portty forwards each SDL key event with its event type and lets the engine encode it.

- **Disambiguate** turns bare `Escape` into `ESC[27u`, so it can no longer be mistaken for the start of an escape sequence, and routes the ambiguous Ctrl/Alt-modified text keys through CSI-u. `Ctrl+A` becomes `ESC[97;5u` instead of `0x01`, so the application can recover the Shift modifier and distinguish `Ctrl+A` from a literal `0x01` byte. A Shift-only text key keeps its character (`Shift+1` is still `!`), and `Enter`, `Tab` and `Backspace` keep their legacy bytes, so a shell stays typable after a program dies without popping the flag.
- **Report event types** adds the type as a sub-field of the modifiers parameter: a press is the default and is never written, a repeat is `:2` and a release is `:3`. A held left arrow is `ESC[D`, `ESC[1;1:2D`, `ESC[1;1:3D`. Without the flag a repeat is an ordinary press — the legacy encoding has no other way to report it — so holding `Backspace` or an arrow key in a shell behaves as it always did. A key that has an escape-code form reports its release too, including a plain text key (`q` released is `ESC[113;1:3u`); only bare `Enter`, `Tab` and `Backspace` keep their bytes and get no release without Report-all.
- **Report alternate keys** adds the shifted form as a sub-field of the key parameter while Shift is held, so a shortcut matcher can see both the unshifted key and what Shift produced (`Ctrl+Shift+A` is `ESC[97:65;6u`). The base-layout alternate (the physical PC-101 key, for non-US layouts) is not yet reported.
- **Report all keys as escape codes** makes every key a CSI-u key event, including text keys and the modifier keys. The first parameter is the **unshifted** codepoint (`A` and `a` are both 97), and Shift, Ctrl, Alt, Super and the lock bits travel in the modifiers parameter. SDL's text input is suppressed while the flag is on, so a key is never delivered twice. Keypad keys use their functional numbers here, and their plain-key equivalents in the legacy encoding.
- **Report associated text** (an enhancement to Report-all) appends the character the key would insert as a third parameter: `Shift+1` is `ESC[49;2;33u` (`33` is `!`), a plain `a` is `ESC[97;;97u`. An application reads the text field instead of guessing from the unshifted key and the modifiers, so shifted punctuation arrives correct on any layout. The text rides press and repeat only, never a release, and never when Ctrl/Alt/Super consume the key.

The flags live on a per-screen stack: the main and alternate screens keep independent stacks, so an editor that enables the protocol on its alt screen leaves the shell's main-screen flags alone. A push into the 16-entry stack evicts the oldest entry, a pop past the bottom resets to the legacy encoding, and `Ctrl+Delete` clears both screens' stacks.

## Dependencies

All platforms:

- coffer (VT engine, consumed via `pkg-config coffer >= 0.26.1`; source at https://github.com/chestso/coffer)
- SDL3 (>= 3.4.0)
- freetype2 (>= 2.13 for COLR v1 APIs)
- harfbuzz (>= 2.0)
- libpng
- ThorVG 1.0 or newer (optional, direct portty dependency for CPU Lottie rasterization; `--disable-lottie` builds without it)

The SDL3 backend uses SDL's GPU renderer for gamma-correct linear-light blending, so a working GPU backend is required **at runtime**: Vulkan on Linux, Direct3D 12 on Windows, Metal on macOS.

Linux only:

- fontconfig (font discovery)
- a Vulkan runtime (loader + ICD, e.g. `mesa-vulkan-drivers`) for the GPU renderer

macOS only:

- Core Text + Core Foundation (system frameworks, always available; SDL3 also links GameController, CoreHaptics, CoreMotion, and CoreMedia)

## plotty — Lottie Player

[plotty](contrib/plotty) is a Python TUI application that plays Lottie animations in portty using the APC protocol. It provides interactive playback with keyboard controls for pause, seek, speed, opacity, and layer toggling. The interface is themed with the [Dracula Theme](https://draculatheme.com/spec) color palette.

### Install

```bash
pip install contrib/plotty
```

Requires Python ≥ 3.10 and [Textual](https://textual.textualize.io/) (installed automatically as a dependency).

### Usage

```bash
# Play an animation (loops by default)
plotty animation.json

# Play once
plotty -L animation.json

# Start at 2× speed
plotty -s 2 animation.json

# Run inside portty
portty -- plotty animation.json
```

### Controls

| Key     | Action              |
| ------- | ------------------- |
| `space` | Pause / resume      |
| `←`/`→` | Seek -5 / +5 frames |
| `+`/`-` | Speed up / down     |
| `r`     | Restart             |
| `L`     | Toggle loop         |
| `b`     | Toggle bg/fg layer  |
| `[`/`]` | Opacity -/+ 10%     |
| `g`     | Toggle soft bg      |
| `?`     | Toggle help panel   |
| `q`     | Quit                |
| `Esc`   | Quit                |

## lottie-arcade — Lottie Game

[lottie-arcade](contrib/lottie-arcade) is a playable vector Breakout: the arena, ball, bricks and sparks are Lottie shapes rasterized by ThorVG, the score line below is real terminal text, and the rules run in Python. It redraws its actor document every tick through the APC protocol while the static half stays cached, which is how a Lottie animation can carry a game without an expression engine. On Windows the same documents travel in the OSC 5555 carrier that ConPTY keeps, and the game drives the console directly for raw input.

```bash
# From a shell inside portty
PYTHONPATH=contrib/lottie-arcade/src python3 -m lottie_arcade

# Watch it play itself
PYTHONPATH=contrib/lottie-arcade/src python3 -m lottie_arcade --auto
```

In `--auto` the game plays itself; touching any key takes over, and `q` quits.

| Key         | Action                           |
| ----------- | -------------------------------- |
| `←`/`→`     | Steer the paddle, held (`a`/`d`) |
| `space`     | Launch the ball, restart         |
| `p`         | Pause / resume                   |
| `r`         | Restart                          |
| `q` / `Esc` | Quit                             |

## Author

Thomas Christensen

## Credits

Third-party libraries portty builds against, all under permissive licenses:

- [QOI](https://github.com/phoboslab/qoi) — "Quite OK Image" format by Dominic Szablewski (MIT). Used by the frame recorder's QOI writer; the single header is downloaded to `third_party/qoi/` by `scripts/fetch-qoi.sh`, pinned to a specific commit since upstream has no version tags.
- [ThorVG](https://github.com/thorvg/thorvg) — vector graphics engine from the ThorVG project, originally by Samsung Electronics (MIT). Portty links `thorvg-1` and rasterizes Lottie frames on its CPU canvas, with coffer supplying the parsed JSON, frame selection and placements; `--disable-lottie` builds without it.

## License

MIT — see [COPYING](COPYING) for details.
