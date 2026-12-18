#!/usr/bin/env python3
"""Generate the writer-experiment fixtures (original, stdlib only).

Writes writer-text.pdf (uncompressed streams) and writer-flate.pdf
(FlateDecode streams) next to this script. Both hold one 612x792
page with the literal text "tam-taos fixture" and a 2x2 DeviceRGB
image XObject /Im1, all red, placed at 200x100 points. Regenerate
with: python3 playpen/make-fixtures.py
"""
import zlib
from pathlib import Path

HERE = Path(__file__).parent

CONTENT = (
    b"BT /F1 24 Tf 72 720 Td (tam-taos fixture) Tj ET\n"
    b"q 200 0 0 100 72 500 cm /Im1 Do Q\n"
)
IMAGE = bytes([255, 0, 0] * 4)  # 2x2 pixels, all red


def stream_obj(num, dict_extra, data, flate):
    body = zlib.compress(data) if flate else data
    filt = " /Filter /FlateDecode" if flate else ""
    dictionary = f"<< /Length {len(body)}{filt}{dict_extra} >>".encode()
    return dictionary + b"\nstream\n" + body + b"\nendstream"


def build(flate):
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
        b"/Resources << /Font << /F1 5 0 R >> "
        b"/XObject << /Im1 6 0 R >> >> /Contents 4 0 R >>",
        stream_obj(4, "", CONTENT, flate),
        b"<< /Type /Type1 /Subtype /Type1 /BaseFont /Helvetica >>",
        stream_obj(
            6,
            " /Type /XObject /Subtype /Image /Width 2 /Height 2"
            " /ColorSpace /DeviceRGB /BitsPerComponent 8",
            IMAGE,
            flate,
        ),
    ]
    out = bytearray(b"%PDF-1.4\n")
    offsets = []
    for i, body in enumerate(objects, start=1):
        offsets.append(len(out))
        out += f"{i} 0 obj\n".encode() + body + b"\nendobj\n"
    xref = len(out)
    out += f"xref\n0 {len(objects) + 1}\n".encode()
    out += b"0000000000 65535 f \n"
    for off in offsets:
        out += f"{off:010d} 00000 n \n".encode()
    out += (
        f"trailer\n<< /Size {len(objects) + 1} /Root 1 0 R >>\n"
        f"startxref\n{xref}\n%%EOF\n"
    ).encode()
    return bytes(out)


def main():
    (HERE / "writer-text.pdf").write_bytes(build(flate=False))
    (HERE / "writer-flate.pdf").write_bytes(build(flate=True))
    print("wrote writer-text.pdf and writer-flate.pdf")


if __name__ == "__main__":
    main()
