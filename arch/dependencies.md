# Dependency policy

Version 0.0.0 has documentation only. The following is the fixed
application dependency set approved on 2026-12-18.

| Direct dependency | Purpose |
|---|---|
| C library, libm and POSIX interfaces | Application, I/O, worker and writer |
| libtam | Shared Tamlinux services |
| tam-atom | Native Wayland window, controls and canvas |
| poppler-glib | Public C interface for PDF reading and supported edits |
| cairo | Pixel surfaces and page rendering |
| GLib, GObject, GIO | Poppler integration and bounded stream conversion |

The system Poppler implementation and its system dependencies are supplied
by the rootstock package manager. GIO includes a zlib-format converter
for Flate streams; use it through the existing GLib family. No direct
zlib, qpdf, GTK, Qt or other PDF engine dependency is planned. qpdf is
a source reference. The native writer is first-party C17.

Build tools are a C17 compiler, Make, pkg-config and the tam-idol timing
helper with Lua 5.5. Test tools may use the compiler's sanitizers, original
fixtures and tam-pane. An independent viewer or qpdf can be used manually
to corroborate results, but the normal build, test and application paths
must work without qpdf.

Scripts are Lua 5.5: test drivers, fixture generators, build helpers and
playpen tools alike. Do not add Python, even standard-library-only or
outside the normal build; Tamlinux builds, runs and tests without it.

At PH01 record the tested versions and minimum API requirements,
including the version of tam-atom. Check direct ELF dependencies and
build manifests with every change to the linked library set.

## Tested versions (PH01, 2026-12-18)

Built and exercised against:

| Library | Version | Source |
|---|---|---|
| tam-atom | 0.4.17 (installed) | `$HOME/.local` (pkg-config) |
| libtam | 0.30.2 (installed) | `$HOME/.local` (pkg-config) |
| poppler-glib | 26.11.0 | system |
| cairo | 1.18.6 | system |
| gio/glib | 2.90.2 | system |
| Lua (make timer) | 5.5.1 | system |
| C compiler | GCC 16.2.1, `-std=c17` | system |

Minimum API requirements: the canvas widget, offscreen windows and
`atom_win_render` in tam-atom (present since 0.4.11); pkg-config
modules `libtam`, `libtam-keymap`, `cairo`, `poppler-glib`, `gio-2.0`.
`tam-atom` is read from `ATOM_PREFIX` (default `$HOME/.local`).
Direct ELF dependencies of the installed binary are libc, libm,
libpoppler-glib, libcairo, libgio, libgobject and libglib (plus
Poppler's own transitive libraries). `make sanitize` runs with
LeakSanitizer off: libfontconfig and libpoppler keep reachable font
caches at exit, which the leak report shows with no tam-taos frames;
ASan and UBSan error detection stays on.
