# PSPEPUB CrossPoint Migration Inventory

Date: 2026-08-11

This inventory records the baseline used for the PSP-native CrossPoint-style
reader migration. The target device for validation is a PSP Go. The code keeps
the native PSP display geometry and uses conservative, measured limits so that
the platform layer does not depend on undocumented memory headroom.

## Repository baseline

- Target repository: `pspepub`, branch `main`, HEAD `8d00e32`.
- Reference repository: `crosspoint-reader`, branch `develop`, HEAD `9b090266`.
- Both repositories were clean except for the user-provided, untracked
  `PSPEPUB_CROSSPOINT_MIGRATION_MEGA_PROMPT.md` in the target.
- CrossPoint is used as an MIT-licensed behavioral and algorithmic reference;
  its ESP32 runtime, HAL, e-ink renderer, and bundled fonts are not being
  imported.

## Current target capabilities

The target currently provides a single SDL/PSP loop with:

- library scanning of `books/*.epub`;
- metadata and cover extraction through miniz and pugixml;
- chapter selection and basic XHTML-to-word extraction;
- incremental word-to-line layout with a fixed-size working set;
- semantic document blocks/runs with bounded image placement metadata;
- SDL2_ttf text rendering with Inter and Droid Sans Fallback;
- bounded SDL_image decode/scaling with negative-result caching and LRU texture
  eviction;
- Night, Sepia, and Light themes;
- font scale, margin, spacing, and status-overlay settings;
- landscape and experimental TATE rendering;
- raw settings/progress files, one global progress record, and a delimiter-based
  library cache;
- PSP clock, battery, clock-scaling, vblank, and idle frame throttling.

The implementation is concentrated in `src/core/main.cpp` (1,130 lines), with
small parser, renderer, input, library, and persistence helpers.

## Build and artifacts

The host is Apple Silicon macOS with Homebrew, CMake, CTest, and the official
arm64 PSPdev prebuilt SDK installed at the user toolchain prefix. The shell
profile exports `PSPDEV` and adds its `bin` directory to `PATH`. The verified
cross compiler is PSPdev GCC 15.2.0, and `psp-config --pspdev-path` resolves to
the installed SDK.

The PSP-side libraries required by the current Makefile are installed through
`psp-pacman`: SDL2 2.32.10, SDL2_image 2.8.12, SDL2_ttf 2.24.0, FreeType 2.11,
HarfBuzz 8.5, bzip2, libpng, and jpeg.

Validation on 2026-08-11:

| Command/artifact | Result |
| --- | --- |
| `make` | PSPdev build passed; produces `EBOOT.PBP` |
| `make host-tests` | 4/4 CTest targets passed |
| `make package-psp-go` | `dist/PSP-BookReader-Go.zip` created |
| `EBOOT.PBP` | 5,897,164 bytes |
| `PSP-BookReader.elf` | 8,415,468-byte MIPS ELF with debug information |
| PPSSPP 1.20.4 smoke | Packaged EBOOT booted; one Cyrillic book was scanned and its cover/title rendered |
| PSP Go hardware smoke test | Not run; no device is attached |

The package uses one canonical external-font policy: both required fonts sit
beside the EBOOT under `fonts/`, and the runtime resolves them from the
launch-root. The transfer archive includes the EBOOT, icon, both fonts,
`books/`, and installation instructions. The PPSSPP check covered boot and
library/cover rendering; desktop input did not provide a reliable reader/TATE
interaction, so that visual check and hardware behavior remain unclaimed.

## Existing fixtures

The following fixtures remain intact and will be used in host and PSP smoke
checks:

- `books/epub-with-cyrillic.epub`
- `books/chinese-epub.epub`
- `books/中文测试.epub`
- `books/epub3-with-images.epub`
- `books/old-epub-with-images.epub`
- `books/old-epub-without-images.epub`
- the long Unicode-named Cyrillic EPUB

The current image fixtures primarily exercise cover loading. Small synthetic
EPUBs will cover malformed paths, missing metadata, bad ZIP entries, invalid
UTF-8, CSS precedence, anchors, true chapter-inline images, and oversized
images without adding copyrighted books.

## CrossPoint decisions

### Adapt as platform-neutral behavior

- streamed container/OPF/NCX/nav parsing with bounded buffers;
- normalized internal hrefs with separate file paths and fragments;
- EPUB 3 nav-first TOC selection with NCX fallback;
- semantic content blocks/runs, inline style push/pop, anchors, footnotes, and
  image alt-text fallback;
- typed CSS properties and predictable cascade precedence;
- incremental page building with first-page availability;
- visible-text offsets and source anchors as stable positions;
- temporary cache files committed only after complete, validated output;
- buffered persistence and debounced progress writes;
- image dimension probing before decode and lazy texture ownership.

### PSP-specific replacements

- SDL2/SDL2_ttf/SDL2_image and PSP display geometry replace GfxRenderer and the
  e-ink framebuffer;
- miniz/pugixml remain the archive/XML foundation behind narrow domain APIs;
- PSP filesystem paths and atomic replacement replace SdFat/HalStorage;
- SDL textures and measured LRU budgets replace packed bitmap/framebuffer caches;
- PSP buttons and analog input replace touch/tilt interactions;
- runtime clock scaling, vblank, and frame throttling replace deep sleep and
  e-ink refresh policies.

### Deferred or excluded

ESP32/Arduino/FreeRTOS/HAL code, e-ink refresh modes, touch and tilt, HTTP/
WebDAV/AP networking, OTA, PDF, games, authoring, and unscaled XTC support are
excluded from the reader core. Hyphenation, dictionary selection, footnote
views, TXT, and optional network clients remain extension points after the
offline EPUB reader is stable.

## Prioritized risks

1. PSP Go hardware smoke coverage and memory measurements are still pending.
2. Relative image/document href resolution still needs broader fixture coverage
   beyond the cache's canonical path normalization.
3. The EPUB parser extracts attacker-controlled sizes without a general output
   limit.
4. The HTML extractor is byte-oriented and loses semantic styling, entities,
   anchors, images, and script-aware Unicode behavior.
5. `main.cpp` owns input consumption, state transitions, layout, rendering,
   persistence, and power policy in one loop.
6. Legacy reader UI paths still contain scattered hard-coded TATE status/menu
   transforms even though page content now uses the shared viewport model.
8. Raw C++ structs and delimiter-separated cache lines are not versioned or
   crash-safe.
9. Whole-chapter buffers, fixed word/line arrays, font duplication, and live
   thumbnails need explicit budgets and eviction.
10. The bounded inline renderer now exists, but true chapter-image visual
    coverage and PSP Go memory telemetry are still pending.

## Migration milestones

1. Platform paths, input snapshots, geometry, versioned atomic persistence, and
   host-test seams while preserving the current reader.
2. Bounded EPUB package/navigation APIs and a semantic document model for the
   launch-to-first-page vertical slice.
3. CSS-aware incremental layout, stable anchors/offsets, and recoverable cache
   records.
4. Unicode-aware font fallback, images, and measured typography support.
5. PSP-native TOC, bookmarks, per-book progress, settings, and modal recovery
   flows.
6. PSP Go profiling, release packaging, documentation, and toolchain/device
   validation.

Each milestone must leave a launchable application and report exact host,
PSPdev, package, and device results. No PSP Go device result is claimed until
the toolchain and hardware check are actually performed.
