"""Tests for lottie_arcade.cli — the event loop must always read the keyboard.

The loop's shape matters more than it looks. Input used to be read only in
the idle branch, so attract mode ignored every key, and a tick that overran
the period starved the keyboard completely.
"""

from __future__ import annotations

import random

import pytest

import lottie_arcade.cli as cli
from lottie_arcade.cli import Layout, run
from lottie_arcade.game import Game, Phase


class Clock:
    """A monotonic clock that jumps 20 ms per reading, so every pass ticks."""

    def __init__(self) -> None:
        self.now = 100.0

    def monotonic(self) -> float:
        self.now += 0.02
        return self.now


@pytest.fixture
def clock(monkeypatch):
    fake = Clock()
    monkeypatch.setattr(cli.time, "monotonic", fake.monotonic)
    return fake


class FakeTerminal:
    """A terminal that hands out one queued chunk per read."""

    def __init__(self, chunks: list[bytes], ticks_allowed: int = 50) -> None:
        self.chunks = list(chunks)
        self.ticks_allowed = ticks_allowed
        self.ticks = 0
        self.loads: list[tuple[int, dict]] = []
        self.texts: list[str] = []
        self.written = b""

    def size(self) -> tuple[int, int]:
        self.ticks += 1
        if self.ticks > self.ticks_allowed:
            raise AssertionError("the loop stopped reading the keyboard")
        return (80, 24)

    def wait_input(self, timeout: float) -> bytes:
        return self.chunks.pop(0) if self.chunks else b""

    def load(self, anim_id: int, lottie: dict, **kwargs) -> None:
        self.loads.append((anim_id, kwargs))

    def delete(self, anim_id: int) -> None:
        pass

    def write(self, data: bytes) -> None:
        self.written += data

    def text(self, row: int, col: int, text: str, sgr: str = "") -> None:
        self.texts.append(text)


def make_game() -> Game:
    return Game(rng=random.Random(11))


def test_attract_mode_quits_on_q(clock) -> None:
    """--auto used to sleep instead of read, so q and p did nothing."""
    term = FakeTerminal([b"q"])
    run(term, make_game(), Layout.fit(80, 24), 60.0, auto=True)
    assert term.loads  # the scene was placed before the key arrived


def test_a_touch_takes_over_from_the_autopilot(clock) -> None:
    term = FakeTerminal([b"", b"p", b"q"])
    game = make_game()
    run(term, game, Layout.fit(80, 24), 60.0, auto=True)

    # The autopilot launched the ball, then 'p' paused it and handed over.
    assert game.phase is Phase.PAUSED
    assert game.held is False
    assert game.score == 0


def test_a_late_loop_still_reads_input(clock) -> None:
    """With the loop permanently behind, the keyboard must not starve."""
    term = FakeTerminal([b"q"])
    run(term, make_game(), Layout.fit(80, 24), 1000.0, auto=False)


def test_plain_mode_reads_the_same_path(clock) -> None:
    term = FakeTerminal([b"q"])
    run(term, make_game(), Layout.fit(80, 24), 60.0, auto=False)
    assert term.loads and term.texts


def test_attract_mode_moves_the_paddle_under_the_ball() -> None:
    game = make_game()
    game.launch()
    game.ball_x = 400.0
    game.vy = 200.0  # falling on the right
    before = game.paddle_x

    cli._autopilot(game)
    assert game.steer == 1
    for _ in range(5):
        game.update(0.05)
        cli._autopilot(game)
    assert game.paddle_x > before


def test_layout_keeps_the_hud_inside_the_screen() -> None:
    layout = Layout.fit(80, 24)
    assert layout.arena_rows + 3 <= 24
    assert layout.help_row <= 24
    assert layout.status_row < layout.help_row
