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
