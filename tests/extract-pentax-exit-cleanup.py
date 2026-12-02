#!/usr/bin/env python3
"""Extract Pentax camera_exit() verbatim for the ASAN cleanup test.

Separate from extract-camera-exit.py, which targets the ptp2 camlib.
"""

import pathlib
import runpy
import sys

extract = runpy.run_path(str(pathlib.Path(__file__).with_name(
    "extract-camera-exit.py")))["extract"]

SIGNATURES = (
    "static int\ncamera_exit (Camera *camera, GPContext *context)",
)

if __name__ == "__main__":
    source = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8")
    bodies = [extract(source, signature) for signature in SIGNATURES]
    pathlib.Path(sys.argv[2]).write_text(
        "/* Generated unchanged production body; no hardware. */\n" +
        "\n\n".join(bodies) + "\n", encoding="utf-8")
