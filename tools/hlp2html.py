"""Converts a WinHelp 3.1 file (RATS.HLP) to HTML pages, because Windows 10 and 11 no longer open .hlp files.

Usage: python tools/hlp2html.py <file.hlp> <output folder>

Writes index.html (the contents topic), topic_<n>.html for every topic, context_<id>.html for every context
number of the help file's map (the game opens help\\context_<id>.html for WinHelp HELP_CONTEXT calls) and the
pictures as PNG files. Covers what RATS.HLP uses: uncompressed topics, no phrase compression, fonts, paragraph
alignment and indents, jumps and popups, pictures stored as metafiles that hold one DIB. Standard library only.
"""
import html
import os
import struct
import sys
import zlib


# ---------------------------------------------------------------- internal file system

def read_files(d):
    magic, dir_start = struct.unpack_from("<Ii", d, 0)
    if magic != 0x35F3F:
        raise ValueError("not a WinHelp file")

    def body(off):
        reserved, used, flags = struct.unpack_from("<IIB", d, off)
        return d[off + 9:off + 9 + used]

    p = dir_start + 9
    page_size, = struct.unpack_from("<H", d, p + 4)
    root, = struct.unpack_from("<h", d, p + 26)
    levels, = struct.unpack_from("<h", d, p + 32)
    pages = p + 38
    page = root
    for _ in range(levels - 1):  # index pages: the first child is the leftmost
        page, = struct.unpack_from("<h", d, pages + page * page_size + 4)
    files = {}
    while page != -1:
        off = pages + page * page_size
        _, count, _, nxt = struct.unpack_from("<Hhhh", d, off)
        q = off + 8
        for _ in range(count):
            end = d.index(b"\0", q)
            name = d[q:end].decode("latin-1")
            pos, = struct.unpack_from("<i", d, end + 1)
            files[name] = body(pos)
            q = end + 5
        page = nxt
    return files


def text_of(b):
    """Windows-1252 text; the bytes it leaves undefined showed as an empty box in Windows 3.1 fonts
    (RATS.HLP uses 0x90 as the tick box of its order form)"""
    return "".join(b[i:i + 1].decode("cp1252", errors="ignore") or "☐" for i in range(len(b)))


# ---------------------------------------------------------------- compressed numbers

class Reader:
    def __init__(self, data, pos=0):
        self.d, self.p = data, pos

    def byte(self):
        v = self.d[self.p]
        self.p += 1
        return v

    def word(self):
        v, = struct.unpack_from("<H", self.d, self.p)
        self.p += 2
        return v

    def short(self):
        v, = struct.unpack_from("<h", self.d, self.p)
        self.p += 2
        return v

    def long(self):
        v, = struct.unpack_from("<i", self.d, self.p)
        self.p += 4
        return v

    def cushort(self):
        return self.word() >> 1 if self.d[self.p] & 1 else self.byte() >> 1

    def cshort(self):
        return (self.word() >> 1) - 0x4000 if self.d[self.p] & 1 else (self.byte() >> 1) - 0x40

    def culong(self):
        if self.d[self.p] & 1:
            v, = struct.unpack_from("<I", self.d, self.p)
            self.p += 4
            return v >> 1
        return self.word() >> 1

    def clong(self):
        if self.d[self.p] & 1:
            v, = struct.unpack_from("<I", self.d, self.p)
            self.p += 4
            return (v >> 1) - 0x40000000
        return (self.word() >> 1) - 0x4000


def context_hashes(data):
    """|CONTEXT: B+ tree of (context name hash, topic offset)"""
    page_size, = struct.unpack_from("<H", data, 4)
    root, = struct.unpack_from("<h", data, 26)
    levels, = struct.unpack_from("<h", data, 32)
    page = root
    for _ in range(levels - 1):
        page, = struct.unpack_from("<h", data, 38 + page * page_size + 4)
    out = {}
    while page != -1:
        off = 38 + page * page_size
        _, count, _, nxt = struct.unpack_from("<Hhhh", data, off)
        for i in range(count):
            h, offset = struct.unpack_from("<iI", data, off + 8 + i * 8)
            out[h] = offset
        page = nxt
    return out


# ---------------------------------------------------------------- pictures

def rle(b):
    out, i = bytearray(), 0
    while i < len(b):
        c = b[i]
        i += 1
        if c & 0x80:
            out += b[i:i + (c & 0x7F)]
            i += c & 0x7F
        else:
            out += bytes([b[i]]) * c
            i += 1
    return bytes(out)


def lz77(b):
    out, i = bytearray(), 0
    while i < len(b):
        flags = b[i]
        i += 1
        for bit in range(8):
            if i >= len(b):
                break
            if flags & (1 << bit):
                w, = struct.unpack_from("<H", b, i)
                i += 2
                n, back = (w >> 12) + 3, (w & 0xFFF) + 1
                for _ in range(n):
                    out.append(out[-back])
            else:
                out.append(b[i])
                i += 1
    return bytes(out)


def unpack(data, method):
    if method in (2, 3):
        data = lz77(data)
    if method in (1, 3):
        data = rle(data)
    return data


def png(width, height, rows):
    """rows: list of RGB byte strings, top first"""
    raw = b"".join(b"\0" + r for r in rows)

    def chunk(tag, payload):
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def dib_to_png(dib):
    size, w, h, planes, bits, comp = struct.unpack_from("<IiiHHI", dib, 0)
    used, = struct.unpack_from("<I", dib, 32)
    if comp != 0:
        raise ValueError("compressed DIB")
    ncolors = used or (1 << bits if bits <= 8 else 0)
    pal = [dib[size + i * 4:size + i * 4 + 3][::-1] for i in range(ncolors)]
    data = dib[size + ncolors * 4:]
    stride = (w * bits + 31) // 32 * 4
    rows = []
    for y in range(abs(h)):
        line = data[y * stride:(y + 1) * stride]
        if bits == 24:
            px = b"".join(line[x * 3:x * 3 + 3][::-1] for x in range(w))
        elif bits == 32:
            px = b"".join(line[x * 4:x * 4 + 3][::-1] for x in range(w))
        else:
            per = 8 // bits
            mask = (1 << bits) - 1
            px = b"".join(pal[(line[x // per] >> (8 - bits * (x % per + 1))) & mask] for x in range(w))
        rows.append(px)
    if h > 0:
        rows.reverse()
    return png(w, abs(h), rows)


def picture(data):
    """|bmN file -> (png bytes, display width, display height)"""
    magic, count = struct.unpack_from("<HH", data, 0)
    off, = struct.unpack_from("<I", data, 4)
    r = Reader(data, off)
    kind, method = r.byte(), r.byte()
    if kind in (5, 6):  # DDB or DIB
        r.culong(), r.culong()
        r.cushort()
        bits = r.cushort()
        w, h, used = r.culong(), r.culong(), r.culong()
        r.culong()
        csize, hsize = r.culong(), r.culong()
        coff, hoff = struct.unpack_from("<II", data, r.p)
        r.p += 8
        ncolors = used or (1 << bits if bits <= 8 else 0)
        colors = data[r.p:r.p + ncolors * 4] if kind == 6 else b""
        if kind == 5 and bits == 1:
            colors = b"\0\0\0\0\xff\xff\xff\0"
            ncolors = 2
        header = struct.pack("<IiiHHIIiiII", 40, w, h, 1, bits, 0, 0, 0, 0, ncolors, 0)
        pixels = unpack(data[off + coff:off + coff + csize], method)
        return dib_to_png(header + colors + pixels), w, h
    if kind == 8:  # metafile: the picture is its StretchDIB record
        r.cushort()
        w, h = r.word(), r.word()
        r.culong()
        csize, hsize = r.culong(), r.culong()
        coff, hoff = struct.unpack_from("<II", data, r.p)
        wmf = unpack(data[off + coff:off + coff + csize], method)
        p = 18
        while p + 6 <= len(wmf):
            n, fn = struct.unpack_from("<IH", wmf, p)
            if n < 3:
                break
            if fn == 0x0F43:  # META_STRETCHDIB: rop, usage, 8 shorts, DIB
                return dib_to_png(wmf[p + 6 + 22:p + n * 2]), round(w / 26.4583), round(h / 26.4583)
            if fn == 0x0B41:  # META_DIBSTRETCHBLT: rop, 8 shorts, DIB
                return dib_to_png(wmf[p + 6 + 20:p + n * 2]), round(w / 26.4583), round(h / 26.4583)
            p += n * 2
        raise ValueError("metafile without a bitmap")
    raise ValueError(f"picture type {kind}")


# ---------------------------------------------------------------- fonts

def read_fonts(data):
    nfaces, ndesc, face_off, desc_off = struct.unpack_from("<HHHH", data, 0)
    face_len = (desc_off - face_off) // max(1, nfaces)
    faces = [data[face_off + i * face_len:face_off + (i + 1) * face_len].split(b"\0")[0].decode("latin-1")
             for i in range(nfaces)]
    fonts = []
    for i in range(ndesc):
        attr, half_points, family, face = struct.unpack_from("<BBBH", data, desc_off + i * 11)
        fg = data[desc_off + i * 11 + 5:desc_off + i * 11 + 8]
        css = [f"font-family:'{faces[face] if face < len(faces) else 'Arial'}',sans-serif",
               f"font-size:{half_points / 2:g}pt"]
        if attr & 1:
            css.append("font-weight:bold")
        if attr & 2:
            css.append("font-style:italic")
        if attr & 4:
            css.append("text-decoration:underline")
        if fg != b"\0\0\0":
            css.append("color:#%02x%02x%02x" % tuple(fg))
        fonts.append(";".join(css))
    return fonts


# ---------------------------------------------------------------- topics

BLOCK = 4096


def topic_stream(data):
    """the |TOPIC blocks without their 12-byte headers, and TOPICPOS -> stream offset"""
    stream = b"".join(data[i + 12:i + BLOCK] for i in range(0, len(data), BLOCK))
    return stream, lambda pos: (pos >> 14) * (BLOCK - 12) + (pos & 0x3FFF) - 12


def records(topic):
    stream, at = topic_stream(topic)
    first, = struct.unpack_from("<i", topic, 4)
    pos = first
    while pos != -1:
        p = at(pos)
        if p < 0 or p + 21 > len(stream):
            break
        size, len2, prev, nxt, len1, kind = struct.unpack_from("<iiiiiB", stream, p)
        d1 = stream[p + 21:p + len1]
        d2 = stream[p + len1:p + size]
        if len2 > size - len1:
            raise ValueError("phrase compressed text is not supported")
        yield pos, kind, d1, d2
        pos = nxt


class Topic:
    def __init__(self, number, title):
        self.number, self.title, self.offset, self.html = number, title, None, []


def paragraph_info(r):
    r.byte()
    r.byte()
    r.word()
    flags = r.word()
    style = []
    if flags & 0x0001:
        r.clong()
    if flags & 0x0002:
        style.append(f"margin-top:{r.cshort() / 15:g}px")
    if flags & 0x0004:
        style.append(f"margin-bottom:{r.cshort() / 15:g}px")
    if flags & 0x0008:
        r.cshort()
    if flags & 0x0010:
        style.append(f"margin-left:{r.cshort() / 15:g}px")
    if flags & 0x0020:
        style.append(f"margin-right:{r.cshort() / 15:g}px")
    if flags & 0x0040:
        style.append(f"text-indent:{r.cshort() / 15:g}px")
    if flags & 0x0100:
        r.byte()
        r.short()
    if flags & 0x0200:
        for _ in range(r.cshort()):
            if r.cushort() & 0x4000:
                r.cushort()
    if flags & 0x0400:
        style.append("text-align:right")
    if flags & 0x0800:
        style.append("text-align:center")
    return ";".join(style)


def convert(hlp, out):
    files = read_files(open(hlp, "rb").read())
    minor, flags = struct.unpack_from("<H", files["|SYSTEM"], 2)[0], struct.unpack_from("<H", files["|SYSTEM"], 10)[0]
    if minor <= 16 or flags & 0x0C:
        raise ValueError(f"only uncompressed WinHelp 3.1 files are supported (minor {minor}, flags {flags})")
    title = "Help"
    r = Reader(files["|SYSTEM"], 12)
    while r.p + 4 <= len(r.d):
        kind, size = r.word(), r.word()
        if kind == 1:
            title = r.d[r.p:r.p + size].split(b"\0")[0].decode("cp1252")
        r.p += size
    fonts = read_fonts(files["|FONT"])
    hashes = context_hashes(files["|CONTEXT"]) if "|CONTEXT" in files else {}
    os.makedirs(out, exist_ok=True)

    pictures = {}

    def picture_html(number):
        if number not in pictures:
            name = f"picture_{number}.png"
            data, w, h = picture(files[f"|bm{number}"])
            with open(os.path.join(out, name), "wb") as f:
                f.write(data)
            pictures[number] = (name, w, h)
        name, w, h = pictures[number]
        return f'<img src="{name}" width="{w}" height="{h}" alt="">'

    topics, cur = [], None
    char_block, char_count = -1, 0
    for pos, kind, d1, d2 in records(files["|TOPIC"]):
        # TOPICOFFSET: topic block number * 0x8000 + characters since the block's first record
        block = pos >> 14
        if block != char_block:
            char_block, char_count = block, 0
        offset = (char_block << 15) + char_count
        if kind == 2:
            cur = Topic(len(topics), d2.split(b"\0")[0].decode("cp1252"))
            cur.offset = offset
            topics.append(cur)
            continue
        if kind != 0x20 or cur is None:
            if kind == 0x23:
                raise ValueError("tables are not supported")
            continue
        r = Reader(d1)
        r.clong()  # topic size
        char_count += r.cushort()
        style = paragraph_info(r)
        text, t = d2, 0
        parts = [f'<p style="{style}">' if style else "<p>"]
        span = link = False
        while True:
            end = text.index(b"\0", t) if b"\0" in text[t:] else len(text)
            parts.append(html.escape(text_of(text[t:end])))
            t = end + 1
            if r.p >= len(d1):
                break
            cmd = r.byte()
            if cmd == 0xFF:
                break
            if cmd == 0x20:
                r.long()
            elif cmd == 0x21:
                r.short()
            elif cmd == 0x80:
                font = r.word()
                if span:
                    parts.append("</span>")
                parts.append(f'<span style="{fonts[font]}">' if font < len(fonts) else "<span>")
                span = True
            elif cmd == 0x81:
                parts.append("<br>")
            elif cmd == 0x82:
                if span:
                    parts.append("</span>")
                    span = False
                parts.append("</p>\n")
                parts.append(f'<p style="{style}">' if style else "<p>")
            elif cmd == 0x83:
                parts.append("&emsp;")
            elif cmd in (0x86, 0x87, 0x88):
                ptype = r.byte()
                psize = r.clong()
                if ptype == 0x22:
                    r.cushort()
                start = r.p
                embedded, number = struct.unpack_from("<HH", d1, start)
                r.p = start + psize
                img = picture_html(number) if embedded == 0 else ""
                if cmd == 0x87:
                    img = img.replace("<img", '<img class="left"')
                elif cmd == 0x88:
                    img = img.replace("<img", '<img class="right"')
                parts.append(img)
            elif cmd == 0x89:
                if link:
                    parts.append("</a>")
                    link = False
            elif cmd in (0x8B,):
                parts.append("&nbsp;")
            elif cmd in (0x8C,):
                parts.append("&#8209;")
            elif cmd in (0xC8, 0xCC):
                n = r.short()
                r.p += n
            elif cmd in (0xE2, 0xE3, 0xE6, 0xE7):
                # the jump names its target by context hash; the topic offset when the hash is unknown
                target = r.long()
                parts.append(f'<a href="#offset{hashes.get(target, target)}">')
                link = True
            elif cmd in (0xEA, 0xEB, 0xEE, 0xEF):
                n = r.short()
                r.p += n
                parts.append('<a>')
                link = True
            else:
                raise ValueError(f"formatting command 0x{cmd:02x} in topic {cur.number}")
        if link:
            parts.append("</a>")
        if span:
            parts.append("</span>")
        parts.append("</p>\n")
        cur.html.append("".join(parts).replace("<p></p>\n", "").replace('<p style="' + style + '"></p>\n', "")
                        if style else "".join(parts).replace("<p></p>\n", ""))

    topics = [tp for tp in topics if tp.title or "".join(tp.html).strip()]

    def topic_for(offset):
        best = topics[0]
        for tp in topics:
            if tp.offset <= offset:
                best = tp
        return best

    def page(tp):
        return "index.html" if tp.number == 0 else f"topic_{tp.number}.html"

    nav = "".join(f'<li><a href="{page(tp)}">{html.escape(tp.title or "Contents")}</a></li>' for tp in topics)
    for tp in topics:
        body = "".join(tp.html)
        while '<a href="#offset' in body:
            i = body.index('<a href="#offset') + len('<a href="#offset')
            j = body.index('"', i)
            body = body[:i - len("#offset")] + page(topic_for(int(body[i:j]))) + body[j:]
        doc = f"""<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<title>{html.escape(title)}: {html.escape(tp.title or "Contents")}</title>
<style>
body {{ margin: 0; display: flex; background: #fff; color: #000; }}
nav {{ min-width: 13em; padding: 1em; background: #eef; font: 10pt Arial, sans-serif; }}
nav ul {{ padding-left: 1.2em; }}
main {{ padding: 1em 2em; max-width: 50em; font: 10pt Arial, sans-serif; }}
img {{ image-rendering: pixelated; vertical-align: middle; }}
img.left {{ float: left; margin: 0 1em 0.5em 0; }}
img.right {{ float: right; margin: 0 0 0.5em 1em; }}
p {{ margin: 0 0 0.4em 0; clear: none; }}
a, a span {{ color: #080 !important; text-decoration: underline; }}
</style></head>
<body><nav><b>{html.escape(title)}</b><ul>{nav}</ul></nav>
<main>
{body}</main></body></html>
"""
        with open(os.path.join(out, page(tp)), "w", encoding="utf-8", newline="\n") as f:
            f.write(doc)

    if "|CTXOMAP" in files:
        m = files["|CTXOMAP"]
        count, = struct.unpack_from("<H", m, 0)
        for i in range(count):
            ctx, offset = struct.unpack_from("<iI", m, 2 + i * 8)
            target = page(topic_for(offset))
            with open(os.path.join(out, f"context_{ctx}.html"), "w", encoding="utf-8", newline="\n") as f:
                f.write(f'<!DOCTYPE html>\n<html><head><meta charset="utf-8"><meta http-equiv="refresh" '
                        f'content="0; url={target}"><title>{html.escape(title)}</title></head>'
                        f'<body><a href="{target}">{html.escape(title)}</a></body></html>\n')
    return title, topics


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    t, tps = convert(sys.argv[1], sys.argv[2])
    for tp in tps:
        print(f"topic {tp.number} at 0x{tp.offset:x}: {tp.title}")
