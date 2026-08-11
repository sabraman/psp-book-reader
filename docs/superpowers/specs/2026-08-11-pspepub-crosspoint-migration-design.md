# PSP-BookReader CrossPoint Migration Design

Date: 2026-08-11  
Status: Approved design, pending written-spec review  
Primary validation device: Sony PSP Go

## Goal and boundaries

Evolve PSP-BookReader into a PSP-native, CrossPoint-inspired EPUB reader. The
first serious release must open common EPUB 2 and EPUB 3 books, preserve the
current library/reader/themes/TATE/power behavior, paginate styled content
incrementally, render bounded inline raster images, preserve reading position
across reflow, and provide reliable TOC, bookmarks, per-book progress, and
recoverable settings/cache storage.

The PSP Go is the primary device target. The implementation will use its
480x272 display and PSP-native controls, but will not assume a fixed amount of
free heap. Runtime telemetry and explicit budgets remain mandatory. There is no
claim of PSP-1000 validation until a PSP-1000 build and smoke test are actually
available.

The core remains offline. ESP32 runtime/HAL code, e-ink refresh behavior,
touch/tilt, OTA, HTTP/WebDAV/AP services, PDF, games, authoring, and unscaled
XTC pages are excluded. CrossPoint source or algorithms will only be copied
when necessary, with MIT attribution and dependency-license review; otherwise
the target will reimplement the behavior around PSP libraries.

## Alternatives considered

### A. Incremental native layers — selected

Extract platform-neutral domain, layout, persistence, and geometry code while
keeping SDL2/PSP at the shell and presentation boundaries. Replace the current
EPUB path in bounded steps, retaining a basic renderer fallback until the new
pipeline can open a fixture end to end.

This preserves a working application at each milestone, enables host tests,
and makes PSP Go-specific resource limits explicit. It is more work than a
localized patch, but it is the only option that addresses the prompt's parser,
layout, cache, and maintainability requirements without another monolith.

### B. Harden the existing monolith

Add guards and tests around the current arrays and `main.cpp`, then extend the
scanner and settings files in place. This is the fastest short-term change, but
it leaves SDL, ZIP parsing, layout, input, and persistence coupled. It cannot
provide reliable CSS, stable reflow positions, or a meaningful host-test seam.

### C. Port CrossPoint's reader tree

Copy CrossPoint activities, caches, and parsers wholesale, replacing their
storage and renderer dependencies. This offers the most apparent feature
parity, but imports ESP32 assumptions, creates a second runtime architecture,
risks license/dependency mistakes, and would be poorly matched to PSP SDL and
480x272 geometry. It is rejected.

## Architecture

The target will keep a small application coordinator and introduce narrow
boundaries:

```text
PSP/SDL platform
  ├─ root/path, clock/battery/vblank, raw events, renderer lifecycle
  └─ viewport/geometry and one-per-frame input snapshot

Storage
  ├─ bounded ZIP entry access and internal-path normalization
  ├─ versioned atomic records and cache files
  └─ library metadata, progress, bookmarks, and layout cache storage

EPUB/domain (no SDL or PSP headers)
  ├─ package metadata, manifest, spine, cover, and navigation tree
  ├─ XHTML semantic blocks/runs, anchors, links, footnotes, and images
  └─ supported CSS rules and computed styles

Layout (host-testable)
  ├─ LayoutConfig and stable ReadingPosition
  ├─ incremental document-to-page builder
  ├─ line/page/image placement records and anchor/offset lookup
  └─ cache-key/schema construction

Presentation
  ├─ SDL text measurement/rendering and font fallback
  ├─ bounded image decode and texture LRU
  └─ theme, clipping, and viewport composition

Application/UI
  ├─ library, reader, TOC, settings, bookmarks, and error flows
  └─ commands/state transitions; no ZIP parsing or raw event consumption
```

The exact file names may evolve, but PSP/SDL includes must remain confined to
platform and presentation headers. Domain and layout interfaces will use value
types and measurement/rendering abstractions rather than `SDL_Texture*`.

## Data flow

1. Resolve the application root from PSP launch/runtime context, preserving the
   existing `books/` and `fonts/` layout and adding `data/` for new records.
2. Scan supported book extensions incrementally or in a bounded scan pass. A
   corrupt book is recorded as a recoverable library item/error, not allowed to
   abort the scan.
3. Open an EPUB through a bounded archive wrapper. Normalize archive paths
   without case folding, strip query/fragment only for file lookup, retain the
   fragment for navigation, and reject decoded traversal.
4. Stream and parse `container.xml`, OPF metadata/manifest/spine, EPUB 3 nav,
   and EPUB 2 NCX. Use EPUB 3 nav as primary TOC, NCX as fallback, and safe
   title/author/cover fallbacks. Mark fixed-layout and DRM/unsupported content
   honestly.
5. Load only the active spine item into a bounded document window. Tokenize
   XHTML into semantic blocks and styled runs, excluding scripts/styles,
   decoding entities, tracking anchors/visible offsets, and representing image
   references without decoding them during parsing.
6. Apply the supported CSS subset using selector specificity/source order,
   inline overrides, inherited direction/language, and bounded dimensions.
7. Feed the document model to an incremental layout builder using a fake
   measurer in host tests and the SDL text measurer on PSP. The builder emits
   page records as soon as the first usable page is available and continues
   under a measured frame budget.
8. Render page records through the presentation layer. Decode an image only
   after archive-size and dimension/decoded-byte checks; scale before texture
   creation; use a placeholder/alt text on failure.
9. Capture the current stable chapter/visible-offset/anchor on every page turn
   and settings/orientation change. Reflow and restore the nearest valid
   position; page hints are accelerators only.
10. Debounce per-book progress/bookmark writes and commit them atomically.

## Stable position and cache model

The canonical position is:

```text
book identity + spine index + visible-text offset + optional source fragment
                                                                  + page hint
```

Book identity combines a normalized path with a bounded content-change signal
(size and archive metadata where available). User-facing cache paths use a
filesystem-safe bounded hash, never raw EPUB paths.

Every layout cache key includes book identity, spine item, viewport width/
height and TATE state, font profile/version, scale, margins, line/paragraph
spacing, alignment, embedded-CSS mode, hyphenation/direction flags, and parser/
layout version. Cache files have magic, schema version, flags, payload length,
and checksum. Counts, offsets, and lengths are range-checked before use.

Builders write a known temporary path, close and validate it, then replace the
previous cache where PSP filesystem semantics allow. Incomplete files carry an
invalid/in-progress marker and are discarded or resumed only when their partial
format is explicitly valid. The previous valid record remains available until
commit succeeds.

## Supported content and typography policy

The initial CSS subset covers tag/class/ID/simple descendant selectors,
specificity, inline style, font size/weight/style/decoration, alignment,
indent, line height, margins/padding, display none, list fallback, vertical
alignment, direction, and readable foreground/background colors. Unsupported or
pathological values are ignored or clamped.

The document parser supports common block and inline XHTML, headings, lists,
preformatted fallback, links, anchors, ruby where practical, footnote
references, entities, BOM/invalid UTF-8 handling, combining marks, soft
hyphens, Unicode whitespace, and a codepoint-aware CJK break policy. It is not a
web browser and never loads remote resources.

Text measurement and rendering must share the same font-selection/shaping path.
The starting external assets are Inter and Droid Sans Fallback. Glyph coverage
will be measured from the actual PSP font stack. Latin, accented Latin,
Cyrillic, CJK, combining marks, and mixed-script lines are release tests.
Arabic/Hebrew support is conditional: it is documented as partial/deferred
unless the installed PSP HarfBuzz/FreeType stack also provides viable shaping,
bidi ordering, and anchor mapping within the PSP Go budget.

## PSP Go controls and geometry

Raw SDL/joystick/key events are normalized once per frame into an immutable
action snapshot. Aliases do not consume each other's edges. Held controls use a
deliberate initial delay and repeat interval.

The default mapping is:

- Library: D-pad left/right select; L/R jump by several books; Cross opens;
  Triangle opens library actions; Circle backs; Start exits.
- Reader: L/R and D-pad left/right page; Triangle opens TOC; Circle toggles
  TATE only when no modal is open and acts as Back in menus; Start returns to
  library; Select opens settings; Square toggles a current-position bookmark.
- TOC/settings/bookmarks: D-pad navigates; Cross confirms; Circle backs; Start
  returns to the owning screen.

`Viewport` is the only source of display dimensions. Landscape is 480x272 and
TATE is a logical 272x480 layout with a single final composition transform.
Line breaks, image bounds, menus, clipping, status placement, and input
semantics derive from that viewport rather than scattered constants.

## Error handling and resource limits

Untrusted archive entries, compressed/uncompressed sizes, decoded image bytes,
CSS sizes, strings, spine/nav counts, and cache fields are bounded before
allocation. Empty chapters, image-only chapters, long unbreakable tokens,
oversized images, malformed content, and unsupported fixed-layout books produce
safe placeholders or dismissible errors.

On memory pressure, stop background layout, evict text/image/metrics caches,
release the prior document window, retry with reduced optional work, then return
to a safe screen with a clear message. No partially initialized pointer is
used.

Missing fonts/images/covers, corrupt individual books, invalid progress, and
bad caches do not brick the library. Diagnostics are bounded and omit book
content.

## Testing and acceptance

The host target will be a small CMake/CTest project containing only platform-
neutral sources. It will cover:

- internal path normalization, href fragments, ZIP/package metadata, EPUB 2/3
  navigation, fallback titles, limits, corrupt entries, and fixture opening;
- entities, UTF-8 replacement, whitespace, styles, blocks/lists, CJK breaks,
  combining marks, anchors, images, and footnote references;
- CSS cascade and safe values, wrapping/emergency breaking, page boundaries,
  stable offsets, orientation reflow, and cache keys;
- versioned persistence, checksum/truncation recovery, old-file migration,
  atomic replacement, per-book progress, bookmarks, and Unicode fields;
- input edge/repeat behavior and landscape/TATE geometry.

The PSP Go acceptance pass requires a reproducible `make clean && make` with
the actual PSPdev environment, a correctly packaged `EBOOT.PBP`, cold launch
from `PSP/GAME/PSP-BookReader`, all retained fixtures, page turns during layout,
TOC/TATE/settings/bookmarks/progress, malformed-book recovery, missing assets,
and repeated open/reflow/close memory checks. Until that environment is
available, reports will distinguish host-test results from unverified PSP
claims.

## Implementation sequence

1. Preserve the baseline and add the inventory/spec.
2. Add root paths, centralized viewport/input snapshots, versioned atomic
   persistence, and the first host-test target without changing reader UX.
3. Add bounded archive/package/navigation APIs and migrate the representative
   normal/image EPUB vertical slice.
4. Add the semantic document model, CSS subset, incremental layout, stable
   offsets, and recoverable layout caches.
5. Add codepoint-aware font fallback, image decode/texture budgets, and honest
   language capability reporting.
6. Split reader/library/TOC/settings/bookmark/error responsibilities from
   `main.cpp`, then finalize PSP-native UX and persistence.
7. Profile on PSP Go, reconcile assets/Makefile/release package, document
   supported/partial/deferred features, and perform the full acceptance pass.

The implementation will use narrow, buildable changes. No broad cleanup,
destructive artifact removal, or CrossPoint firmware compatibility layer is
part of this design.
