#!/usr/bin/env python3
"""Extract add_jpeg_quality_choices() verbatim for the Image Quality test."""

import pathlib
import runpy
import sys

extract = runpy.run_path(str(pathlib.Path(__file__).with_name(
    "extract-camera-exit.py")))["extract"]

SIGNATURES = (
    "static void\nadd_jpeg_quality_choices (CameraWidget *widget, int max_stars)",
)

if __name__ == "__main__":
    source = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8")
    bodies = [extract(source, signature) for signature in SIGNATURES]
    pathlib.Path(sys.argv[2]).write_text(
        "/* Generated unchanged production body; no hardware. */\n" +
        "\n\n".join(bodies) + "\n", encoding="utf-8")
