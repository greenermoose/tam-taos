# tam-taos: the Tamlinux PDF viewer and editor. Plain Make; no other
# build system.
#
#   make            build build/tam-taos
#   make test       unit tests, the offscreen window test, the headless
#                   tam-pane check (skipped without a tam-pane build),
#                   and the version check
#   make sanitize   the tests again, built with ASan and UBSan
#   make install    install to PREFIX (default $HOME/.local)
#   make uninstall  remove what install put there
#   make clean      remove build/
#
# Dependencies are the fixed set in arch/dependencies.md: tam-atom,
# libtam, system Poppler (poppler-glib), Cairo and GLib/GIO, found
# through pkg-config. See arch/dependencies.md for versions.

LUA ?= lua5.5
TIMING ?= 1
export TIMING

# The timer needs Lua 5.5 with the bit and ffi modules that tam-moon installs.
# Without them, or with "make MAKE_TIMER=", the same stages run without
# progress lines, times, stall checks or the block on sudo and pkexec in tests.
ifneq ($(origin MAKE_TIMER),command line)
MAKE_TIMER  := $(LUA) $(CURDIR)/tools/make-timer.lua
ifneq ($(shell TAM_MAKE_STAGE_WAIT_FILE= $(MAKE_TIMER) wait true >/dev/null 2>&1 && echo yes),yes)
MAKE_TIMER  :=
ifeq ($(MAKELEVEL),0)
$(warning no timing, stall checks or root block: $(LUA) cannot load bit and ffi; install tam-moon)
endif
endif
endif
RUN_SESSION  = $(if $(MAKE_TIMER),$(MAKE_TIMER) session,sh -c 'shift; exec "$$@"' _)
RUN_STAGE    = $(if $(MAKE_TIMER),$(MAKE_TIMER) run,sh -c 'shift; exec "$$@"' _)
RUN_EACH     = $(if $(MAKE_TIMER),$(MAKE_TIMER) each,sh -c 'shift; for c; do sh -c "$$c" || exit 1; done' _)
# Build stages use every CPU, or share the jobs of an outer "make -j".
JOBS        ?= $(shell nproc)
PAR          = $(if $(findstring jobserver,$(MAKEFLAGS)),,-j$(JOBS))

PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
# A tam-pane build for the headless check; skipped when it is missing.
TAM_PANE ?= ../tam-pane/build/tam-pane

# Where libtam is: LIBTAM_PREFIX when you name it, then PKG_CONFIG_PATH, then
# the development install in ~/.local.
ifneq ($(LIBTAM_PREFIX),)
ifeq ($(wildcard $(LIBTAM_PREFIX)/lib/pkgconfig/libtam.pc),)
$(error LIBTAM_PREFIX=$(LIBTAM_PREFIX) has no lib/pkgconfig/libtam.pc)
endif
endif
export PKG_CONFIG_PATH := $(if $(LIBTAM_PREFIX),$(LIBTAM_PREFIX)/lib/pkgconfig:)$(if $(PKG_CONFIG_PATH),$(PKG_CONFIG_PATH):)$(HOME)/.local/lib/pkgconfig
PKG_CONFIG ?= pkg-config
# tam-atom is found by folder, not pkg-config: a staged build (Grow) has a
# tam-atom.pc that names the final folder, not where the files are now.
ATOM_PREFIX ?= $(HOME)/.local
ATOM_LIB := $(ATOM_PREFIX)/lib/libatom.a
PKGS := libtam-tui cairo poppler-glib gio-2.0
TAOS_CFLAGS := -I$(ATOM_PREFIX)/include $(shell $(PKG_CONFIG) --cflags $(PKGS))
TAOS_LIBS := $(ATOM_LIB) $(shell $(PKG_CONFIG) --libs $(PKGS)) -lm -lpthread
# Static archives linked in, so a change to one relinks.
TAOS_ARCHIVES := $(wildcard $(ATOM_LIB)) \
	$(shell $(PKG_CONFIG) --variable=archives libtam-tui)

# Where objects and binaries go; make sanitize uses build/sanitize.
B ?= build

VERSION := $(shell tr -d '[:space:]' < VERSION)

CFLAGS ?= -O2 -g
override CFLAGS += -std=c17 -Wall -Wextra -Wpedantic -Wshadow -Wvla \
	-D_XOPEN_SOURCE=700 -Iinclude -I$(B)/include -Isrc \
	-ffile-prefix-map=$(CURDIR)=. -MMD -MP \
	$(TAOS_CFLAGS)

CORE_SRCS = src/document.c src/binds.c src/viewer.c
SRCS = $(CORE_SRCS) src/main.c
CORE_OBJS = $(patsubst src/%.c,$(B)/obj/%.o,$(CORE_SRCS))
OBJS = $(patsubst src/%.c,$(B)/obj/%.o,$(SRCS))
VERSION_H = $(B)/include/taos/version.h

TESTS = $(B)/tests/test_document $(B)/tests/test_viewer

all:
	+@$(RUN_SESSION) "tam-taos: all" $(MAKE) --no-print-directory _all

_all:
	+@$(RUN_STAGE) "Build tam-taos" $(MAKE) $(PAR) --no-print-directory $(B)/tam-taos

$(VERSION_H): VERSION
	@mkdir -p $(@D)
	printf '%s\n' '/* Generated from VERSION by make. */' \
		'#ifndef TAOS_VERSION_H' '#define TAOS_VERSION_H' \
		'#define TAOS_VERSION_STRING "$(VERSION)"' '#endif' > $@

$(B)/obj/main.o: $(VERSION_H)

$(B)/obj/%.o: src/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c -o $@ $<

$(B)/tam-taos: $(OBJS) $(TAOS_ARCHIVES)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS) $(TAOS_LIBS)

$(B)/tests/test_document: tests/test_document.c $(CORE_OBJS) $(TAOS_ARCHIVES)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ tests/test_document.c $(CORE_OBJS) $(TAOS_LIBS)

$(B)/tests/test_viewer: tests/test_viewer.c $(B)/tam-taos
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ tests/test_viewer.c $(CORE_OBJS) $(TAOS_LIBS)

# The playpen writer experiment (plan P01): built into playpen/,
# never installed, and not part of make test.
playpen/writer-experiment: playpen/writer-experiment.c $(CORE_OBJS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ playpen/writer-experiment.c $(CORE_OBJS) $(TAOS_LIBS)

.PHONY: playpen
playpen: playpen/writer-experiment

test:
	+@$(RUN_SESSION) "tam-taos: test" $(MAKE) --no-print-directory _test

_test:
	+@$(RUN_STAGE) "Build tests and tam-taos" $(MAKE) $(PAR) --no-print-directory $(TESTS) $(B)/tam-taos
	@$(RUN_EACH) "Unit tests" $(TESTS)
	@$(RUN_STAGE) "Version check" sh -c 'test "$$($(B)/tam-taos --version)" = "tam-taos $(VERSION) (preview)" || { echo "version: FAILED (tam-taos does not say $(VERSION) (preview))"; exit 1; }; echo "version: tam-taos $(VERSION) (preview): ok"'
	@$(RUN_STAGE) "Headless check" sh tests/headless.sh $(B)/tam-taos $(TAM_PANE)

sanitize:
	+@$(RUN_SESSION) "tam-taos: sanitize" $(MAKE) --no-print-directory _sanitize

_sanitize:
	@# LeakSanitizer off: libfontconfig/libpoppler keep reachable
	@# font caches at exit (verified: no tam-taos frames in the
	@# report); ASan/UBSan error detection stays on.
	+@ASAN_OPTIONS=detect_leaks=0 $(MAKE) --no-print-directory B=build/sanitize \
		CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all' \
		LDFLAGS='-fsanitize=address,undefined' _test

install:
	+@$(RUN_SESSION) "tam-taos: install" $(MAKE) --no-print-directory _install

_install:
	+@$(RUN_STAGE) "Build tam-taos" $(MAKE) $(PAR) --no-print-directory $(B)/tam-taos
	@$(RUN_STAGE) "Install tam-taos" install -Dm755 $(B)/tam-taos $(DESTDIR)$(BINDIR)/tam-taos

uninstall:
	+@$(RUN_SESSION) "tam-taos: uninstall" $(MAKE) --no-print-directory _uninstall

_uninstall:
	@$(RUN_STAGE) "Uninstall tam-taos" rm -f $(DESTDIR)$(BINDIR)/tam-taos

clean:
	+@$(RUN_SESSION) "tam-taos: clean" $(MAKE) --no-print-directory _clean

_clean:
	@$(RUN_STAGE) "Remove build output" rm -rf $(B) build
	@rm -f playpen/writer-experiment

.PHONY: all _all test _test sanitize _sanitize install _install uninstall _uninstall clean _clean

-include $(shell find $(B) -name '*.d' 2>/dev/null)
