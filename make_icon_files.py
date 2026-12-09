"""Creates pyir_icon.png and a multi-size pyir_icon.ico from the logo painted in pyir_widgets.
Run once after changing the logo:   python make_icon_files.py"""
import os, struct, sys
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
from pathlib import Path
from PySide6.QtCore import QBuffer, QByteArray, QIODevice, Qt
from PySide6.QtGui import QGuiApplication, QImage, QPainter
import pyir_widgets as w

app = QGuiApplication(sys.argv)
here = Path(__file__).resolve().parent
sizes = (16, 24, 32, 48, 64, 128, 256)
pngs = []
for sz in sizes:
    img = QImage(sz, sz, QImage.Format.Format_ARGB32)
    img.fill(Qt.GlobalColor.transparent)
    p = QPainter(img)
    w._paint_logo(p, sz)
    p.end()
    ba = QByteArray()
    buf = QBuffer(ba)
    buf.open(QIODevice.OpenModeFlag.WriteOnly)
    img.save(buf, "PNG")
    pngs.append(bytes(ba))
    if sz == 256:
        img.save(str(here / "pyir_icon.png"))
head = struct.pack("<HHH", 0, 1, len(sizes))
offset = 6 + 16 * len(sizes)
entries = b""
for sz, data in zip(sizes, pngs):
    entries += struct.pack("<BBBBHHII", sz % 256, sz % 256, 0, 0, 1, 32, len(data), offset)
    offset += len(data)
(here / "pyir_icon.ico").write_bytes(head + entries + b"".join(pngs))
print("written pyir_icon.png and pyir_icon.ico (sizes", sizes, ")")
