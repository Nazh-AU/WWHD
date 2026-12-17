# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (WWHD adapter); code only, no game data.
"""Readers for the Wii U 2D texture containers (BFLIM, BFFNT, BFRES FTEX) and layouts (BFLYT). Reads only."""
import struct

# ---------------------------------------------------------------- BFLIM
# BFLIM format byte -> (GX2 surface format, component selectors for the preview: 0-3 = R,G,B,A of the data, 4 = 0, 5 = 1)
BFLIM_FORMATS = {
    0x00: ("L8", 0x01, (0, 0, 0, 5)),
    0x01: ("A8", 0x01, (5, 5, 5, 0)),
    0x02: ("LA4", 0x02, (0, 0, 0, 1)),
    0x03: ("LA8", 0x07, (0, 0, 0, 1)),
    0x04: ("HILO8", 0x07, (0, 1, 4, 5)),
    0x05: ("RGB565", 0x08, (0, 1, 2, 5)),
    0x06: ("RGB8", 0x1A, (0, 1, 2, 5)),
    0x07: ("RGB5A1", 0x0A, (0, 1, 2, 3)),
    0x08: ("RGBA4", 0x0B, (0, 1, 2, 3)),
    0x09: ("RGBA8", 0x1A, (0, 1, 2, 3)),
    0x0C: ("BC1", 0x31, (0, 1, 2, 3)),
    0x0D: ("BC2", 0x32, (0, 1, 2, 3)),
    0x0E: ("BC3", 0x33, (0, 1, 2, 3)),
    0x0F: ("BC4L", 0x34, (0, 0, 0, 5)),
    0x10: ("BC4A", 0x34, (5, 5, 5, 0)),
    0x11: ("BC5", 0x35, (0, 0, 0, 1)),
    0x14: ("RGBA8_SRGB", 0x41A, (0, 1, 2, 3)),
    0x15: ("BC1_SRGB", 0x431, (0, 1, 2, 3)),
    0x16: ("BC2_SRGB", 0x432, (0, 1, 2, 3)),
    0x17: ("BC3_SRGB", 0x433, (0, 1, 2, 3)),
    0x18: ("RGB10A2", 0x19, (0, 1, 2, 3)),
}


def bflim(b):
    """-> dict: width, height, format name, gx2 format, comp sel, tile mode, swizzle, image size (data at offset 0)"""
    if len(b) < 0x28 or b[-0x28:-0x24] != b"FLIM":
        raise ValueError("not a BFLIM")
    f = b[-0x28:]
    bom = f[4:6]
    e = ">" if bom == b"\xfe\xff" else "<"
    imag = f[0x14:]
    if imag[:4] != b"imag":
        raise ValueError("no imag block")
    w, h, align = struct.unpack(e + "HHH", imag[8:14])
    fmt, swz_tm = imag[14], imag[15]
    (size,) = struct.unpack(e + "I", imag[16:20])
    if fmt not in BFLIM_FORMATS:
        raise ValueError(f"BFLIM format 0x{fmt:X}")
    name, gx2, sel = BFLIM_FORMATS[fmt]
    return dict(width=w, height=h, fmt=name, gx2=gx2, sel=sel, tilemode=swz_tm & 0x1F,
                swizzle=((swz_tm >> 5) & 7) << 8, size=size, offset=0, mips=1, align=align)


# ---------------------------------------------------------------- BFFNT (Wii U)
BFFNT_SHEET = {  # sheet format (low 15 bits) -> (name, GX2 format, selectors)
    0: ("RGBA8", 0x1A, (0, 1, 2, 3)), 1: ("RGB8", 0x1A, (0, 1, 2, 5)), 2: ("RGB5A1", 0x0A, (0, 1, 2, 3)),
    3: ("RGB565", 0x08, (0, 1, 2, 5)), 4: ("RGBA4", 0x0B, (0, 1, 2, 3)), 5: ("LA8", 0x07, (0, 0, 0, 1)),
    6: ("LA4", 0x02, (0, 0, 0, 1)), 7: ("A4", 0x01, (5, 5, 5, 0)), 8: ("A8", 0x01, (5, 5, 5, 0)),
    9: ("BC1", 0x31, (0, 1, 2, 3)), 10: ("BC2", 0x32, (0, 1, 2, 3)), 11: ("BC3", 0x33, (0, 1, 2, 3)),
    12: ("BC4", 0x34, (5, 5, 5, 0)), 13: ("BC5", 0x35, (0, 0, 0, 1)),
    14: ("RGBA8_SRGB", 0x41A, (0, 1, 2, 3)), 15: ("BC1_SRGB", 0x431, (0, 1, 2, 3)),
    16: ("BC2_SRGB", 0x432, (0, 1, 2, 3)), 17: ("BC3_SRGB", 0x433, (0, 1, 2, 3)),
}  # (nw::font's sheet formats; checked 5 Dec: CKingPic's 0x0E sheet is 256x1024 x 4 bytes = its 1 MiB sheet size)


def bffnt_sheets(b):
    """-> list of dicts (one per sheet) as bflim() returns, with offset set; plus font info"""
    if b[:4] != b"FFNT":
        raise ValueError("not FFNT")
    e = ">" if b[4:6] == b"\xfe\xff" else "<"
    hdr_size, = struct.unpack(e + "H", b[6:8])
    o = hdr_size
    out = []
    while o + 8 <= len(b):
        magic = b[o:o + 4]
        (size,) = struct.unpack(e + "I", b[o + 4:o + 8])
        if magic == b"TGLP":
            cw, ch, nsheets, maxw = b[o + 8], b[o + 9], b[o + 10], b[o + 11]
            sheet_size, = struct.unpack(e + "I", b[o + 12:o + 16])
            baseline, fmt, rows, lines, sw, sh = struct.unpack(e + "HHHHHH", b[o + 16:o + 28])
            data_off, = struct.unpack(e + "I", b[o + 28:o + 32])
            name, gx2, sel = BFFNT_SHEET[fmt & 0x7FFF]
            for i in range(nsheets):
                out.append(dict(width=sw, height=sh, fmt=name, gx2=gx2, sel=sel, tilemode=4, swizzle=0,
                                size=sheet_size, offset=data_off + i * sheet_size, mips=1, sheet=i,
                                cell=(cw, ch), rows=rows, lines=lines))
            break
        if size == 0:
            break
        o += size
    return out


# ---------------------------------------------------------------- BFRES (Wii U) textures
def bfres_textures(b):
    """-> list of dicts per FTEX: name, width, height, depth, mips, gx2 format, tile mode, swizzle, dim, sel,
    offset (image data in the file), size (image size), mip offset/size"""
    if b[:4] != b"FRES":
        raise ValueError("not FRES")
    e = ">"
    out = []
    group_pos = 0x20 + 1 * 4  # index group 1: textures
    rel, = struct.unpack(e + "i", b[group_pos:group_pos + 4])
    count, = struct.unpack(e + "H", b[0x50 + 1 * 2:0x50 + 1 * 2 + 2])
    if not rel or not count:
        return out
    g = group_pos + rel
    n, = struct.unpack(e + "i", b[g + 4:g + 8])
    for i in range(1, n + 1):
        ent = g + 8 + i * 16
        name_rel, data_rel = struct.unpack(e + "ii", b[ent + 8:ent + 16])
        no = ent + 8 + name_rel
        name = b[no:b.index(b"\0", no)].decode("ascii", "replace")
        t = ent + 12 + data_rel
        if b[t:t + 4] != b"FTEX":
            continue
        dim, w, h, d, mips, fmt, aa, use, isize, iptr, msize, mptr, tm, swz, align, pitch = \
            struct.unpack(e + "16I", b[t + 4:t + 0x44])
        sel = tuple(b[t + 0x88:t + 0x8C])
        d_rel, = struct.unpack(e + "i", b[t + 0xB0:t + 0xB4])
        m_rel, = struct.unpack(e + "i", b[t + 0xB4:t + 0xB8])
        out.append(dict(name=name, width=w, height=h, depth=d, dim=dim, mips=mips, gx2=fmt, tilemode=tm,
                        swizzle=swz, sel=tuple(s if s < 6 else 4 for s in sel), offset=t + 0xB0 + d_rel, size=isize,
                        mipoffset=(t + 0xB4 + m_rel) if m_rel else 0, mipsize=msize, fmt=f"GX2 0x{fmt:X}"))
    return out


# ---------------------------------------------------------------- BFLYT: picture pane sizes per texture
def bflyt_texture_sizes(b):
    """-> (layout width, height, {texture name: [(pane w, pane h, kind)]})"""
    if b[:4] != b"FLYT":
        raise ValueError("not FLYT")
    e = ">" if b[4:6] == b"\xfe\xff" else "<"
    hdr, = struct.unpack(e + "H", b[6:8])
    nsec, = struct.unpack(e + "H", b[0x10:0x12])
    o = hdr
    textures, materials = [], []
    lw = lh = 0
    sizes = {}
    for _ in range(nsec):
        if o + 8 > len(b):
            break
        magic = b[o:o + 4]
        size, = struct.unpack(e + "I", b[o + 4:o + 8])
        s = b[o:o + size]
        if magic == b"lyt1":
            lw, lh = struct.unpack(e + "ff", s[0x0C:0x14])
        elif magic == b"txl1":
            n, = struct.unpack(e + "H", s[8:10])
            base = 0x0C
            for i in range(n):
                off, = struct.unpack(e + "I", s[base + 4 * i:base + 4 * i + 4])
                p = base + off
                textures.append(s[p:s.index(b"\0", p)].decode("ascii", "replace"))
        elif magic == b"mat1":
            n, = struct.unpack(e + "H", s[8:10])
            for i in range(n):
                mo, = struct.unpack(e + "I", s[0x0C + 4 * i:0x10 + 4 * i])
                m = s[mo:]
                flags, = struct.unpack(e + "I", m[0x24:0x28])
                ntex = flags & 3
                texs = [struct.unpack(e + "H", m[0x28 + 4 * k:0x2A + 4 * k])[0] for k in range(ntex)]
                materials.append(texs)
        elif magic in (b"pic1", b"wnd1"):
            sx, sy = struct.unpack(e + "ff", s[0x44:0x4C])
            pw, ph = struct.unpack(e + "ff", s[0x4C:0x54])
            mats = []
            if magic == b"pic1":
                mats = [struct.unpack(e + "H", s[0x64:0x66])[0]]
            else:  # window: content material, then frame materials (frame table)
                try:
                    nframes = s[0x5C + 4]
                    content_off, frame_off = struct.unpack(e + "II", s[0x5C + 8:0x5C + 16])
                    mats = [struct.unpack(e + "H", s[content_off + 0x10:content_off + 0x12])[0]]
                    for k in range(nframes):
                        fo, = struct.unpack(e + "I", s[frame_off + 4 * k:frame_off + 4 * k + 4])
                        mats.append(struct.unpack(e + "H", s[fo:fo + 2])[0])
                except Exception:
                    mats = []
            for mi in mats:
                if mi < len(materials):
                    for ti in materials[mi]:
                        if ti < len(textures):
                            sizes.setdefault(textures[ti], []).append(
                                (abs(pw * sx), abs(ph * sy), "picture" if magic == b"pic1" else "window"))
        o += size
    return lw, lh, sizes
