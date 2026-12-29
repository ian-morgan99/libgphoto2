# Pentax support: executable development plan

## K-3 III 2.20 · 27 December 2026

[PC USB evidence](docs/pentax/evidence/2026-12-27/k3iii-usb/SUMMARY.md) for 9243c10e4. Bracketing descriptor lifetime and four empty Custom Image menus fixed. Four physical harness checks, restored settings, one unpacked DNG and post-shot preview passed. No outstanding restoration. Polaris integration and other bodies pending.

## K-1 II 2.51 locked Bulb · 22 December 2026

Physical PC test passed for the locked 20 s timer. Next measure the extra conditions read during preview and check M → B → M on the physical dial before adopting the change on Polaris. Keep K-3 III writable timers separate. No physical capture or duration claim.

## K-01 MSC · 21 December 2026

Keep the K-01 on PC in MSC for the next manual-mode check. Confirm dial M, timed shutter and actual ISO before any writes. Verify one advertised full-stop ISO change and exact restoration, stopping on mismatch. Then test shutter and aperture independently. Use a registered matched-stack candidate on Polaris for #379 only after the PC checks. Verify USB, SCSI discovery, Clog and Mlog 286 before attempting a capture. Native live view remains unavailable through this camlib.

## K-3 III 2.20 direct USB · 20 December 2026

Use the bounded checker from 2b8b001c9 for the next bench window. Direct USB reproduced a stale conditions sample after a verified 1/3200 setting. The first widget read already agreed. No second SET was needed. Still to test on Polaris and with mechanical shutter. Three direct RAW captures verified 1/3200 in EXIF and restored 25 s after each. [Evidence](docs/pentax/evidence/2026-12-20/k3iii-usb/SUMMARY.md).

## K-3 III direct USB · 19 December 2026

The v134 driver pin passed two five-frame preview runs on the PC. Next verify shutter list 268 and preview reconnect on Polaris. [Evidence](docs/pentax/evidence/2026-12-19/k3iii-usb/SUMMARY.md).

## K-1 II live preview and ISO follow-up, 2026-12-14

The K-1 II PC bench reproduced a malformed successful preview response at the
v130 driver pin. The ptp2 change allows one replacement within the existing
preview budget. Replay against the physical camera distinguishes recovery,
persistent corruption and normal delivery. See the dated entry in
`docs/pentax/REAL_HARDWARE_TEST_LOG.md`. The next consumer gate is preview
start, sustained delivery, concurrent controls and stop on the packaged head.
Track ISO 100 → 200 separately. The direct test failed to change live conditions
and independently confirmed ISO 100 after restoration.

Status: canonical plan, revision 2026-08-21

All physical-camera activity is also recorded chronologically in
`docs/pentax/REAL_HARDWARE_TEST_LOG.md`. Updating that log is part of completing
any real-hardware test; the plan status table is not a substitute for it.

The normative feature target is
`docs/pentax/IMAGE_TRANSMITTER_CAPABILITY_MATRIX.md`. Work closes its rows in
tier order. DeviceInfo is evidence about advertisement only; it does not
replace the IMAGE Transmitter model gates or direct-request matrix.

## Progress ledger

| Date | Work | Result | Evidence / next gate |
|---|---|---|---|
| 2026-11-22 | K-01 MSC detection on PC, patcher #378/#379 and driver PR #168 | Duplicate 645D detection reproduced on 9669e360e and removed on dd676defb. Validator passed on the real K-01. | Shutter, aperture and ISO read successfully. ISO 800 to 400 failed on both builds. Original 800 verified on reconnect. Qualify the packaged driver on Polaris separately. |
| 2026-10-29 | Individual static audit: Ricoh WG-M2 PTP (`25fb:210b`) | FAIL-CLOSED / GENERIC ONLY | No IT2 2625 model branch exists. Shared VID/name similarity cannot inherit GR III or Pentax controls; the lookup rejects it before vendor capability selection. |
| 2026-10-29 | Individual static audit: Pentax Optio W90 PTP (`0a17:00f7`) | FAIL-CLOSED / GENERIC ONLY | No IT2 2625 model branch or modern Pentax vendor identity exists. The lookup rejects it before any modern capability or opcode path is selected. |
| 2026-10-29 | Individual static audit: Pentax Optio 43WR PTP (`0a17:000d`) | FAIL-CLOSED / GENERIC ONLY | No IT2 model branch or modern Pentax vendor identity exists. The lookup rejects it before any modern capability or opcode path is selected. |
| 2026-10-29 | Individual static audit: Ricoh GR IIIx PTP (`25fb:2115`) | FAIL-CLOSED / GENERIC ONLY | IT2 lists only GR III model 78350 and the known `0x210f` PID. GR IIIx does not inherit the `0x9017` contract from a name prefix; support requires a distinct source or hardware audit. |
| 2026-10-29 | Individual static audit: Pentax K-01 PTP (`25fb:0131`) | FAIL-CLOSED / GENERIC ONLY | No IT2 model branch exists. The PTP identity is kept separate from the `25fb:0130` MSC/SCSI legacy path and cannot inherit 645D or modern Pentax controls. |
| 2026-10-29 | Individual static audit: Pentax K-3 II PTP (`25fb:017b`) | FAIL-CLOSED / NO IT2 CONTRACT | No IT2 2625 model branch exists; PID/name similarity must not inherit K-3 controls. Generic PTP only; any future support needs a newer normative client or direct protocol evidence. |
| 2026-10-29 | Individual static audit: Ricoh GR III (`25fb:210f`, IT2 78350) | PASS / HARDWARE OPEN | IT2 single-slot/new-transfer/new-focus/movie and Tv/Av bracket flags match; Pentax K-3 III family, card-writing, PC-LV, composition, CI, colour, and file-format gates remain off. Next gate is direct Ricoh read-only identity/descriptor/focus verification. |
| 2026-10-29 | Individual static audit: Pentax KF (`25fb:018e`, IT2 78520) | PASS / HARDWARE OPEN | IT2 single-slot/new-transfer/movie and old-focus flags match; dual-slot, PC-LV, bracketing, composition, CI, colour, and writing-file-format gates remain off. Next gate is direct read-only identity/descriptor/focus verification. |
| 2026-10-29 | Individual static audit: Pentax 645Z (`25fb:0167`, IT2 77840) | PARTIAL / FORMAT GATE OPEN | IT2 dual-slot/old-focus/exposure-bracket contract matches. The generic `CamWritingFileFormat` and TIFF enum are source evidence only; current libgphoto2 keeps the `0xd01b` widget withheld pending a direct descriptor/payload audit. |
| 2026-10-29 | Individual static audit: Pentax 645D (`25fb:0130`, IT2 77320) | PASS / HARDWARE OPEN | IT2 `645D` branch matches extension 0, dual-slot, and old-focus/card-writing flags; the shared K-01 MSC/SCSI PID is kept name-gated. Next gate is direct read-only identity/descriptor verification. |
| 2026-10-29 | Individual static audit: K-3 III Monochrome (`25fb:018f`, IT2 78550) | PASS / HARDWARE OPEN | Specific IT2 branch and K-3 III-family controls match; colour temperature remains disabled and the model is not collapsed into 78420. Covered by the model contract and public colour-control fixture; next gate is direct read-only identity/descriptor/focus verification. |
| 2026-10-29 | Individual static audit: Pentax KP (`25fb:017f`, IT2 78380) | PASS / HARDWARE OPEN | IT2 single-slot/new-transfer/new-focus/movie, Tv/Av bracket, and composition flags match; card-writing, file-format, PC-LV, CI, colour, and K-3 III family gates remain off. Covered by the model contract fixture; next gate is direct read-only identity/descriptor/focus verification. |
| 2026-10-29 | Individual static audit: Pentax K-70 (`25fb:017d`, IT2 78370) | PASS / HARDWARE OPEN | IT2 single-slot/new-transfer/movie and old-focus flags match; dual-slot, file-format, PC-LV, bracketing, composition, and K-3 III controls remain off. Covered by the model contract fixture; next gate is direct read-only identity/descriptor/focus verification. |
| 2026-10-29 | Individual static audit: Pentax K-3 (`25fb:0165`, IT2 77760) | PASS / HARDWARE OPEN | IT2 model branch and all capability flags match the table; old-focus `0x9016` and dual-slot/card-writing are retained, while K-1 direct-LV and K-3 III advanced gates remain off. Covered by the model contract fixture; next gate is direct read-only identity/descriptor/focus verification. |
| 2026-10-29 | Individual static audit: Pentax K-1 (`25fb:0179`, IT2 77970) | PASS / HARDWARE OPEN | IT2 dual-slot/new-transfer/movie, old-focus `0x9016`, direct-LV start, card-writing, and writing-file-format flags match. The K-1 remains separate from K-1 II's `0182` MSC personality and from K-3 III's new-focus gates; next gate is direct read-only identity/descriptor/focus verification. |
| 2026-10-29 | Individual static audit: Pentax K-1 Mark II (`25fb:0183`, IT2 78400) | PASS / HARDWARE PARTIAL | PTP `0183` matches the dual-slot/new-transfer/movie, old-focus `0x9016`, direct-LV, card-writing, and writing-file-format contract; MSC `0182` remains storage-only. Existing hardware evidence covers lifecycle, preview, core exposure, and one capture/transfer; old-focus, repeat-capture, and full-format gates remain open. |
| 2026-10-29 | Individual static audit: Pentax K-3 Mark III (`25fb:0189`, IT2 78420) | PASS / HARDWARE PARTIAL | Exact IT2 branch matches dual-slot/new-transfer/movie, new-focus `0x9017`, bracketing, composition, CI, colour, PC-LV, slot, card-writing, and file-format gates. Existing direct-PC evidence is bounded; remaining source-authorised controls and Polaris qualification stay open. |
| 2026-10-29 | Individual boundary audit: K-1 II MSC personality (`25fb:0182`) | FAIL-CLOSED / STORAGE ONLY | The PTP-list row names the MSC personality but does not receive the `0183` IT2 vendor contract. The lookup rejects it for research-capable PTP control; reconnect in `0183` PTP mode for control testing. |
| 2026-10-29 | Non-SCSI IT2 model catalogue (summary only) | SUPERSEDED BY INDIVIDUAL RECORDS | The model-contract fixture covers every current modern identity and generic-only exclusion, but the authoritative work records are the separate per-row audits above and in `docs/pentax/IMAGE_TRANSMITTER_CAPABILITY_MATRIX.md`. No combined row is a substitute for a body-specific hardware gate. |
| 2026-10-30 | Clean host artifact and K-1 II USB-only inventory | BUILD PASS / DETECTION ONLY | Clean SHA `f97110d9272e24cf242830e83b4105092a0fdde4`; scripted configure/build/20 tests/isolated install passed. At 16:22:21Z, `25fb:0183` detected at `usb:001,006` using the exact installed core/camlib/iolib. No PTP session or firmware query; not a settings/lag/reconnect test. Logs/hashes: `docs/pentax/evidence/2026-10-30/issue-33-session/`. |
| 2026-10-30 | #33/#138 fail-closed Pentax session recovery and reproducible host build | MAIN SOURCE FIX / 20 HOST TESTS PASS / REVIEW AND HARDWARE PENDING | 84 actual-startup-loop cases; busy/unknown/candidate state blocks close/reset, first failures stop recovery, post-reopen observations required, failed-init host allocations released without camera commands. Generic recovery preserved. No new branch or firmware. Start at `docs/pentax/K1II-SESSION-SAFETY-HANDOFF.md`; run `bash tests/run-pentax-host-check.sh` only from clean main. |
| 2026-10-30 | #138 ordinary Pentax disconnect safety | MAIN SOURCE FIX / HOST REGRESSION PASS / HARDWARE PENDING | Removed automatic CameraShutdown, preserved ordered cleanup and prior errors, and now reports failed Pentax CloseSession. Actual-function mock covers 31 scenarios; 19/19 hardware-free Meson tests pass. No new branch or camera session. Separate stale-session reset review and K-1 II/K-3 III reconnect qualification remain open; see `docs/pentax/PENTAX-DISCONNECT-SAFETY.md`. |
| 2026-10-29 | K-1 / K-1 II shared IMAGE Transmitter 2 capability contract | STATIC CODE COMPLETE / K-1 HARDWARE GATE OPEN | Commit `d24819dbe187cbbccc1db7c5595921e77e8d47fc` makes the shared old-focus, format/control, and direct-preview-start contract table-driven; the K-1 and K-1 II capability rows are asserted equal so a model-specific fork cannot drift silently. Normal and research builds pass; K-1 physical preview, capture, setting round-trip, and focus qualification remain open. |
| 2026-10-19 | #104 `0xd018` form-less-descriptor relaxation (`_pentax_prop_get`) | CODE COMPLETE / HARDWARE GATE OPEN | The named `pentaxcolortemperature` control was unreachable on the K-3 III while the raw property read and wrote cleanly. Guard now admits only a `GetSet` scalar with `FormFlag == None`; empty-enumeration properties still fail closed. Next gate: re-qualify the named control on the K-3 III in a build containing this change, and re-confirm `0xd024`–`0xd026` remain withheld. Evidence: `docs/pentax/REAL_HARDWARE_TEST_LOG.md` 2026-10-19. |
| 2026-09-22 | Polaris o-v12e K-3 III capture-completion observation | DOWNSTREAM INTEGRATION EVIDENCE ONLY | A packaged build from libgphoto2 `38d6e2fcb` transferred the completed file but held `gp_camera_capture()` for about 63 seconds before returning busy. This disproves broad activity/+104 as an API-completion predicate in that integration, but is not a direct-libgphoto hardware qualification. Source: [patcher #122 handover](https://github.com/ian-morgan99/benro-polaris-firmware-patcher/issues/122#issuecomment-5782034902). The next-shutter safety predicate remains a separate physical gate. |
| 2026-08-21 | Canonical plan review and cloud publication | PASS | Commit `9ca537595`; obsolete workspace plans moved to `archive/` |
| 2026-08-21 | M0 repository, tool, and camera inventory | PARTIAL | Repository/tool inventory PASS; target hardware BLOCKED; see `docs/pentax/evidence/2026-08-21/M0.1/` |
| 2026-08-21 | P1 client-side protocol extraction | PARTIAL | Passive USB and limited warm-session observations exist; official-client handshake trace and capture/transfer traces remain BLOCKED |
| 2026-08-21 | P2 wrappers and guarded session state | PARTIAL HARDWARE PASS | `0x9001` and `0x9006` have bounded warm-session evidence; all capture/transfer and dormant wrappers remain hardware-blocked |
| 2026-08-21 | P3 vendor lifecycle | CONTROLLED CHECKPOINT PASS / BLOCKED | Warm-state and 3/3 explicitly ready cold starts passed; two earlier less-controlled restarts returned `0x2002`; exact readiness prerequisite and the 10+10/50-cycle gates remain open |
| 2026-08-21 | P4 preview path | PARTIAL HARDWARE PASS | A 50-frame paced warm-session soak passed with cleanup; cold-start lifecycle and 500-frame gates remain |
| 2026-08-21 | P5 capture and transfer state machine | COMPILE PASS | JPEG/RAW/cancel camera gate BLOCKED |
| 2026-08-21 | Obsolete `pentaxmodern` prototype | ARCHIVED | Removed stale build registrations; source retained under workspace `archive/obsolete-source/` and in Git history |
| 2026-08-21 | Pentax parser/transfer-buffer unit tests | PASS | Fresh container compile plus `test-pentax-utils` 1/1 PASS |
| 2026-08-21 | Autotools/source-distribution path | PASS | Removed stale invalid Makefile text; `autoreconf`, configure, and `make dist-xz` PASS; archive contains Pentax utility source |
| 2026-08-21 | Candidate-transfer finalization audit | CORRECTED | New 0x900B–0x900D path now finalizes with GETDATA 0x900E; 0x9003 retained only for legacy object path |
| 2026-08-21 | Multi-block transfer audit | CORRECTED | Operation 3 now consumes repeated bounded 0x900D blocks before requesting the next file command |
| 2026-08-21 | Live-view ownership audit | CORRECTED | Read and retain original 0xD035 value; restore on frame error, malformed frame, and exit; retry restoration during exit after a transient failure |
| 2026-08-21 | B1 candidate-source provenance and safety | PARTIAL PASS | Polaris `6210741`; clean/dirty/archive/version/security preflights PASS; ARM/QEMU/repack BLOCKED without FwPkt |
| 2026-08-21 | Transfer state machine fault injection | PASS | Callback-driven command/block machine; sequencing, seeks, multi-block, malformed, transport, cancel, timeout, and ownership paths pass ASan/UBSan |
| 2026-08-21 | P6 configuration-path audit | DOCUMENTED | Six required settings already have descriptor-gated ptp2 handlers; vendor structures withheld pending real descriptors; see `docs/pentax/PENTAX_CONFIGURATION.md` |
| 2026-08-21 | B2 runtime-shim policy audit | PARTIAL PASS | Polaris R5-II storage/capturetarget shims now require an exact R5 II abilities model and fail closed for Pentax/unknown cameras; native and ARM policy tests PASS; full loader/QEMU/repack remain BLOCKED without FwPkt |
| 2026-08-21 | Candidate filename security audit | PASS | UTF-16 parser rejects separators, non-ASCII/control input, empty names, overflow, and reserved `.`/`..` path components; regression fixtures pass sanitizers |
| 2026-08-21 | B2 complete-loader cross-build | PASS | Polaris `2b505c7`; full Stage-2 loader plus exact-model policy compiles as ARM EABI5 shared object with `-Werror`; execution/package gates remain BLOCKED without FwPkt |
| 2026-08-21 | Legacy capability-claim audit | CORRECTED | Replaced speculative checkmark table and K-3 III/Monochrome PID conflation with implementation-vs-hardware evidence matrix; original moved to workspace archive |
| 2026-08-21 | Pentax live-view framing audit | CORRECTED | Dedicated bounded JPEG parser now requires complete SOI/EOI and rejects missing/trailing/truncated markers; parser fixtures pass sanitizers |
| 2026-08-21 | H1.1 K-3 III passive/read-only discovery | PASS | Real firmware 2.20: MTP `25fb:0189`, CD-ROM `25fb:018a`, exact DeviceInfo model, Microsoft extension `0x6`, SD1/SD2; no mutation commands; serial redacted |
| 2026-08-21 | K-3 III routing correction | HARDWARE PASS | Moved hardware-proven `0189` from legacy USB-SCSI camlib to ptp2; exact model state gates lifecycle/config routing despite Microsoft MTP extension ID |
| 2026-08-21 | H1.2 vendor lifecycle and descriptors | CONDITIONAL PASS | One warm-state lifecycle exposed and then hid Pentax properties, but cold-start repetition failed with `0x2002`; the result proves one session, not a stable handshake |
| 2026-08-21 | Post-enable DeviceInfo cache audit | CORRECTED | Normal config listing initially saw only pre-vendor properties; candidate now atomically refreshes after enable and rolls vendor mode back on refresh/fixup failure |
| 2026-08-21 | Read-only configuration widgets | PARTIAL PASS | Aperture, exposure compensation, and shutter decode correctly; Pentax white-balance vendor labels required effective-vendor routing correction; ISO/focus remain withheld |
| 2026-08-21 | H1.3 single live-view frame | PASS | Valid 1080x720 JPEG returned; disposable host file only; `0xd035` independently verified restored to 0; see evidence record |
| 2026-08-21 | Safe multi-preview harness | IMPLEMENTED | Fixed-model, explicit-port, 1..500-frame tool retains no images, validates complete JPEGs in memory, exposes no setters/capture/delete path, and always runs camera exit cleanup |
| 2026-08-21 | Initial multi-preview timing probe | PARTIAL | Two valid frames followed by frame-3 preview error under an unpaced loop; cleanup ran; harness now uses conservative 250 ms pacing and reports exact failure stage |
| 2026-08-21 | Paced multi-preview probe | PASS | 10/10 complete in-memory JPEGs with 250 ms pacing; no retained images; explicit camera exit succeeded |
| 2026-08-21 | Paced preview soak | PASS | 50/50 complete in-memory JPEGs with 250 ms pacing; no retained images or shutter/card operations; strengthened camera exit reported cleanup success |
| 2026-08-21 | Exit error propagation audit | CORRECTED | Pentax exit continues vendor/session cleanup but now preserves a live-view restoration failure instead of allowing successful vendor disable to mask it |
| 2026-08-21 | First cold-restart config read | FAIL-CLOSED | Camera returned `0x2002` to vendor enable after power cycle; driver sent no later Pentax opcode and exposed generic MTP only; restart-state requirement remains unknown |
| 2026-08-21 | Controlled clean-start shutter read | PASS (3/3) | All first enables succeeded with flags 0; read-only `0x1014` descriptor for `0xd00f` reported current 1 second and 55 choices; all disable/exits succeeded; exact readiness prerequisite and larger lifecycle gates remain open |
| 2026-08-21 | Controlled warm reconnect shutter read | PASS (3/3) | Three independent powered-on sessions each performed one enable, one `0xd00f` descriptor read, one disable, and clean exit; current value remained 1 second; larger lifecycle gates remain open |
| 2026-08-21 | IMAGE Transmitter wake-up audit | NO WAKE COMMAND FOUND | Client opens WPD and immediately sends `0x9001`; post-connect `0x900f` polling maintains a live session; `0x9002` is explicit shutdown only; USB trace still required to reveal WPD-managed session traffic |
| 2026-08-21 | Manual-mode full config snapshots | READ-ONLY PASS | Three 777-line trees were byte-identical after serial/clock/battery normalization; zero setter opcodes; stable decoded and raw vendor-property baseline recorded in H1.4 |
| 2026-08-21 | First bounded K-3 III focus drive | INCONCLUSIVE / STOPPED | Source-derived minimum Near action made no retries but returned `GP_ERROR_IO`; Far was correctly withheld; add stage-specific raw response logging and record AF/MF plus observed movement before another probe |
| 2026-08-21 | Second bounded Near diagnostic | INCONCLUSIVE / STOPPED | Repeated `GP_ERROR_IO` before the instrumented `0x900f`/`0x9017` calls; Far withheld; harness now labels init, action retrieval, and setter stages before any third attempt |
| 2026-08-21 | Final stage-labelled focus diagnostic | BLOCKED AT INIT | Failed at `camera-init` before action retrieval or the focus setter; no `0x900f`/`0x9017` focus-path evidence and no Far command; resume lifecycle/recovery diagnosis before focus work |
| 2026-08-21 | Init-only check after clean power cycle | FAIL / STOPPED | Camera fully disappeared and re-enumerated at a new address after normal-screen readiness, but exact-model init-only harness still returned `GP_ERROR_IO`; instrument initialization substages/raw responses before more hardware commands |
| 2026-08-21 | Container isolation correction | PASS | Combining bus enumeration visibility with an explicit grant for the single USB node produced clean init, vendor flags 0, cleanup, and zero retries; prior init failures were host device-cgroup artifacts |
| 2026-08-21 | Correctly isolated minimum Near | HOST CRASH AFTER TRANSPORT | No transport error appeared before a null `alreadyset` dereference after the focus call; fix compiles and passes focused plus ASan/UBSan tests; record physical observation before Far or repeat |
| 2026-08-21 | Correctly isolated Near observation | NO PHYSICAL MOVEMENT | Operator saw and heard no lens movement; instrument actual `openAvNum`, computed displacement, and raw response before direction reversal or any increase |
| 2026-08-21 | Instrumented minimum Near | TRANSPORT PASS / PHYSICAL PENDING | `openAvNum=28` produced source-derived displacement `+23`; K-3 III returned PTP OK `0x2001`, zero retries, clean exit; record movement observation before Far or increase |
| 2026-08-21 | Minimum Near physical direction | PASS | Operator confirmed `0x9017(+23)` moved the 24–70 focus nearer; permits one equal source-derived Far reversal, still with no retry/escalation |
| 2026-08-21 | Minimum Far reversal | TRANSPORT PASS / PHYSICAL PENDING | Fresh `openAvNum=28` produced `-23`; camera returned PTP OK `0x2001`, zero retries, clean exit; record visible Far movement before closing bidirectional gate |
| 2026-08-21 | Bounded bidirectional focus | PASS (QUALITATIVE) | `+23` moved nearer and `-23` moved farther by approximately the same small amount; both returned `0x2001`, zero retries, clean exits; no calibrated-distance or larger-step claim |
| 2026-08-21 | Bulb-mode full config snapshots | READ-ONLY PASS (2/2) | Both returned 700 lines; exact audit sent zero setters/focus/capture; `0xd00f` becomes a 1–600 s timer domain (current 300), while `0xd013` narrows to 3 choices/current 0; see H1.6 |
| 2026-08-21 | B-mode ISO 3200→1600→restore | INTERRUPTED BEFORE RESTORE | PTP read-back and camera display confirmed `0xd01e` is ISO and changed to 1600; camera then lost USB/power with a flat battery before restore container launch, so no 3200 restore was sent; restore is the next mandatory action after charging |
| 2026-08-21 | H0 interrupted ISO restoration | PASS | After charging, display and a guarded PTP read confirmed retained 1600; exactly one write restored advertised value 3200; a fresh PTP session and operator display confirmation both reported 3200; USB ownership was released cleanly |
| 2026-08-21 | B/Astro condition parser and read-only status | OFFLINE PASS / HARDWARE PENDING | Bounded `0x900f` parser covers activity, raw modes, ISO, Bulb timer, Astro phase/errors/limit, and changeability flags; 508/532-byte boundary fixtures and ptp2 build pass; one status widget performs one read and no write |
| 2026-08-21 | R0 public capture containment | OFFLINE PASS | K-1 II/K-3 III advertise no capture/preview/trigger operations; default dispatch fails before vendor capture operations; explicit compile-time research macro only; default two-camlib build, research build, abilities regression, and ASan/UBSan fixture pass; restricted full suite 7/10 with the same three environment/subset failures already recorded |
| 2026-08-21 | H1.7 K-1 II initial read-only gate | PASS | Firmware 1.02 PC-P mode is hardware-confirmed as `25fb:0183`, Imaging/PTP, exact model; vendor flags `0x00000003`; one 568-byte condition snapshot parsed safely; PC-P hides the settings display, so values remain uncorrelated; no writes/focus/preview/capture/transfer/delete/reset; see H1.7 |
| 2026-08-21 | K-1 II manual-reference DNG download | PASS | Operator-created `K1II8664.DNG` downloaded through standard object path, 38,468,076 bytes, hashed, EXIF parsed, temporary copy deleted, card untouched; ISO 200 agrees across display/status/EXIF; raw exposure mode 21 is a provisional Program AE correlation; see H1.7 |
| 2026-08-21 | H1.8 K-1 II B-mode read-only baseline | PASS (2/2) | Two 188-line configuration snapshots normalized identically after clock/battery removal; each 568-byte condition response reported raw exposure mode 9, ISO 200, Bulb timer 30/1, and inactive Astro/error state; exact audits found zero setters/focus/preview/capture/transfer/delete/reset; only five generic descriptors were exposed; see H1.8 |
| 2026-08-21 | H1.9 K-1 II MSC baseline | PASS | Hardware-confirmed `25fb:0182` storage-only personality with one populated and one empty LUN; misleading volume label; newest-by-mtime DNG hashed read-only for a future cross-backend transfer comparison; see H1.9 |
| 2026-08-21 | H1.10 K-1 II LV control discovery | READ-ONLY PASS | Source-derived `0xd009`, `0xd036`, and `0xd037` returned validated 720×480 geometry, centred 8-byte AF position, and zoom-off value 1; no setters, preview, focus, or capture; see H1.10 |
| 2026-08-21 | H1.11 K-1 II direct descriptor sweep | READ-ONLY PASS 2/2 | Seven conventional properties were byte-stable across individual fresh sessions; corrected drive mode to UINT32; focus-peaking and PC-LV descriptors are stable nonstandard payloads and remain withheld; see H1.11 |
| 2026-08-21 | H1.12 K-1 II single preview | REPRODUCIBLE FAIL-CLOSED | Cardless and inserted-card exact-model attempts both returned the same unlocalized `GP_ERROR_IO`, retained no frame, made no retry, and released USB; card absence is ruled out as sole cause; instrument every start/frame/restore/disable substage before another attempt; see H1.12 |
| 2026-08-21 | H1.13 K-1 II instrumented preview | START/RESTORE PASS; FRAME NOT READY | Exact stages localized failure: empty `0xd035` pre-read, direct start `0x2001`, first frame `0xa008`/NoUpdateImage, explicit stop restore `0x2001`; implement bounded 33 ms polling for only `0xa008`; see H1.13 |
| 2026-08-21 | H1.14 K-1 II bounded single preview | PASS | Only `0xa008` retried under 30-attempt/1.5 s/cancellation bounds; valid 31,126-byte JPEG arrived on attempt 10 after 312 ms; in-memory validation and cleanup passed; see H1.14 |
| 2026-08-21 | H1.15 K-1 II guarded shutter write | ACKNOWLEDGED BUT NOT APPLIED / RESTORED | In physical M, `0xd00f` advertised 1/125 and accepted the exact IT2 payload with `0x2001`, but same- and fresh-session reads retained 1/500; no preview ran; explicit restore and independent read verified 1/500. Setter now verifies application; audit conditions offset 504 before another write; see H1.15 |
| 2026-08-21 | H1.16 K-1 II conditions and shutter preflight | READ PASS / WRITE CLOSED | Raw mode 8 is IT2 Manual; Tv-changeable yes, idle, not task-changing. A source-aligned conditions preflight still left 1/125 acknowledged-but-ignored; hardened setter failed correctly; explicit 1/500 restore and fresh read passed. Do not repeat without new evidence |
| 2026-08-21 | H1.16 K-1 II preview acceptance sequence | PASS | Separate 10-frame, reconnect+1, 50-frame, and 500-frame sessions all completed with valid in-memory JPEGs and cleanup; only each session's first frame needed bounded readiness polling; see H1.16 |
| 2026-08-21 | H1.17 K-1 II warm reconnect gate | PASS 10/10 | Ten independent sessions each enabled with flags 3, read one stable conditions block, exited cleanly, and released USB; ten cold cycles remain before the combined lifecycle gate closes |
| 2026-08-21 | H1.18 K-1 II proportional cold gate | PASS 2/2 | Operator reduced the manual target after warm 10/10 and extensive fresh sessions; both cycles proved absence, fresh enumeration, normal readiness, flags 3, stable conditions, clean exit, and USB release |
| 2026-08-21 | H1.18 K-1 II direct ISO write | ACKNOWLEDGED BUT NOT APPLIED | `0xd01e` advertised 200→400 and raw conditions flags `0x0f` included Sv-changeable, but verified setter failed because camera retained 200; fresh read confirmed original, so no restore was required. Diagnose common exposure-write prerequisite before aperture/WB/Xv writes |
| 2026-08-21 | IT2 exposure-setting source trace | SOURCE COMPLETE / DIFFERENTIAL ISOLATED | Exact UI→list→BitConverter→`0x1016` WPD path matches our codes, widths, byte order, and PTP phases; IT2 ignores exposure setter response codes and relies on later conditions polling. Long-lived 100 ms polling/session behavior is the next bounded differential; WPD traffic capture follows only if that fails |
| 2026-08-21 | H1.19 source-faithful ISO and shutter | HW-W PASS / RESTORED | Long-lived 100 ms conditions verification proved ISO 200→400→200 and shutter 1/500→1/125→1/500; cleanup and independent fresh reads passed. Earlier failure was stale descriptor/immediate-exit verification, not wrong wire mapping |
| 2026-08-21 | K-1 II aperture/EV live baseline | READ PASS | IT2 offsets 280–292 parse aperture 20/10 (f/2.0) and EV 0/10; focused parser fixture and hardware read pass; use these live fields for the next separate restoration gates |
| 2026-08-21 | K-1 II capability-source correction | SOURCE PASS / HARDWARE PENDING | Image Transmitter explicitly selects model 78400/vendor extension 1 and directly requests vendor descriptors absent from DeviceInfo, including `0xd00f`, `0x5007`, `0xd01e`, `0x5010`, and `0x5008`; the five advertised descriptors are not a capability boundary. Audit all official model gates and direct requests before further K-1 II writes |
| 2026-08-21 | Consolidated IMAGE Transmitter capability target | SOURCE MATRIX COMPLETE / IMPLEMENTATION AUDIT OPEN | Normative matrix consolidates model gates, vendor operations, direct properties and compound fields, complete condition layout, current evidence, and mandatory closure tiers; all implementation and hardware claims are now audited against its rows |
| 2026-08-21 | Retrospective matrix audit | CORRECTIONS APPLIED / GATES OPEN | Found and fixed cross-model `0x9017` exposure plus swapped `0xd036`/`0xd037` names; reclassified prior out-of-order hardware results as bounded evidence rather than tier closure; documented direct K-1 II descriptor, model-capability, condition, compound-format, transfer, and recovery gaps in `docs/pentax/archive/CAPABILITY_MATRIX_AUDIT.md` |
| 2026-08-22 | H1.20 K-1 II aperture write | HW-W RESTORED | New `pentaxdirectaperture` widget (`0x5007`); f/2.0→f/2.2→f/2.0 verified through live conditions; shared preflight/verify helpers introduced |
| 2026-08-22 | H1.21 K-1 II EV write | HW-W RESTORED | New `pentaxdirectev` widget (`0x5010` INT16 thousandths vs conditions tenths); EV 0→+0.3→0 verified. All four exposure corners now hardware-proven |
| 2026-08-22 | H1.22 K-1 II LV zoom write | HW-W RESTORED | New `pentaxliveviewzoom` widget (`0xd037`) with raw compound setter `ptp_pentax_set_device_prop_raw`; off→2x→4x→off with read-back verification; AF position unchanged |
| 2026-08-22 | H1.23 K-1 II still capture | HW-W PASS | Research build only; full capture→candidate→transfer→finalize state machine executed on hardware for the first time (`K1II8665.DNG`); post-capture state identical |
| 2026-08-22 | H1.24/H1.25 K-1 II drive mode and WB writes | HW-W RESTORED | `pentaxdrivemode` (IT2 DriveModeLUT) single→continuous-lo→single; `pentaxdirectwb` (IT2 WB table) auto→daylight→auto. Tier 6 scalar writes closed on K-1 II |
| 2026-08-22 | K-3 III scripted suite | 5/7 PASS + 2 gaps fixed | ISO/aperture/shutter-Bulb/drive roundtrips pass; Bulb timer domain write proven (300s→600s→300s). EV getter gap (enum-count=0) and WB 0x800f mapping fixed in code same day; AF-position widget added, write pending supervised test. Evidence: `evidence/2026-08-22/K3III-session-log.md` |
| 2026-08-22 | Battery-depletion fail-closed stop | POLICY UPHELD | K-1 II dropped off bus; K-3 III at 0% but responsive; no writes attempted at low charge; both bodies restored to baseline before power-down |

Current implementation work does not satisfy the definition of done until the
hardware gates and full-build tests pass. Configuration values are deliberately
not guessed without real `GetDevicePropDesc` evidence.

## Current open activities (authoritative)

This list supersedes completed task narratives later in the document.

1. AF-position write (`0xd036`): widget implemented and read-verified on both
   bodies; the single-variable write test with exact restoration remains the
   next authorized hardware action (supervised — it moves the AF point).
2. K-1 II `0x9016` minimum Near/equal Far focus drive: never yet sent;
   requires supervised observation. Never use IT2's focus escalation.
3. Re-run the K-3 III suite after charging: T4 EV and T6 WB should now pass
   with the range-form getter and 0x800f mapping.
4. Bulb remains open for Tier 11. Direct-PC K-3 III PID `0x0189` B-mode
   held-action testing is **PASS only for four one-second starts/stops**, with
   saved DNG/JPEG output and EXIF 1.064–1.073 s; see
   `docs/pentax/REAL_HARDWARE_TEST_LOG.md` and the 2026-10-10 evidence summary.
   The camera-owned timer could not be enabled (`pentaxdirectshutter=00:01`
   returned `GP_ERROR_NOT_SUPPORTED`); timed natural completion, stop/natural
   race, following Manual control, and Polaris/pgphoto integration remain
   **NOT TESTED**. K-3 III Monochrome PID `0x018f` remains held-Bulb-gated.
   Its static IT2 2625 model mapping is 78550, but it has no independent
   hardware qualification. Do not
   report the camera-timed or Polaris path as qualified from the held-action pass.
5. Capture/transfer passed once on K-1 II (H1.23); repeat JPEG capture and
   RAW hash comparison remain before Tier 9/10 can close.
6. White balance raw labels beyond the IT2 table need display correlation on
   each body before broader WB writes are enabled.
7. Lifecycle 50-cycle stress gate deferred as release evidence.

## Current hard stop

The original H1.16 hard stop (shutter acknowledged-but-not-applied) was
superseded by H1.19's live-conditions verification pattern, which has since
proven ISO, shutter, aperture, EV, drive mode, WB, LV zoom, and one full
capture/transfer on hardware. The current constraint is battery/logistics:
no further hardware writes until cameras are recharged, and the next writes
(AF position, `0x9016` focus) require operator supervision because they move
physical camera state. A failed vendor enable remains fail-closed with no
in-session retry or later Pentax opcode.

The earlier `0x2002` diagnosis was partly confounded by incomplete container
isolation. Controlled clean starts subsequently passed 3/3, but the plan's
10+10 and 50-cycle lifecycle gates remain open. Both facts must remain visible;
neither turns the other into evidence that never happened.

### Immediate execution queue

Complete these cards in order. A junior agent must stop on the first failed or
missing exit criterion and must not begin a later card.

#### H0 — Close the interrupted ISO restore (first powered-camera action)

1. Confirm the camera display still shows ISO 1600 and record discrepancies.
2. Establish exclusive USB ownership using both the bus mount and the explicit
   single-device grant; never grant the whole USB bus through the device cgroup.
3. Open one exact-model session, read `0xd01e`, and require current value 1600.
4. Set only `0xd01e` to the recorded original 3200; read it back once.
5. Ask the operator to confirm ISO 3200 on the camera, then exit and verify
   vendor disable/session cleanup. On any mismatch or non-OK response, stop.
6. Update H1.6, the real-hardware log, and this ledger in the same commit.

Exit: **PASS 2026-08-21.** PTP and display both showed 3200 and cleanup
succeeded. See H1.6 and the real-hardware log.

#### H0.1 — Validate the condition snapshot without exposure

1. Keep the dial at B and make one named `status/pentaxconditions` read.
2. Audit the transport log: exactly one `0x900f` for this widget and no setter,
   focus, preview, capture, transfer, delete, or reset opcode.
3. Correlate only visible/static facts: ISO, Bulb timer enabled/value, and raw
   exposure/drive IDs. Do not attempt to enter Astro exposure phases.
4. Repeat once after a clean session. Store sanitized output and exact response
   length; update the protocol and hardware records.

Exit: 2/2 reads parse successfully, observable values agree, cleanup succeeds,
and unknown mode IDs remain numeric.

#### R0 — Contain unverified public capabilities (offline only)

1. Remove `PTP_CAP` and `PTP_CAP_PREVIEW` from the new Pentax ability rows.
2. Compile-gate the Pentax capture/transfer dispatch off by default while
   retaining parser/state fixtures as offline research code.
3. Confirm direct calls fail with `GP_ERROR_NOT_SUPPORTED` unless the research
   build flag is explicitly enabled; no runtime preference may silently enable
   it.
4. Build both `ptp2` and legacy `pentax` camlibs; run the full available test
   suite and focused sanitizer fixtures.

The only research opt-in is the compile-time
`LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE` macro, for example by supplying
`-Dc_args=-DLIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE=1` to a separate Meson
build directory. There is deliberately no runtime preference. The research
build advertises capture, preview and configuration only for exact Pentax PTP
PIDs with an IMAGE Transmitter 2 model path. It currently includes K-1
(`0x0179`), K-1 II PTP mode (`0x0183`), K-3 III (`0x0189`) and K-3 III
Monochrome (`0x018f`, IT2 model 78550). K-1 II `0x0182` is MSC-only and remains an empty
ability row. Those flags are source-authorised access, not hardware
qualification or an upstream support claim; each body still requires its own
hardware row in the Pentax log.

Exit: **PASS 2026-08-21.** Ordinary abilities suppress capture, preview, and
trigger capture for all research rows; a camera-list regression enforces this;
default dispatch returns `GP_ERROR_NOT_SUPPORTED`; both camlibs compile
together; the explicit research variant also compiles and exposes only the
source-authorised PIDs above. Focused tests pass normally and under ASan/UBSan
with leak detection. The deliberately restricted two-camlib full
suite remains 7/10: `test-gp-port` requires host USB semantics,
`test-gphoto2` expects the omitted Directory Browse camlib, and `test-filesys`
fails under the same subset. These are recorded limitations, not passes.

#### R1 — Establish the official cold-start handshake (capture only)

1. Record camera firmware, MTP setting, visible screen, mode dial, power-cycle
   state, USB enumeration time, and host ownership.
2. From a cold camera, capture one IMAGE Transmitter connection and clean
   disconnection without changing a camera setting or taking a photograph.
3. Redact serial/string descriptors and store the capture outside Git; commit a
   transaction table and SHA-256 only.
4. Tabulate USB-level `GetDeviceInfo`, `OpenSession`, `0x9001`, response
   parameters, any intervening commands, descriptor refresh, disable, and
   `CloseSession` in exact order.

Stop: if the official client also receives `0x2002`, do not alter the driver;
record the camera/UI state mismatch for user review.

Exit: the first successful official cold-start handshake is reproducible twice
and its wire order is unambiguous.

#### R2 — Reconcile candidate ordering (one variable per probe)

1. Diff candidate and official transaction tables, including whether WPD opened
   a PTP session implicitly.
2. Write a fixture for the expected command order and response-parameter count.
3. Make the smallest ordering/state change supported by the trace.
4. Build and test offline before connecting hardware.
5. Run one candidate cold-start connection. On any non-OK response, stop; do not
   try another ordering in the same session.

Exit: 3/3 cold-start and 3/3 warm candidate lifecycles pass with exact cleanup,
and a forced `0x2002` fixture proves that no subsequent Pentax opcode is sent.

#### R3 — Implement bounded recovery

1. Represent lifecycle as explicit states: generic, enabling, enabled,
   restoring, disabling, and failed. Reset all fields on initialization and
   after exit.
2. On enable failure, preserve generic access and an actionable diagnostic.
3. Permit one retry only after the old session is closed, USB ownership is
   released, a new connection event occurs, and identity is read again.
4. Unit-test enable failure, descriptor-refresh failure, live-view restoration
   failure, disable failure, disconnect at each state, and two camera instances.

Exit: R2's 10+10 lifecycle gate and then P3's 50-cycle gate pass. Logs prove no
in-place retry, USB reset, speculative parameters, stale state, or serial leak.

#### R4 — Resume read-only setting enumeration

1. Use the successful cold-start lifecycle from R3.
2. Capture three raw descriptor snapshots as specified in P6.
3. Produce a table with property code, datatype, GetSet, default, current,
   form, choices/range, visible camera value, and confidence label.
4. Update `PENTAX_CONFIGURATION.md`, the real-hardware log, and the evidence
   matrix in the same commit. Do not add a setter.

Exit: all stable descriptors are documented; dynamic and unexplained values are
isolated; every unknown remains numeric. Setting writes require a separate,
explicitly approved P6 task.

#### R5 — Close undocumented recovery and live-view controls (offline first)

1. Use `docs/pentax/IMAGE_TRANSMITTER_ERROR_RECOVERY.md` as the recovery
   checklist. Preserve command/data/response phase, opcode, raw response, and
   lifecycle state in every diagnostic.
2. Unit-test the `0xd009` geometry parser, both `0xd036` response forms and its
   setter encoding, the `0xd037` encoding, stop-only `0xa005` handling, and the
   single 16x/`0x201c` to 10x fallback.
3. Do not copy IT2's ten-attempt `0x9017` displacement escalation. Focus actions
   remain one source-derived minimum command with zero automatic retry.
4. After R3 lifecycle passes, read `0xd009`, `0xd036`, and `0xd037` on each body
   without writes. Then approve separate single-variable restore tests.
5. Graduate preview through `gp_camera_capture_preview`. Represent zoom as a
   menu, AF X/Y as bounded range widgets derived from current geometry, and fine
   focus as Near/Far action widgets (or a signed range only if the UI can make
   each activation unambiguous). Keep all widgets model- and state-gated.
6. On every live-view exit, stop frame requests, restore zoom and AF position,
   stop PC live view, then disable vendor mode. Preserve the primary failure and
   log cleanup failures. Never acknowledge/delete a candidate as recovery.

Exit: offline malformed/truncation and response fixtures pass under normal and
ASan/UBSan builds; then both bodies pass read-only geometry/control discovery,
single-variable restoration, the Tier 7 frame ladder, and a forced-failure
cleanup test before any control becomes public.

This is the single source of truth for adding Pentax tethering support to the
libgphoto2 fork and delivering that build through BenroPolarisPatcher. Copies of
this plan elsewhere are informational only.

The primary target is the PENTAX K-3 Mark III colour body in its required MTP
mode (`25fb:0189`). The
PENTAX K-1 Mark II (`25fb:0183`) is the second validation body. Adding a USB ID
does not mean that a camera has vendor support. Unknown Pentax bodies must retain
safe generic PTP behaviour.

The same K-1 II uses `25fb:0182` in MSC mode. This is a separate storage-only
USB personality, not an alias for the `ptp2` entry. Polaris support must dispatch
`0183` to libgphoto2 camera control and `0182` to a mounted-volume backend. That
backend may enumerate/copy/hash files and read metadata, but must not offer
capture, settings, live view, zoom, or focus. Identify the mounted camera using
udev identity plus the resolved block device; never rely on a mutable volume
label, drive letter, or mount path alone.

## 1. Outcome and definition of done

The work is complete only when all applicable rows below have recorded evidence.

| Capability | Native Linux acceptance test | Polaris acceptance test |
|---|---|---|
| Detection | Exact model selected by `gphoto2 --auto-detect` | `pgphoto` selects the new `ptp2` camlib |
| Generic files | One named JPEG and one named RAW download with matching hashes | Same files arrive through the Polaris workflow |
| Configuration | ISO, aperture, shutter, white balance, and focus mode can be read; supported writable values round-trip | Polaris changes every setting it actually exposes |
| Live view | 500 consecutive `--capture-preview` frames, then stop/restart and reconnect | 30 minutes of preview, stop/restart, and cold reconnect |
| Capture | Trigger, completion detection, download, and acknowledgement work for JPEG and RAW | Five consecutive captures, including reconnect and cold boot |
| Status | Validated battery, capture state, transfer candidate, and card/slot values update | Required status reaches the UI or is documented as unused by `pgphoto` |
| Safety | Existing tests pass; a non-Pentax PTP body still initializes | Stock restore image and on-device revert both verified before flashing |

“Works” means a command, result, log, camera/firmware identity, and artifact hash
are recorded under `libgphoto2/docs/pentax/evidence/<date>/`. Compilation alone is never a
feature acceptance test.

## 2. Repository map and authority

- Workspace and extracted reference: `/home/ian/Documents/VSCodeProjects/LibGphoto2`
- libgphoto2 repository: `/home/ian/Documents/VSCodeProjects/LibGphoto2/libgphoto2`
- Polaris repository: `/home/ian/Documents/VSCodeProjects/BenroPolarisPatcher`
- Decompiled reference: `ImageTransmitter2/IMAGETransmitter2/MtpDevice.cs`
- Evidence-status matrix: `CameraCapabilities.md`
- Archived extracted notes: workspace `archive/CameraCapabilities.extracted-obsolete-20260821.md`

The decompiled application is evidence about one host implementation, not a
wire-protocol specification. USB captures and real camera responses outrank it.
Do not copy proprietary source into shipping code. Implement independently from
observed facts and retain provenance in research notes.

Before every task:

1. Run `git status --short` in each Git repository that will be touched.
2. Preserve unrelated changes. `camlibs/ptp2/library.c` may already contain user
   changes.
3. Create one focused commit per completed task card. Do not commit captures,
   firmware, serial numbers, or proprietary binaries.
4. Stop at a hardware gate when its evidence is unavailable. Do not replace an
   observation with guessed constants or a stub.

## 3. Corrections to the obsolete plan

These are non-negotiable design constraints.

1. libgphoto2 initiates PTP. Pentax operations are host-side wrappers that
   construct `PTPContainer` and call `ptp_transaction()`; they are not
   responder-side `case` handlers. Do not invent `ptp_get_data()` or
   `ptp_emit_data()` helpers.
2. `SetPentaxVendorMode` is observed as a no-data command with five parameters:
   `13, model_no, enable, vendor_ext_version, 0`. Its function flag is a response
   parameter, not a data payload. Its exact response index is unverified until
   Task P1 records a trace.
3. Operation and device-property definitions belong in `camlibs/ptp2/ptp.h`,
   beside other vendor constants—not in `mtp.h`.
4. `params->deviceinfo.Model` is the cached model. Model is not fetched through
   a fictional `PTP_DPC_Model` property.
5. Configuration uses the existing `struct menu`, `struct submenu`, typed value
   tables, and getter/setter callbacks in `config.c`. Do not invent
   `GP_CAPTURE_*` constants or edit `gphoto2-port.h` for widget names.
6. Vendor state is per camera/session in `PTPParams`; static global state is
   forbidden.
7. Property datatypes come from captured `GetDevicePropDesc` responses. A C#
   `byte[]` does not establish the PTP datatype.
8. Status offsets are byte offsets. Every read is little-endian and
   bounds-checked. Conflicting documented offsets remain unresolved until traced.
9. Capture is a state machine including completion detection, block-length
   response handling, cancellation, and finalization. New candidate transfer
   uses `0x900e`; `0x9003` is reserved for the separately observed legacy
   GetObject path.
10. Hardware validation occurs after each new transaction, not after all code is
    written.

## 4. Work records required from every task

Create `libgphoto2/docs/pentax/evidence/<YYYY-MM-DD>/<task-id>/README.md`
inside the libgphoto2 Git repository containing:

- source commit and dirty-state summary;
- camera model, firmware, VID:PID, USB mode, host OS, and library version;
- exact commands and relevant environment variables;
- expected and actual results;
- hexadecimal response codes;
- hashes and sizes of generated/downloaded files;
- redacted log/capture filenames;
- PASS, FAIL, or BLOCKED and the reason.

Large captures stay outside Git. Commit only a redacted transaction table and
the capture’s SHA-256.

Every hardware command must also be entered in
`docs/pentax/REAL_HARDWARE_TEST_LOG.md`, including failed and aborted probes.
Record the camera's visible UI state, mode dial, USB setting, whether it was
power-cycled, the time since enumeration, USB owner check, session ordering,
request parameters, response code, and which cleanup operations actually ran.

## 5. Milestones and task cards

Tasks are ordered by dependency. Offline implementation may proceed when a
hardware gate is unavailable, but the affected task remains BLOCKED and no
dependent capability may be called accepted, releasable, or production-ready.
Before release, run the hardware gates in order and return to implementation on
the first failure.

### M0 — Freeze baselines and targets

#### M0.1 Record repository baselines

1. Record `git rev-parse HEAD`, branch, remotes, and `git status --short` for
   both Git repositories.
2. Record compiler, Meson, Autotools, gphoto2 CLI, Docker, and QEMU versions.
3. Inventory available cameras and firmware without assuming both target bodies
   are present.
4. Copy no firmware into the libgphoto2 repository.

Exit: the work record identifies exactly what can be tested. If the K-3 III
colour body is unavailable, mark its hardware tasks BLOCKED; do not silently
substitute the Monochrome model.

#### M0.2 Build the unmodified native baseline

From `libgphoto2` use an out-of-tree build:

```sh
meson setup build-pentax-baseline
meson compile -C build-pentax-baseline
meson test -C build-pentax-baseline --print-errorlogs
```

If Meson dependencies require the documented Autotools route, record why and
use `autoreconf -is`, a separate build directory, `../configure`, `make -j2`,
and `make check`.

Exit: baseline build/test results are recorded before Pentax feature changes.

### P1 — Produce a wire-protocol specification

Protocol extraction is kept separate from feature commits. If hardware is
unavailable, client-derived fields must remain labeled Inferred/Unknown and
must be guarded and validated before use; they cannot satisfy this milestone's
gate.

#### P1.1 Record generic PTP identity and descriptors

For each available target body:

1. Put it in the exact USB mode used for tethering.
2. Record `lsusb -nn`, `gphoto2 --auto-detect`, `--summary`, `--list-config`,
   and `--list-all-config` with debug logging.
3. Record DeviceInfo vendor extension ID/version, exact model string, operations,
   events, and properties.
4. Save every target property descriptor: datatype, GetSet, default/current
   value, and enum/range form.
5. Download one selected JPEG and RAW—not `--get-file all`—and compare SHA-256
   hashes with card-reader copies.

Exit: USB IDs and baseline generic capabilities are established facts.

#### P1.2 Capture Image Transmitter transactions

Capture and tabulate separately:

- connect, session open, DeviceInfo, vendor-mode enable;
- vendor-mode disable and clean disconnect;
- PC live-view start, three frames, stop;
- autofocus and each observed focus-drive operation;
- one JPEG capture/transfer and one RAW capture/transfer;
- cancellation during capture or transfer;
- each configuration property in the first slice;
- GetAllConditions in idle, live-view, capture, transfer, and card-slot states.

Record opcode, data-phase direction, every command parameter, response code,
every response parameter, data size, and ordering. Redact identifiers.

Handshake capture is the first mandatory trace. Determine whether Windows WPD
sends `OpenSession` on the wire before `0x9001`; the decompiled `Connect()` call
sequence (`OpenDevice`, then vendor mode) does not establish USB transaction
ordering because WPD may manage PTP sessions internally. Do not test an
out-of-session vendor command from libgphoto2 until the official-client trace
establishes that ordering.

#### P1.3 Resolve protocol questions

| Question | Required evidence |
|---|---|
| Which response parameter carries `funcAvailFlag`? | Handshake trace plus C# executor indexing |
| When is model number selected? | Exact mapping and handshake trace |
| What enables/stops PC live view? | Full sequence and restored values |
| Is a frame raw JPEG or wrapped? | Hex header, JPEG bounds, decoder result |
| How is transfer completion signalled? | Final data and response lengths, events/status |
| When is 0x9003 sent? | Successful and cancelled transfer traces |
| Which status layout applies per model/version? | Blob lengths and changing byte ranges |
| Which properties are writable in which modes? | Descriptors and set attempts |
| Why does cold-start `0x9001` return `0x2002`? | Repeated official-client and candidate traces with camera UI state and session ordering |

Deliverable: `libgphoto2/docs/pentax/PENTAX_WIRE_PROTOCOL.md`, labeling every
field Observed, Inferred, or Unknown and citing its trace/work-record ID.

Gate P1: no Unknown may affect handshake, preview, or capture. This is a hard
dependency: code may parse captured fixtures offline, but no dependent vendor
transaction may be sent to hardware while the handshake gate is open.

### P2 — Add a minimal protocol layer

#### P2.1 Add constants and per-camera state

Files: `camlibs/ptp2/ptp.h`, plus an optional new `pentax.c` and its build lists.

1. Add constants only for observed operations and properties.
2. Define compact per-camera state in `PTPParams`: matched model, model number,
   extension version, returned flags, vendor/live-view state, and transfer state.
3. Use exact normalized DeviceInfo model plus VID:PID where required. Unknown
   bodies receive no vendor commands.

Tests: warning-clean compile and model-table fixture tests. Confirm two camera
instances cannot share state.

#### P2.2 Implement transaction wrappers

Wrappers contain only packing, `ptp_transaction()`, response extraction, and
bounds checking. Implement and hardware-test one at a time:

1. vendor-mode enable/disable (0x9001);
2. raw GetAllConditions (0x900F);
3. live-view frame (0x9006);
4. initiate/terminate capture (0x9011/0x9012);
5. candidate info, file command, and block transfer (0x900B–0x900D);
6. finalize new candidate transfer (GETDATA 0x900E); retain 0x9003 only for the
   separately observed legacy GetObject path;
7. interrupt (0x9013);
8. focus only if observed and in scope.

Use the observed data phase, named constants, host-order parameters, existing
buffer ownership, and response-parameter count checks. Propagate non-OK PTP
responses. A local “enabled” flag never substitutes for real lifecycle handling.

Gate P2: each wrapper has a successful hardware record or is removed. Stubs and
uncalled wrappers do not pass.

Current corrective task: inventory every `ptp_pentax_*` wrapper. Keep
`SetVendorMode` and live-view-frame wrappers as conditional research code because
they have bounded hardware evidence. Remove or compile-gate the dormant
shutdown, legacy-object, sub-image, main-image, terminate, interrupt, and focus
wrappers until individually observed. Compile-gate the still-capture/transfer
chain so ordinary libgphoto2 callers cannot reach it before P5 passes.

### P3 — Integrate the camera lifecycle

Primary file: `camlibs/ptp2/library.c`.

1. Establish official-client wire ordering from a redacted USB trace.
2. Build a test matrix containing cold power-on, warm reconnect, official-client
   clean disconnect followed by candidate connection, camera shooting/playback/
   menu state, and relevant mode-dial state. Change one factor per test.
3. After the proven session ordering and DeviceInfo retrieval, match an exact
   supported model and send vendor enable once.
4. Store returned flags only after validating response count/code, then refresh
   descriptors if the trace and camera evidence require it.
5. On `0x2002` or any failure, clear Pentax lifecycle/live-view/transfer state,
   retain generic PTP, suppress every Pentax-only feature, and emit an actionable
   diagnostic containing no serial data.
6. Recovery is bounded: release the session and USB ownership; allow at most one
   delayed reconnect after a new connection event and fresh identity read. Never
   loop, automatically USB-reset, power-cycle, or try alternate parameters.
7. On exit, restore live view first; disable vendor mode only if enable succeeded;
   close the PTP session even if cleanup failed, preserving the first meaningful
   cleanup error.
8. Verify reconnect and two simultaneous camera instances.

Gate P3: first pass 10/10 cold-power-on connections and 10/10 warm reconnects;
then 50 connect/disconnect cycles including rejected enable and unplug during
initialization, without crash, hidden retries, stale state, or failure of the
next generic connection. Confirm with logs that no later Pentax opcode follows a
failed enable.

### P4 — Implement live view as the first vertical slice

Integrate with the Pentax branch of `camera_capture_preview()` and only the
existing stream-preview path if required.

1. Save original live-view property values.
2. Apply the observed start sequence with bounded retries.
3. Fetch and validate the observed frame container; never scan unbounded memory
   for JPEG markers.
4. Set the correct MIME type in `CameraFile`.
5. Restore state on completion, cancellation, error, and exit.

Tests: 500 decoded frames; 20 start/stop cycles; cancellation and unplug; still
capture after preview; no Pentax branch for unsupported/non-Pentax devices.

Gate P4: all tests pass on the primary body. Do not infer secondary support.
P4 cannot resume until P3 passes from cold power-on.

### P5 — Implement capture and transfer as one state machine

Document these states and all error transitions in
`libgphoto2/docs/pentax/PENTAX_WIRE_PROTOCOL.md`:

```text
IDLE -> TRIGGERED -> WAITING -> CANDIDATE -> TRANSFERRING
     -> CACHING -> FINALIZING -> COMPLETE -> IDLE
```

1. Wire trigger into the correct `camera_trigger_capture()` and/or
   `camera_capture()` semantics.
2. Use reliable observed events; otherwise bounded status polling with a
   deadline and `GPContext` cancellation.
3. Validate metadata lengths and UTF-16 conversion.
4. Stream blocks via `PTPDataHandler` or bounded buffers. Requested length is
   not assumed to equal returned response length.
5. Verify total size, cache the complete host file, and finalize with `0x900e`
   only after the P1 trace confirms its response/data behavior. Use `0x9003`
   only if separately implementing the observed legacy GetObject path.
6. Surface the correct file path/event and invalidate relevant caches.

Tests: JPEG, RAW, RAW+JPEG if supported, five sequential captures, full card,
no card, two slots, timeout, cancel, unplug, and hash comparison.

Gate P5: no successful or cancelled transfer leaves a stuck candidate unless a
documented protocol limitation requires reconnect.

Before P5 hardware work, remove still-capture capability advertising. Restore
it only in the same commit that records a complete JPEG vertical-slice pass;
RAW and RAW+JPEG remain separately gated. Never use capture itself as a probe to
discover whether the handshake succeeded.

### P6 — Add configuration incrementally

One property per commit: ISO, aperture, shutter, white balance, exposure
compensation, focus mode, drive mode, then file format.

For each property:

1. Require a successful cold-start P3 session. A generic-only configuration
   tree after failed vendor enable is a valid fail-closed result, not evidence
   that vendor properties disappeared from the firmware.
2. Capture two read-only raw descriptor snapshots in one session and a third in
   a fresh session. Normalize only documented dynamic fields such as clock and
   battery before comparing them; explain every other difference.
3. Compare each current value with the camera display without changing it.
4. Use a real `submenu` entry and typed get/put pattern from `config.c`.
5. Use the device descriptor. Hard-code only when the descriptor is absent and
   P1 observed every supported value on each claimed model.
6. Respect GetSet and camera mode; omit unsupported widgets.
7. A write test requires explicit approval and a pre-recorded restoration plan.
   Change one reversible setting by one supported step, refetch it, compare the
   display, restore the exact original value, refetch, and power-cycle to prove
   restoration. Abort further writes on any discrepancy.

Gate P6: the five required settings meet the definition of done. Record genuine
read-only exceptions instead of forcing writes.

### P7 — Parse and expose only validated status

Create bounds-checked little-endian readers. Each field definition states model
layout/version, byte offset, width, signedness, mask/enum, minimum blob length,
and trace evidence.

Initially parse transfer flag/handle, capture state required by P5, confirmed
battery, and confirmed card/activity/current slot. Expose only through existing
summary/config semantics with compatible units. Do not invent vendor property
codes for cached status. Astrotracer and pixel shift are deferred.

Gate P7: fixtures cover short blobs, known layouts, signed values, and state
transitions; hardware values agree with visible camera state.

### Q1 — Native quality and regression gate

```sh
meson compile -C build-pentax
meson test -C build-pentax --print-errorlogs
```

Also run documented style checks, sanitizers on fixtures, and Valgrind on CLI
operations where practical. Test an unknown Pentax in generic mode and one
non-Pentax PTP camera.

Review checklist:

- no globals for session state;
- no unchecked blob/response reads or camera-sized unbounded allocation;
- one owner per returned buffer;
- deadlines and cancellation in every loop;
- no model-prefix matching;
- no logs containing serials or image contents;
- stable public widget names once Polaris depends on them.

Gate Q1: clean build/tests, review checklist, and hardware records accompany the
candidate commit.

### B1 — Make BenroPolarisPatcher consume the candidate source

The patcher currently downloads a released archive. It must test this exact fork.

1. Add `--libgphoto2-source <directory-or-archive>` to shell and PowerShell entry
   points, mutually exclusive with release download.
2. Copy into the Docker context or mount read-only; record Git commit and dirty
   diff hash in output metadata.
3. Update `container/build_ptp2.sh` and `build_fullstack.sh` to use it without
   reapplying release-specific Pentax edits.
4. Preserve and regression-test the release-download path.
5. Fail closed for missing source, dirty source without explicit opt-in, or an
   unexpected build version.
6. Include corresponding LGPL source and diff in the output source offer; never
   include decompiled code.

Gate B1: a dry run proves `ptp2.so` contains a candidate-only marker and metadata
names the exact commit. The ordinary 2.5.34 build still passes its baseline.

### B2 — Polaris compatibility before flashing

Use full-stack mode first because it is hardware-verified. `ptp2-only` is a
separate target, not an assumed fallback.

1. Run existing ELF/ABI, glibc, `DT_NEEDED`, symbol, `_Camera` size, patch-site,
   ownership, hash, and UBIFS `space_fixup` checks.
2. Run QEMU/self-tests and make failures fatal for candidates. QEMU proves
   loading/registration, not USB.
3. Trace `pgphoto` calls, widget names, capture target, paths, and events and
   compare them to P4–P6.
4. Decide from evidence whether Canon-specific shims must be disabled for Pentax;
   default them off for Pentax until tested.
5. Build stage2 and verify install/restore without modifying bootloader, kernel,
   or unrelated appfs files.

Gate B2: package-diff allowlist, QEMU logs, provenance, and verified on-device
revert exist before flashing.

### B3 — On-device and firmware validation

Mandatory order:

1. Keep and hash the stock `FwPkt`.
2. Install reversible stage2 on-device.
3. Test detection, UI settings, preview, capture, download, stop, reconnect, and
   cold boot with logs.
4. Revert stage2 and prove stock operation.
5. Build the flashable image and inspect its file-level diff allowlist.
6. Flash only the documented firmware version with recovery media ready.
7. Repeat acceptance tests, then restore stock once as a recovery rehearsal.

Only real-device results pass B3; cross-build, QEMU, and repack do not.

## 6. Scope control and failure policy

Deferred: unobserved opcodes, “all D0xx” properties, movie transfer,
composition adjustment, dust reduction, Astrotracer, pixel-shift control, and
LS/G900SE support. Each requires a new traced vertical slice.

Do not revive `pentaxmodern` unless evidence shows ptp2 cannot express the
protocol. Do not change public APIs without upstream design review.

- Unsupported feature: omit it and retain generic PTP.
- Vendor enable failure: remain generic and issue no later vendor commands.
- Automatic recovery: clear state and release ownership; retry only once after
  a new connection event, never in-place and never with speculative parameters.
- Malformed response: return an error without partial parsing.
- Timeout/cancel: use only cleanup proven by P1 and report reconnect needs.
- Polaris verification failure: produce no flashable output.
- Missing hardware: mark BLOCKED; simulation never passes a hardware gate.

## 7. Final release evidence

Link the native and Polaris commits, redacted wire specification, build/test
logs, camera matrices with untested cells, stress results, file hashes, patcher
provenance/static report, install/revert/flashed recovery results, limitations,
and an upstreamable commit series.

Only then may documentation say “supported” or “complete.”

## 2026-09-10 hardware checkpoint

Direct testing at `38780d88` added current K-3 III and K-01 evidence to
`docs/pentax/REAL_HARDWARE_TEST_LOG.md`. K-3 III preview and repeated basic
reconnect pass; K-01 basic reconnect passes while vendor controls remain
correctly absent. K-3 III minimum near/far focus fails safely with `0xa00c`, and
an advertised 2x live-view zoom write fails with `0x201c` while leaving the
original off state intact. Both failed writes occurred after reused-session
reconciliation, so the next hardware gate is a physical cold/fresh-session
focus and zoom discriminator. Do not count widget enumeration as support and do
not change focus displacement, retries, or zoom encoding before that gate.

The same-day source-faithful follow-up resolved the focus discriminator without
a cold cycle: Image Transmitter 2 gates Near/Far on active PC live view. With
one valid preview held open in the same session, minimum Near (`+23`) and Far
(`-23`) each returned `0x2001` on their first and only `0x9017` request; cleanup
and four surrounding preview frames passed. One preflighted normal shutter and
download also passed with a valid 6192x4128 JPEG, followed by a successful fresh
summary. The next K-3 III gate is therefore downstream sequencing and physical
direction observation, not opcode/displacement experimentation. The zoom test
still needs the same active-LV retest before its encoding can be judged.

The later K-1 II operator-observation gate corrected a protocol-only false
positive: old-focus `0x9016` returned `0x2001` in both directions and preview
continued, but the lens did not visibly move even after five minimum requests
per direction. The source audit also found Near/Far reversed in the old-family
widget mapping (IT2 direction 0 is Far; direction 1 is Near); that narrow defect
is unit-tested and corrected. K-1 II physical manual focus remains FAIL, not
supported, until a retained-PC-LV test proves lens motion. Do not increase the
magnitude or add retries without a separately documented source and hardware
gate.

## 2026-10-27 K-1 II direct-PC integration checkpoint

The attached K-1 II (firmware 1.02, `25fb:0183`) passed direct-PC five-frame
preview and still capture/download on the current rebuilt checkout. ISO,
aperture, EV, and drive writes applied according to live `pentaxconditions` and
were restored in later fresh-session reads. Immediate post-write widget values
can lag; WB and drive cleanup also returned transient `-110` while the camera
reported `task-changing`, so restoration must be bounded and independently
verified after a fresh session. The final fresh-session state was daylight WB,
single drive, ISO 12800, f/3.5, 1/20, and EV 0.

K-1 II old-family focus was not qualified in this run because the camera's
physical AF/MF switch was not in AF; the driver fail-closed before sending
`0x9016`. No focus claim is made until that physical prerequisite is set and
near/far lens motion is observed.

## 2026-11-09 host-side defect fixes, no camera session

Two defects were reproduced and corrected offline; neither run touched a
camera, wrote the card, or created a restoration obligation.

`pentax_jpeg_bounds()` byte-scanned for the first `ff d9` in a live-view
buffer. An EXIF APP1 segment can embed a thumbnail carrying its own SOI/EOI
pair, and that inner EOI sits inside the APP1 payload, so the scan returned
`GP_OK` with a length ending at the thumbnail. The caller in `library.c`
appended that prefix, set the MIME type and reported a successful preview
whose lower rows were never transmitted. The function now walks markers: every
length-bearing segment is skipped whole, TEM and RSTn are payload-free, and
inside entropy data `ff 00` (a stuffed FF, which per ITU-T T.81 must always
follow FF inside a scan so a bare `ff d9` cannot occur there), `ff d0..d7`
restart markers and `ff` fill bytes are honoured. A segment length running
past the end of the buffer is corrupt data, not a frame. The offset/length
contract is unchanged. The new EXIF-thumbnail case fails on the previous code
and passes with this change, which is what proves the test is load-bearing
rather than tautological.

Issue #141 review feedback on `examples/pentax-persistent-config-benchmark.c`
was reproduced from source and corrected. `set_keep_live_view()` passed a
string literal to `gp_widget_set_value()` for `pentaxpclvkeep`, which is a
`GP_WIDGET_TOGGLE` consumed as an `int`; `"off"` reads back as nonzero, so the
cleanup set `keep_live_view=1` again while logging `live-view-keep=off
result=0`. It takes an `int` now and reads the toggle back after clearing it.
Cleanup also treated a failed readback as "restore not needed"; a failed read
after a write leaves the state unknown, which is not unchanged, so cleanup now
restores best-effort whenever the state is unknown, verifies that restore with
an independent readback, and reports `operation_result`, `restore_result` and
`final_value_verified` separately, exiting non-zero on UNKNOWN or MISMATCH.

`tests/test-pentax-keep-live-view-toggle.c` drives the real
`camera_get_single_config`/`camera_set_single_config` path against a seeded
Pentax fixture with no wire IO. It records one dispatch quirk found while
writing it: in `MODE_SINGLE_GET`, the opcode-gated branch of `_get_config()`
returns `GP_OK` and hands back whatever a declined handler left in its output
pointer, so a non-Pentax `pentaxpclvkeep` get returns `GP_OK` with a NULL
widget. Callers must not assume a non-NULL widget on `GP_OK`. That quirk is
asserted only for the widget and printed as a note; it is not corrected here
because changing `_get_config()` return codes is outside this scope.

Suite state: 23 ok / 2 fail. Both failures are pre-existing and unrelated to
these changes — `test-gp-port` and `test-gphoto2` ("Unknown model") fail
identically on clean HEAD with the fixes stashed. No hardware gate was run, so
no live-view frame, d035 value or focus-peaking state is claimed as measured.

## 2026-11-09 K-1 II preview attempt on main; wedge before any focus test

The attached K-1 II (`25fb:0183`, PTP mode) came back online and one bounded
five-frame PC live-view run was attempted against `origin/main` at `7e6dec95f`,
using the research-enabled build so the Pentax preview path is compiled in. A
read-only init probe passed first with VID:PID verified before any write.

Frames 1 and 2 transferred (`0x2001`, 17093 and 28271 bytes). The post-frame PC
live-view restore after frame 2 returned `0x02ff`, frame 3 then returned
`0x02f9`, and the body left the USB bus entirely. No process held the port, so
this is not a host-side leak; it matches the §6.5 wedge signature where only a
physical power cycle recovers PTP. No recovery was performed or claimed and the
camera is currently unreachable.

Two things this run does **not** establish, both recorded in
`docs/pentax/evidence/2026-11-09/k1ii-pc-lv-preview-wedge.md`:

- `valid_jpeg=yes` is not frame-integrity evidence here. The tested build is
  `main`, which still has the old first-`ff d9` scan; the marker walk is only on
  `feature/polaris-capture-events`. Those two frames need re-validation against
  the new parser before any integrity claim.
- No focus command was sent, so this contributes nothing to the unresolved
  direction question. Neither `0x9016` nor `0x9017` was issued and no lens
  movement was observed.

The earlier note in this file that "no hardware gate was run" applied to the
host-side fixes above and stands for those; this paragraph supersedes it as the
record of what was subsequently attempted on the body. Next step is an operator
power cycle, then re-run preview against a build carrying the marker walk before
anything focus-related is attempted.

## 2026-11-14 physical camera-session checkpoint — corrected

The current split session used K-1 II directly on the PC and K-3 III through
Polaris. The first K-1 preview `-6` result came from the generic host-check
prefix, which was configured with `-Dpentax_research_capture=false`; it is not
current camera or driver failure evidence.

The correct research-enabled build used source
`fc1599552c268bdf863106cf3505d609ea158edc`, isolated prefix
`/tmp/pentax-research-host.Iqq8or/prefix`, and `ptp2.so` SHA-256
`b13f6d1464bb2d2f31b0365f86665ad3d5de953f40274454c0e011f53818d4f6`.
Offline tests passed 26/26. With the exact isolated runtime proven, K-1 II
one-frame and five-frame previews were accepted by the driver's
`pentax_jpeg_bounds()` marker walk, passed the helper's MIME/SOI/EOI boundary
check, and cleaned up. Independent `file` identified all six retained frames
as baseline 8-bit 720x480 three-component JPEGs; no pixel decoder was installed
for rendered-image inspection.
The source-faithful shutter helper also passed `00:20 -> 1/30 -> 00:20`
through live conditions after its parser was corrected for the camera's
`MM:SS` widget form. No focus, still capture, or Bulb command was run.

K-3 Polaris identity, service liveness, exact code-780 firmware, and command-268
shutter-list discovery passed. Capture remains held because the required
exposure-mode query attempts a second gphoto2 USB claim and receives `-53` while
`pgphoto` owns interface 0. This is integration ownership evidence only. The
canonical details and retained paths are in
`docs/pentax/REAL_HARDWARE_TEST_LOG.md`.

Next physical work is operator-gated K-1 focus or capture/Bulb qualification;
K-3 requires a documented single-owner mode oracle before capture. Do not
infer a libgphoto2 defect from the discarded research-disabled invocation or
from the Polaris ownership failure.


## 2026-11-14 offline follow-up — physical session paused

The cameras are unavailable for approximately eight hours, so no further
hardware command was issued. Source audit confirms that the next K-1 II focus
probe is appropriately fail-closed: `_put_Pentax_OldFocusDrive` obtains live
`GetAllConditions`, requires AF mode field offset 196 to be non-zero, then sends
one amount-5 `0x9016` command with no retry. The IT2 old-focus direction and the
current code mapping remain in conflict, and retained hardware evidence has no
observed lens movement. Direction must therefore remain unqualified until the
operator observes a bounded Near/Far pair.

The K-1 preview helper's `valid_jpeg=yes` is only a MIME/SOI/EOI boundary
check, but the running driver also accepted each frame through its marker walk;
independent `file` identified all six retained files as baseline 8-bit 720x480
three-component JPEGs. K-3 capture remains blocked by the proven `pgphoto` USB
ownership issue.
No capture, Bulb, reset, firmware operation, or second USB owner was used while
preparing this handoff.


## 2026-11-14 remote K-1 focus protocol result

With the user authorizing remote operation but unable to observe the lens, the
bounded K-1 II old-focus pair was run against the exact research build. `init`,
`near-lv`, and matching `far-lv` all returned cleanly: each focus command used
amount 5, one `0x9016` request, no retry, response `0x2001`, valid preview
continuity before/after, and cleanup `ok`. A fresh conditions read remained
state 0 and idle with no card or exposure operation. This is a
protocol/transport/cleanup PASS only; physical Near/Far movement and optical
restoration remain UNKNOWN, so the IT2/current mapping dispute is not resolved.


## 2026-11-14 remote K-1 ISO result

The dynamic test helper in `29d9470f9` selected only an advertised adjacent
value from the live descriptor and used bounded 100 ms condition polling. On the
K-1 II it proved `6400 -> 3200 -> 6400` with both target and restoration read
back through live `GetAllConditions`; a fresh session independently confirmed
6400 and idle state. This closes the current-session ISO live-baseline gate as
**HW-W PASS / EXACT RESTORED** without touching capture, card, Bulb, firmware,
or reset paths.


## 2026-11-14 remote K-1 live-view AF-position result

The cleaned-up test helper (`5702a64e8`) proved the K-1 II `0xd036` path with a
non-baseline `360,240 -> 310,190` write, structurally valid readback, preview
continuity, exact `360,240` restoration, explicit keep-live-view OFF, and fresh
`Current: 0` verification. This closes the transport/session-persistence gate
as **HW-W PASS / EXACT RESTORE**; a visible AF-area effect remains outside the
claim.


## 2026-11-14 K-1 II focus-peaking gate and active-PC-LV qualification

The direct-PC K-1 II session supplied the first current evidence for the
focus-peaking control. The pre-fix no-LV read returned GP_ERROR_BAD_PARAMETERS
(-2) even though no focus-peaking write had been attempted. The debug trace
showed the K-1 II 0xd02b descriptor as the known 16-byte array-UINT16 payload,
so the descriptor remains withheld from scalar normalization. The actual
focus-peaking handler is intentionally unavailable until the K-1 II session
owns PC live view; the defect was in the generic _get_config() single-function
dispatcher, which returned GP_OK with a NULL widget instead of propagating
the handler's GP_ERROR_NOT_SUPPORTED.

LibGphoto2 commit 4cbfcf27e fixes that error propagation and adds a
public-path regression assertion. Generic impact is limited to function-backed
single-config errors: no PTP opcode, payload, timeout, session, transfer, or
non-Pentax device behavior changed. The existing build-k1ii-marker research
configuration rebuilt ptp2.so with SHA-256
b0ba97a46b1ec2b893f4207562f7d0ea8e67f345850b20da625bc069d5b3ee99.
The focused offline test passed. The full existing offline run passed 25/27:
the new and all Pentax tests passed; unrelated test-gp-port and
test-gphoto2 remained environment/fixture failures (test-gp-port unsupported
host-port operation and test-gphoto2 unknown model).

The active-PC-LV benchmark then passed one iteration with preview memory only:
start 0x2001, 7,347-byte frame, initial on, on -> off write and read-back,
restore off -> on, independent initial verification, and keep-live-view
OFF read-back 0. A fresh conditions session remained idle and responsive
(state 0, Manual/raw 8, ISO 6400, no shooting/processing/task change,
Tv-changeable yes, no bulb timer). Verdict is HW-W PASS / EXACT RESTORE for
the active-PC-LV control path, not a claim of visually inspected overlay.


## 2026-11-14 K-1 II single-config versus full-tree timing

The same exact rebuilt artifact was run through both public paths on one
persistent PC-LV session. The source-faithful single-lv focus-peaking write
took 0.307991 s and restore took 0.309237 s. The full-lv path took 4.952064 s
and 4.532114 s respectively. Both changed and restored the value with
independent verification, then cleared keep-live-view and read back zero.
Fresh conditions remained idle and restored. This is current direct hardware
evidence that full-tree enumeration costs roughly 15x on this body; it does
not justify weakening the verified single-config path.


## 2026-11-15 camera-session checkpoint — swapped placement

The K-3 III was directly attached to the PC and the K-1 II was behind Polaris.
The exact outcomes are recorded in `docs/pentax/REAL_HARDWARE_TEST_LOG.md`.

- K-3 III: two in-memory previews passed and one source-defined new-focus
  transport action passed. A source-faithful shutter round trip failed closed:
  `00:20 -> 1/8000` read back correctly, but restoration to `00:20` returned
  `-1` and the camera then left the USB bus. Treat this as the first current
  direct-libgphoto2 shutter/session failure to diagnose; do not patch from the
  Polaris K-1 result and do not retry the shutter until physical recovery.
- K-1 II on Polaris: identity, exact v108 provenance, control liveness, preview
  state, battery/storage reads, and one valid 720x480 snapshot passed. Command
  268 returned an empty shutter list and the device logged `shutterString index
  error`; no write was attempted. This is consumer/runtime evidence only while
  `pgphoto` owns the camera USB handle.

Next actions are source/offline first: trace the K-3 restore failure from the
first PTP operation, compare current code with the last known-good shutter
round-trip evidence, and add a deterministic regression before any new
hardware write. For Polaris, fix the empty-list fail-closed path and preserve
single-owner control; do not solve it by launching a second gphoto2 owner.


## 2026-11-15 Polaris K-1 II capture gate — current failure preserved

The user-authorized single capture was run through the existing OpenPolaris
canary helper against the exact v108 runtime. Preflight verified K-1 II
`25fb:0183`, code-780 firmware `6.0.0.54.108`, the retained v108 provenance,
and a live `pgphoto.stage2ondisk` process. Because command 268 returned an
empty list, the test deliberately sent no shutter write or guessed Bulb value;
it used only the helper's default `264 state:1;bulb:0;c:-1;` request after
stopping preview.

The live result was `state:1 -> state:-1005` in 3.629 seconds, with no state 4,
state 0, or code-773 publication. Mlog recorded a camera-side candidate path
`/app/sd/normal/SP_0017.jpg`, then `state:-110` for that same path, followed by
Polaris `PHOTO_RECORD Fail` and app-facing `state:-1005`. No new card file was
present in the before/after inventory. This is current consumer/integration
evidence of a post-initiation candidate/transfer/publication failure. It is not
a direct libgphoto2 qualification result, not the empty shutter-array issue, and
not a reason to patch generic or Pentax library code without a direct-host
reproducer.

The post-failure K-1 II remained responsive (`286 state:1`), preview was left
off as the requested cleanup state (`292 state:0`), storage was unchanged,
`pgphoto` PID 16745 and port 8080 remained alive, and no retry/reset/second USB
owner was attempted. Retained machine result:
`/tmp/k1ii-polaris-capture-20261115.json`. Preserved device logs:
`/tmp/k1ii-polaris-capture-logs-20261115/polaris-logs-20261115-004314.tar.gz`.

Required next steps remain bounded: attach this evidence to patcher issue #145,
preserve the candidate/ownership barrier in the implementation, and only then
design a fresh-session recovery or direct-host reproduction. Do not classify
this as a passing shutter because the camera emitted an intermediate candidate
path; the complete lifecycle and output-publication contract failed.


## 2026-11-15 K-1 II Polaris follow-up — list/preview pass, writes rejected

The post-capture K-1 II remained reachable through exact v108. Five control
liveness probes passed. Two consecutive no-capture command-268 reads returned a
stable 56-entry valid timed list with current index 2 (`00-20`) and no malformed
entries; this is newer evidence than the earlier empty response, but is only a
session-local observation.

A bounded command-291/292 preview cycle passed: preview started with `ret:0`, a
720x480 baseline JPEG was returned by the existing snapshot endpoint (25,057
bytes, SHA-256
`27b04078ee4504e1c310fa3f48df87c3450dbd8f7f54ca696621e684c13d209e`), and
preview stopped with `ret:0` and read back `state:0`. No capture occurred.

With preview confirmed off, one source-defined adjacent advertised value was
selected through app command 261: index 3 (`00-15`) from the live list. The
camera returned raw `ret:-2110` and the device logged `SP_SET_SHUTTER FAIL`.
The exact restoration request for the original index 2 (`00-20`) also returned
`ret:-2110`. A fresh read-only command-268 response still reported index 2, so
no setting changed. The camera, storage, pgphoto PID 16745, and port 8080 stayed
healthy; no retry or capture followed.

This is current Polaris consumer/integration evidence for the known K-1 II
`-2110` write-rejection path, not a direct-libgphoto2 result. It should inform
patcher #235/#274 and the canonical libgphoto2 #143 mode-gating work, but it is
not grounds for a generic library change or an app-side retry/padding
workaround. Raw logs are retained at
`/tmp/k1ii-polaris-2110-logs-20261115/polaris-logs-20261115-005724.tar.gz`.


## 2026-11-15 — current K-1 II capture evidence supersedes the one-shot failure only

Two consecutive user-authorized default captures on the exact v108 Polaris
runtime completed and published one JPEG each: `SP_0018.jpg` and `SP_0019.jpg`.
Both had the complete `1 -> 4 -> 2 -> 3 -> 0` lifecycle and code 773
publication. The second capture entered with `recovery_required=1` and still
passed, so the current recovery admission path did not remain wedged after a
successful transfer. This is stronger current evidence than the earlier
`SP_0017` candidate/`PHOTO_RECORD Fail`, but remains consumer/integration
evidence while `pgphoto` owns the USB handle.

The refreshed complete Mlog/Clog and auxiliary log archive is
`/tmp/k1ii-polaris-camera-logs-repeat-20261115.tar.gz` with SHA-256
`2e5da7538586a71a25ab404b5f79153ab376ca5a73a4b0c2107151ef00917406`.
The archive analysis found no current camera crash signature. It did find
historical `pgphoto is exit`/restart records and repeated Wi-Fi driver resource
warnings; neither occurred during the two successful captures. The command-261
shutter setter still returned `-2110` for both target and exact restoration and
must not be conflated with the successful command-264 capture path.

Required next direct-host gate remains unchanged: reproduce any remaining
failure with the exact clean libgphoto2 SHA and a directly attached body before
changing libgphoto2. Do not claim Bulb or setting-write support from these two
ordinary integration captures.

## 2026-11-15 11:54 UTC — exact-main K-3 III startup gate blocked

Clean e4840f4290ad5acc4df5c228dc9520b044366b87 research-enabled host build passes
26/26 tests; exact installed core/port/camlib paths verified. One --summary on
25fb:0189 usb:001,006 finds a reused PTP session: d035 and GetAllConditions
return 0x2017, vendor enable returns 0x2002. No settings or shutter command was
sent. This is not a clean fresh-session reproducer, and not grounds for guessed
recovery or a consumer workaround. The user cannot physically power-cycle now.
Preserve previous restoration obligations; resume with a physical power-cycle,
fresh conditions and preview, using this same source SHA. Full details and
private-evidence location are in REAL_HARDWARE_TEST_LOG.md.
## 2026-11-17 K-3 III current-main direct-PC continuation

The clean current `main` SHA `4ef07e9209e827a3ab0013edd5ac1f874892c423` was built in an isolated research-enabled prefix. The exact K-3 III (`25fb:0189`, firmware 2.20) remained usable for read-only operation: exact-model init passed, 53/53 in-memory preview frames passed, and five independent configuration sessions reported stable Manual-mode conditions and non-empty advertised control domains. The host gate passed 26/26.

The bounded shutter test selected the advertised `1/16000` value from a live baseline of `00:30`. The target setter returned `-1` and live conditions still reported `30/1`. The baseline request returned `0` and an independent session confirmed `30/1`. The original value was preserved. This does not qualify restoration from a changed value or identify whether the SET or verification failed. Keep the earlier applied-target/failed-restore result open. Start the next write A/B after physical K-3 III recovery and retain raw `GP_LOG_ALL` for the first failed transaction. See the [continuation evidence](docs/pentax/evidence/2026-11-17/k3iii-current-main/SUMMARY.md).

## K-1 Mark II direct USB settings, 21 November 2026

On the v114 pin, shutter speed, aperture, ISO and white balance could change on the body while an immediate public widget read returned the previous selection. The public EV setter took a generic path which bypassed the Pentax readiness and verification checks. Commit `ed958942f4452ffa8e7554ece32acd75804198fd` fixes these paths. All five controls passed changed-value readback, restoration, fresh-session verification and cleanup in Manual on the PC. EV also passed across zero. The direct preview and earlier shutter comparison are recorded in the hardware log.

Use the tested SHA as the candidate for the next Patcher dependency upgrade. Follow the existing upgrade procedure, qualify both camera models on the packaged runtime and keep the native pre-setter idle refusal and EV array publication as separate Patcher work. White-balance latency and K-3 III reconnection still need their own evidence. [Direct test results](docs/pentax/REAL_HARDWARE_TEST_LOG.md) · [Driver issue #169](https://github.com/ian-morgan99/libgphoto2/issues/169) · [Patcher master handover](https://github.com/ian-morgan99/benro-polaris-firmware-patcher/issues/149)

## 2026-11-23 — K-3 III direct USB preview repeat

Driver 0f2f34e00040, USB 25fb:0189. A single preview decoded as a 1080 × 720 JPEG with the production capture macro enabled. The default host build returned -6.

The K-3 III repeat gate failed on direct PC with the v115 driver and the production Pentax capture feature enabled. Five preview requests in one CLI invocation returned two frame payloads (72,249 and 67,398 bytes in 15 and 20 ms). The next three 0x9006 calls each ended with 0xa008 after 30 attempts and zero bytes in 1.28–1.30 s. Fresh readback showed PC live view had changed from off to on. An explicit pentaxpclvmode=off succeeded and another fresh session confirmed off. No still exposure. Compare the preview failure and camera-exit restoration branches against the successful single-frame trace before changing retries or polling intervals. This reproduces below Polaris.

## K-1 II session admission retest

23 November 2026, direct PC retest. The K-1 II was visible at 25fb:0183 on usb:001,011 with no holder reported by fuser before opening. Using the v115 driver pin 0f2f34e with the Pentax research capture build option, a read-only shutterspeed request failed at OpenSession: 0x02fa. Initialization reported the camera state busy or unknown and refused session close and USB reset. No shutter value was obtained, no setting was changed and there is no restoration obligation. This run yields no valid setting or descriptor-cache performance measurement. Local evidence: Patcher out/k1ii-current-eIllas/preflight.debug.

## K-1 II direct USB descriptor-cache A/B, 23 November 2026

After the earlier busy refusal, the camera enumerated at 001,014 and independently reported shutter 00:01. Tested driver 0f2f34e00040, Pentax capture option enabled. Each row is a fresh gphoto2 session. The ten-widget path list was copied from the prior ten-widget trace. The single-widget case reads ISO. Isolated XDG settings directories selected the cache TTL. Each driver trace confirms the selected TTL. All requested widgets returned, with no property writes.

| TTL (s) | Widgets | Wall time (s) | PTP requests | Descriptor reads | Value reads | GetAllConditions |
|---:|---:|---:|---:|---:|---:|---:|
| 2 | 1 | 8.262 | 63 | 30 | 18 | 5 |
| 30 | 1 | 6.624 | 51 | 18 | 18 | 5 |
| 2 | 10 | 58.552 | 500 | 278 | 171 | 41 |
| 30 | 10 | 32.043 | 296 | 74 | 171 | 41 |
| 30 | 10 | 30.338 | 294 | 72 | 171 | 41 |
| 2 | 10 | 57.321 | 492 | 270 | 171 | 41 |

The longer TTL cut roughly 200 descriptor reads per ten-widget walk and about 26–28 seconds. All four ten-widget sessions still made 222 requests other than descriptor reads. Inspect repeated widget-tree construction and uncached reads next. Preserve fresh condition values, writability and mode-specific choices in any optimization. A 30-second global TTL was an experimental control only. The cache compares whole-second time(NULL) timestamps with strict expiry, so a 1.251-second interval can cross two second boundaries; relative time alone cannot establish invalidation. Local raw evidence: out/k1ii-cache-ab-iRi0Ca.

## Follow-up: ten K-1 II controls in 2.89–3.04 seconds

The absolute-path benchmark made ten single-config calls that failed with -2, then returned the requested widgets through the full-tree fallback. The earlier cache experiment measured the cost of that fallback. Repeated the same ten reads with their unique leaf names on USB 001,014, in one fresh gphoto2 session per run, on the same v115 driver and 2-second TTL. All ten returned in 2.887 and 3.044 seconds including startup and teardown, using 20 PTP requests and six descriptor reads per run. The absolute-path runs took 57.321 and 58.552 seconds with 492 and 500 requests. Labels, types, writability and choices matched across methods; all current values matched except the advancing camera clock. Single ISO took 2.223 seconds and 13 requests by leaf. No setting was written or needed restoration. Use leaf names for these tested controls. Do not strip arbitrary paths without checking uniqueness. For appliance latency, verify the names actually passed by pgphoto, per-session init count and timing at the Stage-2 boundary before proposing any cache or firmware change.

## K-1 II continuous live view and shutter setting on direct USB, 23 November 2026

One long-lived v115 driver session (0f2f34e, research capture enabled), K-1 II 25fb:0183 in Manual. Enabled the session-local keep-live-view toggle, started PC live view once and requested frames continuously for 12 seconds, with a 33 ms pause between requests. No still capture. JPEG payloads were checked for start/end markers in memory. This measured delivery to the host, not Android presentation, scene-to-screen latency or the rate of unique sensor exposures.

276 frame payloads returned, 198 distinct byte lengths. First frame at 1.418 s. Excluding startup and the deliberately interposed shutter transaction, median frame delivery gap was 34.7 ms, p95 40.0 ms, maximum 48.9 ms. After frame 103, checked camera conditions, changed the advertised shutter selection from 1 s to 2 s (631 ms including widget fetch), verified conditions and widget (106 ms), then resumed frame delivery. Frame 104 arrived 777.6 ms after frame 103. The 1 s restoration passed in session; a separate session confirmed shutter 00:01, conditions 1/1, idle state 0. Session teardown took 2.228 s.

In a separate three-frame comparison, opening and closing PC live view per frame took 2.906–3.136 s per frame. In the first retained-mode comparison the idle-only test assertion rejected state 46 even though conditions showed 2/1 and later 1/1; fresh session verified restoration. The continuous test kept the idle preflight and checked active-state readback, Manual mode and the camera's shooting/processing/task flags. Trace and test programs: Patcher out/k1ii-preview-mixed-wXQX.

For the appliance owner: correlate real frame acquisition, 8080 frame publication and Android display on a verified K-1 II session. Record whether retention is enabled, count live-view starts/stops, measure time in the admission queue and measure the next delivered frame after a setting. Preserve command priority and bounded radio backoff. The PC's sustained rate is a comparison point, not a safe radio polling rate.

2026-11-24 — K-1 II direct read-only native startup key reproduction recorded in docs/pentax/REAL_HARDWARE_TEST_LOG.md. Investigate optional autofocusdrive discovery fallback at the consumer boundary; verify frequency on Polaris before changing policy.

2026-11-24 — Matched direct API and validator K-1 II read timing recorded in REAL_HARDWARE_TEST_LOG.md. Four matched values; costly full-tree fallback and repeated session lifecycle isolated. See patcher #369.

2026-11-24 — K-3 III direct-PC descriptor gate confirms five zero-element enumerations on the wire. See hardware log and patcher #387 for fixture design.

2026-11-24 — K-1 II current-value read cost: compare one fresh conditions snapshot against cached ISO/aperture leaf reads; details in hardware log and patcher #369. Candidate consumer optimization requires a changed-value/active-view check.

2026-11-24 — Optional physical K-1 II settings, retained live view and two verified release paths completed; fresh session confirmed original shutter/ISO. See hardware log and patcher #369 for single-JPEG event-drain differential.

## 2026-11-21 — v114 K-1 II direct comparison

The exact v114 libgphoto2 pin `4ef07e9209e827a3ab0013edd5ac1f874892c423` passed direct USB read-only init, bounded in-memory preview, Manual shutter `20/1 → 1/30 → 20/1` and ISO `6400 → 3200 → 6400`. Both changes and restores were verified on conditions with clean exit. Preserve the v114 Polaris idle-gate investigation. The direct shutter test selected another advertised target, so the exact 15 s comparison remains separate. See the same-date canonical hardware log and archived direct traces.

The AC-powered direct preview endurance follow-up completed 50/50 in-memory preview buffers with clean teardown on the same v114 pin. BenroHardwareValidator completed 456 passed and 8 skipped over its full offline suite. Exact v114 Stage-2 hash verification and bounded ARM execution passed with 265 relocations resolved and 100,000 instructions executed. The validator does not drive the attached USB camera. Keep the direct and appliance qualification results separate.

The same-target follow-up proves direct 20 s → 15 s → 20 s on the exact v114 library pin, with PTP property and fresh conditions confirmation. Keep the Patcher idle admission trace as the first fix for the matched Polaris rejection. A separate direct preview run confirmed five valid preview buffers with four byte-distinct adjacent pairs. Neither result qualifies native 8080 forwarding. No driver sources changed.

2026-11-24 — K-1 II direct read-only native startup key reproduction recorded in docs/pentax/REAL_HARDWARE_TEST_LOG.md. Investigate optional autofocusdrive discovery fallback at the consumer boundary; verify frequency on Polaris before changing policy.

## 2026-11-24 — K-3 III PC recognition control for Polaris v115/v116 investigation

Host USB 25fb:0189, usb:001,006. Using the v115 host-driver prefix, auto-detect returned Pentax K-3 Mark III (MTP mode). Fresh gphoto2 --summary reported firmware 2.20 and successful Pentax vendor enable with flags 0x00000000. Read-only session, no settings changed or restoration due. Debug log /tmp/k3iii-recognition-aeeCzM/summary.log. This is host evidence only.

2026-11-24 K-3 III USB ownership check (#347): direct host v115 prefix, fresh gp_camera_init succeeded. Candidate binding producer resolved the actual port usb:001,006, published an open unlinked marker for bus 1/device 6/inode 1511, and the same process held /dev/bus/usb/001/006. gp_camera_exit returned 0. No capture or settings changed; no restoration due. PC producer check only; Polaris hotplug qualification pending.

Second fresh direct PC session: patcher a49e252 supervisor started with empty synthetic sysfs view, then the real K-3 III sysfs entry became visible. A host executable exercising the candidate binding code held the actual camera. The production supervisor adopted 1-4|25fb:0189|1:6, without restarting. Camera exit 0, binding fd cleared (-1), no settings changed. Session and supervisor logs: /tmp/k3iii-native-pc-wrbGEy/.

## 2026-11-25 K-1 II direct PC, Bulb baseline discrepancy

Host v115 driver prefix, usb:001,011 (25fb:0183). Two fresh sessions reported raw mode 9 Bulb, idle, Tv-changeable=no, bulb-timer=yes, bulb-seconds=20/1, ISO 200 and aperture 40/10. shutterspeed reported 00:01 in both; pentaxdirectshutter also reported 00:01 on the second session. These are different exposed fields; do not assume either widget verifies the active Bulb timer. No writes or exposure. In-memory pentax-safe-preview requested five frames and stopped at frame one with -6, zero delivered. No cadence measured. Raw records: /tmp/k1ii-pc-preflight-ca9G3g/. No restoration due.

## 16 December 2026 — K-3 III 2.20, PC USB 25fb:0189

Direct main 825d999b67aeb27c33284421a630a9eaacfbf046, capture-enabled host build.
Manual 25 s, ISO 100, f/5, EV 0 and multi-auto WB each changed and restored.
The speed checker needed three reads on restore. Two DNGs unpacked with matching
EXIF. The 30-frame request produced 31 complete frames and returned to LV off.
No outstanding setting restoration. Focus observer unconfirmed. See the
[session record](docs/pentax/evidence/2026-12-16/k3iii-usb/SUMMARY.md) for
raw hashes, negative results and timing. No Polaris claim.

## 17 December 2026 — K-3 III firmware 2.20, PC USB 25fb:0189

Read-only recheck of main 825d999b67aeb27c33284421a630a9eaacfbf046.
All five restored values persisted, body idle, live view off, battery 33%.
No exposure, focus command or change to restore. See the
[readback](docs/pentax/evidence/2026-12-17/k3iii-usb/SUMMARY.md).

### 2026-12-29 · K-1 II Green timer recheck

The direct packaged CLI trace and isolated driver replay are approved as the development baseline for this specific fix. Direct PC qualification is still owed. IT2 2.6.2.5 RemoteAssistant/MtpDevice.cs Connect 3582–3607 enables vendor mode before GetAllConditions. MainWindow.cs 6102 calls GreenButton at 3751, then MtpInterruptFunction at 5300 sends 0x9013 without data or arguments. IT2 ignores the result. Our explicit K-1 II action checks two fresh idle observations before and after, then requires timer-off readback. The only new case is a previously unarmed session whose initial conditions request returned UnknownVendorCode before vendor enable. Consume that allowance once. Preserve the capture recovery flag. No automatic Green press or generic PTP change. The K-3 III and other cameras are excluded. Test timer state, menu and recovery on the installed build before claiming a physical switch.

v144 update: the single Green request was acknowledged, but timer readback remained on. Do not assume a physical timer toggle or repeat blindly. Compare IT2 Tv descriptor and 0x900f flags across a known physical switch. Preserve explicit software-mode gating. See the 29 December v144 hardware record.
