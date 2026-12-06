#!/usr/bin/env python3
"""Render the n67 entry without changing its exact staged bootstrap."""
from pathlib import Path
from build_o66_installer import render_entry

ROOT = Path(__file__).resolve().parents[1]
FAMILY = ROOT / "watchfaces/canopus-installer-prod/xiaomi-band-9-pro"


def render():
    return render_entry(("xiaomi-band-9-pro-3.1.190",))


if __name__ == "__main__":
    (FAMILY / "main.lua").write_text(render())
