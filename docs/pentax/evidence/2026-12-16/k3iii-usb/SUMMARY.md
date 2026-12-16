# K-3 III 2.20 on PC USB, 16 December 2026

Direct host session, Pentax K-3 Mark III (MTP mode), 25fb:0189, usb:001,004.
Driver 825d999b67aeb27c33284421a630a9eaacfbf046 on main. The loader records and hashes in
[USB.txt](USB.txt) and [raw.sha256](raw.sha256) distinguish the exact research-enabled
build from the default host check. Each host build passed 34 tests. The first
default-build preview returned −6 because capture was compiled out at
`camlibs/ptp2/library.c` around line 3845. The enabled build used Meson
`-Dpentax_research_capture=true`. There were no changes to the camera library.
The only edited executable used here was the standalone shutter checker during
the second speed test. Its SHA-256 was
`6224b1fa2ef0442ce8ea286ef9da9a42eb392d241b0c601452d17399be611915`.

Use UTC workstation times. Camera EXIF times run about 49 minutes ahead.
The Polaris K-1 II was on another USB controller and produced its own Mlog/Clog.
Raw inputs are local under BenroPolarisPatcher/out/bench-20261216-2113.
Run `sha256sum -c <path-to-raw.sha256>` from there to verify.
PC tests use PTP traces or the exact-model example output. No matching Polaris
events should be expected.

## Readback results

The initial mode was Manual (8), single, RAW, capture target Internal RAM.
The final check at 21:41:54 UTC confirmed all original settings, 100% battery,
live view off, retention off, no shooting, processing or task change, and USB released.
Raw operation state changed from 0 to 48 after the first capture. The activity
bits are separate in `config.c` around 9520. One extra preflight stopped before
a shutter command because it had required raw zero. Two initiations total.

| Control | Original → tested → restored | Evidence from separate reads |
| --- | --- | --- |
| ISO | 100 → 200 → 100 | D01E, 64000000 → c8000000 → 64000000 and conditions |
| Aperture | f/5 → f/5.6 → f/5 | 5007, f401 → 3002 → f401 and 50/10 → 56/10 → 50/10 |
| EV, 31 choices | 0 → +0.3 → 0 | 5010, 0000 → 2c01 → 0000 and 0/10 → 3/10 → 0/10 |
| WB | multi-auto → daylight → multi-auto | 5005, 0f80 → 0400 → 0f80 and widget |
| Tv | 25 s → 1/16000 → 25 s | Conditions and fresh D00F 1900000001000000 |

The first host EV assertion expected 333 thousandths. The reported +0.3
value encoded 300. The exposure compensation and post-restore checks were
already recorded when that assertion stopped the sequence. No EV rewrite.
The original speed probe combined SET and verification into one failure.
It reported the previous value on immediate restore. Fresh reads agreed
on 25 s. The revised probe recorded SET=0 for both changes, one target
read and three restore reads. It stops on I/O errors and caps progress at
five samples, spaced 100 ms only on mismatch. No repeated SET.
See USB.txt lines 69–95, 153–330 and 434–466. The fixture also tests a
persistent mismatch, unsupported Bulb state and a failed SET despite matching data.

## Preview and stills

- Single frame in 1.140 s, then five in 6.764 s with individual starts,
  restores and four 250 ms gaps. Six 1080×720 JPEGs decoded. Fetches took
  14–18 ms once ready. See USB.txt lines 30–68.
- Retention enabled for one session. The CLI requested 30 frames but reported
  31. All 31 JPEGs decoded at 1080×720 with distinct hashes. This failed the
  exact-count assertion. First completion at 0.999 s, last at 3.957 s,
  median gap 98.96 ms, about 10.14 fps while running. One D035 pair,
  then a fresh off check. See USB.txt lines 97–142 and 467.
- Two separate 25 s exposures, f/5 ISO 100, with `--keep`. IMGP4121.DNG
  was 30,713,783 bytes in 32.493 s and IMGP4122.DNG 30,751,763 bytes in
  34.084 s. LibRaw unpacked both 6304×4224 raw planes. EXIF exposure, ISO,
  aperture and body matched. The time includes open, capture, transfer,
  file publication and close. See USB.txt lines 344–432 for 9011,
  900B, 900D and transfer candidate cleanup 900E. No media delete command.
- Fresh sessions after capture took about 2.8 s versus about 0.55 s before.
  In second-before.ptp lines 257 and 564 the USB reads after 9001 took
  1.12 s and 1.14 s. Keep a session open for performance comparisons.
  Do not infer a camera defect from session setup cost.
- Focus drive was authorised but there was no confirmation of a lens
  observer for card A4. No movement command. Bulb and mode changes excluded.

The protocol comparison used IT2 2.6.2.5 RemoteAssistant/MtpDevice.cs
(SHA-256 e8d11ed772aad3731d7eabd0c06fb0174aae859c5a1f6d241bf73b6d046de059),
preview around 2778 and connection/conditions and disconnect around 3607–3628.
The matched signals are 1016 writes, descriptor reads, 900F conditions,
D035 live view and 9006 frame requests. See the repository's
[setting path](../../../IMAGE_TRANSMITTER_SETTING_PATH.md) for the model and UI gates.
The five-sample ceiling is a probe bound, not a claimed camera guarantee.
