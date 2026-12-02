#!/usr/bin/env python3
"""Extract camera_init() and pslr_result_to_gp() verbatim for the init test.

Kept separate from extract-pentax-save-buffer.py on purpose: the two fixtures
mock different surfaces (transport vs. filesystem/driver wiring), and sharing one
generated .inc would force every mock in both tests to satisfy both bodies.
"""

import pathlib
import runpy
import sys

extract = runpy.run_path(str(pathlib.Path(__file__).with_name(
    "extract-camera-exit.py")))["extract"]

SIGNATURES = (
    "static int\npslr_result_to_gp (int result)",
    "int\ncamera_init (Camera *camera, GPContext *context)",
)

if __name__ == "__main__":
    source = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8")
    bodies = [extract(source, signature) for signature in SIGNATURES]
    pathlib.Path(sys.argv[2]).write_text(
        "/* Generated unchanged production bodies; no hardware. */\n" +
        "\n\n".join(bodies) + "\n", encoding="utf-8")
