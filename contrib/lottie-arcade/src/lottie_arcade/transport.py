"""lottie_arcade.transport — the terminal side: APC, raw input, screen text.

Everything the arcade draws goes out over the coffer Lottie protocol
(``ESC _ <base64-json> ESC \\``), written straight to the tty so a buffered
stdout cannot reorder it against the text HUD.
"""

from __future__ import annotations

import base64
import json
import os
import select
import sys
import termios
import tty

# The APC body shares coffer's OSC buffer: 65536 bytes of base64.
MAX_APC_BASE64 = 65536
CHUNK_BASE64 = 4096


class Terminal:
    """The controlling terminal: APC output, raw input and cursor control."""

    def __init__(self) -> None:
        self.fd_in = sys.stdin.fileno()
        try:
            self.fd_out = os.open("/dev/tty", os.O_WRONLY | os.O_NOCTTY)
        except OSError:
            self.fd_out = sys.stdout.fileno()
        self._saved = None

    # -- setup ---------------------------------------------------------

    def raw(self) -> None:
        self._saved = termios.tcgetattr(self.fd_in)
        tty.setraw(self.fd_in)

    def restore(self) -> None:
        if self._saved is not None:
            termios.tcsetattr(self.fd_in, termios.TCSADRAIN, self._saved)
            self._saved = None
        self.write(b"\x1b[?25h")  # cursor back on

    def close(self) -> None:
        self.restore()
        if self.fd_out not in (sys.stdout.fileno(), sys.stdin.fileno()):
            os.close(self.fd_out)

    # -- output --------------------------------------------------------

    def write(self, data: bytes) -> None:
        try:
            os.write(self.fd_out, data)
        except OSError:
            pass

    def text(self, row: int, col: int, text: str, sgr: str = "") -> None:
        """Write one line at a 1-based cell position, clearing the row first.

        Clearing matters because HUD lines are centred and change length: a
        shorter line must not leave the prefix of the longer one behind.
        """
        line = f"\x1b[{row};1H\x1b[2K\x1b[{row};{col}H{sgr}{text}\x1b[0m"
        self.write(line.encode())

    def enter_screen(self) -> None:
        self.write(b"\x1b[?1049h\x1b[2J\x1b[H\x1b[?25l")
        # Kitty keyboard protocol: report event types. Functional keys then
        # carry a `:2`/`:3` sub-field on repeat/release, which is what makes
        # "hold to steer" independent of the keyboard's repeat rate.
        self.write(b"\x1b[>2u")

    def leave_screen(self) -> None:
        self.write(b"\x1b[<u\x1b[?25h\x1b[?1049l")

    # -- size and input ------------------------------------------------

    def size(self) -> tuple[int, int]:
        """``(columns, rows)`` of the terminal."""
        try:
            size = os.get_terminal_size(self.fd_in)
            return size.columns, size.lines
        except OSError:
            return 80, 24

    def wait_input(self, timeout: float) -> bytes:
        """Return whatever input is ready, waiting up to ``timeout``."""
        ready, _, _ = select.select([self.fd_in], [], [], max(0.0, timeout))
        if not ready:
            return b""
        try:
            return os.read(self.fd_in, 256)
        except OSError:
            return b""

    # -- APC transport -------------------------------------------------

    def _apc(self, command: dict) -> None:
        body = base64.b64encode(json.dumps(command, separators=(",", ":")).encode())
        self.write(b"\x1b_" + body + b"\x1b\\")

    def load(
        self,
        anim_id: int,
        lottie: dict,
        row: int,
        col: int,
        cols: int,
        rows: int,
        layer: str = "foreground",
        opacity: float = 1.0,
    ) -> None:
        """Upload a document and pin its placement to a cell region."""
        placement = {"row": row, "col": col, "cols": cols, "rows": rows}
        text = json.dumps(lottie, separators=(",", ":"))
        if len(text) * 4 // 3 + 64 < MAX_APC_BASE64:
            self._apc(
                {
                    "cmd": "load",
                    "id": anim_id,
                    "lottie": lottie,
                    "placement": placement,
                    "layer": layer,
                    "opacity": round(opacity, 2),
                    "play": {"autostart": False, "loop": False},
                }
            )
            return

        # Too large for one APC: ship the document in chunks, then place and
        # freeze it (a chunked load synthesises a bare `load`, which would
        # otherwise reset the placement and start playing).
        body = base64.b64encode(text.encode()).decode()
        total = (len(body) + CHUNK_BASE64 - 1) // CHUNK_BASE64
        for seq in range(total):
            self._apc(
                {
                    "cmd": "load-chunk",
                    "id": anim_id,
                    "seq": seq,
                    "total": total,
                    "data": body[seq * CHUNK_BASE64 : (seq + 1) * CHUNK_BASE64],
                }
            )
        self._apc(
            {
                "cmd": "place",
                "id": anim_id,
                "placement": placement,
                "layer": layer,
                "opacity": round(opacity, 2),
            }
        )
        self._apc({"cmd": "pause", "id": anim_id})

    def delete(self, anim_id: int) -> None:
        self._apc({"cmd": "delete", "id": anim_id})
