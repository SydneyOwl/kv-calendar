"""Regenerate the bundled Latin bitmap subset on Ubuntu. Not needed to build.

Uses the distro's DejaVu Sans and libfreetype, with no Python packages.
The bundled file includes the original typeface license at the end.
"""
from ctypes import (
    CDLL, POINTER, Structure, byref, c_int, c_long, c_short, c_ubyte, c_uint,
    c_void_p, cast, sizeof,
)
from pathlib import Path
from struct import pack


class Face(Structure):
    _fields_ = [
        ("info", c_long * 5), ("names", c_void_p * 2),
        ("n_sizes", c_int), ("sizes", c_void_p),
        ("n_charmaps", c_int), ("charmaps", c_void_p),
        ("generic", c_void_p * 2), ("bounds", c_long * 4),
        ("metrics", c_short * 8), ("slot", c_void_p),
    ]


class Slot(Structure):
    _fields_ = [
        ("headers", c_void_p * 3), ("index", c_uint),
        ("generic", c_void_p * 2), ("metrics", c_long * 8),
        ("linear", c_long * 2), ("advance", c_long * 2),
        ("format", c_int), ("padding", c_uint), ("rows", c_uint), ("width", c_uint),
        ("pitch", c_int), ("pixels", POINTER(c_ubyte)), ("mode", c_uint),
        ("palette", c_void_p), ("left", c_int), ("top", c_int),
    ]


def check(error):
    if error:
        raise RuntimeError(f"FreeType error {error}")


def main():
    if sizeof(c_long) != 8:
        raise RuntimeError("Run on 64-bit Linux")
    ft = CDLL("libfreetype.so.6")
    library, face = c_void_p(), c_void_p()
    check(ft.FT_Init_FreeType(byref(library)))
    check(ft.FT_New_Face(library, b"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 0, byref(face)))
    check(ft.FT_Set_Pixel_Sizes(face, 0, 56))
    slot = cast(cast(face, POINTER(Face)).contents.slot, POINTER(Slot)).contents
    table = bytearray()
    data = bytearray()
    for code in range(32, 256):
        check(ft.FT_Load_Char(face, code if not 127 <= code < 160 else 63, 4))
        if not 0 <= slot.width <= 64 or not 0 <= slot.rows <= 72 or (code == 65 and not slot.rows):
            raise RuntimeError("Unexpected FreeType bitmap layout")
        table.extend(pack("<BbbBBI", slot.advance[0] // 64, slot.left, slot.top,
                          slot.width, slot.rows, len(data)))
        for y in range(slot.rows):
            for x in range(0, slot.width, 2):
                pos = y * slot.pitch + x
                high = slot.pixels[pos] & 240
                low = (slot.pixels[pos + 1] >> 4) if x + 1 < slot.width else 0
                data.append(high | low)
    check(ft.FT_Done_Face(face))
    check(ft.FT_Done_FreeType(library))
    original = Path("/usr/share/doc/fonts-dejavu-core/copyright").read_text()
    license_text = original.split("Files: debian/")[0].split("Copyright: ")[1]
    (Path(__file__).resolve().parents[1] / "assets" / "latin.bin").write_bytes(
        table + data + b"\nDejaVu Sans, Latin bitmap subset\n" + license_text.encode()
    )


if __name__ == "__main__":
    main()
