# Third-party notices

Portty itself is MIT-licensed — see [COPYING](COPYING). This file lists the
third-party components portty builds on and points to the full license texts in
[licenses/](licenses/). Each license text is the upstream notice; keep it with
any binary or source distribution of portty.

## Linked or compiled into portty

| Component                                                           | License                                   | Notes                                                                                                                                                                                                                                                                    | License text                                                                                                                                   |
| ------------------------------------------------------------------- | ----------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------- |
| [coffer](https://github.com/chestso/coffer)                         | MIT                                       | Terminal emulation: VT parser, grid, scrollback, reflow, images and Lottie data. Linked statically in bundles.                                                                                                                                                           | [licenses/coffer.txt](licenses/coffer.txt)                                                                                                     |
| [SDL3](https://github.com/libsdl-org/SDL)                           | zlib                                      | Windowing, input, timers and the GPU renderer. Linked statically in bundles.                                                                                                                                                                                             | [licenses/SDL3.txt](licenses/SDL3.txt)                                                                                                         |
| [FreeType](https://freetype.org/)                                   | FreeType License (FTL) or GPLv2           | Glyph rasterization. Portty uses the FTL, which requires crediting The FreeType Project in the documentation.                                                                                                                                                            | [licenses/FreeType-LICENSE.txt](licenses/FreeType-LICENSE.txt), [licenses/FreeType-FTL.txt](licenses/FreeType-FTL.txt)                         |
| [HarfBuzz](https://harfbuzz.github.io/)                             | “Old MIT”                                 | Text shaping. Parts under `src/ms-use/` carry Microsoft's MIT license.                                                                                                                                                                                                   | [licenses/HarfBuzz.txt](licenses/HarfBuzz.txt), [licenses/HarfBuzz-ms-use.txt](licenses/HarfBuzz-ms-use.txt)                                   |
| [libpng](http://www.libpng.org/pub/png/libpng.html)                 | PNG Reference Library License version 2   | PNG decode and encode.                                                                                                                                                                                                                                                   | [licenses/libpng.txt](licenses/libpng.txt)                                                                                                     |
| [zlib](https://zlib.net/)                                           | zlib                                      | Compression used by libpng and FreeType.                                                                                                                                                                                                                                 | [licenses/zlib.txt](licenses/zlib.txt)                                                                                                         |
| [ThorVG](https://github.com/thorvg/thorvg)                          | MIT                                       | CPU rasterization of Lottie frames (`--disable-lottie` builds without it). Linked statically in bundles.                                                                                                                                                                 | [licenses/ThorVG.txt](licenses/ThorVG.txt)                                                                                                     |
| [QOI](https://github.com/phoboslab/qoi)                             | MIT                                       | Single-header image codec used by the frame recorder.                                                                                                                                                                                                                    | [licenses/QOI.txt](licenses/QOI.txt)                                                                                                           |
| GCC runtime: `libstdc++` and `libgcc`                               | GPLv3 + GCC Runtime Library Exception 3.1 | Used by the C++-inside-C APIs (ThorVG/HarfBuzz): statically linked in Linux bundles, with `libwinpthread` and `-static-libgcc` in Windows bundles; macOS uses the system `libc++`. The exception permits linking them into independent, non-GPL programs such as portty. | [licenses/GPL-3.0.txt](licenses/GPL-3.0.txt), [licenses/GCC-Runtime-Library-Exception-3.1.txt](licenses/GCC-Runtime-Library-Exception-3.1.txt) |
| [Fontconfig](https://www.freedesktop.org/wiki/Software/fontconfig/) | MIT-style                                 | Font discovery on Linux. Linked dynamically from the system.                                                                                                                                                                                                             | [licenses/Fontconfig.txt](licenses/Fontconfig.txt)                                                                                             |
| [Wayland](https://wayland.freedesktop.org/) (`wayland-client`)      | MIT                                       | Native pointer and drag-and-drop input on Wayland. Linked dynamically from the system.                                                                                                                                                                                   | [licenses/Wayland.txt](licenses/Wayland.txt)                                                                                                   |

<!-- windows-only:start -->

## Windows bundle only

| Component                                                                   | License                        | Notes                                                                            | License text                                                                                                         |
| --------------------------------------------------------------------------- | ------------------------------ | -------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------- |
| [Microsoft Windows Console / ConPTY](https://github.com/microsoft/terminal) | MIT (with third-party notices) | Pinned OpenConsole bundle for Windows builds; loaded by `portty.exe` on Windows. | [licenses/ConPTY-LICENSE.txt](licenses/ConPTY-LICENSE.txt), [licenses/ConPTY-NOTICE.txt](licenses/ConPTY-NOTICE.txt) |

The ConPTY bundle is only shipped by the Windows build; its notices are in
`licenses/ConPTY-NOTICE.txt` and, in a source tree, also in
`data/conpty/NOTICE.md`.

<!-- windows-only:end -->

## Referenced or used by companion/source pieces

| Component                                 | License | Notes                                                                           | License text                                     |
| ----------------------------------------- | ------- | ------------------------------------------------------------------------------- | ------------------------------------------------ |
| [Dracula](https://draculatheme.com/)      | MIT     | Default 16-color ANSI palette (provided by coffer) and selection/cursor colors. | [licenses/Dracula.txt](licenses/Dracula.txt)     |
| [Nerd Fonts](https://www.nerdfonts.com/)  | MIT     | Codepoint conventions translated by the renderer.                               | [licenses/NerdFonts.txt](licenses/NerdFonts.txt) |
| [Textual](https://textual.textualize.io/) | MIT     | TUI framework used by `contrib/plotty`; not part of the portty binary.          | [licenses/Textual.txt](licenses/Textual.txt)     |

## Notes

- FreeType credit (FTL requirement): Portions of this software are copyright
  © The FreeType Project (<https://freetype.org>). All rights reserved.
- Fontconfig and Wayland stay system shared libraries in bundles; their full
  texts are included here for completeness because portty links against them.
- `libstdc++` and `libgcc` are GPLv3 with the GCC Runtime Library Exception.
  The exception is an additional permission under GPLv3 §7 allowing a runtime
  library to be combined with an Independent Module and the combination
  conveyed under the Independent Module's own terms. Portty's binary is
  therefore distributed under the MIT license; the GPLv3 and exception notices
  are included above.
