# Contributing to portty

This document covers how to build, test, and hack on portty. User-facing documentation starts at [README.md](README.md) and lives under `docs/`; for how the program is put together see [ARCHITECTURE.md](ARCHITECTURE.md).

## Building from source

portty uses GNU Autotools and links coffer (its VT engine) through pkg-config.

### Build and install coffer first

portty's `configure` fails on `PKG_CHECK_MODULES([COFFER])` unless coffer is already installed. From a [coffer](https://github.com/chestso/coffer) checkout, run `./autogen.sh`, configure with the same prefix you will use for portty (the examples here use `--prefix=$HOME/.local`), then `make && make install`. If you keep the two checkouts side by side, that is a `../coffer` away; nothing requires a particular directory layout.

### Build portty

From a fresh checkout, with coffer installed:

```bash
./autogen.sh
mkdir build && cd build
PKG_CONFIG_PATH=$HOME/.local/lib/pkgconfig:$HOME/.local/lib64/pkgconfig \
  ../configure --prefix=$HOME/.local
make -j$(nproc)
make check
make install
```

The default build mode is ASan+UBSan (`-O1 -g3`, see below). `--enable-release` selects the optimized build (`-O3 -DNDEBUG`); `--enable-debug` selects unsanitized debug (`-O0 -g3`). `--enable-bundle` links the distribution bundle's dependencies statically (see [Bundle builds](#bundle-builds)). When building for Windows (natively or cross-compiling), the default falls back to unsanitized debug because MinGW ships no sanitizers.

The binary lands at `build/src/portty`; `make install` puts it in `$prefix/bin/portty`.

### Sanitizer build

The default on POSIX hosts when you do not pass your own `CFLAGS`. To select it explicitly:

```bash
../configure --prefix=$HOME/.local \
  CFLAGS="-O1 -g3 -fno-omit-frame-pointer -fno-common \
          -fsanitize=address,undefined -fno-sanitize-recover=undefined" \
  LDFLAGS="-fsanitize=address,undefined"
```

`__asan_default_options()` and `__ubsan_default_options()` are defined in `main.c`: ASan reports go to `/tmp/portty-asan.<pid>`, `detect_leaks=0` silences driver exit leaks, and `abort_on_error=1` gives a core dump to inspect with `coredumpctl info`. The hardened heap allocator (`heap_harden.c`, `PORTTY_HARDEN_HEAP`) is on in debug and sanitizer builds.

### Backend selection

```bash
../configure --prefix=$HOME/.local --with-backend=sdl3   # default, and the only one
```

### Dependency resolution

coffer is found through pkg-config. With coffer installed under `~/.local`, put `~/.local/lib/pkgconfig` and `~/.local/lib64/pkgconfig` on `PKG_CONFIG_PATH` (distributions differ on `lib` vs `lib64`). For Windows builds see the platform notes below.

ThorVG is optional: `configure` enables Lottie when `thorvg-1` is found, and `--disable-lottie` turns it off explicitly.

`scripts/fetch-qoi.sh` downloads the QOI header to `third_party/qoi/` at configure time if it is missing. The pin is a commit hash, not a release. The header is gitignored but listed in `EXTRA_DIST`, so a `make dist` tarball carries it and `configure` never needs the network against a read-only srcdir.

### Bundle builds

`--enable-bundle` is for the distributed binaries and works on Linux, macOS and Windows (MSYS2/UCRT64). It links SDL3, ThorVG, FreeType, HarfBuzz, libpng, zlib and coffer statically — the libraries whose licenses permit it and whose exact versions (SDL3 >= 3.4 in particular) a target system cannot be relied on to provide — plus the C++ runtime and compiler runtime (on Linux/Windows the compiler's `libstdc++.a`, `libwinpthread.a` and `-static-libgcc`; macOS uses the system `libc++`). The **system contract** stays dynamic: glibc (or the macOS/Windows system libraries), the Vulkan/Direct3D 12/Metal GPU stack, the X11/Wayland client libraries SDL dlopens, fontconfig and the system fonts, and the platform frameworks.

Fontconfig stays dynamic because it reads the system's `/etc/fonts`, caches and fonts. Wayland-client is not linked at all: portty compiles against its headers and loads `libwayland-client.so.0` at runtime with `SDL_LoadObject`, the same SONAME SDL's Wayland driver opens, so native Wayland input shares the compositor objects SDL obtained from the system libwayland and a second statically linked copy cannot be mixed in. X11-only systems never open the library and a system without it (or without the symbols the build's headers require) falls back to SDL's pointer handling. On ELF, bundle mode links with `-Wl,--exclude-libs,ALL` so the static FreeType/coffer symbols cannot interpose on the system `libfreetype` that fontconfig loads.

The Linux bundle is built in a pinned **AlmaLinux 8** (glibc 2.28) container with `gcc-toolset-14`, so it runs on glibc 2.28 and newer (RHEL/Rocky/Alma 8+, Ubuntu 20.04+, Debian 11+). The build environment also pins **Wayland 1.18** headers, scanner and pkg-config files (and libdecor 0.2.2 plus IBus headers) in a build-only prefix: headers from Wayland 1.20 onward generate `wl_proxy_marshal_flags` wrappers that Ubuntu 20.04/Debian 11's libwayland-client 1.18 does not have. `scripts/ci-install-linux-deps.sh` sets up that container; `scripts/build-bundle-deps.sh` sets SDL's display libraries to `*_SHARED` so none of X11, Wayland, libdecor or xkbcommon enters the static link line.

Distro packages usually lack the right static archives or all of them, so the bundle jobs build pinned sources with `scripts/build-bundle-deps.sh` into a prefix, build coffer into the same prefix, and configure portty against it. The script handles Linux, macOS and Windows (MSYS2/UCRT64):

```bash
scripts/build-bundle-deps.sh --prefix "$HOME/.local/bundle-deps"
(cd ../coffer && ./autogen.sh && mkdir -p build && cd build &&
  ../configure --prefix="$HOME/.local/bundle-deps" --enable-release &&
  make -j"$(nproc)" && make install)

cd build
export PKG_CONFIG_PATH="$HOME/.local/bundle-deps/lib/pkgconfig:$HOME/.local/bundle-deps/lib64/pkgconfig"
../configure --enable-release --enable-bundle
make -j"$(nproc)"
make check
make dist-portable   # portty-<version>-linux-<arch>-sdl3.tar.gz
```

In CI the dependency prefix is cached per OS and architecture, with the cache key hashing `scripts/ci-install-linux-deps.sh` and `scripts/build-bundle-deps.sh` (and naming the pinned container digest): changing a version pin, build flag or the container image produces a new key and rebuilds the libraries, while coffer is always built from the pinned checkout.

Bundle mode rewrites each pkg-config `-lfoo` to the absolute `.a` path when the package's libdir provides it, and errors at configure time when a static archive is missing instead of silently falling back to a shared library. `make dist-portable` on Linux runs `scripts/check-linux-bundle-elf.sh`, which rejects unexpected `NEEDED` entries (bundled libraries, compiler runtimes, libwayland-client, an RPATH), undefined `wl_*` symbols, and glibc symbols newer than the 2.28 baseline. `scripts/ci-test-linux-baseline.sh` then exercises a bundle inside an old-distro container (glibc 2.28, X11 smoke with libwayland-client hidden), and `scripts/ci-test-linux-old-distros.sh` adds the Ubuntu 20.04 Wayland floor (weston + libwayland-client 1.18, including a real pointer click through the native module). The macOS and Windows bundle jobs configure with `--enable-bundle` too; their CI verification checks that the macOS `.app` ships no dylibs and the Windows ZIP ships no non-ConPTY DLLs.

### Dependencies

All platforms:

- coffer (VT engine, consumed via `pkg-config coffer >= 0.26.1`; source at https://github.com/chestso/coffer)
- SDL3 (>= 3.4.0)
- freetype2 (>= 2.13 for COLR v1 APIs)
- harfbuzz (>= 2.0)
- libpng
- ThorVG 1.0 or newer (optional, direct portty dependency for CPU Lottie rasterization; `--disable-lottie` builds without it)

The SDL3 backend uses SDL's GPU renderer for gamma-correct linear-light blending, so a working GPU backend is required **at runtime**: Vulkan on Linux, Direct3D 12 on Windows, Metal on macOS.

Linux only:

- fontconfig (font discovery)
- a Vulkan runtime (loader + ICD, e.g. `mesa-vulkan-drivers`) for the GPU renderer
- wayland-client headers at build time for native Wayland input; the runtime library (`libwayland-client` 1.18+) is loaded when a Wayland window is created and is not needed on X11

macOS only:

- Core Text + Core Foundation (system frameworks, always available; SDL3 also links GameController, CoreHaptics, CoreMotion, and CoreMedia)

## Make targets

Run these from `build/`:

- `make` — build everything
- `make check` — run the test suite
- `make install` — install to `$prefix` (default `$HOME/.local`); compiles terminfo via `tic`; on Windows, also creates a Start Menu shortcut
- `make format` — clang-format on `src/` and `tests/`, shfmt on `scripts/`, black on `contrib/`, dprint on Markdown
- `make bear` — produce `compile_commands.json` for clangd
- `make regen-shaders` — recompile the GPU fragment shaders (glyph coverage, sRGB8 decode) into their committed SPIR-V headers (requires glslangValidator; run it as `make -C build/src regen-shaders`)
- `make regen-icon` — regenerate the embedded window icon PNG header from the source SVG (requires rsvg-convert; `make -C build/src regen-icon`)
- `make dist-portable` — stage a self-contained bundle for the current host: a `--enable-bundle` Linux tarball, a macOS `.app` ZIP, or a Windows portable ZIP

`portty_version.h` is a `BUILT_SOURCES` file: the rule runs on every build to track the current git HEAD version, and rewrites the header only when the string changes. It therefore does not exist in a fresh source tree. Besides `PORTTY_VERSION`, it carries the numeric `PORTTY_VERSION_MAJOR`/`MINOR`/`PATCH` that `src/portty.rc` embeds as the Windows `FILEVERSION`/`PRODUCTVERSION` quad; `tests/test_version.c` pins the fields against the string.

## Helper scripts

| Script                                 | Purpose                                                                                                                                       |
| -------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------- |
| `scripts/build-bundle-deps.sh`         | Build the pinned static dependencies (zlib, libpng, FreeType, HarfBuzz, SDL3, ThorVG) for `--enable-bundle` on Linux, macOS or Windows        |
| `scripts/check-linux-bundle-elf.sh`    | Gate a Linux bundle binary: `NEEDED` allowlist, no `wl_*` symbols, no RPATH, glibc symbol versions <= 2.28                                    |
| `scripts/ci-install-linux-deps.sh`     | Prepare the AlmaLinux 8 container: packages, gcc-toolset-14, Wayland 1.18/libdecor/IBus build-only tools, meson/ninja venv, Xvfb and lavapipe |
| `scripts/ci-test-linux-baseline.sh`    | Run a bundle's old-distro smokes in the current container (LD_BIND_NOW, headless, X11, weston/Wayland with click when available)              |
| `scripts/ci-test-linux-old-distros.sh` | Run the baseline smokes inside pinned AlmaLinux 8 and Ubuntu 20.04 containers                                                                 |
| `scripts/ci-*.sh`                      | Other CI helpers: bundle verification, installer smoke tests, smoke tests and release checks                                                  |
| `scripts/ci-test-install.ps1`          | CI helper: runs `install.ps1` against the Windows bundle built in the job                                                                     |
| `scripts/make-dist-zip.sh`             | Assemble a portable bundle for Linux, macOS or Windows (called by `make dist-portable`)                                                       |
| `scripts/install.sh`                   | Install the latest release bundle for the current user on Linux or macOS (`curl -fsSL https://chest.so/portty/install.sh \| sh`)              |
| `scripts/install.ps1`                  | Install the latest release bundle for the current user on Windows (`irm https://chest.so/portty/install.ps1 \| iex`)                          |
| `scripts/install-shortcut.ps1`         | Install a Start Menu shortcut for Portty on Windows (called by `make install` and `install.ps1`)                                              |
| `scripts/uninstall-shortcut.ps1`       | Uninstall the Start Menu shortcut (called by `make uninstall`)                                                                                |

## Architecture

[ARCHITECTURE.md](ARCHITECTURE.md) explains the layers, the backends, the event loop, timers, the render pipeline, animation pacing and the coffer boundary. Read it before changing anything structural; the rest of this document is about the mechanics of working on the tree.

## Code style

`make format` (from `build/`) formats everything: clang-format for C sources and headers, black for `contrib/` Python, shfmt for scripts, dprint for Markdown.

```bash
# Fedora 41+
sudo dnf install clang-tools-extra black shfmt
cargo install dprint   # or see https://dprint.dev/install/
```

The rules that matter beyond the formatter:

- **4-space indentation, no tabs** in C. **Tabs** in shell scripts.
- **Pointer alignment right** (`int *ptr`), Allman braces for functions and structs, K&R for control statements, no column limit.
- Error reporting is `fprintf(stderr, "ERROR: ...")`; debug output is `vlog()` (`common.h`, enabled by `-v`), which logs file:function:line.
- **Comments and docs state current behaviour only.** No "X was removed", "formerly", "used to", "the old bug". History belongs in `git log`. Explaining an invariant or a non-obvious reason is welcome — that describes the present.
- Invariant violations use `PORTTY_BUG_ABORT(...)` (`portty_bug.h`): it writes to stderr, calls the registered dumpers and aborts. Expected failures do not use it.

### Standard file header

Every C source and header carries the same banner as its first text: a one-line description, `SPDX-License-Identifier: MIT`, and the copyright line.

- `build-aux/add-header.sh FILE DESCRIPTION` inserts it into one file (idempotent).
- `build-aux/descriptions.tsv` maps every source file to its description; regenerating every banner is a loop over that file.
- Generated files bake the banner into their generator: the `portty_version.h` rule in `src/Makefile.am` and `build-aux/bin2c.sh` (used by `regen-shaders` and `regen-icon`).

After adding a source file, run `build-aux/add-header.sh` on it and add its row to the TSV.

## Running tests

```bash
cd build && make check
```

`TESTS = $(check_PROGRAMS)` plus the shell tests, so a new C test is in the suite as soon as it is in `check_PROGRAMS`. Run one test directly for verbose output: `./build/tests/test_atlas -v`.

| Test                      | What it covers                                                                                                                                                    |
| ------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `test_term_cfr`           | Terminal backend bridging to coffer                                                                                                                               |
| `test_altscreen_mouse`    | Altscreen + mouse-tracking mode state                                                                                                                             |
| `test_selection_extend`   | Shift+Click selection extension                                                                                                                                   |
| `test_selection_scroll`   | Selection scroll adjustment and damage-aware clearing                                                                                                             |
| `test_osc52`              | OSC 52 clipboard set sequences                                                                                                                                    |
| `test_sixel`              | Sixel image end-to-end through host bridge                                                                                                                        |
| `test_kitty`              | Kitty graphics end-to-end through the portty bridge (pixels, placements, z-index)                                                                                 |
| `test_osc1337`            | iTerm2 inline image end-to-end through the portty bridge                                                                                                          |
| `test_lottie`             | Lottie animation end-to-end through host bridge (APC load/pause/play/seek/delete/place/tick/clear)                                                                |
| `test_lottie_cache`       | Lottie cache logic (pure C, no GPU dependency)                                                                                                                    |
| `test_lottie_raster`      | ThorVG CPU rasterization: frames, sink buffers, seek, resize, invalid JSON, teardown                                                                              |
| `test_dump`               | Terminal state dump (JSON) serializer                                                                                                                             |
| `test_conf`               | Config parser: fonts, geometry, hinting, booleans                                                                                                                 |
| `test_diag`               | Diagnostics report generation                                                                                                                                     |
| `test_panel`              | Panel state management                                                                                                                                            |
| `test_link_hint`          | Link hint panel positioning                                                                                                                                       |
| `test_path_compat`        | MSYS2/Unix → Windows path conversion                                                                                                                              |
| `test_clip_policy`        | Clipboard read consent policy: modes, OTP issue/revoke/consume, TTL, constant-time compare, OS RNG smoke                                                          |
| `test_clipboard_deferred` | Deferred-clipboard-free linked list logic                                                                                                                         |
| `test_paste_normalize`    | Clipboard line-ending normalization                                                                                                                               |
| `test_paste_sanitize`     | Terminal-control stripping of pasted and dropped payloads                                                                                                         |
| `test_shell_quote`        | Shell quoting of dropped file paths (POSIX + Windows styles, join)                                                                                                |
| `test_uri_list`           | text/uri-list parsing for dropped file paths (local file URIs, comments, escapes)                                                                                 |
| `test_scroll`             | Mouse-wheel scroll logic (sub-tick accumulation)                                                                                                                  |
| `test_boxdraw`            | Procedural box-drawing alignment and coverage-mask ink (CPU pixel buffer)                                                                                         |
| `test_cursor_render`      | Cursor-only render regression test                                                                                                                                |
| `test_rend_common`        | Shared GPU-agnostic renderer helpers                                                                                                                              |
| `test_vs15_routing`       | VS15 emoji routing regression test                                                                                                                                |
| `test_atlas`              | Texture atlas: insert/lookup, shelf packing, eviction (SDL3 backend only)                                                                                         |
| `test_timer`              | Event-driven timer manager against a fake scheduler (epochs, stale events, deadline grid)                                                                         |
| `test_frame_pacer`        | Frame pacer against a simulated display (cadence at 24/30/60 fps, 59.96/144 Hz, stalls, modes)                                                                    |
| `test_present_hold`       | Present hold: settle fallback until sync is seen, burst cap, flood spacing, synchronized-output hold and timeout, stale bursts (no SDL)                           |
| `test_pace_trace`         | Pace trace line format and file round-trip                                                                                                                        |
| `test_portty_app`         | PorttyApp terminal callbacks, host shortcuts and middle-click primary paste                                                                                       |
| `test_debug_script`       | Script parser                                                                                                                                                     |
| `test_version`            | `portty_version.h` fields against the version string                                                                                                              |
| `test_dpi_scale`          | DPI scale calculations                                                                                                                                            |
| `test_content_scale`      | Content scale calculations                                                                                                                                        |
| `test_mouse_scale`        | Mouse coordinates use window_scale while cells use content_scale (regression for `--dpi-scale`)                                                                   |
| `test_pty_pause`          | PTY pause/resume during selection (POSIX only)                                                                                                                    |
| `test_pty_winsize`        | TIOCGWINSZ pixel report: device pixels, 0 = unreported (POSIX, real PTY)                                                                                          |
| `test_pty_reap`           | SIGCHLD reaping of non-PTY children (POSIX, real forks)                                                                                                           |
| `test_pty_sigdefault`     | Child starts with default SIGPIPE/SIGXFSZ, not the terminal's ignore (POSIX, real PTY)                                                                            |
| `test-drop.sh`            | End-to-end file/text drop: delivery, multi-file join, quoting boundary (skipped on Windows)                                                                       |
| `test-clipboard-seam.sh`  | End-to-end clipboard test seam: set/clear/image, paste delivery and image-only empty bracketed paste (skipped on Windows)                                         |
| `test-clipboard-read.sh`  | End-to-end OSC 5522 clipboard reads: paste events, OTP, off/always policies, 8 MiB stress (skipped on Windows)                                                    |
| `test-image-downscale.sh` | Inline image minification is area-filtered, not a bare sampler tap (end-to-end, skipped on Windows)                                                               |
| `test-lottie-render.sh`   | Lottie raster extent and color, and the display migration (end-to-end, skipped on Windows)                                                                        |
| `test-lottie-arcade.sh`   | The Lottie arcade renders its arena and its text HUD inside portty (end-to-end, skipped on Windows)                                                               |
| `test-pace-report.sh`     | `scripts/pace-report.sh` hold histogram on hand-built traces (skipped on Windows)                                                                                 |
| `test-pty-sync.sh`        | Synchronized output end to end: no present inside a held frame, release on the end marker, the watchdog, a frame left open by a dead program (skipped on Windows) |
| `test-thai-clusters.sh`   | Thai cluster widths end to end, against the built binary (skipped on Windows)                                                                                     |

The framework is custom (not glib/gtest): `tests/test_helpers.h` provides `ASSERT_TRUE`, `ASSERT_EQ`, `ASSERT_STR_EQ`, `ASSERT_NULL`, `ASSERT_NOT_NULL`, `RUN_TEST()` and `TEST_SUMMARY()`; `tests/test_common.c` provides the `vlog` stub and `-v` parsing. Stubs (`tests/sdl_stubs.c`, `tests/term_stubs.c`) isolate a unit from SDL and terminal initialization. Tests compile the sources they exercise directly from `../src/`; a test that needs coffer links `$(COFFER_LIBS)` and includes `$(COFFER_CFLAGS)`.

### Adding a test

1. Create `tests/test_<feature>.c` using the macros from `tests/test_helpers.h`.
2. Add it to `check_PROGRAMS` in `tests/Makefile.am`, with sources and link libraries following the existing patterns.
3. Run `make check`.
4. **Prove it fails on the unfixed code.** Stash the fix, rebuild, confirm the new test fails, restore. A test that passes before and after guards nothing. For a shell test, resolve built binaries via the current directory first, then `$0`'s directory: automake may invoke the script through its srcdir path while running from the build directory.

## Debug scripts

`portty -S FILE` drives the UI headlessly: send input, wait for output, assert on the buffer, move the mouse, resize, change the display scale, and capture the presented frame, an offscreen render or a recording. The vocabulary is documented in [docs/scripting.md](docs/scripting.md) and the harness in [ARCHITECTURE.md](ARCHITECTURE.md#debug-scripts-and-tests); it is the fastest way to reproduce compositing, GPU and timing bugs, because the unit tests cannot see a frame.

When authoring a script from a shell, watch who expands `\n` first. `printf 'send ls\n' > s.txt` writes a real newline and splits the script line, so the send never gets its newline and the run sits at a prompt. Use a quoted heredoc, where every backslash stays literal until portty reads the file:

```bash
cat > /tmp/s.txt <<'EOF'
sendln echo hi
wait-for hi
screendump /tmp/out.png
quit
EOF
./build/src/portty -S /tmp/s.txt
```

Captures need a redraw. Rendering only runs when the terminal is dirty, so a `screendump` taken without a change re-captures the previous frame; identical PNGs between steps usually mean no redraw happened, not a frozen render.

## Working on coffer

portty is where coffer bugs surface. Most "rendering" reports — cell width, grapheme clustering, reflow, scrollback, alt screen, DECSC/DECRC — are engine-side, and the fix belongs in coffer's `src/`, not in portty's renderer. The coffer paths below assume a checkout beside portty at `../coffer`; substitute wherever yours lives.

### Triage with the coffer CLI

`coffer` (built from `../coffer/src/coffer.c`) is a headless PTY inspector: it spawns a child on a PTY, pipes the output through coffer and renders the grid as text. If the bug reproduces there, it is in coffer; if not, it is in portty's renderer, the `term_cfr.c` bridge, or the font stack.

```sh
coffer -c 100 -r 30 -- htop      # headless render through coffer
coffer -o raw.bin -- bash -l     # capture raw PTY output for replay
coffer -d -s 12 -- vim           # dump row 12 with cell data (cp, width)
coffer -f script.txt -- bash -l  # scripted: send/raw/assert-contains
```

Full usage is in `../coffer/docs/coffer-cli.md`. The flag traps:

- `-q`/`--quiet` with `-s` restricts the output to the listed rows; `-q` alone is a full dump.
- `send`/`raw` write to the **child's stdin**, not to coffer's parser. To exercise a VT sequence, have the child print it: `send printf '\033[?12l'\n` (note `\033`, because the script parser expands `\e` first).
- `-S`/`--style-data` dumps per-cell SGR (underline, fg/bg, attributes), which verifies colour and styling bugs engine-side without a renderer.

### Boundary

| Symptom                                         | Likely owner                                           |
| ----------------------------------------------- | ------------------------------------------------------ |
| Cell width, VS16, ambiguous width, graphemes    | `../coffer/src/width.c`, `../coffer/src/grapheme.c`    |
| Reflow, scrollback clamping                     | `../coffer/src/reflow.c`, `../coffer/src/scrollback.c` |
| Sixel/Lottie/APC protocol decode                | `../coffer/src/sixel.c`, `../coffer/src/lottie.c`      |
| Cursor save/restore, altscreen swap behavior    | `../coffer/src/term.c`, `../coffer/src/modes.c`        |
| Glyph raster, emoji routing, atlas, box drawing | `src/rend_common.c`, `src/rend_sdl3.c`                 |
| Selection, clipboard, scrolling UX              | `src/term.c`                                           |

### Workflow for a coffer-side fix

1. Read coffer's notes on the cell invariants callers rely on (width-0 continuation cells, the `grapheme_id == 0` fast path, DECSC not restoring cursor visibility, `scrollback = -1` semantics).
2. Fix in `../coffer/src/`, then `make check` there.
3. `make install` in coffer, then rebuild portty (`make` in portty's `build/`).
4. Add the regression test where the bug lives: `../coffer/tests/` for engine behaviour, a coffer script (`assert-contains`/`assert-not-contains`), or `tests/test_term_cfr.c` for end-to-end coverage.

### The installed library is what you link

Building portty from its `build/` links the **installed** coffer under the prefix you installed it to (`~/.local/lib/` in the examples), not the fresh one in coffer's own build directory. Editing coffer and rebuilding portty therefore changes nothing until `make install` runs in coffer. The same holds for the `coffer` CLI: the installed copy is only refreshed by `make install`.

When committing a coffer-side fix, stage only the files you touched — never `git add -A`.

## Continuous integration

GitHub Actions in `.github/workflows/`:

- `linux.yml` — build and test inside a pinned AlmaLinux 8 container: the static bundle dependencies are built in the same container, a `--enable-bundle` portty is tested and packaged, the baseline smoke and install-script test run there, and an `old-distro-smoke` job verifies the uploaded tarball in AlmaLinux 8 and Ubuntu 20.04 containers (X11, headless, and Wayland 1.18 under weston with a pointer click)
- `macos.yml` — build the static bundle dependencies and test a `--enable-bundle` portty on macOS (arm64), then upload the `.app` ZIP
- `windows.yml` — build the static bundle dependencies and test a `--enable-bundle` portty on Windows (MSYS2/UCRT64), then upload the portable ZIP
- `release.yml` — tag-triggered (`v*`): publishes the source tarball and the Linux/macOS/Windows bundles, then verifies the published Linux and macOS assets

Each job checks out coffer from `chestso/coffer`. The pin lives in two places and they must move together: the `ref:` of the coffer checkout step in `.github/workflows/*.yml`, and the minimum in `PKG_CHECK_MODULES([COFFER], [coffer >= X.Y.Z])` in `configure.ac`. Check both rather than trusting a version quoted in a document.

The Linux and Windows jobs dump `test-suite.log` and every per-test log when `make check` goes red, so a failure names an assertion instead of printing `FAIL: test-drop.sh`.

## Platform-specific build notes

### Windows native build (MSYS2/UCRT64)

portty builds natively on Windows using MSYS2 with the UCRT64 environment. The Windows build uses ConPTY for terminal emulation.

#### Prerequisites

Install [MSYS2](https://www.msys2.org/), then in a UCRT64 shell (`msys2_shell.cmd -ucrt64`):

```bash
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-sdl3 \
      mingw-w64-ucrt-x86_64-freetype mingw-w64-ucrt-x86_64-harfbuzz \
      mingw-w64-ucrt-x86_64-libpng mingw-w64-ucrt-x86_64-autotools \
      curl unzip

# Optional: only needed to regenerate the Windows .ico (see below)
pacman -S mingw-w64-ucrt-x86_64-imagemagick mingw-w64-ucrt-x86_64-librsvg
```

coffer is not in the official pacman repo — build and install it separately (`make install` in the coffer repo, or ensure `PKG_CONFIG_PATH` points at its build output).

`configure` fetches the pinned Microsoft.Windows.Console.ConPTY bundle for the host architecture when `data/conpty/<arch>/` is missing (`curl`/`wget` plus `unzip`, `bsdtar`, `7z` or Python). `make fetch-conpty` prefetches it, `make fetch-conpty-all` fetches all three architectures, and `make verify-conpty` checks the PE machine type and checksums. Release tarballs carry all three, so builds from a tarball need no network.

#### Building

From a UCRT64 shell:

```bash
./autogen.sh   # or: aclocal && autoheader && automake && autoconf
mkdir build && cd build
../configure
make -j$(nproc)
make check
```

The default build mode skips ASan/UBSan (not available on MinGW) and uses unsanitized debug flags automatically.

#### `autoreconf` fails on scoop-installed MSYS2 (sh workaround)

On some MSYS2 installs (notably scoop-managed), `/usr/bin/sh` and `/usr/bin/bash` are the same binary. When bash is invoked as `sh` — as `libtoolize` does via `#!/usr/bin/env sh` — its POSIX-mode `test -d` builtin intermittently fails to see `/ucrt64` paths (a mount-table visibility race), aborting `autoreconf` with:

```
libtoolize: error: $pkgauxdir is not a directory: '/ucrt64/share/libtool/build-aux'
```

Shadow `sh` with a bash copy earlier on `PATH` before running `autoreconf`:

```bash
FIXSH=$(mktemp -d /tmp/portty-fixsh.XXXXXX)
cp /usr/bin/bash "$FIXSH/sh"
export PATH="$FIXSH:$PATH"
./autogen.sh          # now succeeds
rm -rf "$FIXSH"
```

#### Regenerating the Windows icon

The committed `data/icons/portty.ico` is a multi-resolution icon (256/128/64/48/32/16) generated from the source SVG via a 2-pass process: `rsvg-convert` renders each size individually, then `icotool` combines them. To regenerate after changing the SVG:

```bash
SVG=data/icons/hicolor/scalable/apps/portty.svg
OUTDIR=data/icons
for size in 16 32 48 64 128 256; do
    rsvg-convert -w $size -h $size -f png "$SVG" -o "$OUTDIR/portty-$size.png"
done
icotool -c -o "$OUTDIR/portty.ico" "$OUTDIR"/portty-{16,32,48,64,128,256}.png
rm "$OUTDIR"/portty-{16,32,48,64,128,256}.png
```

Requires `rsvg-convert` (librsvg) and `icotool` (icoutils).

To regenerate the embedded window icon (used by `SDL_SetWindowIcon`):

```bash
make -C build/src regen-icon    # needs rsvg-convert
```

## Submitting changes

- Open a pull request against `master`.
- Ensure `make check` passes and run `make format` before committing.
