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

At PH01 record the tested versions and minimum API requirements,
including the version of tam-atom. Check direct ELF dependencies and
build manifests with every change to the linked library set.
