TARGET = PSP-BookReader
OBJS = src/core/main.o src/core/debug_logger.o src/core/viewport.o \
       src/storage/app_paths.o src/storage/record_store.o \
       src/storage/reader_state_store.o \
       lib/pugixml/pugixml.o lib/miniz/miniz.o \
       src/epub/epub_reader.o src/input/input_handler.o \
       src/renderer/text_renderer.o src/renderer/cover_renderer.o \
       src/renderer/inline_image_cache.o \
       src/parser/html_text_extractor.o src/parser/document_model.o \
       src/parser/css_parser.o src/parser/xhtml_parser.o \
       src/layout/layout_engine.o src/layout/async_chapter_loader.o \
       src/library/library_manager.o

PSPSDK=$(shell psp-config --pspsdk-path 2>/dev/null)

INCDIR = include lib/pugixml lib/miniz $(if $(PSPSDK),$(PSPSDK)/include/SDL2,)
CFLAGS = -O1 -G0 -Wall -std=c++11
CXXFLAGS = $(CFLAGS)
ASFLAGS = $(CFLAGS)

LIBDIR =
LDFLAGS =
# Keep third-party/static application libraries before PSP SDK libraries. The
# SDK's build.mak appends its standard import stubs; specialized PSP libraries
# are appended after that block below so psp-fixup-imports sees each module in
# one contiguous run instead of warning about out-of-order stubs.
LIBS = -lSDL2_ttf -lharfbuzz -lfreetype -lbz2 -lSDL2_image -lSDL2main \
       -lSDL2 -lGL -lz -lstdc++ -lpng -ljpeg
PSP_EXTRA_LIBS = -lpspvfpu -lpsphprm -lpspaudio -lpspvram -lpspgu \
                 -lpspgum -lpsppower

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = PSP-BookReader
PSP_EBOOT_ICON = ICON0.PNG
# Fonts are deliberately external files under the application directory. The
# runtime opens both Inter-Regular.ttf and DroidSansFallback.ttf relative to
# the resolved root; embedding one font as ADATA would duplicate assets and
# would not provide a normal filesystem path for the other font.

.PHONY: all host-tests package-psp-go

# Keep the default target aligned with the device deliverable. Host checks are
# intentionally opt-in so `make` always validates the PSPdev build path.
all: EBOOT.PBP

host-tests:
	cmake -S . -B build-host -DPSPEPUB_BUILD_HOST_TESTS=ON
	cmake --build build-host
	ctest --test-dir build-host --output-on-failure

package-psp-go: EBOOT.PBP
	./tools/package_psp_go.sh

# `make host-tests` must remain usable on a host without PSPdev. Every other
# invocation needs the PSP SDK because the default target is the EBOOT.
PSP_BUILD_GOALS := $(if $(strip $(MAKECMDGOALS)),$(filter-out host-tests,$(MAKECMDGOALS)),all)
ifneq ($(strip $(PSP_BUILD_GOALS)),)
ifeq ($(strip $(PSPSDK)),)
$(error PSPdev toolchain not found: install psp-config/PSPSDK before running the PSP build)
endif
include $(PSPSDK)/lib/build.mak
LIBS += $(PSP_EXTRA_LIBS)
endif
