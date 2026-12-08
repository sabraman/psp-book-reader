# Release v1.10.0: Fonts & EPUB Fixes

This release fixes font loading on device, adds bold/italic rendering and user-supplied font variants, and improves compatibility with EPUBs that use self-closing tags.

## Install

1. Download `PSP-BookReader-v1.10.0.zip` from the release assets.
2. Copy the included `PSP-BookReader` folder to `PSP/GAME/` on your Memory Stick.
3. Keep the bundled `fonts/` directory next to `EBOOT.PBP`.
4. Put your `.epub` files in the app folder's `books/` directory.
5. Launch the app from the PSP Game menu.

## Upgrading

The app anchors its working directory to the folder containing `EBOOT.PBP` when the loader supplies that path. If you previously kept books or fonts in the Memory Stick root or another loader working directory, move them next to `EBOOT.PBP` before upgrading. Progress files stored in the old location are not migrated automatically.

## Changes

### Fonts

- Fixed missing or incorrectly rendered text when a font style failed to load on device.
- Font files are resolved from the application folder even when the loader starts the app from another directory.
- Added bold and italic rendering for `<b>`, `<strong>`, `<i>`, `<em>`, and inline `font-weight` / `font-style` declarations.
- Added optional real font variants: place `Inter-Bold.ttf`, `Inter-Italic.ttf`, and `Inter-BoldItalic.ttf` in `fonts/`. The same names with the `DroidSansFallback` prefix are supported for CJK text.
- When a variant file is absent, SDL_ttf synthetic bold/italic is used.
- Fonts embedded inside EPUB files (`@font-face`) are not used yet.

### EPUB compatibility

- Fixed self-closing tags in XHTML so tags such as `<script .../>` and `<img .../>` no longer swallow the rest of a chapter.
- Improved handling of malformed markup while keeping chapter extraction bounded.

### Reliability

- Prevented a divide-by-zero in layout when no font could be loaded.
- Added host regression tests and CI for the HTML extractor, layout helpers, and font selection policy.

## Verification

- Host tests: 191 passed, including a 20,000-iteration fuzz pass.
- PSP build completed with PSPDEV.
- PPSSPP smoke test of the packaged release: the library and a book opened normally. Feature-level font and orientation checks are recorded in PR #12.
