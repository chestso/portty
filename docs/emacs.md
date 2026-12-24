# GNU Emacs integration

portty ships `data/portty.el`, installed by `make install` to `$(datadir)/emacs/site-lisp/term/portty.el` (typically `~/.local/share/emacs/site-lisp/term/portty.el`). For the default prefix that directory is on Emacs's default `load-path`, and on POSIX portty also prepends `$(datadir)/emacs/site-lisp` to the child's `EMACSLOADPATH`, so `portty.el` loads without configuration. Between the gamma-correct rendering, working mouse, and the fixes below, `emacs -nw` in portty can look better than GUI Emacs 😜

## Automatic loading

Emacs loads terminal-specific initialization files at startup via `tty-run-terminal-initialization`. It searches for `term/<TERM>.el` in `load-path`, stripping hyphenated suffixes until it finds a match. With `TERM=portty-vty-256color`:

1. Looks for `term/portty-vty-256color.el` — not found
2. Strips `-vty-256color`, looks for `term/portty.el` — **found**

So `portty.el` loads automatically. No user configuration or `init.el` changes are needed. When loaded, it:

1. Loads Emacs's built-in `term/xterm.el` — reuses the entire xterm terminal initialization (keymaps, 256-color support, bracketed paste, focus tracking)
2. Explicitly enables `modifyOtherKeys` and `setSelection` via `xterm-extra-capabilities` — this avoids xterm version detection (which would not trigger for portty's `TERM`) and directly activates both features
3. Enables `xterm-mouse-mode` so the mouse works in `emacs -nw`

## Mouse support in `emacs -nw`

`portty.el` turns on `xterm-mouse-mode` during terminal initialization, so Emacs sends `DECSET 1000` (`?1000h`), `DECSET 1003` (`?1003h`), and the SGR mouse extension `DECSET 1006` (`?1006h`) on startup. portty parses those modes via coffer and forwards mouse events (including motion) to Emacs. No user configuration is required.

This is needed because Emacs does not enable xterm mouse tracking just because `TERM` is xterm-compatible. Emacs 31+ auto-enables `xterm-mouse-mode` only for a hardcoded allowlist of terminal names after querying XTVERSION (`Konsole`, `VTE`, `WezTerm`, `iTerm2`, `kitty`, `foot`), and portty isn't in that list. Emacs 30 has no XTVERSION-based auto-enable path at all. The terminal init file is the supported hook that works across both, and it runs for any Emacs version that loads `term/portty.el`.

On Emacs 31+, `portty.el` honors an explicit opt-out: if `xterm-mouse-mode` has already been called (for example `(xterm-mouse-mode -1)` in your init file), the auto-enable is skipped. On Emacs 30 that variable does not exist, so the mode is enabled unconditionally. Emacs 30 users who want mouse events to stay with the terminal instead of Emacs can opt out with:

```elisp
(add-hook 'tty-setup-hook (lambda () (xterm-mouse-mode -1)))
```

### Verifying it loaded

To confirm the terminal init ran, check that `xterm-extra-capabilities` is bound (it's defined by `term/xterm.el`, which `portty.el` loads):

```elisp
(boundp 'xterm-extra-capabilities)  ; => t
```

## Emoji / VS16 width in `emacs -nw`

In `emacs -nw`, Emacs's `char-width-table` follows the baseline Unicode East-Asian-Width tables, which treat U+FE0F (Variation Selector-16, the emoji-presentation selector) as width 0 and most dual text/emoji base characters (e.g. U+2328 ⌨) as width 1. A compliant terminal such as portty renders base+VS16 as a 2-column wide glyph, so on Emacs ≤ 31 Emacs's idea of the cursor position can drift away from the terminal's, garbling the display on movement/redisplay. `portty.el` does not change Emacs's width tables; if you hit this, apply the workaround yourself:

```elisp
(set-char-table-range char-width-table #xFE0F 1)
(setq-default auto-composition-mode nil)
```

- **Emacs ≥ 32**: no workaround is needed. `tty-display-emoji-force-wide` (default `t`) makes `produce_composite_glyph` emit a padding glyph for recognized emoji sequences (base + VS16/modifier/ZWJ), so Emacs and the terminal agree on 2 columns. This needs `auto-composition-mode` ON, so don't apply the snippet above on Emacs 32+.

Reference: `etc/NEWS` under "Improved Emoji support on text-only terminals" (Emacs 32.1); `src/term.c` `composite_glyph_is_emoji_sequence` and `produce_composite_glyph`.
