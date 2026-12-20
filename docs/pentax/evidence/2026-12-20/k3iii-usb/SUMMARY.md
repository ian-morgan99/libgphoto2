# K-3 III 2.20 on PC USB, 20 December 2026

Private inputs are relative to BenroPolarisPatcher/out/v136-work/bench-20261220-1724. Check SHA256SUMS there. No captures or lens drive. The production camera library is unchanged.


Direct USB 25fb:0189, Meson pin 825d999b67aeb27c33284421a630a9eaacfbf046, same camlib source as v136. Checksums (checks.txt), loader.* and individual test loader logs. Init only. Baseline (initial.txt) M raw 8, 25 s, f/5, ISO 100, EV 0, RAW, internal RAM, keep 0, PC LV off, battery 66%. First (first.log) and five (five.log) yielded six different fully decoded 1080×720 frames. All seven follow-up config files equal the original. No Polaris logs apply to this USB connection.

Image Transmitter 2 2.6.2.5 RemoteAssistant/MtpDevice.cs SHA256 e8d11ed772aad3731d7eabd0c06fb0174aae859c5a1f6d241bf73b6d046de059. Lines 2460–2496 fetch 53263 (D00F), special handling for KP only. Lines 5166–5170 refresh on electronic shutter change. The 576-byte GetAllConditions payload at offset 564 after its 12-byte PTP header reports 1 in initial.ptp and after-minimal.ptp line 399. No mechanical comparison or dial flip. M has 58 speeds from 1/16000 to 30 s. Index 7 selects 1/3200, index 50 selects 6 s.

- The local test variants restrict the example to baseline 00:25 and target 1/3200 via shutterspeed. config.c 15145 and 15484 route both names to the same functions. First (speed.log) printed −1 with stale 25/1 then restored. That example overwrites SET status on conditions mismatch, so its first result cannot establish write failure.
- Trace (traced.log) and traced.ptp 498–574, 890–968 show D00F SET and GET for the change and restoration. Minimal (minimal.log) reproduced raw SET success, first conditions 25/1 while widget already 1/3200, then 1/3200 after a widget read and 200 ms sleep. No repeated SET. Restoration verified and USB released.
- Main already has checker fix 2b8b001c9. Original fixture (test-pentax-shutter-readback.log) and exact sequence (observed.log) passed offline with pinned libraries. The latter used observed.c, one stale response and one correct response with one write. No production driver change. Do not use a stale conditions sample to replace a verified M shutter property.
