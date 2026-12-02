"""lottie_arcade.cli — the event loop, the layout and the text HUD."""

from __future__ import annotations

import argparse
import sys
import time
from dataclasses import dataclass

from . import render
from .game import DESIGN_W, PADDLE_W, START_LIVES, Phase, Game
from .keys import decode_keys
from .transport import Terminal

BG_ID = 1
FX_ID = 2


@dataclass
class Layout:
    """The cell regions: a title row, the arena, then two HUD rows."""

    cols: int
    rows: int
    arena_col: int = 1
    arena_row: int = 1
    arena_cols: int = 0
    arena_rows: int = 0

    @classmethod
    def fit(cls, cols: int, rows: int) -> "Layout":
        arena_cols = max(16, cols - 2)
        arena_rows = max(8, rows - 3)
        return cls(cols, rows, 1, 1, arena_cols, arena_rows)

    @property
    def title_row(self) -> int:
        return self.arena_row  # 1-based row above the arena

    @property
    def status_row(self) -> int:
        return self.arena_row + self.arena_rows + 1

    @property
    def help_row(self) -> int:
        return self.arena_row + self.arena_rows + 2


def _sgr(hex_colour: str) -> str:
    value = hex_colour.lstrip("#")
    r, g, b = (int(value[i : i + 2], 16) for i in (0, 2, 4))
    return f"\x1b[38;2;{r};{g};{b}m"


CYAN = _sgr("#7dd3fc")
ROSE = _sgr("#ff5f6d")
AMBER = _sgr("#ffe066")
VIOLET = _sgr("#c084fc")
DIM = _sgr("#5b6478")
BOLD = "\x1b[1m"


class Hud:
    """The text below (and above) the animation: real cells, not vectors."""

    def __init__(self, term: Terminal, layout: Layout) -> None:
        self.term = term
        self.layout = layout
        self._last: dict[int, str] = {}

    def forget(self) -> None:
        """Drop the cache so every line is redrawn at its new position."""
        self._last.clear()

    def _line(self, row: int, parts: list[tuple[str, str]]) -> None:
        """Draw one centred line from (text, colour) parts, clipped to width."""
        width = self.layout.cols - 1
        visible = sum(len(text) for text, _ in parts)
        if visible > width:
            room = width
            clipped: list[tuple[str, str]] = []
            for text, colour in parts:
                if room <= 0:
                    break
                clipped.append((text[:room], colour))
                room -= len(text[:room])
            parts = clipped
            visible = sum(len(text) for text, _ in parts)

        col = max(1, (self.layout.cols - visible) // 2 + 1)
        text = "".join(colour + body for body, colour in parts)
        if self._last.get(row) == text:
            return
        self._last[row] = text
        self.term.text(row, col, text)

    def draw(self, game: Game) -> None:
        self._line(
            self.layout.title_row,
            [("LOTTIE ARCADE / VECTORBREAK", BOLD + VIOLET)],
        )

        hearts = "♥" * game.lives + "·" * max(0, START_LIVES - game.lives)
        self._line(
            self.layout.status_row,
            [
                ("SCORE ", CYAN),
                (f"{game.score:05d}   ", CYAN + BOLD),
                ("LIVES ", ROSE),
                (f"{hearts}   ", ROSE + BOLD),
                ("LEVEL ", AMBER),
                (f"{game.level}   ", AMBER + BOLD),
                ("BRICKS ", DIM),
                (f"{game.remaining}", DIM),
            ],
        )

        self._line(self.layout.help_row, [(self._help(game), DIM)])

    @staticmethod
    def _help(game: Game) -> str:
        if game.phase is Phase.READY:
            return "SPACE launch    ←/→ steer    P pause    Q quit"
        if game.phase is Phase.PAUSED:
            return "PAUSED — P to resume, Q to quit"
        if game.phase is Phase.OVER:
            return "GAME OVER — R to restart, Q to quit"
        if game.phase is Phase.CLEAR:
            return "LEVEL CLEAR"
        if game.phase is Phase.DEAD:
            return ""
        return "←/→ steer    P pause    Q quit"


def _autopilot(game: Game) -> None:
    """Play the game for the demo: chase the ball, lagging like a person."""
    if game.phase is Phase.READY:
        game.launch()
        return
    if game.phase is not Phase.PLAY:
        return
    # Aim where the ball will come down, and only when it is coming down.
    target = DESIGN_W / 2 - PADDLE_W / 2
    if game.vy > 0:
        target = game.ball_x - PADDLE_W / 2 + (game.ball_x - DESIGN_W / 2) * 0.05
    delta = target - game.paddle_x
    if abs(delta) < 5.0:
        game.steer_directly(0)
    else:
        game.steer_directly(1 if delta > 0 else -1)


STEERING = {"left": "left", "a": "left", "right": "right", "d": "right"}


def _handle(game: Game, key: str, kind: str) -> bool:
    """Apply one key event; returns False when the game should quit.

    Steering is held state: the paddle moves every tick while a key is down,
    so the speed is the game's, not the keyboard's repeat rate. A terminal
    that reports no releases still works through Game.hold()'s fallback.
    """
    if key in STEERING:
        direction = STEERING[key]
        if kind == "release":
            game.release(direction)
        else:
            game.hold(direction)
        return True

    if kind == "release":
        return True  # nothing else acts on a release
    if key in ("q", "ctrl-c", "esc"):
        return False
    if key == "space":
        if game.phase is Phase.READY:
            game.launch()
        elif game.phase is Phase.OVER:
            game.restart()
    elif key == "p" and kind == "press":
        game.toggle_pause()
    elif key == "r":
        game.restart()
    return True


def run(term: Terminal, game: Game, layout: Layout, fps: float, auto: bool) -> None:
    hud = Hud(term, layout)

    def region() -> dict:
        return dict(
            row=layout.arena_row,
            col=layout.arena_col,
            cols=layout.arena_cols,
            rows=layout.arena_rows,
        )

    def place() -> None:
        area = region()
        term.load(BG_ID, render.bg_document(game), **area)
        term.load(FX_ID, render.fx_document(game), **area)

    place()
    bricks_sent = game.remaining
    hud.draw(game)

    period = 1.0 / fps
    last = time.monotonic()
    next_tick = last + period
    pending = b""
    over_at: float | None = None
    autopilot = auto

    running = True
    while running:
        # Always read input first: a tick that overruns the period must not
        # starve the keyboard, and attract mode must still honour keys.
        timeout = next_tick - time.monotonic()
        data = term.wait_input(timeout if timeout > 0.0 else 0.0)
        if data:
            keys, pending = decode_keys(pending + data)
            for key, kind in keys:
                # Touching the keyboard in attract mode hands over control.
                autopilot = False
                running = _handle(game, key, kind)
                if not running:
                    break
        if not running:
            break

        now = time.monotonic()
        if now < next_tick:
            continue

        dt = min(now - last, 0.1)
        last = now
        next_tick += period
        if next_tick < now:
            next_tick = now + period

        if term.size() != (layout.cols, layout.rows):
            layout = Layout.fit(*term.size())
            hud.layout = layout
            hud.forget()
            term.write(b"\x1b[2J")
            place()
            bricks_sent = game.remaining

        if autopilot:
            if game.phase is Phase.OVER:
                over_at = now if over_at is None else over_at
                if now - over_at > 2.5:
                    game.restart()
                    over_at = None
            else:
                over_at = None
            _autopilot(game)

        game.update(dt)

        if game.remaining != bricks_sent:
            bricks_sent = game.remaining
            term.load(BG_ID, render.bg_document(game), **region())

        if game.dirty:
            term.load(FX_ID, render.fx_document(game), **region())

        hud.draw(game)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="lottie-arcade",
        description="A vector Breakout drawn with Lottie in portty",
    )
    parser.add_argument("--fps", type=float, default=60.0, help="ticks per second")
    parser.add_argument(
        "--auto",
        action="store_true",
        help="play by itself (attract mode, useful for captures)",
    )
    args = parser.parse_args(argv)

    if not sys.stdin.isatty():
        parser.error("the arcade needs a terminal; run it inside portty")

    term = Terminal()
    game = Game()
    layout = Layout.fit(*term.size())

    term.raw()
    term.enter_screen()
    try:
        run(term, game, layout, args.fps, args.auto)
    except KeyboardInterrupt:
        pass
    finally:
        term.delete(FX_ID)
        term.delete(BG_ID)
        term.leave_screen()
        term.close()
    return 0
