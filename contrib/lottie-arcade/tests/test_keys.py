"""Tests for lottie_arcade.keys — raw bytes to key events."""

from __future__ import annotations

from lottie_arcade.keys import decode_keys


def test_plain_keys() -> None:
    assert decode_keys(b"q") == ([("q", "press")], b"")
    assert decode_keys(b"Q") == ([("q", "press")], b"")
    assert decode_keys(b" ") == ([("space", "press")], b"")
    assert decode_keys(b"\r") == ([("enter", "press")], b"")
    assert decode_keys(b"\x03") == ([("ctrl-c", "press")], b"")


def test_cursor_keys() -> None:
    assert decode_keys(b"\x1b[D") == ([("left", "press")], b"")
    assert decode_keys(b"\x1b[C") == ([("right", "press")], b"")
    assert decode_keys(b"\x1b[A\x1b[B") == (
        [("up", "press"), ("down", "press")],
        b"",
    )


def test_modified_cursor_keys_keep_the_direction() -> None:
    assert decode_keys(b"\x1b[1;5C") == ([("right", "press")], b"")
    assert decode_keys(b"\x1b[1;2D") == ([("left", "press")], b"")


def test_event_types() -> None:
    """`CSI 1 ; mods:event A` — the kitty repeat/release sub-field."""
    assert decode_keys(b"\x1b[1;1:2D") == ([("left", "repeat")], b"")
    assert decode_keys(b"\x1b[1;1:3D") == ([("left", "release")], b"")
    assert decode_keys(b"\x1b[1;5:3A") == ([("up", "release")], b"")
    assert decode_keys(b"\x1b[1;1:1D") == ([("left", "press")], b"")


def test_tilde_and_ss3_keys() -> None:
    assert decode_keys(b"\x1b[3~") == ([("del", "press")], b"")
    assert decode_keys(b"\x1b[3;1:3~") == ([("del", "release")], b"")
    assert decode_keys(b"\x1b[5;2:2~") == ([("pgup", "repeat")], b"")
    assert decode_keys(b"\x1bOP") == ([("f1", "press")], b"")
    assert decode_keys(b"\x1b[1;1:3Q") == ([("f2", "release")], b"")


def test_kitty_csi_u_keys() -> None:
    assert decode_keys(b"\x1b[113u") == ([("q", "press")], b"")
    assert decode_keys(b"\x1b[113;1:3u") == ([("q", "release")], b"")


def test_unknown_sequences_are_not_keys() -> None:
    """A focus report or an unsupported key must not look like Escape."""
    assert decode_keys(b"\x1b[I") == ([], b"")
    assert decode_keys(b"\x1b[200~") == ([], b"")


def test_application_cursor_keys() -> None:
    assert decode_keys(b"\x1bOD") == ([("left", "press")], b"")


def test_partial_sequence_is_kept() -> None:
    keys, rest = decode_keys(b"\x1b[")
    assert keys == []
    assert rest == b"\x1b["

    keys, rest = decode_keys(rest + b"D")
    assert keys == [("left", "press")]
    assert rest == b""


def test_lone_escape_waits_for_the_next_read() -> None:
    keys, rest = decode_keys(b"p\x1b")
    assert keys == [("p", "press")]
    assert rest == b"\x1b"
