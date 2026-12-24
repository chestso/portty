# plotty

A Python TUI application that plays Lottie animations in [portty](https://github.com/chestso/portty),
using the coffer Lottie APC protocol.

## Theme

The interface uses the [Dracula Theme](https://draculatheme.com/spec) color
palette (Dracula Classic). Colors are referenced by token name in the CSS —
`{{Purple}}`, `{{Background Dark}}`, `{{Comment}}` — and resolved from
`src/plotty/assets/dracula.json`. Add a token there and reference it as
`{{Token Name}}` in `src/plotty/tui.py` to extend the palette.

## Installation

Requires Python ≥ 3.10 and [Textual](https://textual.textualize.io/) (installed automatically as a dependency).

```bash
pip install contrib/plotty   # from the portty checkout
# or, from this directory:
pip install .
```

## Usage

```bash
plotty [options] <file.json>

# Run inside portty
portty -- plotty animation.json

# Play once, or start at 2x speed
plotty -L animation.json
plotty -s 2 animation.json
```

### Options

| Flag                   | Description                              |
| ---------------------- | ---------------------------------------- |
| `-l`, `--loop`         | Loop playback (default)                  |
| `-L`, `--no-loop`      | Play once and exit                       |
| `-s`, `--speed <rate>` | Playback speed multiplier (default: 1.0) |
| `--bg`                 | Render as background layer               |
| `--opacity <val>`      | Opacity 0.0–1.0 (default: 1.0)           |

### Controls

| Key       | Action                                  |
| --------- | --------------------------------------- |
| `space`   | Pause / resume                          |
| `←`/`→`   | Seek −5 / +5 frames                     |
| `+`/`−`   | Speed up / slow down                    |
| `r`       | Restart from frame 0                    |
| `L`       | Toggle loop                             |
| `b`       | Toggle background/foreground layer      |
| `[`/`]`   | Decrease / increase opacity (10% steps) |
| `g`       | Toggle soft background                  |
| `?`       | Toggle help panel                       |
| `q`/`Esc` | Quit                                    |
