"""Génère assets/velin.png et assets/velin.ico (Pillow requis)."""
import io
import struct
from pathlib import Path
from PIL import Image, ImageDraw

K = 16  # l'icône est dessinée sur une grille de 64, comme celles de Kif-Kif et de P'tit Bac
S = 64 * K
root = Path(__file__).resolve().parent.parent / "assets"
root.mkdir(exist_ok=True)

CREAM, INK, WOOD = (255, 244, 224), (42, 24, 64), (222, 146, 84)
RED, YELLOW, GREEN, BLUE = (239, 91, 76), (255, 192, 70), (28, 168, 143), (74, 120, 238)


def box(d, x, y, w, h, r, fill):
    d.rounded_rectangle((x * K, y * K, (x + w) * K - 1, (y + h) * K - 1), radius=r * K, fill=fill)


def bookcase(small):
    """Une bibliothèque un peu penchée ; droite et sans détail pour les petites tailles."""
    layer = Image.new("RGBA", (S, S))
    d = ImageDraw.Draw(layer)
    box(d, 8, 5, 48, 54, 7.5, INK)
    box(d, 11.5, 8.5, 41, 47, 4.2, WOOD)
    for y in (12, 34):
        box(d, 15, y, 34, 18, 1.8, INK)
    books = [(17.5, 15.5, 8.5, 14.5, RED), (28, 13.5, 7.5, 16.5, YELLOW),
             (17.5, 35.5, 7.5, 16.5, BLUE), (27, 38.5, 9.5, 13.5, GREEN), (38.5, 36.5, 8, 15.5, RED)]
    if small:
        books.append((37.5, 15.5, 9, 14.5, BLUE))
    for x, y, w, h, color in books:
        box(d, x, y, w, h, 1.2, color)
    if not small:
        for x, y, w in ((19.5, 19, 4.5), (30, 17, 3.5), (30, 20.5, 3.5), (19.5, 39, 3.5), (29, 42, 5.5), (40.5, 40, 4)):
            box(d, x, y, w, 1.8, 0.9, (255, 255, 255))
        lean = Image.new("RGBA", (S, S))  # le livre qui penche contre les autres
        e = ImageDraw.Draw(lean)
        box(e, 40, 15, 7.2, 15, 1.2, GREEN)
        box(e, 41.9, 18.5, 3.4, 1.8, 0.9, (255, 255, 255))
        layer.alpha_composite(lean.rotate(12, Image.BICUBIC, center=(47.2 * K, 30 * K)))
        layer = layer.rotate(6, Image.BICUBIC)
    icon = Image.new("RGBA", (S, S))
    ImageDraw.Draw(icon).rounded_rectangle((0, 0, S - 1, S - 1), radius=14 * K, fill=CREAM)
    scale = 0.96 if small else 0.86
    n = round(S * scale)
    icon.alpha_composite(layer.resize((n, n), Image.LANCZOS), ((S - n) // 2, (S - n) // 2))
    return icon


icon, tiny = bookcase(False), bookcase(True)
icon.resize((256, 256), Image.LANCZOS).save(root / "velin.png")


def dib(img):
    """Entrée ICO au format bitmap (BGRA + masque) : celui qu'attendent la barre des tâches
    et l'Explorateur pour les petites tailles. Pillow n'écrit que du PNG."""
    w, h = img.size
    header = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    px = img.load()
    rows = []
    for y in range(h - 1, -1, -1):  # de bas en haut
        rows.append(b"".join(struct.pack("BBBB", px[x, y][2], px[x, y][1], px[x, y][0], px[x, y][3]) for x in range(w)))
    stride = ((w + 31) // 32) * 4
    mask = bytearray()
    for y in range(h - 1, -1, -1):
        bits = bytearray(stride)
        for x in range(w):
            if px[x, y][3] == 0:
                bits[x // 8] |= 0x80 >> (x % 8)
        mask += bits
    return header + b"".join(rows) + bytes(mask)


sizes = [16, 20, 24, 32, 40, 48, 64, 96, 256]
entries = []
for s in sizes:
    img = (tiny if s <= 24 else icon).resize((s, s), Image.LANCZOS)
    if s == 256:
        buf = io.BytesIO()
        img.save(buf, "PNG")
        entries.append((s, buf.getvalue()))
    else:
        entries.append((s, dib(img)))
out = struct.pack("<HHH", 0, 1, len(entries))
offset = 6 + 16 * len(entries)
for s, data in entries:
    out += struct.pack("<BBBBHHII", s % 256, s % 256, 0, 0, 1, 32, len(data), offset)
    offset += len(data)
(root / "velin.ico").write_bytes(out + b"".join(d for _, d in entries))
print("ok")
