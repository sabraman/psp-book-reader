TARGET = PSP-BookReader
OBJS = src/core/main.o src/core/debug_logger.o src/core/viewport.o \
       src/storage/app_paths.o src/storage/record_store.o \
       src/storage/reader_state_store.o \
       lib/pugixml/pugixml.o lib/miniz/miniz.o \
       src/epub/epub_reader.o src/input/input_handler.o \
       src/renderer/text_renderer.o src/renderer/cover_renderer.o \
       src/parser/html_text_extractor.o src/parser/document_model.o \
       src/parser/css_parser.o src/parser/xhtml_parser.o \
       src/layout/layout_engine.o src/library/library_manager.o

PSPSDK=$(shell psp-config --pspsdk-path 2>/dev/null)

INCDIR = include lib/pugixml lib/miniz $(if $(PSPSDK),$(PSPSDK)/include/SDL2,)
CFLAGS = -O2 -G0 -Wall -std=c++11
CXXFLAGS = $(CFLAGS)
ASFLAGS = $(CFLAGS)

LIBDIR =
LDFLAGS =
LIBS = -lSDL2_ttf -lharfbuzz -lfreetype -lbz2 -lSDL2_image -lSDL2main -lSDL2 -lGL -lz -lstdc++ -lpng -ljpeg -lpspvfpu -lpsphprm -lpspaudio -lpspvram -lpspgu -lpspgum -lpsppower -lpsprtc -lpspdebug -lpspdisplay -lpspge -lpspctrl

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = PSP-BookReader
PSP_EBOOT_ICON = ICON0.PNG
# Fonts are deliberately external files under the application directory. The
# runtime opens both Inter-Regular.ttf and DroidSansFallback.ttf relative to
# the resolved root; embedding one font as ADATA would duplicate assets and
# would not provide a normal filesystem path for the other font.

.PHONY: host-tests package-psp-go
host-tests:
	cmake -S . -B build-host -DPSPEPUB_BUILD_HOST_TESTS=ON
	cmake --build build-host
	ctest --test-dir build-host --output-on-failure

package-psp-go: EBOOT.PBP
	./tools/package_psp_go.sh

ifneq ($(filter host-tests,$(MAKECMDGOALS)),host-tests)
ifeq ($(strip $(PSPSDK)),)
$(error PSPdev toolchain not found: install psp-config/PSPSDK before running the PSP build)
endif
include $(PSPSDK)/lib/build.mak
endif
