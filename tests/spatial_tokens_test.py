#!/usr/bin/env python3
"""Check the imported design palette against the native renderer."""
import json
import re
from pathlib import Path

root = Path(__file__).resolve().parents[1]
tokens = json.loads((root / "docs/ui/spatial-01.tokens.json").read_text())
theme = (root / "theme.h").read_text()
names = {"opaque": "TH_CONTENT", "ink": "TH_TEXT", "secondary": "TH_TEXT_DIM",
         "accent": "TH_SPATIAL_ACCENT", "focus": "TH_SPATIAL_FOCUS",
         "glass": "TH_SPATIAL_GLASS"}
for key, name in names.items():
    expected = int(tokens[key][1:7], 16)
    match = re.search(rf"^#define\s+{name}\s+0x([0-9a-fA-F]+)u\b", theme, re.M)
    if not match or int(match[1], 16) != expected:
        raise SystemExit(f"Spatial 01: {name} must match {tokens[key]}")
alpha = re.search(r"^#define\s+TH_SPATIAL_GLASS_ALPHA\s+(\d+)\b", theme, re.M)
if not alpha or int(alpha[1]) != int(tokens["glass"][7:9], 16):
    raise SystemExit("Spatial 01: launcher glass opacity differs from the kit")
print("Spatial 01: native text, background, accent, focus and glass match the kit")
