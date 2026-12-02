#!/usr/bin/env python3
"""Extract save_buffer() and open_buffer_size() verbatim for the download test.

Same approach as extract-camera-exit.py: compile the real production bodies
against mocked transport helpers, so the test exercises the control flow we ship
rather than a copy of it. No hardware, no camera.
"""

import pathlib
import runpy
import sys

extract = runpy.run_path(str(pathlib.Path(__file__).with_name(
    "extract-camera-exit.py")))["extract"]

SIGNATURES = (
    "static uint32_t\nopen_buffer_size(pslr_handle_t camhandle)",
    "static int\nsave_buffer(pslr_handle_t camhandle, int bufno, "
    "pslr_buffer_type buftype, uint32_t jpegres, CameraFile *file)",
)

if __name__ == "__main__":
    source = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8")
    bodies = [extract(source, signature) for signature in SIGNATURES]
    pathlib.Path(sys.argv[2]).write_text(
        "/* Generated unchanged production bodies; no hardware. */\n" +
        "\n\n".join(bodies) + "\n", encoding="utf-8")
