"""Tests for lottie_arcade.doc, render and the APC transport.

The documents go to a real terminal in normal use, so these tests pin the
parts the protocol cares about: JSON shape, draw order, and the size that has
to fit in one APC sequence.
"""

from __future__ import annotations

import base64
import json
import random

from lottie_arcade import doc, render
from lottie_arcade.game import Phase, Game
from lottie_arcade.transport import APC_CLOSE, APC_OPEN, MAX_APC_BASE64, Terminal


class Recorder(Terminal):
    """A Terminal that keeps what it would have written."""

    def __init__(self) -> None:
        self.frames: list[bytes] = []

    def write(self, data: bytes) -> None:
        self.frames.append(data)

    def commands(self) -> list[dict]:
        out = []
        for frame in self.frames:
            assert frame.startswith(APC_OPEN) and frame.endswith(APC_CLOSE)
            body = base64.b64decode(frame[len(APC_OPEN) : -len(APC_CLOSE)])
            out.append(json.loads(body))
        return out


def test_colour_conversion() -> None:
    assert doc.rgb("#ff8000") == [1.0, 128 / 255, 0.0, 1.0]


def test_document_has_the_design_size() -> None:
    layer = doc.shape_layer([doc.rect(10, 10, 4, 4, doc.rgb("#ffffff"))], "x")
    json_doc = doc.document(480, 360, [layer])
    assert json_doc["w"] == 480
    assert json_doc["h"] == 360
    assert json_doc["ip"] == 0 and json_doc["op"] > 0
    assert json_doc["assets"] == []
    json.dumps(json_doc)  # serializable, always


def test_shapes_are_listed_top_first() -> None:
    """Lottie lists shapes top-first: the first group drawn is the last item."""
    back = doc.rect(0, 0, 1, 1, doc.rgb("#000000"))
    front = doc.rect(0, 0, 1, 1, doc.rgb("#ffffff"))
    layer = doc.shape_layer([back, front], "x")
    assert layer["shapes"][0] is front
    assert layer["shapes"][1] is back


def test_background_fits_in_a_single_apc() -> None:
    game = Game(rng=random.Random(1))
    payload = json.dumps(render.bg_document(game), separators=(",", ":"))
    assert len(payload) * 4 // 3 < MAX_APC_BASE64


def test_actor_document_is_small_and_tracks_the_ball() -> None:
    game = Game(rng=random.Random(1))
    game.launch()
    game.update(1 / 60)
    payload = json.dumps(render.fx_document(game), separators=(",", ":"))
    assert len(payload) < 20000

    moved = Game(rng=random.Random(1))
    moved.launch()
    assert render.fx_document(game) != render.fx_document(moved)


def test_bricks_leave_the_background_when_broken() -> None:
    game = Game(rng=random.Random(1))
    groups = len(render.bg_document(game)["layers"][0]["shapes"])
    game.bricks[0].alive = False
    fewer = len(render.bg_document(game)["layers"][0]["shapes"])
    assert fewer == groups - 2  # body and highlight


def test_actor_document_hides_the_ball_after_a_miss() -> None:
    game = Game(rng=random.Random(1))
    game.launch()
    game.lives = 1
    game.ball_y = 365.0
    game.vy = 400.0
    game.update(1 / 60)
    assert game.phase is Phase.DEAD
    names = json.dumps(render.fx_document(game))
    assert "#f2fdff" not in names  # the ball core colour is gone


def test_load_writes_one_apc_with_the_placement() -> None:
    recorder = Recorder()
    game = Game()
    recorder.load(1, render.bg_document(game), 1, 2, 40, 20)
    (command,) = recorder.commands()
    assert command["cmd"] == "load"
    assert command["id"] == 1
    assert command["placement"] == {"row": 1, "col": 2, "cols": 40, "rows": 20}
    assert command["play"]["autostart"] is False


def test_oversized_documents_are_chunked() -> None:
    recorder = Recorder()
    big = {"w": 4, "h": 4, "ip": 0, "op": 1, "layers": [{"pad": "x" * 90000}]}
    recorder.load(2, big, 0, 0, 10, 5)

    commands = recorder.commands()
    assert commands[0]["cmd"] == "load-chunk"
    assert commands[0]["total"] == len(
        [c for c in commands if c["cmd"] == "load-chunk"]
    )
    assert commands[-2]["cmd"] == "place"
    assert commands[-1] == {"cmd": "pause", "id": 2}


def test_delete_sends_a_delete() -> None:
    recorder = Recorder()
    recorder.delete(3)
    assert recorder.commands() == [{"cmd": "delete", "id": 3}]
