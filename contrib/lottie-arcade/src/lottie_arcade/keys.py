"""lottie_arcade.keys — decode raw terminal bytes into key events.

A key event is ``(name, kind)`` where ``kind`` is ``"press"``, ``"repeat"`` or
``"release"``. Releases only arrive when the terminal reports them: the arcade
pushes the kitty keyboard protocol's *report event types* flag (``CSI > 2 u``)
on entry, and portty then tags a functional key's modifiers parameter with
``:2``/``:3``.

A read from the tty can end in the middle of an escape sequence, so decoding
returns the unconsumed tail and the caller prepends it to the next read.
"""

from __future__ import annotations

# Cursor/keypad keys that carry the key in the final byte.
LETTER_KEYS = {
    "A": "up",
    "B": "down",
    "C": "right",
    "D": "left",
    "H": "home",
    "F": "end",
    "P": "f1",
    "Q": "f2",
    "R": "f3",
    "S": "f4",
}

# Keys encoded as `CSI <code> ~`.
TILDE_KEYS = {
    2: "ins",
    3: "del",
    5: "pgup",
    6: "pgdn",
    15: "f5",
    17: "f6",
    18: "f7",
    19: "f8",
    20: "f9",
    21: "f10",
    23: "f11",
    24: "f12",
}

EVENTS = {2: "repeat", 3: "release"}


def _split_event(field: str) -> tuple[str, str]:
    """Split a modifiers field into (modifiers, event).

    ``"5:3"`` is ctrl with a release; a field without a sub-parameter is a
    press, which is the kitty default.
    """
    mods, sep, kind = field.partition(":")
    if not sep:
        return mods, "press"
    return mods, EVENTS.get(int(kind) if kind.isdigit() else 0, "press")


def _number(field: str, default: int = -1) -> int:
    return int(field) if field.isdigit() else default


def _csi_key(fields: list[str], final: str) -> tuple[str, str] | None:
    """Decode the optional-parameter body of a CSI key sequence."""
    if final in LETTER_KEYS:
        # `CSI A` (press) or `CSI 1 ; mods[:event] A`.
        if not fields or fields == ["1"]:
            return LETTER_KEYS[final], "press"
        if len(fields) == 2 and fields[0] == "1":
            return LETTER_KEYS[final], _split_event(fields[1])[1]
        return None

    if final == "~" and fields:
        name = TILDE_KEYS.get(_number(fields[0]))
        if name is None:
            return None
        event = _split_event(fields[1])[1] if len(fields) >= 2 else "press"
        return name, event

    if final == "u" and fields:
        # Kitty's `CSI code ; mods[:event] u` carries a codepoint.
        code = _number(fields[0])
        event = _split_event(fields[1])[1] if len(fields) >= 2 else "press"
        if 32 <= code < 127:
            return chr(code).lower(), event
        return None

    return None


def decode_keys(data: bytes) -> tuple[list[tuple[str, str]], bytes]:
    """Split ``data`` into key events, plus the trailing partial sequence."""
    keys: list[tuple[str, str]] = []
    index = 0
    while index < len(data):
        byte = data[index]

        if byte == 0x1B:
            if index + 1 >= len(data):
                break  # lone ESC so far: keep it for the next read
            introducer = data[index + 1]
            if introducer == ord("["):
                end = index + 2
                while end < len(data) and not 0x40 <= data[end] <= 0x7E:
                    end += 1
                if end >= len(data):
                    break  # sequence still arriving
                body = data[index + 2 : end].decode("ascii", "replace")
                decoded = _csi_key(body.split(";") if body else [], chr(data[end]))
                if decoded:
                    keys.append(decoded)
                index = end + 1
                continue
            if introducer == ord("O"):
                if index + 2 >= len(data):
                    break
                name = LETTER_KEYS.get(chr(data[index + 2]))
                if name:
                    keys.append((name, "press"))
                index += 3
                continue
            keys.append(("esc", "press"))
            index += 1
            continue

        if byte in (10, 13):
            keys.append(("enter", "press"))
        elif byte == 32:
            keys.append(("space", "press"))
        elif byte == 3:
            keys.append(("ctrl-c", "press"))
        elif byte in (8, 127):
            keys.append(("backspace", "press"))
        elif 32 < byte < 127:
            keys.append((chr(byte).lower(), "press"))
        index += 1

    return keys, data[index:]
