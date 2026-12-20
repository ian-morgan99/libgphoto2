# K-3 III 2.20 on PC USB, 20 December 2026

Private inputs are relative to BenroPolarisPatcher/out/v136-work/bench-20261220-1724. Check SHA256SUMS there. No captures or lens drive during the initial settings and preview run. The production camera library is unchanged.


Direct USB 25fb:0189, Meson pin 825d999b67aeb27c33284421a630a9eaacfbf046, same camlib source as v136. Checksums (checks.txt), loader.* and individual test loader logs. Init only. Baseline (initial.txt) M raw 8, 25 s, f/5, ISO 100, EV 0, RAW, internal RAM, keep 0, PC LV off, battery 66%. First (first.log) and five (five.log) yielded six different fully decoded 1080×720 frames. All seven follow-up config files equal the original. No Polaris logs apply to this USB connection.

Image Transmitter 2 2.6.2.5 RemoteAssistant/MtpDevice.cs SHA256 e8d11ed772aad3731d7eabd0c06fb0174aae859c5a1f6d241bf73b6d046de059. Lines 2460–2496 fetch 53263 (D00F), special handling for KP only. Lines 5166–5170 refresh on electronic shutter change. The 576-byte GetAllConditions payload at offset 564 after its 12-byte PTP header reports 1 in initial.ptp and after-minimal.ptp line 399. No mechanical comparison or dial flip. M has 58 speeds from 1/16000 to 30 s. Index 7 selects 1/3200, index 50 selects 6 s.

- The local test variants restrict the example to baseline 00:25 and target 1/3200 via shutterspeed. config.c 15145 and 15484 route both names to the same functions. First (speed.log) printed −1 with stale 25/1 then restored. That example overwrites SET status on conditions mismatch, so its first result cannot establish write failure.
- Trace (traced.log) and traced.ptp 498–574, 890–968 show D00F SET and GET for the change and restoration. Minimal (minimal.log) reproduced raw SET success, first conditions 25/1 while widget already 1/3200, then 1/3200 after a widget read and 200 ms sleep. No repeated SET. Restoration verified and USB released.
- Main already has checker fix 2b8b001c9. Original fixture (test-pentax-shutter-readback.log) and exact sequence (observed.log) passed offline with pinned libraries. The latter used observed.c, one stale response and one correct response with one write. No production driver change. Do not use a stale conditions sample to replace a verified M shutter property.

## Authorized still follow-up at 17:42 UTC

A separate direct USB release at the same pin used the verified electronic shutter setting of 1/3200 s in M. A fresh preflight showed both the property and conditions at 1/3200. One 9011 with focus 2, one 900b, six 900d reads, one 900e and session close. No focus drive or media delete. CLI used --keep. One 28,433,946-byte DNG, fully unpacked by LibRaw at 6304 × 4224. EXIF matched K-3 III, 1/3200, f/5, ISO 100. CLI elapsed 6.569 s including transfer and close.

Fresh session verified 25 s restored, no shooting, processing or task change, live view off, USB released. Raw state changed from 0 to 48 and battery widget from 66% to 100%. No inference about actual charging. Private commands, traces, hashes and decoder in BenroPolarisPatcher/out/v136-work/still-20261220-1741. No Polaris or client qualification.

## Direct USB repeat, 17:46–17:47 UTC

Two further separate captures produced 28,408,791 and 28,269,726 byte DNGs in 7.430 and 7.606 seconds including CLI transfer. Both unpacked at 6304 × 4224. Each trace showed one release, no AF drive or media delete, transfer cleanup and session close. Three distinct DNGs including the earlier exposure. All EXIF values matched 1/3200 s, f/5, ISO 100. Fresh sessions verified 25 s restored and idle after each. One earlier preflight stopped before release because the temporary script required exactly 100% battery and saw 66%. The corrected script accepted either observed value. Private checks and traces in BenroPolarisPatcher/out/v136-work/repeat-20261220-1744.
