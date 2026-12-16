"""Assemble the rendered .ppm screens into one PNG contact sheet (needs Pillow)."""
import glob
import os
import sys

from PIL import Image, ImageDraw

src, dst = sys.argv[1], sys.argv[2]
files = sorted(glob.glob(os.path.join(src, "*.ppm")))
scale, cols = 2, 3
w, h = 240 * scale, 135 * scale
rows = (len(files) + cols - 1) // cols
sheet = Image.new("RGB", (cols * (w + 20) + 20, rows * (h + 36) + 20), (60, 60, 60))
draw = ImageDraw.Draw(sheet)
for i, f in enumerate(files):
    im = Image.open(f).resize((w, h), Image.NEAREST)
    x = 20 + (i % cols) * (w + 20)
    y = 20 + (i // cols) * (h + 36)
    sheet.paste(im, (x, y + 16))
    draw.text((x, y), os.path.basename(f)[:-4], fill=(255, 255, 255))
sheet.save(dst)
