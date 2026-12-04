# What others wrote

Everything in `third_party/` is as its authors published it; only `sqlite-3.54.1/SOURCE.txt` (where that release came from) and `licences/` (the texts the app shows under Licences, with their list) were put there by us. The rest of the repository is our own code, under the MPL 2.0 (`LICENSE`).

| Part | Version and origin | Licence | Used for |
| --- | --- | --- | --- |
| `third_party/SDL3-3.4.18/` | SDL 3.4.18, `SDL3-3.4.18.tar.gz` from <https://github.com/libsdl-org/SDL/releases/tag/release-3.4.18>, SHA-256 `9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3` | zlib: `LICENSE.txt` there; parts below | the window, touch and drawing of the database viewer (Android) |
| `third_party/sqlite-3.54.1/` | SQLite 3.54.1, `sqlite-amalgamation-3540100.zip` from <https://sqlite.org/download.html>; the hashes are in `SOURCE.txt` there | public domain | reading databases in the viewer (Android); the garage's file (Apple). The Android app's garage uses the phone's own SQLite |
| `third_party/adwaita-fonts/` | Adwaita Mono Regular and Bold, from adwaita-fonts 51.0, <https://gitlab.gnome.org/GNOME/adwaita-fonts> | SIL Open Font License 1.1: `LICENSE` there | the viewer's text |
| inside `web/logger-engine.js` | parts of wasi-libc (git `2e6fb9d8`, <https://github.com/WebAssembly/wasi-libc>) and of LLVM's compiler-rt 23.1.5, compiled into WebAssembly with our `logger/vbo2dlog.c` | Apache 2.0 with LLVM exceptions, Apache 2.0, MIT, CC0 (dlmalloc) and BSD 2-clause (cloudlibc): `third_party/licences/wasi-*.txt` and `compiler-rt.txt` | the C library of the logger reader |

Schedule (`schedule/`) uses the same pages, and copies nothing more of others: on Linux it links the system's SDL3, FreeType, Fontconfig and SQLite, on Windows the system's `winsqlite3`, and on Android the phone's SQLite.

cloudlibc's BSD 2-clause text and musl's copyright notice, both part of wasi-libc, are in `third_party/wasi-libc/`, unchanged from its source. The app's Licences screen does not show these two yet.

## SDL: what is left out, and its own parts

Only whole files and folders are left out, none of which the Android build uses: `test`, `examples`, `docs`, `Xcode`, `VisualC`, `VisualC-GDK`, `build-scripts`, `wayland-protocols`, most of `android-project`, and the folders of other systems in `src`. Every file that is here is the same as in the release. To see that, unpack the release beside this repository and run

    diff -r SDL3-3.4.18 garage/third_party/SDL3-3.4.18 | grep -v '^Only in SDL3-3.4.18'

which prints nothing.

| In SDL | By | Licence |
| --- | --- | --- |
| `src/hidapi/` | Alan Ott, Signal 11 Software, and others | one of three at choice; here the BSD-style one, `src/hidapi/LICENSE-bsd.txt` |
| `src/video/yuv2rgb/` | Adrien Descamps | BSD 3-clause: `LICENSE` there |
| `src/libm/` | Sun Microsystems | a permissive notice in each file |
| `src/video/khronos/`, `include/SDL3/SDL_opengl*` | The Khronos Group | Apache 2.0, MIT: in each file |
| `src/video/miniz.h`, `src/video/stb_image.h` | Rich Geldreich; Sean Barrett and others | public domain: in each file |
| `src/events/imKStoUCS.*` | Jamey Sharp, Josh Triplett, Red Hat, Oracle | MIT: in each file |
| `cmake/FindFFmpeg.cmake`, `cmake/GetGitRevisionDescription.cmake` | Matthias Kretz and others; Iowa State University, Ryan Pavlik | BSD; Boost 1.0: in each file. For the build only, not in the app |

## The guide

The guide's notes are our own words. The facts and numbers marked SOURCED come from rule books, a standard, a table of materials and encyclopedia articles, each named on its page; none of their text is copied. Rule books change every year and belong to their publishers: get the current one from them.

## Names

Android, iPhone, iPad, Mac, Xcode, VBO, RaceBox, RaceChrono and MyChron are names of their owners. This app is not made, checked or endorsed by them, nor by any racing organization named in the guide.
