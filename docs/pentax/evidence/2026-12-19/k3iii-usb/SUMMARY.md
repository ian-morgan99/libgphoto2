# K-3 III · 19 December 2026 UTC

Firmware 2.20, direct workstation USB 25fb:0189, usb:001,007. Two independent
five-frame pentax-safe-preview runs returned ten decodable 1080×720 JPEGs.
Each ended with cleanup OK. Each fresh gphoto2 settings and storage read matched
its own pre-run bytes. Manual 25 seconds, f/5, ISO 100, EV 0, multi-auto WB,
RAW, internal RAM, keep 0 and PC live view off. The battery widget reported
100% at the first check and 66% at the second. No shutter, focus or setting
writes. No restoration due.

[Loader and JPEG checks](checks.txt) use the same capture-enabled host build
of 825d999b67aeb27c33284421a630a9eaacfbf046 as [16 December](../../2026-12-16/k3iii-usb/SUMMARY.md).
The read-only preview example uses gp_camera_capture_preview and gp_camera_exit.
No new protocol or model gate. Raw logs, frames and PTP reads stay local under
patcher out/v134-install-20261219/k3 and out/v134-tester/usb. This is the driver
pin of Polaris v134. Test shutter list 268, client preview and capture on the head
separately. Direct USB does not exercise that path.
