# lottie-arcade

A vector Breakout that runs inside [portty](https://github.com/chestso/portty):
the arena, ball, bricks and sparks are Lottie shapes rasterized by ThorVG, the
score line underneath is ordinary terminal text, and the game rules live in
Python.

Start it from a shell inside portty — it writes the APC sequences straight to
the terminal it is already attached to, and never starts a terminal of its own:

```bash
PYTHONPATH=contrib/lottie-arcade/src python3 -m lottie_arcade
```

or install it as a command:

```bash
pip install contrib/lottie-arcade
lottie-arcade

# Watch it play itself
lottie-arcade --auto
```

It needs a terminal that speaks the coffer Lottie protocol — portty. In another
emulator the APC sequences are silently ignored and nothing appears.

### Windows

portty on Windows carries the child's output through ConPTY, which strips APC
and hands the program a console instead of a tty. The transport covers both:
documents travel in coffer's OSC 5555 carrier, which ConPTY does pass through;
raw input comes from `SetConsoleMode` (virtual terminal input, no line editing,
no quick-edit freeze) read by a thread, because a console handle is not
selectable; the console is switched to UTF-8 so the HUD's arrows and hearts
survive; and output goes out in console-buffer-sized pieces, since a console
handle drops a single large write. Run it from the same MSYS2 shell as
everywhere else — `python3` there is the UCRT64 interpreter, and `PYTHONPATH`
is translated for it.

## Controls

| Key         | Action                       |
| ----------- | ---------------------------- |
| `←` / `→`   | Steer the paddle (`a` / `d`) |
| `space`     | Launch the ball, restart     |
| `p`         | Pause / resume               |
| `r`         | Restart                      |
| `q` / `Esc` | Quit                         |

`--auto` plays the game by itself (attract mode), which is what the capture in
the portty test suite uses. Touching any key hands control back to you, and `q`
still quits. `--fps N` changes the tick rate (default 60).

## How it works

The games at [lottie.games](https://lottie.games/) embed JavaScript in the
Lottie JSON: the player compiles each expression and evaluates it every frame,
so the animation file is the game. ThorVG has no expression engine, so the
arcade takes the other route — **the rules stay in Python and the document is
the frame**.

Two animations are placed over the same cell region:

- **`bg`** (id 1) holds what does not move: the gradient field, the rails and
  the surviving bricks. It is uploaded once and re-uploaded only when a brick
  breaks, so its texture stays cached in the renderer.
- **`fx`** (id 2) holds what does move: the paddle, the ball and its trail, the
  shards and the impact rings. It is rebuilt from the game state on every tick
  and re-uploaded with `load`, which replaces the document in place and keeps
  its placement.

A tick is therefore: read keys, step the simulation, build a `fx` document
(2–10 KB of JSON), base64 it into one APC sequence (an OSC 5555 on Windows,
which is the same payload in the carrier ConPTY keeps), and update the HUD if a
number changed.

Steering is held state, not key repeat: on entry the game pushes the kitty
keyboard protocol's _report event types_ flag (`ESC[>2u`, popped on exit), so
portty tags a held arrow with `:2` and its release with `:3`. The paddle then
moves `PADDLE_SPEED * dt` every tick while a key is down, which makes its speed
the game's rather than the desktop's autorepeat setting. A terminal that
ignores the push still works: the first press falls back to a 160 ms repeat
window, and the first release event switches the game over to exact reporting
for good. The simulation works in the document's 480×360 design units;
`fit: "contain"` scales the raster to the cell region, so the game never needs
the terminal's pixel size and looks right at any window size.

Lottie lists shapes **top-first**, the opposite of painter order, so
`doc.shape_layer` takes its groups back-to-front and reverses them. That one
line is the difference between a game and a screenshot of a gradient.

Files:

| File                             | Role                                      |
| -------------------------------- | ----------------------------------------- |
| `src/lottie_arcade/doc.py`       | Lottie shapes, groups, layers, documents  |
| `src/lottie_arcade/game.py`      | simulation, collisions, levels, particles |
| `src/lottie_arcade/render.py`    | game state → `bg` and `fx` documents      |
| `src/lottie_arcade/transport.py` | APC/OSC output, raw mode, cursor, text    |
| `src/lottie_arcade/keys.py`      | raw bytes → key names                     |
| `src/lottie_arcade/cli.py`       | event loop, layout, HUD                   |

## Tests

```bash
python3 -m pytest contrib/lottie-arcade/tests
```

The end-to-end check lives with the rest of portty's suite:
`tests/test-lottie-arcade.sh` starts the game in headless portty, asserts the
HUD reached the grid and that the raster contains brick pixels.
