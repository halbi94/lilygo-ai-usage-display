"""Combines the simulator's screenshots into two overview images."""
import glob, os, re
from PIL import Image, ImageDraw, ImageFont

def natural(p):
    return [int(t) if t.isdigit() else t for t in re.split(r"(\d+)", os.path.basename(p))]

def sheet(pattern, out, cols):
    files = sorted(glob.glob(pattern), key=natural)
    if not files:
        return
    scale, pad, label_h = 2, 24, 30
    w, h = 320 * scale, 170 * scale
    rows = (len(files) + cols - 1) // cols
    img = Image.new("RGB", (cols * (w + pad) + pad, rows * (h + label_h + pad) + pad), (238, 238, 238))
    draw = ImageDraw.Draw(img)
    try:
        font = ImageFont.truetype("DejaVuSans.ttf", 18)
    except OSError:
        font = ImageFont.load_default()
    for i, f in enumerate(files):
        x = pad + (i % cols) * (w + pad)
        y = pad + (i // cols) * (h + label_h + pad)
        img.paste(Image.open(f).resize((w, h), Image.NEAREST), (x, y))
        name = os.path.splitext(os.path.basename(f))[0].split("_", 2)[2].replace("_", " ")
        draw.text((x, y + h + 5), name, fill=(60, 60, 60), font=font)
    img.save(out)
    print("wrote", out)

sheet("out/theme_*.ppm", "out/color-schemes.png", 2)
sheet("out/state_*.ppm", "out/screens.png", 3)
