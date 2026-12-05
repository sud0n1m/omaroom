#!/usr/bin/env python3
"""Render the three hand-drawn SVGs at actual pixel size on two backgrounds.

Requires rsvg-convert and ImageMagick. Fonts are used only for sheet annotations,
never in the icon assets. Run from any working directory.
"""
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
SIZES = (16, 32, 48, 128, 256)
CENTERS = (254, 334, 430, 570, 810)
FONT = subprocess.check_output(["fc-match", "-f", "%{file}", "sans"], text=True).strip()
with tempfile.TemporaryDirectory(prefix="omaroom-candidates-") as temp:
    cmd = ["magick", "-size", "990x2040", "xc:#0c0b0c", "-font", FONT]
    for panel, (bg, fg, muted, label) in enumerate((
        ("#0c0b0c", "#FAFCFB", "#b59790", "LAST HORIZON / #0c0b0c"),
        ("#f4f1ec", "#241f22", "#584e51", "LIGHT / #f4f1ec"),
    )):
        top = panel * 1020
        cmd += ["-fill", bg, "-draw", f"rectangle 0,{top} 989,{top+1019}"]
        def label_at(x, y, text, size, color):
            cmd.extend(["-fill", color, "-pointsize", str(size), "-draw", f"text {x},{y} '{text}'"])
        label_at(36, top + 54, "OMAROOM / Three directions", 26, fg)
        label_at(36, top + 90, label + "   /   Actual pixel sizes", 13, muted)
        for size, x in zip(SIZES, CENTERS):
            label_at(x - 18, top + 130, f"{size} px", 13, muted)
        for row, (candidate, name, detail) in enumerate((
            ("a", "A / OZ", "Shared O + Z rails"),
            ("b", "B / Focus", "One tile in a lens"),
            ("c", "C / Chorus", "Three voices, one tile"),
        )):
            cy = top + 280 + row * 280
            label_at(36, cy - 4, name, 16, fg)
            label_at(36, cy + 24, detail, 13, muted)
            for size, x in zip(SIZES, CENTERS):
                png = str(Path(temp) / f"{candidate}-{size}.png")
                subprocess.run([
                    "rsvg-convert", "-w", str(size), "-h", str(size),
                    str(HERE / f"omaroom-{candidate}.svg"), "-o", png,
                ], check=True)
                cmd += [png, "-geometry", f"+{x-size//2}+{cy-size//2}", "-composite"]
    cmd += [str(HERE / "preview.png")]
    subprocess.run(cmd, check=True)
print(HERE / "preview.png")
