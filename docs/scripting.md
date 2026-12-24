# Scripting

portty includes a built-in scripting harness for automated debugging and regression testing. Scripts are plain-text files loaded via the `-S` / `--script` CLI flag. The runner executes one command per event-loop pass, so you can drive the terminal, inspect its state, and capture screenshots at precise points; a `wait`, `wait-for` or `await-exit` arms an event timer instead of polling, so the loop keeps servicing output while the script waits.

The script engine and its core vocabulary live in coffer (`include/coffer/script.h`, also used by the `coffer` CLI; design notes in [script-engine-design.md](https://github.com/chestso/coffer/blob/master/docs/script-engine-design.md)). portty registers the UI commands listed below.

```bash
portty --script debug.txt -- my-shell
```

## Script File Format

One command per line. Lines starting with `#` and blank lines are ignored. The `send`, `sendln`, `emit` and `wait-for` commands expand `\n`, `\r`, `\t`, `\e` (ESC), `\xNN`, and `\\`; `\033` is deliberately left alone so it reaches a `printf` argument intact. `assert-contains`/`assert-not-contains` take their text literally. Surrounding quotes — double or single — are stripped.

## Commands

### Core commands (shared with coffer)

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

### portty UI commands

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

## Exit status

`portty -S FILE` exits 1 when the script fails to load or a command fails the
run (`assert-*`, a `wait-for`/`await-exit` timeout, or an extension command
error). It exits 0 on `quit` or normal end of file. The child's own exit
status is not propagated — assert it with `await-exit` + `assert-exit`. With
no `-S` flag, portty's exit status is unaffected.

While a script is running, the child exiting does not end the session: the
PTY close/exit is delivered to the script, so `await-exit`/`assert-exit` and
any later commands run. Once the script finishes, the app quits as it would
have without one.

## `send` vs `emit`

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

## Example Scripts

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

## Waiting for output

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

## Mouse and hover commands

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

## Display-scale changes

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

## Frame Recording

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
