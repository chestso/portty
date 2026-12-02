"""Tests for lottie_arcade.game — the physics and the level rules."""

from __future__ import annotations

import random

from lottie_arcade.game import (
    BALL_R,
    BRICK_H,
    BRICK_W,
    DESIGN_W,
    FIELD_LEFT,
    HOLD_WINDOW,
    PADDLE_W,
    PADDLE_Y,
    START_LIVES,
    Brick,
    Game,
    Phase,
)


def fresh() -> Game:
    game = Game(rng=random.Random(7))
    game.launch()
    return game


def park_ball(game: Game, x: float, y: float, vx: float, vy: float) -> None:
    game.ball_x, game.ball_y = x, y
    game.vx, game.vy = vx, vy
    game.phase = Phase.PLAY


def test_launch_leaves_the_paddle_heading_up() -> None:
    game = Game(rng=random.Random(1))
    game.launch()
    assert game.phase is Phase.PLAY
    assert game.vy < 0
    assert game.held is False


def test_left_wall_reverses_the_ball() -> None:
    game = fresh()
    park_ball(game, FIELD_LEFT + BALL_R + 2.0, 200.0, -400.0, 0.0)
    game.update(1 / 60)
    assert game.vx > 0
    assert game.ball_x >= FIELD_LEFT + BALL_R


def test_brick_break_scores_and_spawns_shards() -> None:
    game = fresh()
    brick = game.bricks[0]
    # Approach the top brick from above, centred on it.
    park_ball(game, brick.x + BRICK_W / 2, brick.y - BALL_R - 1.0, 0.0, 300.0)
    game.update(1 / 60)

    assert brick.alive is False
    assert game.score == 50  # top row: (5 - 0) * 10 * level 1
    assert game.vy < 0  # bounced back up
    assert len(game.particles) > 0
    assert game.remaining == len(game.bricks) - 1


def test_ball_tunnelling_is_prevented() -> None:
    """A ball fast enough to cross a brick in one tick still hits it."""
    game = fresh()
    brick = game.bricks[0]
    park_ball(game, brick.x + BRICK_W / 2, brick.y - 40.0, 0.0, 4000.0)
    game.update(1 / 60)
    assert brick.alive is False


def test_paddle_steers_the_ball_by_contact_point() -> None:
    game = fresh()
    # Hit the left third of the paddle on the way down.
    left = game.paddle_x + PADDLE_W * 0.25
    park_ball(game, left, PADDLE_Y - BALL_R - 1.0, 0.0, 300.0)
    game.update(1 / 60)

    assert game.vy < 0
    assert game.vx < 0  # deflected to the left

    game.restart()
    game.launch()
    right = game.paddle_x + PADDLE_W * 0.75
    park_ball(game, right, PADDLE_Y - BALL_R - 1.0, 0.0, 300.0)
    game.update(1 / 60)
    assert game.vx > 0


def test_losing_the_ball_costs_a_life_then_the_game() -> None:
    game = fresh()
    for expected in range(START_LIVES - 1, -1, -1):
        park_ball(game, 240.0, 365.0, 0.0, 400.0)
        game.update(1 / 60)
        assert game.lives == expected

        # Run out the dead delay, then the ball is either held or it is over.
        game.update(2.0)
        if expected:
            assert game.phase is Phase.READY
            game.launch()
        else:
            assert game.phase is Phase.OVER

    assert game.phase is Phase.OVER
    assert game.lives == 0


def test_clearing_the_bricks_advances_the_level() -> None:
    game = fresh()
    for brick in game.bricks:
        brick.alive = False
    last = Brick(x=100.0, y=60.0, row=2)
    game.bricks = [last]
    park_ball(game, last.x + BRICK_W / 2, last.y - BALL_R - 1.0, 0.0, 300.0)
    game.update(1 / 60)

    assert game.phase is Phase.CLEAR
    game.update(2.0)
    assert game.phase is Phase.READY
    assert game.level == 2
    assert game.remaining == len(game.bricks)
    assert all(b.alive for b in game.bricks)


def test_release_stops_the_paddle_on_the_next_tick() -> None:
    """A terminal that reports releases steers exactly, however long you hold."""
    game = Game(rng=random.Random(3))

    # The first release tells the game the terminal reports events.
    game.hold("left")
    game.update(0.05)
    game.release("left")
    assert game.release_support is True
    assert game.steer == 0

    start = game.paddle_x
    game.hold("left")
    for _ in range(20):  # far longer than the fallback window
        game.update(0.05)
    assert game.paddle_x < start
    assert game.steer == -1

    game.release("left")
    assert game.steer == 0
    stopped = game.paddle_x
    game.update(0.5)
    assert game.paddle_x == stopped


def test_repeat_window_is_the_fallback_without_releases() -> None:
    """No releases: one press moves for HOLD_WINDOW, and a repeat renews it."""
    game = Game(rng=random.Random(3))
    start = game.paddle_x
    game.hold("left")
    game.update(HOLD_WINDOW / 2)
    assert game.paddle_x < start

    game.hold("left")  # autorepeat arrives
    game.update(HOLD_WINDOW / 2)
    moving = game.paddle_x
    assert moving < start

    game.update(HOLD_WINDOW)  # the window lapses
    assert game.steering == set()
    stopped = game.paddle_x
    game.update(0.5)
    assert game.paddle_x == stopped


def test_opposite_keys_cancel_out() -> None:
    game = Game(rng=random.Random(6))
    game.release("left")  # switch to exact reporting
    game.hold("left")
    game.hold("right")
    assert game.steer == 0

    game.release("left")
    assert game.steer == 1


def test_direct_steering_does_not_expire() -> None:
    """Attract mode drives the paddle directly: no key, no repeat window."""
    game = Game(rng=random.Random(7))
    start = game.paddle_x
    game.steer_directly(1)
    for _ in range(10):  # half a second, far past HOLD_WINDOW
        game.update(0.05)
    assert game.paddle_x > start

    game.steer_directly(0)
    stopped = game.paddle_x
    game.update(0.5)
    assert game.paddle_x == stopped


def test_paddle_comes_to_rest_at_the_walls() -> None:
    game = Game(rng=random.Random(4))
    game.steer_directly(-1)
    for _ in range(30):
        game.update(0.05)
    assert game.paddle_x == FIELD_LEFT + 2.0  # the clamp, not just "inside"

    game.steer_directly(1)
    for _ in range(40):
        game.update(0.05)
    assert game.paddle_x == DESIGN_W - FIELD_LEFT - PADDLE_W - 2.0


def test_paused_state_is_frozen() -> None:
    game = fresh()
    game.toggle_pause()
    assert game.phase is Phase.PAUSED
    before = (game.ball_x, game.ball_y, game.vx, game.vy)
    for _ in range(10):
        game.update(0.05)
    assert (game.ball_x, game.ball_y, game.vx, game.vy) == before
    assert game.dirty is False  # nothing to redraw while frozen


def test_brick_geometry_matches_the_design() -> None:
    """Bricks must sit inside the rails and stay within the field."""
    game = Game()
    assert len(game.bricks) == 50
    for brick in game.bricks:
        assert brick.left >= FIELD_LEFT
        assert brick.right <= DESIGN_W - FIELD_LEFT
        assert brick.bottom <= PADDLE_Y
        assert brick.bottom - brick.top == BRICK_H
