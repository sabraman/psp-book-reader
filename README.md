# PSP-BookReader

Turn a Sony PSP into a dedicated EPUB reader.

PSP-BookReader is a C++/SDL2 homebrew app for reading EPUB books on real PSP hardware, with cover art, persistent progress, theme controls, TATE rotation, and careful optimization for the PSP's memory and battery limits.

![PSP-BookReader Library View](thumbnail.png)

## Features

-   **Interface**: Library view with cover art support and system status overlays.
-   **Orientation**: Supporting vertical (TATE) mode for a 9:16 reading aspect ratio.
-   **Typography**: TrueType font rendering with character cache.
-   **Navigation**: EPUB 2/3 chapter navigation, incremental pagination, and
    per-book visible-offset tracking.
-   **Library Management**: Bounded EPUB metadata/navigation parsing and
    recoverable library indexing cache.
-   **Resource Efficiency**: LRU texture caching, bounded image decoding, and
    incremental background layout.
-   **Customization**: User-selectable themes (Night, Sepia, Light), font scale, and margin adjustments.
-   **System Integration**: Real-time clock and battery percentage monitoring.
-   **Wide Character Support**: Conditional font switching for CJK (Chinese,
    Japanese, Korean), Latin, Cyrillic, and mixed-script chapters.
-   **Power Management**: Dynamic frequency scaling and inactivity-based frame throttling.

## Why It Stands Out

-   **Built for PSP Go constraints**: Designed around texture caps, Memory
    Stick I/O, and bounded heap use.
-   **Actually pleasant to read on**: Themes, font scaling, margin controls, chapter navigation, and progress persistence make it feel like a reader instead of a tech demo.
-   **Hardware-aware battery savings**: Dynamic CPU scaling and idle throttling reduce power draw during long reading sessions.
-   **Unusual but useful device reuse**: It gives old PSP hardware a calm, practical second life as a pocket ebook reader.

## Quick Start

1.  Download the latest packaged release from the [GitHub Releases page](https://github.com/sabraman/psp-book-reader/releases/latest), or build it yourself with the PSP toolchain.
2.  Copy the app folder containing `EBOOT.PBP` to `PSP/GAME/` on your Memory Stick.
3.  Keep the bundled `fonts/` assets alongside the app files.
4.  Place your `.epub` files in the app folder's `books/` directory. The
    reader creates `data/` there for settings, progress, bookmarks, and cache.
5.  Launch the app from the PSP Game menu.

## Controls

| Button | Action |
| :--- | :--- |
| **Cross (X)** | Select Book / Open Menu Item |
| **Circle (O)** | Back in menus; toggle TATE in the reader |
| **Triangle** | Open/Close Chapter Menu |
| **Square** | Save a bookmark at the current position |
| **Start** | Return to Library (from Reader) / Exit App (from Library) |
| **Select** | Open Settings Menu |
| **L / R Triggers** | Fast Scroll (Library) / Page Turn (Reader) |
| **D-Pad Up/Down** | Navigate Menu / Font Size Adjustment |
| **D-Pad Left/Right** | Navigate Library / Adjust Settings |

## Build Instructions

### Dependencies

The project requires the following libraries in the PSP toolchain:

-   **SDL2**: System abstraction and rendering.
-   **SDL2_ttf**: FreeType-based font rendering.
-   **SDL2_image**: Image decoding (PNG/JPG).
-   **pugixml**: XML parsing for metadata and navigation.
-   **miniz**: ZIP extraction for EPUB data.

### Building

1.  Install the official PSPdev SDK for your host. On Apple Silicon, the
    current arm64 archive is available from the
    [PSPdev releases](https://github.com/pspdev/pspdev/releases); extract it as
    `$HOME/pspdev` and export `PSPDEV="$HOME/pspdev"` with
    `PATH="$PATH:$PSPDEV/bin"`.
2.  Install the PSP-side libraries with the toolchain package manager:

    ```sh
    psp-pacman -S --needed sdl2 sdl2-ttf sdl2-image freetype2 harfbuzz \
      bzip2 libpng jpeg
    ```

3.  Execute `make` in the repository root. `make host-tests` runs the
    platform-independent checks without requiring PSPdev.

The resulting `EBOOT.PBP` will be located in the root directory.

The PSPdev toolchain is not bundled with this repository. Host-side parser,
layout, geometry, input, and persistence checks can be run with:

```sh
make host-tests
```

To create the PSP Go transfer archive after building:

```sh
make package-psp-go
```

The archive is written to `dist/PSP-BookReader-Go.zip`; copy its
`PSP-BookReader` folder to `PSP/GAME/` on the PSP Go.

## Technical Implementation Details ("Development Hacks")

Developing a modern reader for the PSP Go required explicit budgets and
platform-neutral seams so the same EPUB/layout behavior can be checked on a
host before hardware testing.

### 1. Dynamic Power Management (DFS)
To maximize battery life, the application implements event-driven frequency scaling:
-   **Automated Scaling**: The CPU drops to **66MHz** after 2 seconds of inactivity, scaling back to **222MHz** for UI interaction and **333MHz** for intensive tasks like library scanning.
-   **Frame Throttling**: The main loop reduces poll frequency when idle, significantly lowering CPU utilization during passive reading.

### 2. Bounded semantic document pipeline
EPUB package paths, container/OPF/navigation data, XHTML input, CSS rules,
text runs, image references, and layout work all have explicit limits. Malformed
or oversized individual books become recoverable library errors instead of
terminating the application.

### 3. Adaptive Incremental Layout
To prevent UI stutter upon loading large book chapters, we avoid blocking the main thread.
-   **Frame Throttling**: The layout engine processes 500 words per frame. This budget is dynamically doubled if the user is actively waiting (e.g., pressing "Next Page").
-   **Position Anchors**: Reading positions use a chapter and visible-text offset
    with an optional source fragment/page hint. Font-size and orientation changes
    rebuild pages and restore the nearest valid offset.

### 4. Hardware-Specific Memory Guards
The PSP Go target uses bounded decoded images and incremental layout to keep
peak memory predictable. PSP-1000 validation is not claimed.
-   **Cover Guard**: Encoded and decoded images are bounded before texture creation
    to prevent OOM (Out of Memory) crashes.
-   **GE Texture Limit**: The PSP Graphics Engine has a 512x512 texture size limit. The app detects oversized covers and re-samples them locally to stay within hardware bounds.

### 5. Disk I/O & Serialization Hacks
-   **RWops Buffering**: Data is decompressed via `miniz` directly to memory and fed to SDL via `SDL_RWFromMem`. This bypasses the slow Memory Stick I/O for all image decoding.
-   **Checksummed Serialization**: Settings, per-book progress, and bookmarks use
    versioned little-endian records with CRC checks, debounce, and atomic temp-file
    replacement. The old `config.bin`/`progress.bin` format is read for migration.
-   **Metadata Caching**: A bounded, atomically replaced `data/library.cache`
    avoids expensive ZIP/XML parsing on every launch.

### 6. Optimized Font Pipeline
-   **Dual-Tier Caching**: Uses a combined hardware texture cache and a theoretical metrics cache (FNV-1a hashed) to make layout an O(N) arithmetic task.
-   **Zero-Check Font Switching**: Detects book language from OPF metadata and locks the renderer to a specific font (Droid Sans Fallback vs Inter) to avoid per-character Unicode checks during the render loop.

### 7. TATE Coordinate Engine
-   **Viewport contract**: A shared geometry type exposes 480x272 landscape and
    a 272x480 logical TATE canvas, with one final physical composition transform.
-   **Event Latching**: Atomic state transitions in the input handler prevent "double-triggering" across multiple logical states in a single frame.

## Promotion Notes

This project tends to resonate with:

-   PSP homebrew and retro handheld communities
-   EPUB and ebook tooling communities
-   People who enjoy repurposing older hardware
-   Developers interested in optimization on constrained devices

If you share it publicly, lead with the core hook: a real EPUB reader running on original PSP hardware, not just an emulator demo.

For launch copy and channel planning, see [LAUNCH_COPY.md](/Users/sabraman/sandbox/pspepub/LAUNCH_COPY.md) and [PROMOTION_PLAN.md](/Users/sabraman/sandbox/pspepub/PROMOTION_PLAN.md).

## Contribution

Technical contributions are welcome via Pull Requests.

## License

This project is open source.
