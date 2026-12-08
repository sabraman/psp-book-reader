TARGET = PSP-BookReader
OBJS = src/core/main.o src/core/debug_logger.o lib/pugixml/pugixml.o lib/miniz/miniz.o src/epub/epub_reader.o src/input/input_handler.o src/renderer/text_renderer.o src/renderer/cover_renderer.o src/parser/html_text_extractor.o src/library/library_manager.o

INCDIR = include lib/pugixml lib/miniz $(shell psp-config --psp-prefix)/include/SDL2
CFLAGS = -O2 -G0 -Wall
CXXFLAGS = $(CFLAGS)
ASFLAGS = $(CFLAGS)

LIBDIR =
LDFLAGS =
LIBS = -lSDL2_ttf -lharfbuzz -lfreetype -lbz2 -lSDL2_image -lSDL2main -lSDL2 -lGL -lz -lstdc++ -lpng -ljpeg -lpspvfpu -lpsphprm -lpspaudio -lpspvram -lpspgu -lpspgum -lpsppower -lpsprtc -lpspdebug -lpspdisplay -lpspge -lpspctrl

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = PSP-BookReader
PSP_EBOOT_ICON = ICON0.PNG
PSP_EBOOT_ADATA = fonts/Inter-Regular.ttf

PSPSDK=$(shell psp-config --pspsdk-path 2>/dev/null)
# Guarded so host-side tooling (make host-test) works without the PSP
# SDK installed; on a machine with psp-config nothing changes.
ifneq ($(strip $(PSPSDK)),)
include $(PSPSDK)/lib/build.mak
endif

# --- Host-side tests (no PSP toolchain needed) ---
# Regression tests for the HTML extractor and the shared blank-line
# layout logic. The only PSP dependencies (TextStyle via the
# SDL2-needing text_renderer.h; DebugLogger) are stubbed in tests/stubs,
# so this builds and runs on any host.
HOSTCXX ?= c++

.PHONY: host-test
host-test: tests/host_test.cpp tests/stubs/text_renderer.h \
           tests/stubs/debug_logger.h tests/stubs/html_text_extractor.h \
           src/core/blank_line_layout.h \
           src/core/line_segments.h \
           src/renderer/font_selection.h \
           src/parser/html_text_extractor.cpp
	cmp -s tests/stubs/html_text_extractor.h include/html_text_extractor.h || { echo 'tests/stubs/html_text_extractor.h is out of sync with include/html_text_extractor.h - refresh it with: cp include/html_text_extractor.h tests/stubs/'; exit 1; }
	awk '/enum class TextStyle/,/};/ {sub(/\/\/.*$$/,""); print}' include/text_renderer.h | tr -d ' \t\r' > .enum-real.txt; awk '/enum class TextStyle/,/};/ {sub(/\/\/.*$$/,""); print}' tests/stubs/text_renderer.h | tr -d ' \t\r' > .enum-stub.txt; [ -s .enum-real.txt ] && [ -s .enum-stub.txt ] && cmp -s .enum-real.txt .enum-stub.txt || { echo 'TextStyle enum in tests/stubs/text_renderer.h is out of sync with include/text_renderer.h'; rm -f .enum-real.txt .enum-stub.txt; exit 1; }; rm -f .enum-real.txt .enum-stub.txt
	awk '/enum class FontMode/,/};/ {sub(/\/\/.*$$/,""); print}' include/text_renderer.h | tr -d ' \t\r' > .enum-real.txt; awk '/enum class FontMode/,/};/ {sub(/\/\/.*$$/,""); print}' tests/stubs/text_renderer.h | tr -d ' \t\r' > .enum-stub.txt; [ -s .enum-real.txt ] && [ -s .enum-stub.txt ] && cmp -s .enum-real.txt .enum-stub.txt || { echo 'FontMode enum in tests/stubs/text_renderer.h is out of sync with include/text_renderer.h'; rm -f .enum-real.txt .enum-stub.txt; exit 1; }; rm -f .enum-real.txt .enum-stub.txt
	awk '/enum TextFlag/,/};/ {sub(/\/\/.*$$/,""); print}' include/text_renderer.h | tr -d ' \t\r' > .enum-real.txt; awk '/enum TextFlag/,/};/ {sub(/\/\/.*$$/,""); print}' tests/stubs/text_renderer.h | tr -d ' \t\r' > .enum-stub.txt; [ -s .enum-real.txt ] && [ -s .enum-stub.txt ] && cmp -s .enum-real.txt .enum-stub.txt || { echo 'TextFlag enum in tests/stubs/text_renderer.h is out of sync with include/text_renderer.h'; rm -f .enum-real.txt .enum-stub.txt; exit 1; }; rm -f .enum-real.txt .enum-stub.txt
	$(HOSTCXX) -std=c++11 -Wall -Wextra -g \
	  -fsanitize=address,undefined \
	  -Itests/stubs -Isrc/core -Isrc/renderer -Iinclude tests/host_test.cpp \
	  src/parser/html_text_extractor.cpp -o host-test
	./host-test --fuzz 20000; rc=$$?; rm -f host-test; rm -rf host-test.dSYM; exit $$rc

# User-facing release archive (requires a built EBOOT.PBP).
# Command-line/environment values are kept literal: a version such as
# '$(shell touch pwned)' must reach the script's validator, not execute
# during make expansion. Only the default is evaluated by git.
ifneq ($(filter command% environment,$(origin PACKAGE_VERSION)),)
override PACKAGE_VERSION := $(value PACKAGE_VERSION)
else
PACKAGE_VERSION := $(shell git describe --tags --always --dirty)
endif
PACKAGE_VERSION_NORMALIZED := $(patsubst v%,%,$(PACKAGE_VERSION))
ifneq ($(filter command% environment,$(origin PACKAGE_SOURCE)),)
override PACKAGE_SOURCE := $(value PACKAGE_SOURCE)
else
PACKAGE_SOURCE := $(CURDIR)
endif
ifneq ($(filter command% environment,$(origin PACKAGE_OUTPUT)),)
override PACKAGE_OUTPUT := $(value PACKAGE_OUTPUT)
else
PACKAGE_OUTPUT := $(CURDIR)/PSP-BookReader-v$(PACKAGE_VERSION_NORMALIZED).zip
endif
# Export all three and expand them only in the recipe shell. This
# avoids both Make expansion and shell command substitution on
# untrusted values containing $(...).
export PACKAGE_VERSION PACKAGE_SOURCE PACKAGE_OUTPUT
.PHONY: package package-smoke
package:
	bash tools/package_psp.sh "$$PACKAGE_VERSION" "$$PACKAGE_SOURCE" "$$PACKAGE_OUTPUT"

# Packaging integration tests use a fixture EBOOT, so they run on any
# host without PSPDEV and also exercise the public make target.
package-smoke:
	bash tests/package_psp_test.sh
