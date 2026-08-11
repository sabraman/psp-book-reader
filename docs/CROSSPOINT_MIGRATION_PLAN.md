# PSPEPUB CrossPoint Migration Implementation Plan

The implementation follows the approved design in
`docs/superpowers/specs/2026-08-11-pspepub-crosspoint-migration-design.md`.
The PSP Go is the primary device target. Each phase must leave the application
launchable; the host target must remain independent of PSP and SDL headers.

## Slice 1: foundations

- Add a central `Viewport`/geometry value type for 480x272 landscape and
  272x480 TATE layout.
- Normalize input once per frame and expose non-consuming edge/repeat actions.
- Resolve application/data paths with a host fallback and preserve the current
  `books/` and `fonts/` layout.
- Replace raw settings/progress writes with versioned, checksummed, atomic
  records and a per-book progress/bookmark model; retain a safe legacy reader.
- Add a CMake/CTest target for these platform-neutral utilities.

## Slice 2: EPUB vertical slice

- Introduce normalized archive paths and bounded miniz entry access.
- Parse container, OPF metadata/manifest/spine, EPUB 3 nav, and EPUB 2 NCX with
  safe fallbacks and retained fragments.
- Replace fixed-size metadata buffers with bounded value types while retaining
  compatibility accessors for the current UI.
- Add semantic chapter blocks/runs with anchors, images, and visible offsets.
- Keep a basic rendering path until the incremental layout builder is wired.

## Slice 3: layout and cache

- Add the supported CSS cascade and computed styles.
- Build pages incrementally through a text measurement interface.
- Store stable anchors/visible-text offsets and restore them after reflow.
- Add versioned layout-cache keys and crash-safe temporary-file commits.

## Slice 4: rendering and reader UX

- Centralize font fallback and invalidate caches on all layout-affecting changes.
- Add bounded image decode, scaling, placeholders, and texture eviction.
- Split reader, library, TOC, settings, bookmarks, and error flows from the
  coordinator without introducing a second runtime architecture.
- Make controls, TATE, recent/progress indicators, and modal Back behavior
  consistent with the approved PSP Go mapping.

## Slice 5: release validation

- Reconcile external font packaging and release assets.
- Add fixture/stress coverage and memory telemetry.
- Run host tests, `make` with PSPdev, PSP packaging checks, and an emulator
  smoke pass. Report unavailable hardware/device checks honestly.

## Integration rules

- Use existing miniz, pugixml, SDL2, SDL2_ttf, SDL2_image, FreeType, and
  HarfBuzz packages; do not add a second copy.
- Keep platform and presentation headers out of domain/layout code.
- Do not delete existing release artifacts or fixtures while developing.
- Keep code changes narrow and compileable; update the Makefile only after
  pure modules and tests have a stable interface.

## Current implementation status

The foundation through reader integration is implemented for the PSP Go target:
the coordinator resolves the launch root, loads external font assets, opens
bounded EPUB chapters into the semantic/incremental layout path, restores
visible offsets, persists debounced progress/bookmarks, and uses the shared
TATE viewport. Host checks cover the platform-neutral layers. The official
arm64 PSPdev toolchain is installed and `make` produces a valid MIPS
`EBOOT.PBP`.

The rendering slice now includes a PSP-safe inline image cache with bounded
decode/scaling, negative-result caching, texture eviction, alt-text fallback,
and logical-coordinate TATE composition. TATE content uses a 272x480 logical
page with 18-pixel top/bottom UI reservations and 24-pixel text margins; the
old fixed landscape line path is retained only as a compatibility fallback.
The packaged EBOOT boots and renders the library in PPSSPP 1.20.4. A true
chapter-inline-image fixture, reliable emulator reader/TATE interaction, and a
real PSP Go smoke pass remain pending and are not claimed by this repository
state.
