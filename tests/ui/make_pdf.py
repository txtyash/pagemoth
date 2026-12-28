#!/usr/bin/env python3
"""Writes the documents the UI tests read. No dependencies: the PDF is put
together by hand. Usage: make_pdf.py OUTDIR"""
import pathlib
import sys
import zlib

WORDS = ("Shared queues need a scheduler because workers that wake together compete "
         "for the same lock and a fair order keeps every caller moving forward ").split()


def build(pages, outline=True):
    objs = []

    def add(body):
        objs.append(body if isinstance(body, bytes) else body.encode("latin-1"))
        return len(objs)

    def stream(data, extra=""):
        packed = zlib.compress(data)
        head = f"<< /Length {len(packed)} /Filter /FlateDecode {extra}>>\nstream\n"
        return head.encode() + packed + b"\nendstream"

    catalog, tree, outlines = add(""), add(""), add("")
    regular = add("<< /Type /Font /Subtype /Type1 /BaseFont /Times-Roman >>")
    bold = add("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>")
    # a small colourful "photo"
    side = 64
    rgb = bytes(v for y in range(side) for x in range(side) for v in (x * 4, y * 4, 160))
    image = add(stream(rgb, f"/Type /XObject /Subtype /Image /Width {side} /Height {side} "
                            "/ColorSpace /DeviceRGB /BitsPerComponent 8 "))
    kids = [add("") for _ in range(pages)]
    items = []
    for n, page in enumerate(kids):
        c = [f"BT /B 20 Tf 72 720 Td (Chapter {n + 1}) Tj ET"]
        y = 690
        for line in range(34):
            words = [WORDS[(n * 7 + line * 11 + i) % len(WORDS)] for i in range(11)]
            c.append(f"BT /R 11 Tf 72 {y} Td ({' '.join(words)}) Tj ET")
            y -= 14
        if n % 3 == 0:
            c.append("q 180 0 0 130 342 60 cm /Im Do Q")
        c.append("0.1 0.3 0.8 rg BT /R 11 Tf 72 110 Td (See the last chapter) Tj ET")
        c.append(f"0 g BT /R 10 Tf 300 30 Td ({n + 1}) Tj ET")
        content = add(stream("\n".join(c).encode()))
        link = add(f"<< /Type /Annot /Subtype /Link /Rect [72 106 180 122] /Border [0 0 0] "
                   f"/Dest [{kids[-1]} 0 R /XYZ 0 792 0] >>")
        web = add("<< /Type /Annot /Subtype /Link /Rect [72 84 220 100] /Border [0 0 0] "
                  "/A << /S /URI /URI (https://example.org/chapter?q=" + "x" * 3000 + ") >> >>")
        objs[page - 1] = (f"<< /Type /Page /Parent {tree} 0 R /MediaBox [0 0 612 792] "
                          f"/Contents {content} 0 R /Annots [{link} 0 R {web} 0 R] /Resources "
                          f"<< /Font << /R {regular} 0 R /B {bold} 0 R >> /XObject << /Im {image} 0 R >> >> >>").encode()
        if outline:
            items.append(add(""))
    for i, item in enumerate(items):
        more = (f" /Prev {items[i - 1]} 0 R" if i else "") + (f" /Next {items[i + 1]} 0 R" if i + 1 < len(items) else "")
        objs[item - 1] = f"<< /Title (Chapter {i + 1}) /Parent {outlines} 0 R /Dest [{kids[i]} 0 R /XYZ 0 792 0]{more} >>".encode()
    objs[outlines - 1] = (f"<< /Type /Outlines /First {items[0]} 0 R /Last {items[-1]} 0 R /Count {len(items)} >>"
                          if items else "<< /Type /Outlines /Count 0 >>").encode()
    objs[catalog - 1] = f"<< /Type /Catalog /Pages {tree} 0 R /Outlines {outlines} 0 R >>".encode()
    objs[tree - 1] = f"<< /Type /Pages /Count {pages} /Kids [{' '.join(f'{k} 0 R' for k in kids)}] >>".encode()

    out = bytearray(b"%PDF-1.7\n")
    offsets = []
    for i, body in enumerate(objs):
        offsets.append(len(out))
        out += f"{i + 1} 0 obj\n".encode() + body + b"\nendobj\n"
    start = len(out)
    out += f"xref\n0 {len(objs) + 1}\n0000000000 65535 f \n".encode()
    out += b"".join(f"{o:010} 00000 n \n".encode() for o in offsets)
    out += f"trailer\n<< /Size {len(objs) + 1} /Root {catalog} 0 R >>\nstartxref\n{start}\n%%EOF\n".encode()
    return bytes(out)


def form():
    """One page with a line of text, a text field, a tick box and a list."""
    text = b"BT /R 14 Tf 72 720 Td (Please fill in this form about queues) Tj ET"
    box = b"0 0 m 16 16 l 16 0 m 0 16 l S"
    objs = [
        b"<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [6 0 R 7 0 R 8 0 R 11 0 R] /DR << /Font << /Helv 5 0 R >> >> /DA (/Helv 12 Tf 0 g) >> >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R /Annots [6 0 R 7 0 R 8 0 R 11 0 R] /Resources << /Font << /R 5 0 R >> >> >>",
        b"<< /Length %d >>\nstream\n" % len(text) + text + b"\nendstream",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
        b"<< /Type /Annot /Subtype /Widget /FT /Tx /T (name) /Rect [72 640 372 670] /F 4 /P 3 0 R /DA (/Helv 12 Tf 0 g) /MK << /BC [0 0 0] >> >>",
        b"<< /Type /Annot /Subtype /Widget /FT /Btn /T (agree) /V /Off /AS /Off /Rect [72 590 102 620] /F 4 /P 3 0 R /MK << /BC [0 0 0] >> /AP << /N << /Yes 9 0 R /Off 10 0 R >> >> >>",
        b"<< /Type /Annot /Subtype /Widget /FT /Ch /Ff 131072 /T (colour) /Opt [(Red) (Green) (Blue)] /Rect [72 540 222 570] /F 4 /P 3 0 R /DA (/Helv 12 Tf 0 g) /MK << /BC [0 0 0] >> >>",
        b"<< /Type /XObject /Subtype /Form /BBox [0 0 16 16] /Length %d >>\nstream\n" % len(box) + box + b"\nendstream",
        b"<< /Type /XObject /Subtype /Form /BBox [0 0 16 16] /Length 0 >>\nstream\n\nendstream",
        # a field holding more than can be edited
        b"<< /Type /Annot /Subtype /Widget /FT /Tx /T (essay) /V (" + b"word " * 300 + b") /Rect [72 440 372 470] /F 4 /P 3 0 R /DA (/Helv 12 Tf 0 g) /MK << /BC [0 0 0] >> >>",
    ]
    out = bytearray(b"%PDF-1.7\n")
    offsets = []
    for i, body in enumerate(objs):
        offsets.append(len(out))
        out += f"{i + 1} 0 obj\n".encode() + body + b"\nendobj\n"
    start = len(out)
    out += f"xref\n0 {len(objs) + 1}\n0000000000 65535 f \n".encode()
    out += b"".join(f"{o:010} 00000 n \n".encode() for o in offsets)
    out += f"trailer\n<< /Size {len(objs) + 1} /Root 1 0 R >>\nstartxref\n{start}\n%%EOF\n".encode()
    return bytes(out)


if __name__ == "__main__":
    where = pathlib.Path(sys.argv[1])
    where.mkdir(parents=True, exist_ok=True)
    (where / "book.pdf").write_bytes(build(12))
    (where / "notes.pdf").write_bytes(build(3, outline=False))
    (where / "form.pdf").write_bytes(form())
    (where / "a-much-longer-file-name-about-scheduling-work-across-shared-queues.pdf").write_bytes(build(2))
    (where / "many").mkdir(exist_ok=True)
    for i in range(30):
        (where / "many" / f"{i + 1:02}.pdf").write_bytes(build(1, outline=False))
    (where / "broken.pdf").write_bytes(b"%PDF-1.7\nthis is not really a document\n")
