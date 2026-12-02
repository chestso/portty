# Known Issues

## Wayland: selection stops updating while the pointer is outside the window

While a selection drag is live and the pointer is outside the content surface,
the compositor sends no coordinates: the selection pins to the last cell it
reached, and it follows the pointer again only once the pointer is back over
the surface. The drag itself survives the excursion, and the button release
ends it wherever the pointer happens to be — `src/native_input_wayland.c` reads
the button from `wl_pointer` directly because SDL cannot (see
`docs/native-input.md`).

There is no client-side way around the missing coordinates.
`SDL_WINDOW_MOUSE_CAPTURE` is set for the whole drag (`capture=1` in the SDL
event stream), so SDL is not clamping them either. Confining the pointer with
`zwp_pointer_constraints_v1` (`SDL_SetWindowMouseGrab` on Wayland) does keep
the coordinates flowing — the cursor then stops at the window edge instead of
leaving — but it also takes away the ability to move the pointer out of the
window during a drag, which is not an acceptable trade.

Guarded by `test_portty_app`'s `test_drag_survives_leaving_the_window`, and end
to end by `scripts/wayland-drag-e2e.py`, which drives a real pointer through
Mutter's RemoteDesktop D-Bus.

## NVIDIA: high CPU while an animation plays, from the driver's own polling

While an animation plays, a terminal that presents once per refresh spends about
9% of its cycles in `osDevReadReg032` on NVIDIA's driver: the kernel module
polling the GSP firmware for RPC completion (`kgspRecvPoll_IMPL` under
`kgspHealthCheck_TU102`, `rpcRmApiControl/Alloc/Free_GSP` and the message-queue
drain), plus a display-interrupt read. It is per submit/ioctl — the price of one
frame per refresh, not of vsync — and it shows up as CPU time and heat while
anything animates.

Vsync is the obvious suspect and it is the wrong one. A/B on 12 s of a 60 fps
full-screen Lottie (`cpu_core/cycles/` with LBR callchains, two runs each, the
same binary):

|                             | vsync on (paced) | vsync off (`PORTTY_PACE_FREE=1`) |
| --------------------------- | ---------------- | -------------------------------- |
| CPU user+sys                | 5.99 s, 5.98 s   | 6.02 s, 6.11 s                   |
| driver polling              | 9.3%             | 8.3–8.5%                         |
| display-interrupt sub-chain | 2.68%            | 2.04%                            |

Turning vsync off moves one point of cycles out of the driver and puts it back
as system time, and the display-interrupt part survives because the submit path
reads it either way. What it does cost is the clock: `SDL_SetRenderVSync` is
what makes a present block on the display, so without it the pacer falls back to
`PACER_FREE` (see [Animation pacing](ARCHITECTURE.md#animation-pacing)) and
frames repeat on some refresh phases instead of the paced one-per-refresh lock.
Vsync here is load-bearing and free; do not trade it for CPU.

There is no client-side remedy: the remaining cost scales with the number of
submits, and the pacing design cannot present less than once per refresh.

Observed with NVIDIA's proprietary driver 620.70.06 (open kernel modules; the
userspace drivers and the GSP firmware are closed) on an RTX 4060, Wayland +
GNOME. A different driver branch may poll differently.
