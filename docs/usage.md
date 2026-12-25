# Using portty

Running, configuring and operating portty. Related pages: [keyboard.md](keyboard.md), [scripting.md](scripting.md), [emacs.md](emacs.md) and [features.md](features.md).

## Running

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

## CLI Flags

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
| `-S FILE` / `--script FILE` | Run script FILE (see [Scripting](scripting.md))                 |
| `-W` / `--ambiguous-wide`   | Render ambiguous-width chars as 2 cells                         |
| `-B` / `--borderless`       | Disable window decorations (title bar and borders)              |

## Keyboard Shortcuts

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

## Terminal Reset

A program can leave the terminal in a mode the shell cannot talk to: the usual case is a TUI that enables the [kitty keyboard protocol](https://sw.kovidgoyal.net/kitty/keyboard-protocol/) (`CSI > flags u`) and dies without popping it. Every `Ctrl`+key is then sent as `CSI 97;5u` instead of a control byte, `Enter` stops submitting the line, and the shell looks like it is echoing escape codes.

`Ctrl+Delete` (the same chord as kitty's `kitty_mod+delete` "reset terminal") clears that state: the kitty keyboard flags, xterm `modifyOtherKeys`, application cursor keys (`DECCKM`), application keypad, mouse reporting and focus reporting all go back to their defaults. The screen and the scrollback are left alone. A notification panel names what was stuck.

`Ctrl+Shift+F8` does the full reset — the same thing the shell command `reset` does: the screen, the scrollback and every mode go back to their initial state, and the terminal line discipline is restored so a program that died in raw mode does not leave the shell without echo.

portty also pops the kitty keyboard flags on its own when the program that pushed them is gone (detected on POSIX from the terminal's foreground process group), so a crashed TUI normally cannot leave the shell unusable in the first place.

## Notification Panels

Notification text appears in a full-width panel at the top of the grid and disappears on its own: the destination of a `Ctrl+Shift+F7` state dump (or the reason it failed), failures to open an OSC-8 link, the keyboard-protocol reset notice, and the visual bell. The text is left-aligned in the panel; the accent stripe is coloured by severity — blue for information, yellow for warnings, red for errors.

## Clipboard reads

portty answers the read side of kitty's clipboard protocol (OSC 5522). When a program enables paste events (`CSI ? 5522 h`), portty's paste action — Ctrl+Shift+V or right-click paste — does not paste text: it sends the program a paste event carrying the clipboard's type list and a one-time password. The program then asks for one type with that password.

The paste keypress is the consent. portty issues the password only when you paste; it is 128 bits from the OS random source, valid for 30 seconds, compared in constant time, and consumed by the first successful data request (a wrong or empty password does not use it up). The `clipboard_read` config key selects the policy:

- `paste` (default) — type-list requests are always answered; a data request needs the one-time password from a paste keypress.
- `always` — any program on the pty may read the clipboard, with or without a password (this lets anything on the pty read your clipboard).
- `off` — the feature is not installed at all: capability probes (`CSI ? 5522 $ p`) answer 0 and read requests get no reply.

OSC 52 read queries stay refused. Clipboard reads travel in-band through the terminal, so over SSH the paste key reads the clipboard of the machine you are sitting at (where the terminal runs), not the remote machine's — a job the external helper commands cannot do.

When the clipboard holds no text but carries a file manager copy (`text/uri-list`, with `x-special/gnome-copied-files` as fallback), the paste action pastes the local files' paths as shell-quoted words, exactly like a file drop.

When the clipboard holds no text but advertises an `image/*` type, the paste action sends an empty bracketed paste (`CSI 200~` immediately followed by `CSI 201~`) if the child enabled bracketed paste, so a TUI can tell that the clipboard holds an image; with bracketed paste off it sends nothing.

## Diagnostics Report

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

| Key                         | Values                                                | Default                        | Description                                                                                                                                                                                                                                                                                         |
| --------------------------- | ----------------------------------------------------- | ------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `font`                      | Font family and size                                  | system default (`monospace`)   | Font family and size (e.g. `monospace-16`; a Fontconfig pattern on Linux). Windows uses the console's configured face when it is not set                                                                                                                                                            |
| `geometry`                  | `COLSxROWS`                                           | `80x24`                        | Initial terminal dimensions                                                                                                                                                                                                                                                                         |
| `hinting`                   | `none`, `light`, `normal`, `mono`                     | `light`                        | FreeType hinting mode                                                                                                                                                                                                                                                                               |
| `verbose`                   | `true`/`false`                                        | `false`                        | Debug output                                                                                                                                                                                                                                                                                        |
| `word_chars`                | Character string                                      | `A-Za-z0-9_-./~`               | Characters treated as word for double-click                                                                                                                                                                                                                                                         |
| `scrollback`                | Non-negative integer                                  | `1000`                         | Scrollback history lines (0 disables)                                                                                                                                                                                                                                                               |
| `shell`                     | Shell path (optionally with args)                     | `$SHELL`/`COMSPEC`             | Default shell when no `--` args given (e.g. `/bin/bash --norc`); falls back to `$SHELL` then `/bin/sh` on Unix, `$COMSPEC` then `cmd.exe` on Windows                                                                                                                                                |
| `text_composition_strategy` | `kitty`, `neutral`/`correct`, or `<gamma> <contrast>` | `neutral`                      | Glyph-weight curve on top of linear-light blending, luminance-aware on the GPU renderer (`kitty` = gamma 1.7 / contrast 30)                                                                                                                                                                         |
| `dim_opacity`               | Number `0.0`–`1.0`                                    | `0.6`                          | Opacity of SGR 2 (dim/faint) foreground text: `0` blends fully into the cell background, `1` leaves dim text at full intensity                                                                                                                                                                      |
| `bell`                      | `always`, `unfocused`, `none`                         | `unfocused`                    | When BEL shows the visual bell: on every beep, only while the window lacks focus, or never                                                                                                                                                                                                          |
| `clipboard_read`            | `off`, `paste`, `always`                              | `paste`                        | How OSC 5522 clipboard reads are answered: `off` does not install the feature; `paste` answers type lists always and data only with the paste keypress's one-time password (single use, 30 s); `always` lets any program on the pty read your clipboard                                             |
| `ambiguous_wide`            | `true`/`false`                                        | `false`                        | Render East Asian Ambiguous-width characters as 2 cells (opt-in; matches xterm `cjk` locale behavior)                                                                                                                                                                                               |
| `borderless`                | `true`/`false`                                        | `false`                        | Disable window decorations (title bar and borders) at startup (equivalent to `--borderless`)                                                                                                                                                                                                        |
| `dump_dir`                  | Directory path                                        | `$XDG_STATE_HOME/portty/dumps` | Directory for `Ctrl+Shift+F7` terminal-state dumps (Windows: `%LOCALAPPDATA%\portty\dumps`; also `$PORTTY_DUMP_DIR`)                                                                                                                                                                                |
| `foreground`                | Color                                                 | `#f8f8f2`                      | Default foreground color — what `SGR 39` text and `OSC 10;?` resolve to                                                                                                                                                                                                                             |
| `background`                | Color                                                 | `#000000`                      | Default background color — the window clear color, `SGR 49` text, `OSC 11;?`                                                                                                                                                                                                                        |
| `cursor`                    | `block`, `underline`, `bar` (aliases `hbar`, `vbar`)  | `block`                        | Cursor shape; also what DECSCUSR `CSI 7 SP q` and RIS restore to                                                                                                                                                                                                                                    |
| `cursor_blink`              | `true`/`false`                                        | `true`                         | Cursor blinking; apps can still change it at runtime (DECSCUSR, `CSI ?12`)                                                                                                                                                                                                                          |
| `present_settle`            | `true`/`false`                                        | `true`                         | Wait for PTY output to go quiet (2 ms, capped at 12 ms) before presenting; the fallback turns off for the rest of the session once synchronized output (DECSET 2026) has been seen. `false` presents each parsed chunk immediately (lowest latency; programs without 2026 may tear on large writes) |
| `cursor_color`              | Color                                                 | `#bd93f9`                      | Cursor fill color; also what `OSC 112` resets to                                                                                                                                                                                                                                                    |
| `cursor_text_color`         | Color                                                 | unset (drawn normally)         | Glyph color under a block cursor (portty-only — no OSC sequence changes it)                                                                                                                                                                                                                         |

Boolean values accept `true`/`false`, `yes`/`no`, or `1`/`0`. Lines starting with `#` or `;` are comments.

### Colors

The default 16-color ANSI palette is [Dracula](https://draculatheme.com) (per the [official spec](https://draculatheme.com/spec)), provided by coffer. The default terminal background is pitch-black (`#000000`), separate from the palette's AnsiBlack. An application can override any indexed entry at run time with OSC 4 (and restore it with OSC 104); the built-in values are what coffer's `cfr_default_palette_rgb()` reports.

`foreground`, `background` and `cursor_color` set the non-indexed default colors; every other entry comes from the palette above.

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
