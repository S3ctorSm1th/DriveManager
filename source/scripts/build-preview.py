#!/usr/bin/env python3
"""Bundle the desktop preview into one offline HTML file."""
import argparse
import base64
import mimetypes
from pathlib import Path

root = Path(__file__).resolve().parents[1] / "preview"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path, help="Path to the bundled HTML")
args = parser.parse_args()
html = (root / "index.html").read_text()
style = (root / "style.css").read_text()
script = (root / "app.js").read_text()
for asset in sorted((root / "assets").iterdir()):
    kind, _ = mimetypes.guess_type(asset)
    url = f"data:{kind};base64,{base64.b64encode(asset.read_bytes()).decode('ascii')}"
    reference = f"assets/{asset.name}"
    style = style.replace(reference, url)
    script = script.replace(reference, url)
html = html.replace('<link rel="stylesheet" href="style.css">', f"<style>\n{style}</style>")
html = html.replace('<script src="app.js" defer></script>', "")
html = html.replace("</body>", f"<script>\n{script}</script>\n</body>")
args.output.parent.mkdir(parents=True, exist_ok=True)
args.output.write_text(html, encoding="utf-8")
