#!/usr/bin/env python3
"""Source contract: every CHECK_INIT exit path must run CAMERA_UNUSED.

CHECK_INIT (libgphoto2/gphoto2-camera.c) increments pc->used. CAMERA_UNUSED
decrements it. While pc->used is non-zero, CHECK_INIT returns
GP_ERROR_CAMERA_BUSY (-110) immediately for *every* guarded entry point --
capture, get_config, set_config, wait_for_event and the rest -- so a single
function that returns without decrementing wedges the camera for the whole
session.

That happened in gp_camera_get_extra_capture_files: both of its returns skipped
CAMERA_UNUSED. The function is called after every capture to report dual-format
companions, so the leak fired on the ordinary path. Observed on a K-1 II on the
head (build astro-v122-config-name-fix-refusal-log-20261130):

    captureImageEvent:0  Path:K1II8859.JPG     <- exposure succeeded
    ARG_CAPTURE_IMAGE  0                       <- camlib accepted it
    captureImage ret -110                      <- delivery refused
    updateViewFinder enable:0 ret:-110         <- 8m46s later, unrelated call
    command 29 info shutterspeed ret -110      <- still refused 11 minutes on

The file exists on the camera and never reaches the head, and nothing recovers
because no counter is ever decremented. A bounded retry or a wait clamp cannot
help: neither decrements a counter someone else failed to decrement.

This contract checks the invariant structurally rather than pinning one
function, so a future guarded function with the same omission fails here.
"""

import os
import re
import sys


def strip_comments(source: str) -> str:
    out = []
    index = 0
    while index < len(source):
        if source.startswith("/*", index):
            end = source.find("*/", index + 2)
            index = len(source) if end < 0 else end + 2
        elif source.startswith("//", index):
            end = source.find("\n", index)
            index = len(source) if end < 0 else end + 1
        else:
            out.append(source[index])
            index += 1
    return "".join(out)


def function_bodies(source: str):
    """Yield (name, body) for every top-level function in the file."""
    lines = source.split("\n")
    index = 0
    while index < len(lines):
        line = lines[index]
        # A definition header ends with ')' at column 0..N and is followed by '{'.
        if re.match(r"^\w[\w \t\*]*\b\w+\s*\(", line) or re.match(r"^int\s*$", line):
            header_end = index
            while header_end < len(lines) and "{" not in lines[header_end]:
                if re.match(r"^\}", lines[header_end]):
                    break
                header_end += 1
            if header_end >= len(lines) or lines[header_end].strip() != "{":
                index += 1
                continue
            depth = 0
            end = header_end
            while end < len(lines):
                depth += lines[end].count("{") - lines[end].count("}")
                if depth <= 0:
                    break
                end += 1
            header = "\n".join(lines[index:header_end])
            match = re.findall(r"(\w+)\s*\(", header)
            name = match[-1] if match else "?"
            yield name, "\n".join(lines[index:end + 1])
            index = end + 1
            continue
        index += 1


def returns_after_check_init(body: str):
    """Yield (line_text, released) for each return following the last CHECK_INIT."""
    lines = body.split("\n")
    guards = [n for n, line in enumerate(lines) if "CHECK_INIT" in line]
    if not guards:
        return
    start = guards[-1]
    for offset in range(start, len(lines)):
        line = lines[offset]
        if not re.search(r"\breturn\b", line):
            continue
        preceding = "\n".join(lines[start:offset])
        # CR()/CR (run CAMERA_UNUSED on their error branch, so a guarded call
        # made through them is already accounted for.
        released = ("CAMERA_UNUSED" in preceding
                    or re.search(r"\bCR\s*\(", preceding) is not None)
        yield line.strip(), released


def main() -> int:
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    path = os.path.join(root, "libgphoto2", "gphoto2-camera.c")
    with open(path, encoding="utf-8") as handle:
        source = strip_comments(handle.read())

    failures = []
    checked = 0
    for name, body in function_bodies(source):
        for line, released in returns_after_check_init(body):
            checked += 1
            if not released:
                failures.append(f"{name}: {line[:80]}")

    # The specific regression must stay fixed, independently of the general scan.
    body = next(b for n, b in function_bodies(source)
                if n == "gp_camera_get_extra_capture_files")
    assert "CAMERA_UNUSED" in body, (
        "gp_camera_get_extra_capture_files must release pc->used; without it every "
        "guarded call returns -110 for the rest of the session")

    if failures:
        print(f"FAIL: {len(failures)} return path(s) after CHECK_INIT with no "
              "CAMERA_UNUSED/CR:")
        for item in failures:
            print(f"  {item}")
        return 1

    print(f"PASS: {checked} guarded return paths all release pc->used")
    return 0


if __name__ == "__main__":
    sys.exit(main())
