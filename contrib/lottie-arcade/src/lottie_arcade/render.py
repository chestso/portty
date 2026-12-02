"""lottie_arcade.render — game state turned into two Lottie documents.

``bg_document`` holds everything that does not move: the gradient field, the
rails and the surviving bricks. It is re-sent only when a brick breaks.

``fx_document`` holds everything that moves and is rebuilt every tick: the
paddle, the ball and its trail, the shards and the impact rings.
"""

from __future__ import annotations

from . import doc
from .game import (
    BALL_R,
    BRICK_H,
    BRICK_W,
    DESIGN_H,
    DESIGN_W,
    PADDLE_H,
    PADDLE_W,
    PADDLE_Y,
    WALL,
    Brick,
    Game,
    Phase,
)

BG_TOP = "#161d33"
BG_BOTTOM = "#05060c"
RAIL = "#1b2338"
RAIL_EDGE = "#3b4f86"
PADDLE_BODY = "#c084fc"
PADDLE_GLOW = "#a855f7"
PADDLE_CORE = "#f3e8ff"
BALL_CORE = "#f2fdff"
BALL_RIM = "#7dd3fc"
BALL_GLOW = "#38bdf8"
HIGHLIGHT = "#ffffff"


def _brick(brick: Brick) -> list[dict]:
    cx = brick.x + BRICK_W / 2
    cy = brick.y + BRICK_H / 2
    body = doc.rgb(brick.color)
    return [
        doc.rect(cx, cy, BRICK_W, BRICK_H, body, radius=3.5),
        doc.rect(
            cx,
            brick.y + 4.0,
            BRICK_W - 10.0,
            2.5,
            doc.rgb(HIGHLIGHT),
            radius=1.2,
            opacity=26.0,
        ),
    ]


def bg_document(game: Game) -> dict:
    """The static half of the scene."""
    groups: list[dict] = [
        doc.gradient_rect(
            DESIGN_W / 2,
            DESIGN_H / 2,
            DESIGN_W,
            DESIGN_H,
            [(0.0, doc.rgb(BG_TOP)), (1.0, doc.rgb(BG_BOTTOM))],
        )
    ]

    # Rails: a dark bar with a brighter inner edge on the playing side.
    edge = 2.5
    groups.append(doc.rect(WALL / 2, DESIGN_H / 2, WALL, DESIGN_H, doc.rgb(RAIL)))
    groups.append(
        doc.rect(
            WALL - edge / 2,
            DESIGN_H / 2,
            edge,
            DESIGN_H,
            doc.rgb(RAIL_EDGE),
            opacity=55.0,
        )
    )
    groups.append(
        doc.rect(DESIGN_W - WALL / 2, DESIGN_H / 2, WALL, DESIGN_H, doc.rgb(RAIL))
    )
    groups.append(
        doc.rect(
            DESIGN_W - WALL + edge / 2,
            DESIGN_H / 2,
            edge,
            DESIGN_H,
            doc.rgb(RAIL_EDGE),
            opacity=55.0,
        )
    )
    groups.append(doc.rect(DESIGN_W / 2, WALL / 2, DESIGN_W, WALL, doc.rgb(RAIL)))
    groups.append(
        doc.rect(
            DESIGN_W / 2,
            WALL - edge / 2,
            DESIGN_W,
            edge,
            doc.rgb(RAIL_EDGE),
            opacity=55.0,
        )
    )

    for brick in game.bricks:
        if brick.alive:
            groups.extend(_brick(brick))

    return doc.document(DESIGN_W, DESIGN_H, [doc.shape_layer(groups, "arena")])


def fx_document(game: Game) -> dict:
    """The moving half of the scene, rebuilt from the current state."""
    sx = game.shake_x
    sy = game.shake_y
    groups: list[dict] = []

    for ring in game.rings:
        fade = max(0.0, ring.life / ring.ttl)
        groups.append(
            doc.ring(
                ring.x + sx,
                ring.y + sy,
                ring.radius,
                ring.radius,
                1.0 + 2.0 * fade,
                doc.rgb(ring.color),
                opacity=70.0 * fade,
            )
        )

    if game.phase is not Phase.DEAD:
        trail = game.trail if not game.held else []
        for index, (x, y) in enumerate(trail):
            t = (index + 1) / (len(trail) + 1)
            groups.append(
                doc.ellipse(
                    x + sx,
                    y + sy,
                    BALL_R * (0.35 + 0.55 * t),
                    BALL_R * (0.35 + 0.55 * t),
                    doc.rgb(BALL_GLOW),
                    opacity=34.0 * t * t,
                )
            )

    for particle in game.particles:
        fade = max(0.0, particle.life / particle.ttl)
        groups.append(
            doc.rect(
                particle.x + sx,
                particle.y + sy,
                particle.size * 1.6,
                particle.size,
                doc.rgb(particle.color),
                radius=1.0,
                opacity=90.0 * fade,
                rotation=particle.angle,
            )
        )

    if game.phase is not Phase.DEAD:
        groups.append(
            doc.ellipse(
                game.ball_x + sx,
                game.ball_y + sy,
                BALL_R * 2.1,
                BALL_R * 2.1,
                doc.rgb(BALL_GLOW),
                opacity=22.0,
            )
        )
        groups.append(
            doc.ellipse(
                game.ball_x + sx,
                game.ball_y + sy,
                BALL_R,
                BALL_R,
                doc.rgb(BALL_CORE),
            )
        )
        groups.append(
            doc.ring(
                game.ball_x + sx,
                game.ball_y + sy,
                BALL_R,
                BALL_R,
                1.6,
                doc.rgb(BALL_RIM),
                opacity=85.0,
            )
        )
        groups.append(
            doc.ellipse(
                game.ball_x - BALL_R * 0.3 + sx,
                game.ball_y - BALL_R * 0.35 + sy,
                BALL_R * 0.28,
                BALL_R * 0.28,
                doc.rgb(HIGHLIGHT),
                opacity=85.0,
            )
        )

    height = PADDLE_H * (1.0 - 0.45 * game.squash)
    width = PADDLE_W * (1.0 + 0.10 * game.squash)
    cx = game.paddle_x + PADDLE_W / 2 + sx
    cy = PADDLE_Y + height / 2 + sy
    groups.append(
        doc.rect(
            cx,
            cy + 2.0,
            width + 10.0,
            height + 12.0,
            doc.rgb(PADDLE_GLOW),
            radius=8.0,
            opacity=18.0,
        )
    )
    groups.append(
        doc.rect(cx, cy, width, height, doc.rgb(PADDLE_BODY), radius=height / 2)
    )
    groups.append(
        doc.rect(
            cx,
            cy - height * 0.22,
            width * 0.72,
            max(1.5, height * 0.22),
            doc.rgb(PADDLE_CORE),
            radius=1.5,
            opacity=70.0,
        )
    )

    return doc.document(DESIGN_W, DESIGN_H, [doc.shape_layer(groups, "actors")])
