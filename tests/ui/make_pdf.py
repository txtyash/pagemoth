#!/usr/bin/env python3
"""Writes the documents the UI tests read. No dependencies: the PDF is put
together by hand. Usage: make_pdf.py OUTDIR"""
import base64
import gzip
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


# A "scan": two lines of text as a picture, 850 by 300 dots, one bit each.
SCAN = (
    "c-rmTJ&xQq6bEq1G$I!Z%cTng@)2CR2&^2%M@Z=+h%_hgk<2c~Fmr-1l~riPyf0E;Bkj(PF$nCp#bQ1*{7Ez9Bf0yZ7;p9CqEbpJ"
    "rIb=iDW#NBN-3q3Qc5YMlu}A5rPPl^x#-)g8x76>f*OozZby~3ql$~Du{`?pAE3+)srE)x6{TN1a-3a7x!X~p{t>CZ`VlF756g5P"
    "dp>o^9v&KH9QazE>5EKZXBu%x_EZ8~D^v$JhGL)UjEt+^z*S<YvK|f(rlLbScmSV?&NQCJVPE6jU}}0Sh7a%{4ABa1z(d|NyA;-3"
    "qP(&2S_@PMFQ!{@cxi}*+t8R$Z}6^%lNt>)9^NPFJ)WmC)gCqA;Y4-NYKNuDqTW$`9PaP|2e+ZwQmEJXR0kf_>+mj7@A!<$J*tO;"
    "m@-VY@fqq|iia2Y0G_}wQLm84=ixCM!`no?<ukH-R4AceAO-#46g%tzrgAlW>L)6b4L;DCwzp%V%%29Dgd>Ks2g<ZU8R!y2vFaDI"
    "&hG1hDLCZc_!)bbX+kwxxQ7%xFc#3sU|9UcJrKHG*A5m=YiQxAP^8XoqruL*N7cT8R*5R(ef)x>11_PWd(?I50N+4e`6d(`k4L)}"
    "jyTa^VX6cj&ZyffOfV>zlF{75$ArCw@4?B32AT~G4p5;=KAPqo7ekdO{LDkWst0ol&y1)#QSgqJi2|jjtDjMzG;kPIhdBjG3lA=*"
    "zS$&lN|aRI0jY6D^))oRqUa)t@=~#x@-2?fc4umws3tvl5!F79!U_L`_m-5MQ591#C?=|Air(=#)iAXzyR&7CO_X0!<wU`2fvOi2"
    ")=Z(AIkl<qv&Gp&(RE|(Kx(ur3OneAf>QHns)V-T(lXU&isulf;E)REi#cVec5W$SOtZ6)UQ#|$k*nrJ4bbw2GLNPzddKEem#K~}"
    "YobO|Y^dQH%4EvnJU64@sdi2ES5b}hKq%Pdk^*}}726(oK-sjAMhXgbq9V^%sV3nkTP}MbRlPHveP?a4rpk#5D=NAz)jXXVW>hpQ"
    "YOrg{Uq%&~YSO|+s4i1nh{pxR1#nBX`_w5>p-GESq3~6y2GUQltbs(i73H5q`89RAlIk*5?^4wns@|cReaa=OXDV!|;S42Z9Tqf8"
    "DjZR5qAKcv{tQ)~p(^fy>uMog=qv??-{%z*u7jAmpLGkIP`-Y{ZecTp{1;eEWvXQgPodqTs`z(a2SQt&OpVRd*<o=x)&V*@j|`@u"
    "uD}O2B+55J+1T$<0UJoGTU@iIS$NDt7}uaMxS$o;i9oAxG^`EFkSS9Ug=^G3s>i7~ui1@xE|i&SAWkh<b7f}Xbs3gbc<o!Ef>2}r"
    "1I3maGQ~TQyG+?kIi|3>XA1ZR4*DomFH}6BBDOi(U%kmxo<!i3;Vr~j*H08~72pz5_Z|}E(qDMaP%iDSaBt|%A8Ep$rbcLoHaNK9"
    "$W%|8DVs-9Csa7Qzv7=h?;NnLd?(CLuEWjfa^FO|W?yZ$=F9g_|4giuQc5YMlu}A5rIb=iDW#NBN-3q3Qc5YMlu}ClMAWeO=ZSrC"
    "YkjShQa=fG!*Qk54@P0EoBur>YTHwEBzIiSj&x1Bn?v68L$4a?G5SR<6$cc?x-sGnw`%L~NQz_Q|M0D+xPZZYErn7!<o#RA8F+k^"
    "3mDt(3rx>&K>XKgk9x_u>Jo3&l=mJej!hK47+zgO4me_>JG?g^C0L2UaOW{;;E|%1JjNP!sJoo2z5@y)aG01BiV_AMj$lec-at{("
    "2E!Q+dFPOlfcV`mMX_!S?ZK^@^4^%NVCorBn4rYiOFc@+`(wit1w!x*aUD_;5P!Z)QLMYb2)C)fV%|G?{3QX)Z`3O~j@VM78$O%g"
    "Id4nBaAz?zUfctf0^<7==DcgnapQqChMb!enWAJzG#JFj)+x~)3d->!g~4!F4)B3t2$)+cFqyPNVXQm094vx!g6`e5&?ZwYcVx`^"
    "U?v(9-2t18lJ2{Y4l~XUqsBQPzDrro$imxW6NQa1MWe??O1Dw!ijvnrN|Y)Jg|T942~(N7RLLK)P@IVx7gWjNUP*MXDU4MyMFH_+"
    "ipEG!v91CKRDm8*g_JIewmV53)|3{HQ(Vo_0I#W~=^HKwRGlfyzYeG}1;j3+sz*?i%<d>QgrPuq=5&UV7~x~6iYhxLC=00;vT7Jh"
    "YMnxP@PSFjjcTz&&BaXBtGQxB;a6CMq5$COkcv!Ee9uLWq&}JoM-)`8k}iZ&!c5sThg?j#hbU@2Q<6tC<r66LAcd`GN>Y~e4WkRG"
    "@nPyjL2#iuo}D=qcPZ8Omr#zI!@%67)L>(O)B_`52)$xPMG7!pNL3F~PO1@8pSZbjIn`fC`A@Q@GM7{JoU*HG!MVs!T+W$#Cseng"
    "9x6;Yh>2R&Kszl;@j_Bm9+on)GITB1z&QI9o<I#t>fM}rC6vFClKCoAG=}g(e3K}%OC3#(LV2R5S-8m5n5mGcKE*<TYWM>aYJ8A_"
    "kDRHzwm8K;QI>~mlU4>xiq;krb+n8Ts+&=`VxpxHZ%p7_{fAnoL^lQbY0*K!@D+8qIFomnYv8mF>{_2FKq{s%(LGTV4Ci&=L>(<T"
    "i7E!6a0^7MTi0}n>S(mkzCp78LSZo6;XY|b9WA7#vcDi|TC+RzEKv?a*x34*zP`hos9{>OPt?)&K<2C0TrKiW#G79d<r5V*l$D*x"
    "L>+B<<g(v0mG@V{yi8P&mrAW;qMLfW6{?i|)kGa_<>a!Z2IgJkU_K;jM4Bj^phA=SKLx{i*EmsQv0HBC&o*hlO?zQSo2S{4)qL}t"
    "hZ+UL-DdOq0CnNd?EBsBF@J5kf*Ni}RR^tv?@IMIr0U&PzQoO!hpwW+KJ|I}+s${O{62MBf5qWCs-Jz8aNSC``ijWaRC_=b-<OI9"
    "l>M$$vEPb2Gc#U8mHVv>XL^PHt4t}Slu}A5rIb=iDW#NBN-3q3Qc5YMlu}A5rIb=iDW#NBN-3p&Lh3(^!OJl")


def scan():
    bits = zlib.decompress(base64.b85decode(SCAN))
    packed = zlib.compress(bits)
    paint = b"q 468 0 0 165 72 560 cm /Im Do Q"
    return assemble([
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R /Resources << /XObject << /Im 5 0 R >> >> >>",
        b"<< /Length %d >>\nstream\n" % len(paint) + paint + b"\nendstream",
        b"<< /Type /XObject /Subtype /Image /Width 850 /Height 300 /ColorSpace /DeviceGray /BitsPerComponent 1 /Filter /FlateDecode /Length %d >>\nstream\n" % len(packed) + packed + b"\nendstream",
    ])


def synctex(where):
    """What pdflatex -synctex=1 would write for book.pdf: line 10n of main.tex
    made a line of text on page n."""
    sp = lambda bp: round(bp * 65781.76)
    rows = ["SyncTeX Version:1", "Input:1:./main.tex", "Magnification:1000", "Unit:1", "X Offset:0", "Y Offset:0", "Content:"]
    for n in range(12):
        rows += [f"{{{n + 1}", f"[1,1:{sp(72)},{sp(720)}:{sp(460)},{sp(660)},0",
                 f"(1,{10 * (n + 1)}:{sp(72)},{sp(300)}:{sp(400)},{sp(12)},{sp(3)}",
                 f"x1,{10 * (n + 1)}:{sp(200)},{sp(300)}", ")", "]", f"}}{n + 1}"]
    (where / "book.synctex.gz").write_bytes(gzip.compress("\n".join(rows).encode() + b"\n", mtime=0))
    (where / "main.tex").write_text("\n" * 130)


def tiny(pages):
    """Far more pages than one screen can hold at any sensible size."""
    kids = " ".join(f"{3 + i} 0 R" for i in range(pages)).encode()
    mark = b"0 0 m 20 20 l S"
    return assemble([
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count %d /Kids [%s] >>" % (pages, kids),
        *[b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 20 20] /Contents %d 0 R >>" % (3 + pages)] * pages,
        b"<< /Length %d >>\nstream\n" % len(mark) + mark + b"\nendstream",
    ])


def greedy():
    """One page asking for more links and more text than any real one has."""
    # 110 short lines of 10000 tiny letters, all on the page
    # (a text object to each line: MuPDF grows one object a piece at a time,
    # which takes minutes under the sanitizers and is not what is tested here)
    paint = zlib.compress(b"".join(b"BT /F 0.05 Tf 10 %d Td (" % (700 - i) + b"a" * 10000 + b") Tj ET\n" for i in range(110)))
    link = b"<< /Type /Annot /Subtype /Link /Rect [1 1 9 9] /A << /S /URI /URI (https://example.org/) >> >>"
    return assemble([
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R /Annots [" + b"6 0 R " * 6000 +
        b"] /Resources << /Font << /F 5 0 R >> >> >>",
        b"<< /Length %d /Filter /FlateDecode >>\nstream\n" % len(paint) + paint + b"\nendstream",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
        link,
    ])


def slides():
    """Ten wide, short slides; every one after the first is wholly a link to the last."""
    objs = ["<< /Type /Catalog /Pages 2 0 R >>", "", "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"]
    kids = [4 + 2 * i for i in range(10)]
    for i, page in enumerate(kids):
        text = f"BT /R 40 Tf 60 270 Td (Slide {i + 1}) Tj ET"
        link = (f"/Annots [<< /Type /Annot /Subtype /Link /Rect [0 0 960 540] /Border [0 0 0] "
                f"/Dest [{kids[-1]} 0 R /Fit] >>]") if i else ""
        objs.append(f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 960 540] /Contents {page + 1} 0 R {link} "
                    "/Resources << /Font << /R 3 0 R >> >> >>")
        objs.append(f"<< /Length {len(text)} >>\nstream\n{text}\nendstream")
    objs[1] = f"<< /Type /Pages /Count 10 /Kids [{' '.join(f'{k} 0 R' for k in kids)}] >>"
    return assemble([o.encode() for o in objs])


def assemble(objs):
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
    (where / "scan.pdf").write_bytes(scan())
    (where / "tiny.pdf").write_bytes(tiny(600))
    (where / "greedy.pdf").write_bytes(greedy())
    (where / "slides.pdf").write_bytes(slides())
    synctex(where)
    (where / "a-much-longer-file-name-about-scheduling-work-across-shared-queues.pdf").write_bytes(build(2))
    (where / "many").mkdir(exist_ok=True)
    for i in range(30):
        (where / "many" / f"{i + 1:02}.pdf").write_bytes(build(1, outline=False))
    (where / "broken.pdf").write_bytes(b"%PDF-1.7\nthis is not really a document\n")
