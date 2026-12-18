#!/usr/bin/env python3
"""Regenerate tests/fixtures/multi.pdf (stdlib only).

Three pages of different sizes, one known text line each:
  page 1: 612x792 (letter portrait)   "tam-taos page one"
  page 2: 792x612 (letter landscape)  "tam-taos page two"
  page 3: 306x396 (half letter)       "tam-taos page three"
plain.pdf and password.pdf are not regenerated here.
"""
import os

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                   "fixtures", "multi.pdf")


def stream(text, x, y, size, maxlen):
    ops = []
    if maxlen:
        ops.append(f"{maxlen} TL")
    ops.append(f"BT /F1 {size} Tf {x} {y} Td ({text}) Tj ET")
    body = ("\n".join(ops) + "\n").encode("ascii")
    return b"<< /Length " + str(len(body)).encode() + b" >>\nstream\n" + body + b"endstream"


OBJECTS = [
    b"<< /Type /Catalog /Pages 2 0 R >>",
    b"<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>",
    b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
    b"/Contents 6 0 R /Resources << /Font << /F1 9 0 R >> >> >>",
    b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 792 612] "
    b"/Contents 7 0 R /Resources << /Font << /F1 9 0 R >> >> >>",
    b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 306 396] "
    b"/Contents 8 0 R /Resources << /Font << /F1 9 0 R >> >> >>",
    stream("tam-taos page one", 72, 720, 24, 0),
    stream("tam-taos page two", 72, 540, 24, 0),
    stream("tam-taos page three", 36, 340, 18, 0),
    b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
]


def build():
    out = bytearray(b"%PDF-1.4\n")
    offsets = []
    for i, obj in enumerate(OBJECTS, start=1):
        offsets.append(len(out))
        header = ("%d 0 obj\n" % i).encode("ascii")
        out += header + obj + b"\nendobj\n"
    xref = len(out)
    n = len(OBJECTS) + 1
    out += ("xref\n0 %d\n" % n).encode("ascii")
    out += b"0000000000 65535 f \n"
    for off in offsets:
        out += ("%010d 00000 n \n" % off).encode("ascii")
    out += ("trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n"
            % (n, xref)).encode("ascii")
    return bytes(out)


def main():
    with open(OUT, "wb") as f:
        f.write(build())
    print("wrote", OUT)


if __name__ == "__main__":
    main()
