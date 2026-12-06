"""lottie_arcade.transport — the terminal side: Lottie output, raw input, text.

Everything the arcade draws goes out over the coffer Lottie protocol — a
base64 JSON body carried by an APC (``ESC _ … ESC \\``), or by OSC 5555 on
Windows, where ConPTY strips APC — written straight to the tty so a buffered
stdout cannot reorder it against the text HUD.

Raw input is the other part the platforms do differently. A POSIX tty is put
into raw mode through ``termios`` and polled with ``select``. A Windows console
has no termios and no selectable stdin, so the console mode is edited with
``SetConsoleMode`` and the handle is read on a thread that feeds a queue.
"""

from __future__ import annotations

import base64
import json
import os
import sys

# The APC body shares coffer's OSC buffer: 65536 bytes of base64.
MAX_APC_BASE64 = 65536
CHUNK_BASE64 = 4096

WINDOWS = os.name == "nt"

# coffer takes the Lottie body either as a real APC (``ESC _ … ESC \``) or
# wrapped in OSC 5555, because the Windows ConPTY host strips APC before the
# terminal ever sees it. The payload is identical; only the carrier differs.
APC_OPEN = b"\x1b]5555;" if WINDOWS else b"\x1b_"
APC_CLOSE = b"\x07" if WINDOWS else b"\x1b\\"

# A console handle refuses a large WriteFile, so output goes out in pieces no
# larger than the console's own buffer.
CONSOLE_WRITE_CHUNK = 8192

if WINDOWS:
    import ctypes
    import msvcrt
    import queue
    import threading

    _ENABLE_PROCESSED_INPUT = 0x0001
    _ENABLE_LINE_INPUT = 0x0002
    _ENABLE_ECHO_INPUT = 0x0004
    _ENABLE_QUICK_EDIT_MODE = 0x0040
    _ENABLE_VIRTUAL_TERMINAL_INPUT = 0x0200

    _kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _kernel32.GetConsoleMode.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint)]
    _kernel32.GetConsoleMode.restype = ctypes.c_int
    _kernel32.SetConsoleMode.argtypes = [ctypes.c_void_p, ctypes.c_uint]
    _kernel32.SetConsoleMode.restype = ctypes.c_int
    _kernel32.FlushConsoleInputBuffer.argtypes = [ctypes.c_void_p]
    _kernel32.FlushConsoleInputBuffer.restype = ctypes.c_int
    _kernel32.GetConsoleCP.restype = ctypes.c_uint
    _kernel32.SetConsoleCP.argtypes = [ctypes.c_uint]
    _kernel32.SetConsoleCP.restype = ctypes.c_int
    _kernel32.GetConsoleOutputCP.restype = ctypes.c_uint
    _kernel32.SetConsoleOutputCP.argtypes = [ctypes.c_uint]
    _kernel32.SetConsoleOutputCP.restype = ctypes.c_int

    _UTF8 = 65001

    class _COORD(ctypes.Structure):
        _fields_ = [("X", ctypes.c_short), ("Y", ctypes.c_short)]

    class _SMALL_RECT(ctypes.Structure):
        _fields_ = [
            ("Left", ctypes.c_short),
            ("Top", ctypes.c_short),
            ("Right", ctypes.c_short),
            ("Bottom", ctypes.c_short),
        ]

    class _CONSOLE_SCREEN_BUFFER_INFO(ctypes.Structure):
        _fields_ = [
            ("dwSize", _COORD),
            ("dwCursorPosition", _COORD),
            ("wAttributes", ctypes.c_ushort),
            ("srWindow", _SMALL_RECT),
            ("dwMaximumWindowSize", _COORD),
        ]

    _kernel32.GetConsoleScreenBufferInfo.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(_CONSOLE_SCREEN_BUFFER_INFO),
    ]
    _kernel32.GetConsoleScreenBufferInfo.restype = ctypes.c_int

    def _raw_console_mode(mode: int) -> int:
        """The input mode the arcade wants: no line editing, no echo, no freeze.

        Quick-edit has to go too: while it is on, a click into the window
        suspends output until the selection is dismissed. Virtual terminal
        input is what makes the console hand back the escape sequences the key
        decoder expects instead of swallowing the arrows.
        """
        quiet = (
            _ENABLE_PROCESSED_INPUT
            | _ENABLE_LINE_INPUT
            | _ENABLE_ECHO_INPUT
            | _ENABLE_QUICK_EDIT_MODE
        )
        return (mode & ~quiet) | _ENABLE_VIRTUAL_TERMINAL_INPUT

else:
    import select
    import termios
    import tty


class Terminal:
    """The controlling terminal: Lottie output, raw input and cursor control."""

    def __init__(self) -> None:
        self.fd_in = sys.stdin.fileno()
        self.fd_out = self._open_output()
        self._saved = None
        self._saved_cp = None  # Windows: (input, output) code pages
        self._pending = None  # Windows: queue fed by the reader thread

    def _open_output(self) -> int:
        """The tty to write to, so buffered stdout cannot reorder a document."""
        if not WINDOWS:
            try:
                return os.open("/dev/tty", os.O_WRONLY | os.O_NOCTTY)
            except OSError:
                pass
        return sys.stdout.fileno()

    # -- setup ---------------------------------------------------------

    def raw(self) -> None:
        if not WINDOWS:
            self._saved = termios.tcgetattr(self.fd_in)
            tty.setraw(self.fd_in)
            return

        handle = msvcrt.get_osfhandle(self.fd_in)
        mode = ctypes.c_uint()
        if not _kernel32.GetConsoleMode(ctypes.c_void_p(handle), ctypes.byref(mode)):
            raise OSError("stdin is not a console")
        self._saved = (handle, mode.value)
        _kernel32.SetConsoleMode(ctypes.c_void_p(handle), _raw_console_mode(mode.value))
        # Whatever was typed before the game started (the newline that ran it,
        # say) must not be replayed as the first key press.
        _kernel32.FlushConsoleInputBuffer(ctypes.c_void_p(handle))

        # The console decodes what the child writes with its output code page,
        # so the HUD's UTF-8 arrows and hearts arrive as mojibake unless the
        # page is UTF-8.
        self._saved_cp = (_kernel32.GetConsoleCP(), _kernel32.GetConsoleOutputCP())
        _kernel32.SetConsoleCP(_UTF8)
        _kernel32.SetConsoleOutputCP(_UTF8)

        self._pending = queue.Queue()
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self) -> None:
        """Drain the console on a thread; a console handle is not selectable."""
        while True:
            try:
                data = os.read(self.fd_in, 256)
            except OSError:
                return
            if not data:
                return
            self._pending.put(data)

    def restore(self) -> None:
        if self._saved is not None:
            if WINDOWS:
                handle, mode = self._saved
                _kernel32.SetConsoleMode(ctypes.c_void_p(handle), mode)
                if self._saved_cp is not None:
                    _kernel32.SetConsoleCP(self._saved_cp[0])
                    _kernel32.SetConsoleOutputCP(self._saved_cp[1])
                    self._saved_cp = None
            else:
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
            if not WINDOWS:
                os.write(self.fd_out, data)
                return
            # A console handle drops a single large WriteFile: a whole
            # document handed over in one call never reaches the parser.
            # Hand it over in console-buffer-sized pieces instead.
            view = memoryview(data)
            while view:
                sent = os.write(self.fd_out, view[:CONSOLE_WRITE_CHUNK])
                if sent <= 0:
                    return
                view = view[sent:]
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
        if WINDOWS:
            # A console's size lives on the output handle: the input handle
            # has no screen buffer, so get_terminal_size cannot read it.
            info = _CONSOLE_SCREEN_BUFFER_INFO()
            handle = msvcrt.get_osfhandle(self.fd_out)
            if _kernel32.GetConsoleScreenBufferInfo(
                ctypes.c_void_p(handle), ctypes.byref(info)
            ):
                cols = info.srWindow.Right - info.srWindow.Left + 1
                rows = info.srWindow.Bottom - info.srWindow.Top + 1
                if cols > 0 and rows > 0:
                    return cols, rows
            return 80, 24

        try:
            size = os.get_terminal_size(self.fd_in)
            return size.columns, size.lines
        except OSError:
            return 80, 24

    def wait_input(self, timeout: float) -> bytes:
        """Return whatever input is ready, waiting up to ``timeout``."""
        timeout = max(0.0, timeout)

        if WINDOWS:
            if self._pending is None:
                return b""
            try:
                return self._pending.get(timeout=timeout)
            except queue.Empty:
                return b""

        ready, _, _ = select.select([self.fd_in], [], [], timeout)
        if not ready:
            return b""
        try:
            return os.read(self.fd_in, 256)
        except OSError:
            return b""

    # -- Lottie transport ----------------------------------------------

    def _emit(self, command: dict) -> None:
        body = base64.b64encode(json.dumps(command, separators=(",", ":")).encode())
        self.write(APC_OPEN + body + APC_CLOSE)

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
            self._emit(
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
            self._emit(
                {
                    "cmd": "load-chunk",
                    "id": anim_id,
                    "seq": seq,
                    "total": total,
                    "data": body[seq * CHUNK_BASE64 : (seq + 1) * CHUNK_BASE64],
                }
            )
        self._emit(
            {
                "cmd": "place",
                "id": anim_id,
                "placement": placement,
                "layer": layer,
                "opacity": round(opacity, 2),
            }
        )
        self._emit({"cmd": "pause", "id": anim_id})

    def delete(self, anim_id: int) -> None:
        self._emit({"cmd": "delete", "id": anim_id})
