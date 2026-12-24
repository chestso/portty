# portty

**Homepage:** <https://chest.so/portty/>

A terminal emulator with pluggable backends for terminal emulation, rendering, platform windowing, and fonts.

Currently ships with coffer (terminal), SDL3 (renderer/platform), FreeType/HarfBuzz (fonts). Builds natively on Windows (MSYS2/UCRT64: bundled pinned OpenConsole ConPTY, native GDI/DirectWrite font resolver, DWM styling) and macOS (Core Text font resolver).

## Documentation

- [docs/features.md](docs/features.md) — the full feature list
- [docs/usage.md](docs/usage.md) — running portty, CLI flags, keys, configuration, terminal reset, clipboard reads, diagnostics and terminfo
- [docs/scripting.md](docs/scripting.md) — the headless script harness (`-S`)
- [docs/keyboard.md](docs/keyboard.md) — Ctrl encoding and the kitty keyboard protocol
- [docs/emacs.md](docs/emacs.md) — GNU Emacs integration
- [ARCHITECTURE.md](ARCHITECTURE.md) — threads, timers, the render pipeline, animation pacing, cell widths and embedded terminals
- [docs/inline-image-architecture.md](docs/inline-image-architecture.md) — sixel, iTerm2 and kitty graphics decoding and compositing
- [docs/native-input.md](docs/native-input.md) — why portty reads pointer buttons itself on Wayland
- [docs/embedded-terminals-linear-light.md](docs/embedded-terminals-linear-light.md) — the linear-light render target
- [CONTRIBUTING.md](CONTRIBUTING.md) — building, dependencies, tests and hacking
- [BUGS.md](BUGS.md) — known issues and platform limitations

## Highlights

- **Terminal emulation via [coffer](https://github.com/chestso/coffer)** — UAX #11/#29 grapheme clusters, reflow, scrollback, sixel, iTerm2 inline and kitty graphics, Lottie animations, OSC 8 links, OSC 52/5522 clipboard, synchronized output and the full kitty keyboard protocol.
- **Gamma-correct rendering** — glyph coverage composited in linear light through SDL3's GPU renderer (Vulkan, Direct3D 12, Metal), with one render path for the main view, pager overlay and panels.
- **Fonts** — FreeType rasterization, HarfBuzz shaping, COLR v1 paint graphs, variable fonts, dynamic fallback, coverage-aware emoji routing and Nerd Fonts.
- **Interaction** — selection and primary paste, drag and drop, soft-wrap-aware copying, OSC 8 link hints, visual bell, resize overlay, scrollback navigation and a built-in diagnostics report.
- **Headless debugging** — the `-S FILE` script harness drives input, asserts on the buffer and captures frames or recordings.

See [docs/features.md](docs/features.md) for everything.

## Quick start

Install the latest release bundle for the current user (Linux x86_64, macOS arm64 or Windows x86_64):

```sh
# Linux and macOS
curl -fsSL https://chest.so/portty/install.sh | sh
```

```powershell
# Windows (PowerShell)
irm https://chest.so/portty/install.ps1 | iex
```

To build from source, coffer must be installed first; dependencies and full instructions are in [CONTRIBUTING.md](CONTRIBUTING.md). Portable bundles are also attached to each GitHub release; all three are built with `--enable-bundle` and statically link SDL3, ThorVG, FreeType, HarfBuzz, libpng, zlib and coffer (see [Bundle builds](CONTRIBUTING.md#bundle-builds)).

```bash
./autogen.sh
mkdir build && cd build
../configure --prefix=$HOME/.local
make -j$(nproc)
make check
make install
```

```bash
portty                      # start a shell
portty -- htop              # run a command instead of the default shell
portty -S debug.txt         # run a headless script
```

Configuration, keyboard shortcuts and CLI flags are documented in [docs/usage.md](docs/usage.md).

## Companion applications

- [plotty](contrib/plotty) — play Lottie animations in portty, with interactive controls.
- [lottie-arcade](contrib/lottie-arcade) — a playable vector Breakout drawn with Lottie shapes.

## Author

Thomas Christensen

## Credits

portty builds on these projects:

- [coffer](https://github.com/chestso/coffer) — terminal emulation engine: VT parser, grid, scrollback, reflow, inline images and Lottie data (MIT).
- [SDL3](https://github.com/libsdl-org/SDL) — windowing, input, timers and the GPU renderer (zlib license).
- [FreeType](https://freetype.org/) — glyph rasterization (FreeType License or GPLv2; portty uses the FTL).
- [HarfBuzz](https://harfbuzz.github.io/) — text shaping (Old MIT; `src/ms-use` under Microsoft's MIT).
- [libpng](http://www.libpng.org/pub/png/libpng.html) — PNG decode and encode (PNG Reference Library License version 2).
- [zlib](https://zlib.net/) — compression used by libpng and FreeType (zlib license).
- [Fontconfig](https://www.freedesktop.org/wiki/Software/fontconfig/) — font discovery on Linux (MIT-style license).
- [Wayland](https://wayland.freedesktop.org/) (`wayland-client`) — native pointer and drag-and-drop input on Wayland (MIT).
- [GCC](https://gcc.gnu.org/) — `libstdc++`, `libgcc` and `libwinpthread` runtime, statically linked into Linux and Windows bundles; macOS uses the system `libc++` (GPLv3 with the GCC Runtime Library Exception).
- [Microsoft Windows Console / ConPTY](https://github.com/microsoft/terminal) — the pinned OpenConsole bundle in `data/conpty/` for Windows (MIT; third-party notices in [data/conpty/NOTICE.md](data/conpty/NOTICE.md), license in [data/conpty/LICENSE](data/conpty/LICENSE)).
- [ThorVG](https://github.com/thorvg/thorvg) — vector graphics engine, originally by Samsung Electronics; portty links `thorvg-1` and rasterizes Lottie frames on its CPU canvas (`--disable-lottie` builds without it) (MIT).
- [QOI](https://github.com/phoboslab/qoi) — "Quite OK Image" format by Dominic Szablewski; the frame recorder's QOI writer uses the single header fetched to `third_party/qoi/` by `scripts/fetch-qoi.sh`, pinned to a commit since upstream has no version tags (MIT).
- [Textual](https://textual.textualize.io/) — TUI framework used by plotty (MIT).
- [Dracula](https://draculatheme.com/) — the default 16-color ANSI palette, by Zeno Rocha and contributors (MIT).
- [Nerd Fonts](https://www.nerdfonts.com/) — codepoint conventions translated by the renderer (MIT).

Full third-party license texts are in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) and [licenses/](licenses/).

## License

MIT — see [COPYING](COPYING) for details.
