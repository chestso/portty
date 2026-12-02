"""lottie_arcade.game — the simulation, in the animation's design coordinates.

The Lottie document is 480x360 design units and the protocol scales it to fit
the cell region, so the simulation never needs to know the terminal's pixel
size. All motion is written in units per second and stepped with a real dt.
"""

from __future__ import annotations

import math
import random
from dataclasses import dataclass, field

DESIGN_W = 480.0
DESIGN_H = 360.0

WALL = 8.0
FIELD_LEFT = WALL
FIELD_RIGHT = DESIGN_W - WALL
FIELD_TOP = WALL
FIELD_BOTTOM = DESIGN_H

BALL_R = 7.0
BALL_SPEED = 300.0
BALL_SPEED_STEP = 18.0
BALL_SPEED_MAX = 520.0
BALL_MAX_BOUNCE = math.radians(60.0)

PADDLE_W = 76.0
PADDLE_H = 10.0
PADDLE_Y = 330.0
PADDLE_SPEED = 540.0
# How long one press keeps the paddle moving on a terminal that cannot report
# key releases. The fallback path only; see Game.hold().
HOLD_WINDOW = 0.16

BRICK_COLS = 10
BRICK_ROWS = 5
BRICK_W = 39.0
BRICK_H = 16.0
BRICK_GAP_X = 5.0
BRICK_GAP_Y = 6.0
BRICK_X = (DESIGN_W - (BRICK_COLS * BRICK_W + (BRICK_COLS - 1) * BRICK_GAP_X)) / 2
BRICK_Y = 54.0

BRICK_COLORS = ["#ff5f6d", "#ffa93a", "#ffe066", "#4ade80", "#38bdf8"]
PARTICLE_COLORS = BRICK_COLORS

START_LIVES = 3
DEAD_DELAY = 0.8
CLEAR_DELAY = 1.6
MAX_PARTICLES = 96

GRAVITY = 420.0
SHAKE_DECAY = 6.0
SQUASH_DECAY = 5.0


class Phase:
    READY = "ready"
    PLAY = "play"
    PAUSED = "paused"
    DEAD = "dead"
    CLEAR = "clear"
    OVER = "over"


@dataclass
class Brick:
    x: float
    y: float
    row: int
    alive: bool = True

    @property
    def left(self) -> float:
        return self.x

    @property
    def top(self) -> float:
        return self.y

    @property
    def right(self) -> float:
        return self.x + BRICK_W

    @property
    def bottom(self) -> float:
        return self.y + BRICK_H

    @property
    def color(self) -> str:
        return BRICK_COLORS[self.row % len(BRICK_COLORS)]


@dataclass
class Particle:
    x: float
    y: float
    vx: float
    vy: float
    size: float
    spin: float
    angle: float
    life: float
    ttl: float
    color: str


@dataclass
class Ring:
    x: float
    y: float
    radius: float
    growth: float
    life: float
    ttl: float
    color: str


@dataclass
class Game:
    rng: random.Random = field(default_factory=random.Random)

    phase: str = Phase.READY
    level: int = 1
    score: int = 0
    lives: int = START_LIVES

    paddle_x: float = (DESIGN_W - PADDLE_W) / 2
    # Steering keys that are down. With release reporting this is exact; on a
    # terminal without it, one entry expires after HOLD_WINDOW.
    steering: set[str] = field(default_factory=set)
    release_support: bool = False
    # True while `steering` came from a key press that has to expire on its own
    # because the terminal reports no releases. Direct drives (attract mode)
    # and release-reported holds are exact and never expire.
    steering_expires: bool = False
    hold_timer: float = 0.0

    ball_x: float = DESIGN_W / 2
    ball_y: float = PADDLE_Y - BALL_R
    vx: float = 0.0
    vy: float = 0.0
    speed: float = BALL_SPEED
    held: bool = True

    trail: list[tuple[float, float]] = field(default_factory=list)
    bricks: list[Brick] = field(default_factory=list)
    particles: list[Particle] = field(default_factory=list)
    rings: list[Ring] = field(default_factory=list)

    squash: float = 0.0
    shake: float = 0.0
    shake_x: float = 0.0
    shake_y: float = 0.0

    timer: float = 0.0
    dirty: bool = True
    bounce: int = 0

    def __post_init__(self) -> None:
        if not self.bricks:
            self._build_bricks()
        self._hold_ball()

    # -- level setup ---------------------------------------------------

    def _build_bricks(self) -> None:
        self.bricks = []
        for row in range(BRICK_ROWS):
            for col in range(BRICK_COLS):
                self.bricks.append(
                    Brick(
                        x=BRICK_X + col * (BRICK_W + BRICK_GAP_X),
                        y=BRICK_Y + row * (BRICK_H + BRICK_GAP_Y),
                        row=row,
                    )
                )

    def restart(self) -> None:
        self.phase = Phase.READY
        self.level = 1
        self.score = 0
        self.lives = START_LIVES
        self.speed = BALL_SPEED
        self.paddle_x = (DESIGN_W - PADDLE_W) / 2
        self.steering.clear()
        self.particles.clear()
        self.rings.clear()
        self.squash = self.shake = 0.0
        self._build_bricks()
        self._hold_ball()
        self.dirty = True

    def _hold_ball(self) -> None:
        self.held = True
        self.ball_x = self.paddle_x + PADDLE_W / 2
        self.ball_y = PADDLE_Y - BALL_R
        self.vx = self.vy = 0.0
        self.trail.clear()

    def hold(self, key: str) -> None:
        """A steering key went down (or repeated)."""
        if self.release_support:
            self.steering.add(key)
            self.steering_expires = False
        else:
            # No releases from this terminal: keep the repeat window as the
            # best available model of "still held". A repeat renews it.
            self.steering = {key}
            self.steering_expires = True
            self.hold_timer = HOLD_WINDOW
        self.dirty = True

    def release(self, key: str) -> None:
        """A steering key came up: the terminal reports releases."""
        self.release_support = True
        self.steering.discard(key)
        self.steering_expires = False
        self.hold_timer = 0.0
        self.dirty = True

    def steer_directly(self, direction: int) -> None:
        """Drive the paddle without the keyboard (attract mode)."""
        if direction > 0:
            self.steering = {"right"}
        elif direction < 0:
            self.steering = {"left"}
        else:
            self.steering = set()
        self.steering_expires = False
        self.hold_timer = 0.0
        self.dirty = True

    def launch(self) -> None:
        if self.phase is not Phase.READY:
            return
        angle = math.radians(90.0 + self.rng.uniform(-18.0, 18.0))
        self.vx = math.cos(angle) * self.speed
        self.vy = -abs(math.sin(angle) * self.speed)
        self.held = False
        self.phase = Phase.PLAY
        self.dirty = True

    def toggle_pause(self) -> None:
        if self.phase is Phase.PLAY:
            self.phase = Phase.PAUSED
        elif self.phase is Phase.PAUSED:
            self.phase = Phase.PLAY
        self.dirty = True

    # -- per-frame -----------------------------------------------------

    def update(self, dt: float) -> None:
        """Advance the world by ``dt`` seconds; sets ``dirty`` on any change."""
        self.dirty = False
        if self.phase is Phase.PAUSED:
            return

        if self.steering_expires and self.steering:
            self.hold_timer -= dt
            if self.hold_timer <= 0.0:
                self.steering.clear()
        if self.steering:
            self._move_paddle(dt)

        if self.phase is Phase.PLAY:
            self._step_ball(dt)
            self.dirty = True
        elif self.phase in (Phase.DEAD, Phase.CLEAR):
            self.timer -= dt
            self.dirty = True
            if self.timer <= 0.0:
                self._finish_timer()

        if self._step_effects(dt):
            self.dirty = True

    def _move_paddle(self, dt: float) -> None:
        left = FIELD_LEFT + 2.0
        right = FIELD_RIGHT - PADDLE_W - 2.0
        self.paddle_x = min(
            max(self.paddle_x + self.steer * PADDLE_SPEED * dt, left), right
        )
        if self.held:
            self.ball_x = self.paddle_x + PADDLE_W / 2
        self.dirty = True

    def _step_ball(self, dt: float) -> None:
        # Small fixed steps keep a fast ball from tunnelling through a brick.
        travel = math.hypot(self.vx, self.vy) * dt
        steps = max(1, int(math.ceil(travel / 4.0)))
        step = dt / steps
        for _ in range(steps):
            self._advance(step)
            if self.phase is not Phase.PLAY:
                break

        self.trail.append((self.ball_x, self.ball_y))
        if len(self.trail) > 9:
            self.trail.pop(0)

    def _advance(self, dt: float) -> None:
        self.ball_x += self.vx * dt
        self.ball_y += self.vy * dt

        # Walls
        if self.ball_x - BALL_R < FIELD_LEFT:
            self.ball_x = FIELD_LEFT + BALL_R
            self.vx = abs(self.vx)
            self._wall_hit(self.ball_x, self.ball_y)
        elif self.ball_x + BALL_R > FIELD_RIGHT:
            self.ball_x = FIELD_RIGHT - BALL_R
            self.vx = -abs(self.vx)
            self._wall_hit(self.ball_x, self.ball_y)
        if self.ball_y - BALL_R < FIELD_TOP:
            self.ball_y = FIELD_TOP + BALL_R
            self.vy = abs(self.vy)
            self._wall_hit(self.ball_x, self.ball_y)

        self._bounce_paddle()

        if self.ball_y - BALL_R > FIELD_BOTTOM:
            self._lose_life()
            return

        self._bounce_bricks()

    def _bounce_paddle(self) -> None:
        if self.vy <= 0.0:
            return
        top = PADDLE_Y
        if self.ball_y + BALL_R < top or self.ball_y - BALL_R > top + PADDLE_H:
            return
        left = self.paddle_x - BALL_R * 0.5
        right = self.paddle_x + PADDLE_W + BALL_R * 0.5
        if not left <= self.ball_x <= right:
            return

        offset = (self.ball_x - (self.paddle_x + PADDLE_W / 2)) / (PADDLE_W / 2)
        offset = max(-1.0, min(1.0, offset))
        angle = offset * BALL_MAX_BOUNCE
        speed = min(math.hypot(self.vx, self.vy), BALL_SPEED_MAX)
        self.vx = math.sin(angle) * speed
        self.vy = -math.cos(angle) * speed
        self.ball_y = top - BALL_R
        self.squash = 1.0
        self.shake = max(self.shake, 1.2)
        self.bounce += 1
        self.rings.append(
            Ring(
                x=self.ball_x,
                y=top,
                radius=BALL_R,
                growth=90.0,
                life=0.25,
                ttl=0.25,
                color="#c084fc",
            )
        )

    def _bounce_bricks(self) -> None:
        for brick in self.bricks:
            if not brick.alive:
                continue
            centre_x = min(max(self.ball_x, brick.left), brick.right)
            centre_y = min(max(self.ball_y, brick.top), brick.bottom)
            dx = self.ball_x - centre_x
            dy = self.ball_y - centre_y
            if dx * dx + dy * dy > BALL_R * BALL_R:
                continue

            if dx == 0.0 and dy == 0.0:
                # Centre inside the brick: leave by the shallowest side.
                ways = (
                    (self.ball_x - brick.left, 0),
                    (brick.right - self.ball_x, 1),
                    (self.ball_y - brick.top, 2),
                    (brick.bottom - self.ball_y, 3),
                )
                exit_side = min(ways)[1]
                if exit_side < 2:
                    self.vx = -self.vx
                    self.ball_x = (
                        brick.left - BALL_R if exit_side == 0 else brick.right + BALL_R
                    )
                else:
                    self.vy = -self.vy
                    self.ball_y = (
                        brick.top - BALL_R if exit_side == 2 else brick.bottom + BALL_R
                    )
            elif abs(dx) > abs(dy):
                self.vx = -self.vx
                self.ball_x = centre_x + math.copysign(BALL_R + 0.01, dx)
            else:
                self.vy = -self.vy
                self.ball_y = centre_y + math.copysign(BALL_R + 0.01, dy)

            self._break(brick)
            return

    def _break(self, brick: Brick) -> None:
        brick.alive = False
        self.score += (BRICK_ROWS - brick.row) * 10 * self.level
        self.shake = max(self.shake, 2.0)
        self.rings.append(
            Ring(
                x=brick.x + BRICK_W / 2,
                y=brick.y + BRICK_H / 2,
                radius=BALL_R,
                growth=150.0,
                life=0.28,
                ttl=0.28,
                color=brick.color,
            )
        )
        x = brick.x + BRICK_W / 2
        y = brick.y + BRICK_H / 2
        for _ in range(6):
            if len(self.particles) >= MAX_PARTICLES:
                break
            life = self.rng.uniform(0.35, 0.7)
            self.particles.append(
                Particle(
                    x=x + self.rng.uniform(-BRICK_W / 3, BRICK_W / 3),
                    y=y + self.rng.uniform(-BRICK_H / 3, BRICK_H / 3),
                    vx=self.rng.uniform(-90.0, 90.0),
                    vy=self.rng.uniform(-150.0, -20.0),
                    size=self.rng.uniform(2.5, 5.0),
                    spin=self.rng.uniform(-540.0, 540.0),
                    angle=self.rng.uniform(0.0, 360.0),
                    life=life,
                    ttl=life,
                    color=brick.color,
                )
            )

        if not any(b.alive for b in self.bricks):
            self.phase = Phase.CLEAR
            self.timer = CLEAR_DELAY
            self.held = True
            self.vx = self.vy = 0.0
        self.dirty = True

    def _wall_hit(self, x: float, y: float) -> None:
        self.rings.append(
            Ring(
                x=x,
                y=y,
                radius=BALL_R,
                growth=70.0,
                life=0.18,
                ttl=0.18,
                color="#7dd3fc",
            )
        )

    def _lose_life(self) -> None:
        self.lives -= 1
        self.phase = Phase.DEAD
        self.timer = DEAD_DELAY
        self.shake = 4.0
        self.held = True
        self.vx = self.vy = 0.0
        self.rings.append(
            Ring(
                x=self.ball_x,
                y=FIELD_BOTTOM,
                radius=BALL_R,
                growth=220.0,
                life=0.5,
                ttl=0.5,
                color="#ff5f6d",
            )
        )
        self.dirty = True

    def _finish_timer(self) -> None:
        if self.phase is Phase.CLEAR:
            self.level += 1
            self.speed = min(self.speed + BALL_SPEED_STEP, BALL_SPEED_MAX)
            self._build_bricks()
            self.paddle_x = (DESIGN_W - PADDLE_W) / 2
            self._hold_ball()
            self.phase = Phase.READY
        elif self.phase is Phase.DEAD:
            if self.lives > 0:
                self._hold_ball()
                self.phase = Phase.READY
            else:
                self.phase = Phase.OVER
        self.dirty = True

    def _step_effects(self, dt: float) -> bool:
        changed = False

        if self.particles:
            alive = []
            for p in self.particles:
                p.life -= dt
                if p.life <= 0.0:
                    changed = True
                    continue
                p.vy += GRAVITY * dt
                p.x += p.vx * dt
                p.y += p.vy * dt
                p.angle += p.spin * dt
                alive.append(p)
            self.particles = alive
            changed = True

        if self.rings:
            alive = []
            for r in self.rings:
                r.life -= dt
                if r.life <= 0.0:
                    continue
                r.radius += r.growth * dt
                alive.append(r)
            self.rings = alive
            changed = True

        if self.squash > 0.0:
            self.squash = max(0.0, self.squash - SQUASH_DECAY * dt)
            changed = True

        if self.shake > 0.0:
            self.shake = max(0.0, self.shake - SHAKE_DECAY * dt)
            self.shake_x = self.rng.uniform(-1.0, 1.0) * self.shake
            self.shake_y = self.rng.uniform(-1.0, 1.0) * self.shake
            changed = True
        else:
            self.shake_x = self.shake_y = 0.0

        return changed

    # -- read-only helpers ---------------------------------------------

    @property
    def steer(self) -> int:
        """-1, 0 or 1: which way the held keys point."""
        return (1 if "right" in self.steering else 0) - (
            1 if "left" in self.steering else 0
        )

    @property
    def remaining(self) -> int:
        return sum(1 for b in self.bricks if b.alive)
