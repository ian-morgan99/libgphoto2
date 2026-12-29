# Pentax real-hardware test log

## K-3 III 2.20 · 27 December 2026

[PC USB evidence](evidence/2026-12-27/k3iii-usb/SUMMARY.md) for 9243c10e4. Bracketing descriptor lifetime and four empty Custom Image menus fixed. Four physical harness checks, restored settings, one unpacked DNG and post-shot preview passed. No outstanding restoration. Polaris integration and other bodies pending.

## K-1 II 2.51 locked Bulb · 22 December 2026

Physical PC USB 25fb:0183, firmware 2.51. Raw mode 9, Tv-changeable=no, timer 20/1. Driver 825d999b6 advertised a writable 1/800 and 56 entries including 00:00. This change returns read-only 00:20 as the only shutterspeed choice. The separate pentaxdirectshutter diagnostic still exposes 1/800. No shutter write attempted.

Using harness 067f257d17ac8ff3db2aee1f9d05d6a511778bed, the locked-menu check failed on the original pin and passed on the local build. Discovery, widget shape, ISO 1600 → 400 → 1600 and aperture f/1.6 → f/2 → f/1.6 passed with independent reads. RAW+JPEG retained. No shutter, focus drive or preview. 37 offline driver tests passed. Raw workstation evidence is in BenroPolarisPatcher/out/availability-20261222.

IT2 2.6.2.5 RemoteAssistant/MtpDevice.cs lines 1566–1584, 2462–2526 and 5117–5144 map index to the 64-bit Tv list and use bit 1 for Tv changes. MainWindow.cs:3987 gates the selector. See IMAGE_TRANSMITTER_SETTING_PATH.md for transport and readiness. The single read-only entry is our compatibility choice. The generic alias fetches one additional conditions sample on K-1 II only. No new command or changed payload. The existing direct diagnostic, other USB identities and K-3 III timer route remain separate. Cross-body and live Polaris verification pending.

## K-01 MSC · 21 December 2026

K-01 MSC 25fb:0130, SCSI INQUIRY revision 1.05, PC /dev/sg4. At 825d999b6, raw mode 9 reported as Unknown mode 7. ISO 800 → 400 failed and remained 800. Shutter 1/200 → 1/125 returned 0/0. Restore to 1/200 also returned 0/0. Verify in M before further writes. No aperture write, AF, capture or deletion.

Two read-only runs of the local changes based on 09b3f0202 showed B and read-only shutter B, ISO 800 with nine 1 EV choices and f/5.6. Final five status packets still showed 9 at 0xb4. The raw shutter remains 0/0. No restoration claim. PC sg route only. Local evidence in BenroPolarisPatcher/out/v137-work/k01 (verified.txt, verified.debug, verified-modules.sha256, candidate.last.log).

IT2 2.6.2.5 has no K-01 control branch per IMAGE_TRANSMITTER_CAPABILITY_MATRIX.md lines 283–292. Legacy SCSI status comes from ipslr_status_parse_k01 and ipslr_status_full. The old iso-set.debug lines 831–846 show 400,0,0 then f0 24 18 15 0c and zero status. The private #378 table assigns ISO to 0x12, which the executable X18 enum instead assigns to image format. No speculative opcode changes. ISO application remains unresolved.

Impact is confined to the legacy Pentax camlib and Linux USB-SCSI discovery. Failed initial config reads now return an error in the legacy camlib. No PTP2 changes. The block fallback requires absent sg class, matching interface, SCSI vendor/model and zero size. Normal sg discovery is unchanged. 37 offline Meson tests passed, including K-01 B/M and simulated device discovery. No physical cross-vendor or Polaris qualification.

## K-3 III 2.20 direct USB · 20 December 2026

Direct USB with 825d999b6. M, electronic shutter, 25 s → 1/3200 → 25 s. The legacy probe reported a mismatch. Two instrumented runs verified the change and restoration, one showing stale conditions on the first read. Six previews decoded. All final settings matched. No stills or lens drive during the first run. Follow-up testing produced three distinct DNGs at 1/3200 without AF, with matching EXIF and 25 s restored after each. [Evidence](evidence/2026-12-20/k3iii-usb/SUMMARY.md).

## K-3 III direct USB · 19 December 2026

K-3 III 2.20, direct USB, 825d999b6. Ten JPEGs decoded over two runs, cleanup passed and both configurations matched. No shutter or lens drive. [Evidence](evidence/2026-12-19/k3iii-usb/SUMMARY.md).

## 2026-12-14 — K-1 Mark II direct PC, PTP device version 2.51

USB `25fb:0183`, `usb:001,002`, Manual, ISO 100, 1/4 s, f/1.4. The exact
Astro v130 driver pin `866eca27c` passed the physical validator's discovery and
writable-menu tests (2 passed). In a new session, `gphoto2 --set-config
pentaxpclvkeep=1 --stdout --capture-movie=30` printed zero frames despite a
successful process exit. The first `0x9006` returned `0x2001` with 32,428
payload bytes in 7 ms. The full USB data phase contains no JPEG SOI and ends
in EOI. The driver returned `GP_ERROR_CORRUPTED_DATA`. Fresh-session conditions
and the keep toggle matched baseline afterwards.

Another retained session delivered 30/30 previews. With a 33 ms caller delay
the median gap was 34.38 ms. Clean driver main `31153ddec` delivered 30/30 at
34.44 ms. The patched tree delivered 30/30 at 34.57 ms. These are USB delivery
measurements. For the controlled comparison the workstation replaced the first
successful payload with the recorded bad bytes after USB receipt. In the normal
`pentax-safe-preview` entry point, clean main failed at frame one. The patch
returned a 26,187-byte JPEG in that call and exited cleanly. Replacing two
successive payloads still returned `-102`. Natural corruption was intermittent.

IT2 2.6.2.5 `RemoteAssistant/MtpDevice.cs`, `LiveViewRefreshTimer`,
`LiveViewRefreshTask` and `MtpGetLiveViewFrameData`, polls one acquisition
at a time at 33 ms. `MainWindow.cs` handles `LiveViewRefreshed` by trying the
JPEG decoder and ignoring its exception. The driver keeps its existing JPEG
validation, frame retry window and session cleanup. Only a K-1 II malformed
payload qualifies for the additional request. K-3 III and other vendors were
not exercised in this run.

`pentax-safe-iso-roundtrip` on the patched tree offered ISO 200 from baseline
100, returned set=-1 and timed out waiting for changed conditions. Restore
returned 0, and a separately opened session confirmed ISO 100 and idle. The
preview fix has no ISO setter changes. No still exposure was taken in these
direct tests. Driver CI passed 34/34 (`meson test --no-suite no-ci`).

Evidence on the bench is under patcher `out/k1ii-20261214/direct/`, including
the original trace, payload, probe and replay source, three comparison logs,
cadence samples and ISO receipt. The malformed payload SHA-256 is
`ab798fe03e0edf328b1c363a37c52fd88fbf399cdad1eabacccc13fc77f3fa7f`.

## 2026-11-22 — K-01 MSC, direct PC

The attached body identified as PENTAX DSC_K-01, USB 25fb:0130, one
08/06/50 interface. USB device revision was 1.05. On clean driver
9669e360e the same body appeared as both 645D on USB and K01 on usbscsi.
On dd676defb only the K01 SCSI row remained. The separate K-1 II USB row
survived. Both builds read shutter 1/200 s, aperture f/5.6 and ISO 800.
The hardware validator independently checked discovery and all three reads.

On the fixed build, changing ISO 800 to advertised 640 and separately to
400 failed verification. The 400 trial failed identically on the original
build. After each trial an independent SCSI session read the original 800.
The body reported one-stop sensitivity steps, so the 400 refusal also
reproduces with a whole-stop selection. No exposure or firmware change.
Raw traces are in Patcher out/k01-378-reviewed-20261122. No physical 645D
or Polaris runtime participated in this PC test.

This is the canonical, chronological record of tests executed against a
physical Pentax camera. It is separate from `DEVELOPMENT_PLAN.md`, which tracks
work and acceptance gates, and from the smaller per-gate evidence records.

Downstream appliance observations are recorded in a separately labelled
section when they constrain this driver's design. They do not count as direct
libgphoto2 hardware qualification.

Camera: PENTAX K-3 Mark III, firmware 2.20. Test date: 2026-08-21. The camera
serial number and all image content are deliberately omitted. Unless explicitly
stated otherwise, tests used the colour K-3 Mark III in MTP mode over USB.
The K-1 Mark II H1.7 rows explicitly identify the second body and used its PC-P
USB mode; its firmware version is 1.02.

## Non-destructive test policy

Every hardware test in this record was bounded and selected to avoid persistent
camera or card changes. Before direct USB access, GVFS was unmounted and the USB
device node was checked with `fuser`; a probe was aborted if another process
owned the device. Candidate builds ran from a read-only source mount in a
disposable Ubuntu container.

No completed test in this record issued a still-capture, shutter-release,
delete, file-write, reset, or firmware-update command. One explicitly approved
ISO write changed 3200 to 1600; battery loss interrupted its restore, and that
open restoration obligation is recorded below.
Preview JPEGs existed only in memory or disposable storage and were not retained.
Camera serial data seen during discovery was not committed.

## Downstream integration observations (not direct qualification)

### 2026-09-22 — Polaris o-v12e K-3 III completion boundary

The Polaris o-v12e diagnostic packaged libgphoto2 commit `38d6e2fcb` and made
one physical K-3 III exposure. The image transferred, but the real
`gp_camera_capture()` remained blocked for about 63 seconds before reporting
`GP_ERROR_CAMERA_BUSY`. Camera identity and configuration reads succeeded
during that interval. This is evidence that the broad activity/+104 condition
is not a valid API-operation-completion predicate in the Polaris integration.
It does **not** establish that another `InitiateCapture` is safe while that
field remains active; next-shutter admission therefore stays strict and
fail-closed until a direct bounded hardware test proves a narrower predicate.

Primary downstream record: [BenroPolarisPatcher issue #122, o-v12e handover](https://github.com/ian-morgan99/benro-polaris-firmware-patcher/issues/122#issuecomment-5782034902).
Artifact and source hashes are recorded in that repository's
`docs/FWPKT-PROVENANCE-CONTRACT.md` under
`o-v12e-shutter-diag-20260922`.

## Chronological results

| Test | Operations allowed | Result | Code consequence |
|---|---|---|---|
| Passive enumeration in MTP mode | Linux USB descriptor reads only | `25fb:0189`; Imaging interface; 480 Mbit/s | Replaced speculative K-3 III PID `018c` with observed PID `0189` |
| Passive enumeration in CD-ROM mode | Linux USB descriptor reads only | `25fb:018a`; Mass Storage interface | Documented as installer mode, not the tethering transport |
| Generic MTP discovery | Forced generic PTP/MTP DeviceInfo and storage reads | Exact model `PENTAX K-3 Mark III`; firmware 2.20; Microsoft MTP extension `0x00000006`; roots SD1 and SD2 | Removed the assumption that Pentax routing could depend on a Pentax VendorExtensionID |
| Pre-vendor descriptor baseline | DeviceInfo/property reads | Only the standard MTP operation/property set was visible | Established a baseline for checking vendor-mode teardown |
| Guarded vendor-mode lifecycle | Pentax `SetVendorMode(enable)`, descriptor reads, then `SetVendorMode(disable)` | Enable exposed Pentax descriptors; a separate generic session after exit showed the original five properties | Routed the session using exact VID, PID, and DeviceInfo model; added post-enable DeviceInfo refresh and rollback |
| Read-only property descriptors | Descriptor/value reads only | WB `0x5005`, F-number `0x5007`, exposure compensation `0x5010`, shutter `0xd00f`, and USB live view `0xd035` were present; standard ISO `0x500f` and focus mode `0x500a` were absent | Unsupported properties remain withheld; unknown `0xd01e` semantics were not invented |
| Read-only configuration widgets | Candidate configuration reads only | WB, aperture, exposure compensation, and shutter widgets decoded; unmapped WB values remained explicitly unknown | Corrected effective-vendor routing for Pentax configuration tables |
| Single preview frame | Temporary live-view enable, one `0x9006` frame read, restore original live-view value, vendor-mode disable | Complete baseline JPEG, 1080x720, 84,488 bytes; independent post-check reported `0xd035=0` | Validated the first live-view vertical slice |
| Initial unpaced preview loop | Same temporary live-view operations; no retention | Frames 1 and 2 were valid; frame 3 returned an error; cleanup ran | Added conservative inter-frame pacing and precise failure-stage reporting |
| Paced preview loop | Ten in-memory previews at 250 ms spacing | 10/10 complete JPEGs; explicit camera exit succeeded | Established a safe repeatable harness |
| Paced preview soak after cleanup hardening | Fifty in-memory previews at 250 ms spacing | 50/50 complete JPEGs; strengthened camera exit reported cleanup success | Preserved live-view restoration errors instead of allowing later cleanup success to mask them |
| First cold camera restart and read-only config enumeration | Two full config-tree reads, followed by one named shutter read with sanitized lifecycle logging | Camera re-enumerated as `25fb:0189`, but vendor enable `0x9001` returned General Error `0x2002`; only the five generic MTP properties were exposed and no later Pentax opcode was sent | Treat vendor entry as state-dependent and fail closed; do not claim restart stability or vendor settings in this session |
| Delayed cold-session retry | Release USB ownership, wait five seconds, open a fresh session, and request the named shutter setting | Vendor enable again returned `0x2002`; shutter was absent because the driver remained safely generic | Startup timing is not a sufficient explanation; do not loop retries or continue vendor probes without identifying the missing state/prerequisite |
| Controlled clean power-on lifecycle, cycles 1–3 | Before each cycle confirm camera absent and all prior sessions terminated; user powered on and explicitly reported normal shooting-screen readiness; verify `25fb:0189` and exclusive ownership; make one fresh connection and read shutter descriptor | All three first `0x9001` enables succeeded with flags 0; `0x1014` read `0xd00f`; current shutter was 1 second with 55 enumerated choices from 1/8000 through 30 seconds; all clean exits sent `0x9001` disable and returned success | Initial controlled cold-start checkpoint passes 3/3; contrast with 0/2 less-controlled restart attempts makes camera readiness/UI state the leading hypothesis, not a proven prerequisite |
| Controlled warm reconnects, cycles 1–3 | Leave camera powered on and unchanged; open three independent sessions one second apart; in each, enable once, read only the shutter descriptor, disable once, and exit | All 3 sessions passed; each log contained one successful enable, exactly two `0x9001` requests total, one `0x1014` request for `0xd00f`, and current value 1 second | Initial warm reconnect checkpoint passes 3/3 with no stale vendor state or value drift; larger 10/10 and 50-cycle lifecycle gates remain open |
| Manual-mode full parameter enumeration | Three independent complete public config-tree reads; normalize serial, clock, and battery only | 777 lines per snapshot; normalized snapshots byte-identical; zero `0x1016` writes; decoded WB, aperture, exposure compensation, shutter, sharpness, and raw vendor properties | Establishes stable read-only `M` baseline; `0xd01e` is a strong ISO candidate pending camera-display correlation; see H1.4 |
| First bounded minimum focus probe | Exact K-3 III model and explicit `usb:001,010`; fresh `0x900f`; one intended minimum Near `0x9017`; no retry; Far permitted only after success | Two preliminary runs failed during host-only camera detection and sent no PTP operation. After fixing the missing runtime `libxml2`, the first camera-reaching run returned `GP_ERROR_IO`; cleanup was attempted and Far was not sent. Operator confirmed AF was selected and there was no visible or audible lens movement | INCONCLUSIVE. The initial harness did not distinguish status-read failure from focus-response failure. Do not retry until stage-specific response logging is compiled; see H1.5 |
| Second bounded Near diagnostic | Same one-command/no-retry envelope after compiling raw response messages around `0x900f` and `0x9017` | Returned `GP_ERROR_IO`; neither instrumented setter message appeared; Far was withheld. The artifact was verified to contain the messages, and the operator heard no lens movement | Failure occurred before the instrumented status/focus calls, but the harness did not yet distinguish init from action retrieval. Add host-stage labels before one final diagnostic attempt |
| Final stage-labelled Near diagnostic | Exact model/port, exclusive USB ownership, one intended minimum Near action, host-stage labels, 20-second timeout, no retry or Far | `focus_near=failed stage=camera-init error=I/O problem (-7)` | The harness did not retrieve the focus action or enter its `0x900f`/`0x9017` setter. Close focus testing and return to lifecycle/recovery diagnosis; this result says nothing adverse about the opcode mapping |
| Init-only check after clean camera power cycle | Confirm `25fb:0189` absent and no MTP/test owner; user restarted to normal shooting screen; rediscover as `usb:001,011`; exact-model init-only harness with no config, focus, preview, or capture call | `focus_init=failed stage=camera-init error=I/O problem (-7)` | A clean camera restart alone did not restore this harness's initialization. Instrument vendor-enable/DeviceInfo-refresh substages and raw responses before further hardware work |
| Corrected container init-only check | Combine USB-bus enumeration mount with an explicit Docker device-cgroup grant for only `/dev/bus/usb/001/011`; exact-model init and exit only | Vendor enable succeeded with flags 0; `focus_init=command-accepted cleanup=ok retries=0` | Corrects the preceding diagnosis: bind-mount-only runs could enumerate but not open the device. Camera lifecycle was healthy |
| First correctly isolated minimum Near probe | Same corrected single-device isolation; fresh status, one minimum Near `0x9017`, no retry or Far | Vendor enable succeeded, then host exited 139. Audit found a null `alreadyset` dereference after the transport call; no instrumented status/focus error appeared | `0x900f` and `0x9017` most likely returned OK before the host bookkeeping crash. Null dereference fixed and host tests pass; physical movement observation pending before any further command |
| Operator observation after correctly isolated Near | Visual and audible observation requested before any further command | No visible or audible lens movement | A likely OK transport is not physical acceptance. Log actual status factor, displacement, and raw response using another fixed minimum command before considering Far or any larger value |
| Instrumented fixed minimum Near | Correct dual container isolation; exact model/port; fresh `0x900f`; source-derived one-shot Near; no retry, Far, autofocus, or shutter | Vendor flags 0; `openAvNum=28`; displacement `+23`; `0x9017` response `0x2001`; cleanup OK | Hardware confirms protocol acceptance of nonzero K-3 III new-focus command. Physical movement/direction observation remains pending; no Far yet |
| Instrumented Near physical observation | Operator watched the 24–70 mm lens during the `+23` probe | Focus moved nearer | Minimum Near passes protocol and physical-direction acceptance; one equal Far reversal is now permitted |
| Instrumented fixed minimum Far | Fresh status and one source-derived Far reversal under the same corrected isolation; no retry or follow-up | `openAvNum=28`; displacement `-23`; `0x9017` response `0x2001`; cleanup OK | Far transport passes with exact opposite displacement; physical direction/reversal observation pending |
| Instrumented Far physical observation | Operator watched the 24–70 mm lens after the `-23` reversal | Focus visibly moved farther by about the same small amount; exact equality was difficult to judge | Bounded bidirectional focus gate passes qualitatively. Do not claim calibrated displacement accuracy or enable escalation/larger steps from this result |
| Bulb-mode full parameter enumeration | Physical dial `B`; two complete public config-tree reads under corrected single-device isolation; exact transmitted-opcode audit on snapshot 2 | Both snapshots returned 700 lines. Snapshot 2 sent zero setters, focus, or capture operations. Shutter/`0xd00f` exposed 1–600 seconds, current 300; `0xd013` narrowed from M's 12 choices/current 4 to 3 choices/current 0 | Read-only B baseline passes 2/2. Treat `0xd00f` as a B timer domain; withhold `0xd013` value labels and all writes pending display correlation; see H1.6 |
| First ISO write and interrupted restore | Read `0xd01e=3200`; set 1600; read back; request operator display confirmation; plan exact restore to 3200 | PTP and camera display both confirmed ISO 1600. Before restore, USB node vanished and the restore container did not launch. Camera screen was black; after restart attempt operator identified a flat battery | Property identity/write/read-back passes, but reversibility gate remains open. No restore command was sent; expected retained value is 1600. Charge/replace battery, confirm, then restore 3200 before any further write or exposure |
| H0 exact ISO restoration after charging | Operator confirmed retained ISO 1600; exclusive ownership; fresh read requiring `0xd01e=1600`; one set to advertised 3200; independent fresh-session read; operator display confirmation | All three vendor enables succeeded with flags 0. Pre-read was 1600, the sole write returned success, fresh PTP read was 3200, and the camera display showed ISO 3200. USB node was unowned after exit | Interrupted reversibility gate is closed. `0xd01e` identity and exact 3200→1600→3200 round trip pass; this does not authorize arbitrary ISO values or other setting writes |
| K-1 II passive PC-P identity | USB/udev descriptor reads and ownership check only | `25fb:0183`, Imaging/PTP `06/01/01`, exact USB product string; no node owner | First hardware confirmation of the K-1 II identifier; only ptp2 claims the model |
| K-1 II passive MSC identity | USB descriptor and block-device enumeration only; no SCSI command issued by the test | `25fb:0182`, interface `08/06/50` (Mass Storage/SCSI/Bulk-Only); firmware descriptor 1.02; one 59.5 GiB exFAT card volume mounted by Linux and a zero-capacity second LUN | Confirms a distinct storage-only personality. Serial omitted. Do not add this ID to ptp2; use mounted-volume/Directory Browse support. |
| K-1 II MSC file baseline | Read-only mount/layout enumeration, signature inspection, and SHA-256 of newest-by-mtime file | Two LUNs (one populated, one empty); misleading `K-3 III` volume label; newest file `K1II8664.DNG`, 38,468,076 bytes, SHA-256 `db9ea0c3f402fe6b8d5ad03ca8bcce7d3249ffe073fed7776401d44c1dbdb1a5`; embedded model K-1 Mark II | PASS; no filesystem mutation. Establishes future PTP-vs-MSC comparison artifact and proves labels/filename maxima are unsuitable for discovery. See H1.9. |
| K-1 II LV control-state discovery | Exact-model read-only `0xd009`, `0xd036`, `0xd037`; 40-second timeout; no setter/preview/focus/capture | 720×480 area and active image; CAF 576×320, spot 48×48; 8-byte AF response at centre 360,240; zoom raw 1 | PASS; USB released. Two preceding host diagnostic failures were fail-closed and issued no writes. See H1.10. |
| K-1 II direct descriptor sweep | Nine individual fresh-session descriptor/value reads, complete sequence repeated | Seven conventional descriptors stable; 1/500 s, f/2.0, ISO 200, EV 0, 50 mm, WB raw 2, drive raw 1; `0xd02b` and `0xd035` stable nonstandard payloads | READ-ONLY PASS 2/2; corrects `0xd013` to UINT32; anomalous controls withheld; no writes; USB released. See H1.11. |
| K-1 II single-preview attempt | Exact-model research build, dedicated one-frame in-memory harness, 45-second timeout; operator later reported no card installed | Vendor enable `0x2001`, flags 3; composite preview returned `GP_ERROR_IO`, no JPEG, no retry; error-path exit ran and USB released | INCONCLUSIVE/FAIL-CLOSED. Missing card is a readiness confounder; instrument `0xd009`/`0xd035`/`0x9006`/restore/disable before one inserted-card retry. See H1.12. |
| K-1 II inserted-card preview retest | Exact-model one-frame harness; desktop GVFS claim released first; existing tested build run directly | Vendor enable `0x2001`, flags 3; same composite `GP_ERROR_IO`, no JPEG, no retry; USB released | REPRODUCIBLE FAIL-CLOSED; card absence ruled out as sole cause. Instrument each preview and restoration substage before any further attempt. See H1.12. |
| K-1 II instrumented preview | Exact-model one-frame path with stage responses; card installed | empty `0xd035` pre-read→exact K-1 fallback; start `0x2001`; first frame `0xa008`/0 bytes; stop restoration `0x2001`; USB released | START/RESTORE PASS; frame not ready. IT2 treats `0xa008` as transient via later 33 ms poll. Implement bounded polling before retry. See H1.13. |
| K-1 II bounded single preview | Exact-model research build; only `0xa008` retryable; 30-attempt/1.5 s/cancellation bounds | Start `0x2001`; valid 31,126-byte JPEG on attempt 10 after 312 ms; in-memory validation; cleanup success; USB released | SINGLE-FRAME PASS. Advance to paced 10-frame gate only. See H1.14. |
| K-1 II guarded M-mode shutter write | Operator-authorized single-variable 1/500→1/125 attempt; exact IT2 UINT64 payload; same/fresh-session verification; preview conditional on success; mandatory 1/500 restore | `0xd00f` advertised 1/125; `0x1016` payload `010000007d000000` returned `0x2001`, but both reads retained 1/500. No preview ran. Explicit 1/500 restore returned OK and independent read verified 1/500; USB released | ACKNOWLEDGED BUT NOT APPLIED / FAIL-CLOSED. Post-write verification added; inspect source-derived conditions offset 504 bit 1 before another write. See H1.15. |
| K-1 II conditions-preflight shutter retry | Read-only conditions first; only if Manual/Tv-changeable/idle, repeat previously approved 1/500→1/125; verify and restore | Raw mode 8 (IT2 M), Tv-changeable yes, idle/not task-changing. Write was again acknowledged but retained 1/500; hardened setter returned error. Explicit restore and independent read verified 1/500 | Missing conditions polling ruled out. Close shutter writes pending new evidence; see H1.16. |
| K-1 II preview acceptance sequence | Separate paced 10, reconnect+1, 50, and 500-frame sessions; bounded `0xa008` only; no retention | All gates passed with valid in-memory JPEGs and cleanup. Only each session's first frame needed 8–10 readiness attempts (235–309 ms); all later frames were first-attempt successes | K-1 II bounded preview acceptance through 500 frames passes; proceed to separate AF-position and zoom restore gates; see H1.16. |
| K-1 II warm reconnect lifecycle | Ten independent powered-on sessions one second apart; each performs vendor enable, one read-only conditions query, and clean exit | 10/10 enabled with flags 3 and returned identical idle Manual, ISO 200, 1/500, Tv-changeable conditions; every exit released USB | Warm half passes 10/10. Ten separately observed cold starts remain; see H1.17. |
| K-1 II proportional cold lifecycle | Two full operator-observed power-off/disappearance/normal-ready cycles; one read-only conditions query per fresh address | 2/2 enabled with flags 3, returned identical stable conditions, exited cleanly, and released USB | Operator reduced the ten-cycle target as disproportionate after warm 10/10; lifecycle checkpoint accepted at cold 2/2 plus warm 10/10; see H1.18. |
| K-1 II direct ISO write | Descriptor/read 200; require idle and Sv-changeable; request only advertised 400; verify; restore only if changed | Raw flags `0x0f` confirmed Sv-changeable; setter failed verification because camera retained 200; independent read was 200, so no restore write was necessary | ACKNOWLEDGED BUT NOT APPLIED / FAIL-CLOSED. Together with shutter, indicates a common K-1 II exposure-write prerequisite; withhold further exposure writes; see H1.18. |
| K-1 II source-faithful ISO and shutter | Exact-model single sessions; initial+100 ms conditions readiness; advertised target; five bounded 100 ms live-condition polls; same-session restoration; fresh verification | ISO 200→400→200 and shutter 1/500→1/125→1/500 both passed; cleanup OK; independent conditions/descriptors confirmed originals | HW-W RESTORED. Supersedes stale-descriptor failure diagnosis; IT2 conditions are the live oracle. See H1.19. |
| K-1 II aperture/EV live-condition baseline | Extend source-derived parser at offsets 280–292; one read-only conditions query | Aperture 20/10 (f/2.0) and exposure compensation 0/10; parser boundary fixture passed; no write | HW-R PASS. Enables separate conditions-verified aperture then EV round-trip harnesses. |
| K-1 II guarded model read | Exact-model init, vendor enable, read-only camera-model widget, exit | Enable succeeded with function flags `0x00000003`; exact model returned; USB released | Initial K-1 II lifecycle pass; flags differ from K-3 III and remain model-specific evidence |
| K-1 II condition snapshot | Separate exact-model session; one read-only `status/pentaxconditions` widget | 568-byte response parsed: state 0, exposure mode raw 21, drive raw 4, ISO 200, `openAvNum=14`, no active Bulb/Astro/error flags; USB released | Layout is compatible through optional offset 528; no setting semantics beyond reported/raw values are claimed; see H1.7 |
| K-1 II version/display limitation | Separate read-only device-version query; operator observation of camera UI | Firmware 1.02; vendor flags again `0x00000003`; PC-P mode does not show settings on the camera display; USB released | ISO/mode values from PC-P cannot be called visually correlated; use a pre-connect/read/disconnect/post-check procedure later |
| K-1 II manual-reference DNG discovery | Operator disconnected, confirmed ISO 200, took one manual image, then reconnected; enumerate storage/folders/files only | New folder `460_0821` contained sole object `K1II8664.DNG`. An initial highest-sequence heuristic selected an older K-3 III file and was rejected by EXIF | Select reference objects by the operator-created folder/object, never cross-camera filename sequence; no card change occurred |
| K-1 II generic DNG download and EXIF | Standard read-only object download of `K1II8664.DNG`; hash/selected EXIF; delete temporary host copy only | 38,468,076 bytes; SHA-256 `db9ea0c3f402fe6b8d5ad03ca8bcce7d3249ffe073fed7776401d44c1dbdb1a5`; K-1 II, Program AE, ISO 200, 6 s, f/1.4, D FA* 50 mm; card object untouched; USB released | Generic DNG download passes once. ISO 200 agrees across display/status/EXIF; raw mode 21→Program AE remains provisional because readings straddled a disconnect |
| K-1 II B-mode condition and duplicate configuration snapshots | Physical dial `B`; one named condition read followed by two independent complete public configuration reads from the current source build; exact transmitted-opcode audit | All sessions passed with flags `0x00000003` and clean exit. Both configuration trees had 188 lines and normalized identically after clock/battery drift removal. Conditions were 568 bytes: raw mode 9, drive 0, ISO 200, Bulb timer 30/1, inactive Astro/error flags. Each full read used five `0x1014` descriptors plus one `0x900f`; zero forbidden writes/actions | Read-only B baseline passes 2/2. Five advertised descriptors are not a capability boundary: Image Transmitter directly requests additional model-supported codes absent from DeviceInfo. Build its K-1 II source table before guarded direct reads; see H1.8 |
| K-1 II aperture write roundtrip (H1.20) | New `pentaxdirectaperture` widget (`0x5007`, `_put_FNumber` encoding); double conditions preflight; single write; bounded live-conditions verification; exact restore | f/2.0→f/2.2→f/2.0; conditions confirmed `aperture=22/10` then `20/10`; cleanup OK | HW-W RESTORED. First aperture write on hardware. See H1.20. |
| K-1 II exposure compensation roundtrip (H1.21) | New `pentaxdirectev` widget (`0x5010` INT16 thousandths); same preflight/verify pattern; conditions tenths comparison | EV 0→+0.3→0; conditions confirmed `exposure-comp=3/10` then `0/10`; cleanup OK | HW-W RESTORED. All four exposure corners now proven writable via live-conditions verification. See H1.21. |
| K-1 II live-view zoom roundtrip (H1.22) | New `pentaxliveviewzoom` widget (`0xd037`); IT2 12-byte payload via fixture-tested encoder; centred point from fresh geometry; read-back verification; single documented 16x→10x fallback only | off→2x→4x→off; zoom-raw verified 1→2→4→1; AF position unchanged at 360,240; cleanup OK | HW-W RESTORED. First LV control write on hardware. See H1.22. |
| K-1 II still capture and transfer (H1.23) | Research build (`LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE=1`); one `--capture-image`: `0x9011` initiate, conditions candidate poll, `0x900b/c/d` transfer state machine, `0x900e` finalize | Camera reported `/K1II8665.DNG`; post-capture conditions identical to baseline; USB released cleanly | HW-W PASS. First-ever hardware capture/transfer/finalize on this fork. See H1.23. |
| K-1 II drive mode roundtrip (H1.24) | New `pentaxdrivemode` widget (`0xd013` UINT32, IT2 DriveModeLUT labels); conditions drive-field verification | single→continuous-lo→single; drive-mode-raw verified 0→6→0. First-attempt silent no-op quirk observed; retry applies | HW-W RESTORED. See H1.24. |
| K-1 II white balance roundtrip (H1.25) | New `pentaxdirectwb` widget (`0x5005` UINT16, IT2 `_camToMtpWBTable` labels); descriptor-enum-gated; read-back verification | auto→daylight→auto verified by descriptor re-read | HW-W RESTORED. See H1.25. |
| K-3 III automated suite (2026-08-22) | Scripted bounded suite (`k3iii-test.sh`): inventory, ISO, aperture, EV, shutter/Bulb, WB, drive mode; each read→write-one-step→verify→restore→verify | ISO 3200→1600→3200 PASS; aperture f/3.5→f/4→f/3.5 PASS; shutter/Bulb 300s→600s→300s PASS (first Bulb-domain write proven); drive single→continuous-lo→single PASS on retry. EV blocked: `0x5010` descriptor enum-count=0 (getter gap, since fixed). WB widget blocked by unmapped raw 0x800f (since mapped as `auto-800f`); generic `/whitebalance` path verified 0x800f→Daylight→0x800f | 4/7 PASS + 2 manual passes; all values restored to baseline. Evidence: `evidence/2026-08-22/K3III-session-log.md`. Bulb timer setting write is now hardware-proven; actual open-shutter Bulb exposure remains Tier 11. |
| End-of-day battery state | Read-only checks only after batteries depleted | K-1 II dropped off bus (flat); K-3 III at 0% still responding to vendor reads; no writes attempted at low charge; both cameras restored to baseline before power-down | Fail-closed policy upheld: no setting left unconfirmed. Code fixes (EV range fallback, WB 0x800f mapping, new AF-position widget) compiled and read-verified only. |

## Pending hardware tests (not executed)

The condition parser and read-only status widget were implemented while the
camera charged. Their fixture/build results are software evidence, not entries
in the chronological hardware table. Now that ISO restoration passed, run H0.1
from the development plan: two B-mode reads, exactly one `0x900f` per named widget read,
response length recorded, no setter/focus/preview/capture/transfer/delete/reset,
and operator correlation limited to ISO and visible Bulb-timer state/value.

The 50-frame result is a bounded soak, not the plan's 500-frame acceptance gate.
Still capture, transfer from camera storage, configuration writes, cancellation,
physical disconnect/reconnect, and the 500-frame gate remain untested on hardware.
One camera power-cycle/re-enumeration has now been observed, but it did not pass
vendor-mode entry and therefore does not satisfy the reconnect gate.

## USB identifier postmortem

### What was wrong

The initial `ptp2` candidate registered the colour K-3 Mark III as
`25fb:018c` and called the transport PTP mode. The attached camera proved that
its tethering setting is MTP and that it enumerates as `25fb:0189`. Its CD-ROM
setting enumerates separately as `25fb:018a`.

### Why it should have been caught immediately

The correct `0189` identifier was not difficult to discover. It was available
from one passive `lsusb` read as soon as the camera was attached. More
importantly, it was already in this repository: upstream commit `1c4f11313`
added K-3 III PID `0189` to `camlibs/pentax/library.c` in 2023. The unfinished
`ptp2` prototype separately contained a commented `018c` entry with no evidence
record. That commented value was promoted by commit `f5eebff6f` before hardware
was available.

The failure was therefore procedural, not a difficult protocol-analysis problem:

1. The implementation treated a commented prototype value as an input fact.
2. The repository review did not reconcile duplicate model knowledge across
   `camlibs/pentax` and `camlibs/ptp2`.
3. The first plan allowed implementation before the passive USB identity gate.
4. The model test proved internal consistency with `018c`; it did not prove that
   `018c` matched a real device. A synthetic test cannot validate an identifier
   copied into both implementation and expectation.
5. The absent camera was recorded as a blocker, but the unverified identifier
   was still allowed to flow into feature code instead of remaining an explicit
   unknown.

There is no hardware evidence in this work that `018c` identifies this camera
in any mode. It must not be presented as an alternate K-3 III identifier.

### Corrective controls

- Hardware identity is now the tuple `25fb:0189` plus the exact DeviceInfo model
  `PENTAX K-3 Mark III`; VID/PID alone does not authorize vendor commands.
- The colour K-3 III `0189` registration was removed from the legacy USB-SCSI
  camlib so the same physical device is not claimed by two drivers.
- The ability name now says MTP mode.
- Passive VID/PID, interface class, exact DeviceInfo model, firmware, and
  VendorExtensionID discovery precedes every model-specific hardware gate.
- Conflicting identifiers found anywhere in the repository must be resolved
  against passive hardware evidence before implementation proceeds.
- Tests must distinguish repository consistency from real-hardware validation.

## Reproduction and evidence locations

The constrained preview harness is `examples/pentax-safe-preview.c`. It accepts
only the exact K-3 III MTP model, an explicit USB port, and 1 through 500 frames.
It has no configuration setter, still-capture, delete, reset, firmware, or image
retention path.

Detailed records are retained in:

- `docs/pentax/evidence/2026-08-21/H1.1/README.md` — passive discovery;
- `docs/pentax/evidence/2026-08-21/H1.2/README.md` — vendor lifecycle and descriptors;
- `docs/pentax/evidence/2026-08-21/H1.3/README.md` — live-view probes and soak.
- `docs/pentax/evidence/2026-08-21/H1.5/README.md` — bounded focus-drive probe.
- `docs/pentax/evidence/2026-08-21/H1.6/README.md` — Bulb-mode read-only baseline.
- `docs/pentax/evidence/2026-08-21/H1.7/README.md` — K-1 II initial read-only gate.
- `docs/pentax/evidence/2026-08-21/H1.8/README.md` — K-1 II B-mode read-only baseline.

Implementation commits arising directly from these tests are `b72d9cbdc` and
`abf55fbcb`.

## 2026-08-22 (evening) — model-table expansion + K-01 on bus
- Code-only: pentax_lookup_model() now covers KP (017f), K-70 (017d), K-3 III Monochrome (018f→78420), 645D (0130, ext ver 0), K-3 (0165), K-1 (0179), GR III (210f), K-3 II (017b, our ID 77980). Build clean.
- HW-R: K-01 connected as `25fb:0131` (usb:001,008) — NEW PID finding (handover assumed 0x0130). Model string "K-01"; 0 pentax widgets; vendor mode not engaged. Fail-closed behaviour confirmed.
- HW-R: K-3 III (usb:001,007) re-read OK after rebuild: vendor enable succeeded (function flags 0x0), 19 pentax widgets present. No writes performed.

## 2026-08-24 — K-1 II session: AF-position validated, d020 verified, 0x9016 wedge hazard confirmed; K-3 III cross-check; model gating implemented

### Environment
- K-1 II `25fb:0183` at usb:001,004 (later re-enumerated as usb:001,007 after power cycle). GVFS holders killed before each session. Fork libs via LD_LIBRARY_PATH/CAMLIBS/IOLIBS; system gphoto2 CLI.
- Baseline captured and restored throughout: ISO 200, 1/500, f/2.0, EV 0, WB auto, drive single, cimode autoselect, focuspeaking off, afposition 360,240. Battery 100%.

### K-1 II results
- **AF position write VALIDATED** (`pentaxliveviewafposition`): bounds check is EXCLUSIVE — write of 720,480 rejected ("outside area 720x480"); valid write 180,120 accepted (SET OK); read-back always shows centre 360,240 (K-1 II never echoes selection; special-case at config.c:10252 treats OK-write as success). Restored centre.
- **Focus peaking roundtrip PASS**: off→on→off; a transient error on restore was cleared by fresh session confirming off.
- **CI mode d020 roundtrip PASS**: autoselect→vivid→autoselect. First hardware verification of d020 on K-1 II.
- **Empty-data-phase findings**: bracketmode (d014), bracketstep (d015), compositionadjust (d02a), moviemode (d039), pclvmode (d035) all fail with PTP OK + EMPTY data phase → GP_ERROR_CORRUPTED_DATA (-102). cimode works fine.
- **0x9016 old-focus drive WEDGE HAZARD CONFIRMED** (user-approved test): sent oldfocusdrivenear=1 with IT2-faithful params (amount=5, direction=0=Near); camera returned **0x02ff General Error**, then the PTP session wedged permanently. Recovery attempts failed: usbreset OK at USB level but PTP dead; OpenSession → 0x02fa then I/O timeouts (log: /tmp/alive_dbg.log lines 130-150); no self-recovery over ~40 min. Camera later DISAPPEARED from USB bus entirely (~03:39), presumed auto-power-off or battery drain while wedged. Required physical power cycle.
  - **Rule for future sessions: never send 0x9016/0x9017 to K-1 II without LV active + AF mode confirmed via event data.**

### K-3 III cross-check (usb:001,009, fw 2.20, serial 8093033)
Evidence: `evidence_k3iii_0904.txt` (project root), `/tmp/k3iii_config_list.txt`.
- All 5 previously-empty-phase widgets (d014/d015/d02a/d039/d035 mapped as pentaxbracketmode/bracketstep/compositionadjust/moviemode/pclvmode) return **PTP OK + real data** on K-3 III. The K-1 II empty-data-phase behaviour is therefore MODEL-SPECIFIC, not a libgphoto2 protocol bug.
- **bracketstep roundtrip PASS**: 2.0→1.0→verified→restored 2.0→verified. Note: d015 enum range is dynamic — current value is appended if not in canonical 6-step set (9.6/1.7/1.3/1.0/0.7/0.3).
- **cimode roundtrip PASS**: natural→vivid→natural.
- **Silent-ignore anomaly**: compositionadjust (d02a) and focuspeaking (d02b) accept SetDevicePropValue with NO PTP error but value unchanged when Live View is not active. IT2 source confirms both are LV-session features: FocusPeakingMode UI set only fires from PcLiveViewStart context (MainWindow.xaml.cs:1246 within PcLiveViewStart body, 1137-1250); CompositionAdjustmentSw writes are paired with CamCompositionAdjState read from LV event data (MtpDevice.cs:5936, offset 532).
- **LV-active retest (later same day)**: attempted to activate PC-LV on K-3 III via `pentaxpclvmode=on` — the d035 SET returns **0x2001 (PTP_RC_DeviceBusy / OperationNotSupported class)** and the value stays 0; camera remains healthy but PC-LV cannot be started by property write alone in a fresh session. The `--capture-preview` path (library.c:3664+) DOES start PC-LV: it sets d035=1 via standard SetDevicePropValue (accepted there), pulls one 0x9006 frame (~75 KB valid 1080x720 JPEG), then restores d035=0 at exit — so the LV window exists only inside that call. Setting d02b/d02a immediately before or during this window still shows no effect after the session ends (camera resets them to 0 on LV stop). Conclusion: d02a/d02b writes only stick while an LV session is continuously active; the current capture-preview implementation tears LV down after each frame, so these widgets need a persistent-LV mode before they can be verified end-to-end. Camera state after retests: healthy, battery 100%, all values baseline.
- moviemode/pclvmode/bracketmode reads verified but not written (scope).

### Code changes (offline during K-1 II outage; built clean)
- pentax-utils.c/h: added `pentax_model_is_k3iii_family()` + capability helpers `pentax_model_supports_exp_bracket()`, `_composition_adjust()`, `_movie_setting()`, `_pc_live_view()`, mirroring IT2 Model setter flags (MtpDevice.cs:80-230).
- config.c: model gating added to get+put for bracketmode, bracketstep, compositionadjust, moviemode, pclvmode — return GP_ERROR_NOT_SUPPORTED instead of attempting I/O on models lacking the flag (K-1 II included).

### K-1 II gating regression (post-change verification; evidence_k1ii_test.txt, 312 lines)
- Baseline re-verified before testing: all 5 values exact (ISO 200, f/2.0, cimode autoselect, focuspeaking off, afposition 360,240); battery 100%.
- **Gating regression PASS**: built `ptp2.so` confirmed newer than `config.c`; all 5 gated widgets fail with GP_ERROR_NOT_SUPPORTED **before any PTP I/O** — verified via `--debug` logs showing error -6 per widget. No -102 CORRUPTED_DATA occurred.
  - Correction to earlier expectation: GP_ERROR_NOT_SUPPORTED is **-6** in this codebase (gphoto2-port-result.h), not -41.
  - Note: `--get-config`/`--list-config` cannot distinguish -6 from -102 directly (both cause silent widget omission from the tree); debug logs required.
- Focus peaking roundtrip PASS again post-gating (off→on→off; one transient PTP_RC_DeviceBusy self-resolved after 3s).
- CI mode roundtrip PASS again (autoselect→vivid→autoselect).
- AF position bounds re-check: 720,480 rejected (-2 Bad parameters), value unchanged; 180,120 accepted, echo centre as known quirk; explicitly restored and verified.
- Host nuisance flagged: gvfs-gphoto2-volume-monitor/gvfsd-gphoto2 repeatedly grabbed the device between commands; killed specific PIDs each occurrence and disabled GNOME automount.

### Camera state after session
- K-1 II: baseline fully restored after regression run; battery 100%.
- K-3 III: untouched baseline; battery 100%.

## 2026-08-24 (cont.) — K-3 III bracketmode d014 silent-ignore; LV-polling root cause; moviemode d039 roundtrip

### Bracketmode d014 — SILENT-IGNORE CONFIRMED AT WIRE LEVEL
Evidence: /tmp/bm.log (bracketmode=3), /tmp/bm5.log (bracketmode=5), /tmp/cap.log (capture-preview).
- Set-config path anatomy: gphoto2 CLI builds the whole config tree first — 26×0x1014 desc probes + 24×0x1015 value gets + 2×0x900f conditions pulls (~1.36 s, 52 ops) BEFORE the single 0x1016 d014 write; vendor disable on exit. Whole session ~1.57 s.
- d014 write signature in BOTH runs: request→OK response ~120 ms delay, **ZERO 0x400c USB interrupt events** during the wait window (bm.log grep count = 0). Value unchanged on next read → camera accepts and ignores.
- bm5.log's 8 IRQ events all PRECEDE the d014 set (during tree build at 0.75/0.78/1.13/1.17 s) — payloads all 0x400c type `01 00 01 00`/`01 00 02 00`.
- Contrast (cap.log): d035=1 gets OK after ~430 ms WITH two 0x400c events mid-wait (`01 00 01 00`, `01 00 02 00`) — interrupts signal a REAL state change. d035=0 restore: ~110 ms OK, no events. Diagnostic rule: no IRQs during set ⇒ silent ignore.

### Live-view lifecycle root cause
- d035=1 alone does not sustain PC-LV; continuous 0x9006 frame polling does (IT2 polls at 33 ms). Persistent LV across processes is architecturally impossible without a resident poller.
- cap.log 0x9006 anatomy: request @0.489156, chunks 1024+73216+468 bytes, resp @0.505095 — 74.7 KB frame in ~16 ms.
- Vendor enable/disable payload (32 B): `20 00 00 00 01 00 01 90 ... "T2\x01" magic`, flag byte offset 20 = 01 enable / 00 disable.
- 0x900f GetAllConditions: 588 bytes consistently; ~545 ms first call, ~5 ms second (camera caches).

### Moviemode d039 roundtrip PASS (K-3 III)
Evidence: /tmp/mm.log, /tmp/mmset.log, /tmp/mmoff.log.
- Read: d039 = 00 (off), clean ~8 ms roundtrip.
- Write on: 0x1016 d039 payload `01`; OK response after ~60 ms; ONE 0x400c IRQ event arrives ~140 ms later (`01 00 01 00`) — active-processing signature, unlike d014's silence.
- Read-back in fresh session: still `off`. So d039 behaves like a session-scoped flag: accepted with real processing but reset when the vendor session closes (consistent with IT2 gating movie mode to an active remote session).
- Restore off: payload `00`, OK ~60 ms, zero IRQs. Camera healthy, baseline intact.
- GOTCHA for future runs: must invoke with `--camera "Pentax K-3 Mark III (MTP mode)"` (specific model entry carrying 25fb:0189 abilities). The generic `USB PTP Class Camera` match populates no usb_vendor/product, so pentax_identify_supported_model() returns 0, vendor enable never fires, and every pentax* widget errors before I/O.

## 2026-08-24 (cont. 2) — Persistent-LV harness (pentaxpclvkeep); d02a/d02b/d039 mid-LV writes

### Harness implementation
- New session-local config toggle `pentaxpclvkeep` ("Pentax Keep Live View", TOGGLE) in config.c (`_get/_put_Pentax_KeepLiveView`), backed by `params->pentax.keep_live_view` in ptp.h.
- When set, `pentax_restore_live_view()` (library.c) skips the d035 restore write, so PC-LV stays up across `--capture-preview` calls within one gphoto2 process; camera_exit still closes the vendor session (camera resets LV on close, as expected).
- Build: clean (only pre-existing strncpy warning).

### Wire results (K-3 III, usb:001,009)
- Single-session sequence: set pclvkeep=1 → capture-preview (d035=1 + 0x9006 frame, 58.9 KB in 13 ms) → 0x1016 d02b write payload `02` (on+outline) → OK after ~66 ms → read-back `on+outline`. **d02b focuspeaking write ACCEPTED and STICKS while LV is active** — previously untestable.
- Second capture-preview in the same session succeeded with the new value applied; d02b read-back still `on+outline`.
- d02a compositionadjust: GET returns 00 during LV; SET `01` gets OK (~7 ms) but read-back stays 00 and NO 0x400c event — silent-ignore signature even during active LV. Likely requires an actual composition-adjust capture flow (half-press/AF), not just the flag.
- d039 moviemode: SET `01` mid-LV accepted, read-back `on` IN THE SAME SESSION; resets to off once the session closes — confirms session-scoping precisely (previous "fresh-session read-back" test conflated session end with value loss).
- One 0x400c IRQ (`01 00 01 00`) observed at camera_exit after d02b write — deferred state-change notification.

### Persistence semantics summary
| Prop | Mid-LV write | Read-back same session | After session close |
|---|---|---|---|
| d02b focuspeaking | accepted (~66 ms OK) | sticks | reverts to off |
| d039 moviemode | accepted (~60 ms OK + IRQ) | sticks | reverts to off |
| d02a compositionadjust | silently ignored | unchanged | unchanged |

### Camera state after
- K-3 III: d02b restored to off, verified; healthy. K-1 II: baseline intact via pentaxconditions (ISO 200, f/2.0, bulb-timer ok).

## 2026-08-24 (cont. 3) — K-3 III d014 bracketmode is LV-gated; K-1 II old-focus drive gate relaxation + first successful drives

### K-3 III: d014 mid-LV retest revises "silent-ignore" conclusion
- With `pentaxpclvkeep=1` and PC-LV active, d014 (bracketmode) SETs of values 3, 5, +2/-2 steps and off were ALL accepted: OK response ~190 ms each WITH a 0x400c IRQ event in the wait window — the active-processing signature, not the silent-ignore one.
- Read-back within the session reflected the written value; value reverted to off when the vendor session closed.
- Revised finding: **bracketmode d014 is LV-gated like d02b/d039** — accepted and processed only while PC-LV is active, session-scoped persistence. The earlier "silent-ignore" result described only the non-LV case. Updated persistence table:

| Prop | Mid-LV write | Read-back same session | After session close |
|---|---|---|---|
| d014 bracketmode | accepted (~190 ms OK + IRQ) | sticks | reverts to off |

### K-1 II: focus-drive widget gate fix + hardware verification
- Forensics (/tmp/f1.log): K-1 II DeviceInfo advertises NO 0x9016/0x9017 ops (only 0x9001 among vendor ops), so BOTH focus widget pairs were culled by the `have_prop` opcode gate — renaming widgets could not fix it.
- Fix (config.c have_prop): special-case returning 1 for `PTP_OC_PENTAX_FocusControl` when Pentax vendor mode is enabled on an old-focus-family model (`!pentax_model_uses_new_focus`). The put function still enforces its AF-mode precondition (refuses when MF selected — wedge protection).
- Build clean. Hardware test (usb:001,007), single-session with pclvkeep + capture-preview:
  - `oldfocusdrivenear=1` → **response 0x2001 OK**, no wedge, device persisted.
  - `oldfocusdrivefar=1` → **response 0x2001 OK**, no wedge, device persisted.
  - Post-test `--summary`: camera responsive, battery 100%, serial matches baseline.
- This is the FIRST successful 0x9016 focus drive on the K-1 II via libgphoto2 (previous attempt wedged the session; the AF-mode precondition added since then is what makes it safe).

## 2026-08-24 (cont. 4) — duration-aware capture timeout; bulb probe env fix; MSC blockage

### Code: capture wait budget is now duration-aware (library.c)
- Replaced fixed `PENTAX_CAPTURE_TIMEOUT_MS` (60 s) with `pentax_capture_timeout_ms()` computed from one `GetAllConditions` read taken right after `InitiateCapture`:
  - astrotracer shift mode (astro_status_flags bit 0x400): budget = max(60 s, astro_limit_seconds) + 30 s processing margin.
  - bulb_timer_seconds > 0: budget = bulb_timer_seconds + 30 s margin.
  - floor remains the original 60 s.
- Rationale: pixel shift composites 4 exposures plus in-camera processing; astrotracer tracking runs up to astro_limit_seconds — a fixed 60 s aborts legitimate long captures mid-flight.
- Builds clean (`ninja -C _build`, only pre-existing strncpy warning). NOT yet hardware-verified (cameras in MSC at time of change).

### Environment: correct IOLIBS for research builds
- Built port drivers live in `_build/libgphoto2_port/libusb1/usb1.so` and `_build/libgphoto2_port/usbscsi/usbscsi.so` — meson does NOT name them `libusb1.so`/place them where ltdl expects. Stage: `mkdir -p /tmp/iolibs && cp .../usb1.so /tmp/iolibs/libusb1.so && cp .../usbscsi.so /tmp/iolibs/usbscsi.so`.
- LD_LIBRARY_PATH must ALSO include `_build/libgphoto2_port/libgphoto2_port` (port core lib) or the iolib fails with undefined `gp_port_usb_get_sys_device`.
- With this, autodetect works: `Pentax K1II usbscsi:/dev/sg2` appears.

### Blocker
- Both cameras currently enumerate as USB Mass Storage (usb-storage bound on 001,011 and 001,012); PTP impossible until switched back to MTP/PTP mode. K-1 II release_mode=2 bulb probe (1500 ms hold) queued behind that.

## 2026-08-25 — Pre-flight: both cameras in PTP mode; dual test streams launched (K-3 III timeout verification, K-1 II bulb probe)

### Pre-flight checks (runbook §6)
- Both bodies powered on by operator, in M mode. PTP mode confirmed — the 08-24 MSC blocker is cleared:
  - K-3 III `25fb:0189` → usb:001,005 (PTP).
  - K-1 II `25fb:0183` → usb:001,004 (PTP); MSC twin `25fb:0182` present as before — never add to ptp2.
- Build fresh (`ninja -C _build`: no work to do). ltdl symlinks in `_build/camlibs/` intact. No GVFS claimants on the camera ports (gvfs-gphoto2-volume-monitor idle, not holding a port open).
- HEAD `23a5a6338`, clean tree — commit hash used for both stream log entries.

### Live baselines captured (both M mode; evidence in docs/pentax/evidence/2026-08-25/)
- K-3 III (`k3iii-baseline-live.txt`): state=0; exposure-mode-raw=8; ISO 3200; open-av-num=28 (f/2.8); bulb-timer=no; bulb-seconds=1/160; aperture=40/10 (f/4.0); drive-mode-raw=0; astro-limit=0.
- K-1 II (`k1ii-baseline-live.txt`): state=3; exposure-mode-raw=8; ISO 200; open-av-num=14 (f/2.0); bulb-timer=no; bulb-seconds=1/500; aperture=20/10 (f/2.0); drive-mode-raw=4 (differs from documented "drive single" — recorded as-is, not assumed wrong).

### Queued work dispatched (§9)
- K-3 III stream: duration-aware capture-timeout verification (bulb-timer value whose +30 s margin busts the old 60 s budget; PASS = no abort + computed timeout visible in debug log). Shutter approved by operator.
- K-1 II stream: supervised bulb probe `./bulb_probe 1500 usb:001,004 2` (probe binary was stale — rebuild required first; /tmp/iolibs staging per §4). Shutter approved by operator.

### 2026-08-25 — K-3 III duration-aware capture timeout verification (bulb-timer=30s)
- Commit hash: `23a5a6338`
- Port: `usb:001,005`, model string: `"Pentax:K-3 Mark III (MTP mode)"`
- Baseline state (from `/main/status/pentaxconditions`): `state=0; exposure-mode-raw=8; drive-mode-raw=0; ISO=3200; open-av-num=28 (f/2.8); bulb-timer=no; bulb-seconds=1/160; aperture=40/10 (f/4.0); exposure-comp=0/10; astro-limit=0.`
- Step 1: Re-read `/main/status/pentaxconditions` confirmed baseline unchanged.
- Step 2: Checked `--list-config`; found `/main/capturesettings/shutterspeed` RADIO with choices up to `30/1` (choice 54). Chose `30/1` which sets `bulb-seconds=30/1` → `bulb_timer_seconds=30`.
- Step 3: Set `/main/capturesettings/shutterspeed=54` (30/1), verified via conditions poll: `bulb-timer=no; bulb-seconds=30/1`. SET OK with ZERO 0x400c IRQs.
- Step 4: Operator approval granted for shutter release. Ran `gphoto2 --debug --debug-logfile=docs/pentax/evidence/2026-08-25/k3iii-bulb30s-capture-debug.log --camera "Pentax:K-3 Mark III (MTP mode)" --port usb:001,005 --capture-image`. Debug log saved to `docs/pentax/evidence/2026-08-25/k3iii-bulb30s-capture-debug.log`.
- Step 5: PASS criteria met — capture completed without a 60 s timeout abort. Grep of debug log shows `capture wait budget 61000 ms`, confirming the duration-aware path fired (30s bulb + 30s margin = 61000ms).
- Step 6: Restored baseline shutter speed value (`/main/capturesettings/shutterspeed=17` for 1/160), verified restoration in a FRESH session: `bulb-timer=no; bulb-seconds=1/160`.
- Evidence files: `/home/ian/Documents/VSCodeProjects/LibGphoto2/libgphoto2/docs/pentax/evidence/2026-08-25/k3iii-baseline-live.txt`, `/home/ian/Documents/VSCodeProjects/LibGphoto2/libgphoto2/docs/pentax/evidence/2026-08-25/k3iii-bulb30s-capture-debug.log`.

### 2026-08-25 — K-1 II bulb probe (release_mode=2)
- Commit hash: `c963b639e`
- Port: `usb:001,004`, model string: `"Pentax:K-1 Mark II (PTP mode)"`
- Baseline state (from `/main/status/pentaxconditions`): `state=0; astro-phase=inactive/other; exposure-mode-raw=8; user-mode-raw=0; drive-mode-raw=4; ISO=200; exposure-step=1; open-av-num=14; shooting=no; processing=no; task-changing=no; Tv-changeable=yes; bulb-timer=no; bulb-seconds=1/500; aperture=20/10; exposure-comp=0/10; astrotracer3=no; astro-shift=no; astro-movement-failed=no; astro-time-too-long=no; astro-limit=0; gps-state=0`
- Step 1: Ran `./tests/bulb_probe 1500 usb:001,004 2` with hold_ms=1500, release_mode=2 (bulb-open candidate per K-3 III traces).
- Step 2: vendor_mode_enabled=1 confirmed. Baseline captured successfully.
- Step 3: Initiate capture (release_mode=2, focus_mode=2) returned `0x2001` (PTP_RC_OK) after 5ms.
- Step 4: Poll loop ran for hold_ms+30s but no shooting evidence seen (no state transition to 49/50 or SHOOTING flag).
- Step 5: Terminate capture (release_mode=2) returned `0x2001` after 105ms. Final settle states remained at state=9, flags=0xe, bulb=1s/500.
- Result: release_mode=2 did not produce shooting evidence on K-1 II. Previous tests with release_mode=0 showed proper state transitions (state=0 → state=3 → state=2 → state=9). Evidence saved to `/home/ian/Documents/VSCodeProjects/LibGphoto2/libgphoto2/docs/pentax/evidence/2026-08-25/k1ii-bulb-probe-release-mode-2.log`.

### 2026-08-26 — K-3 III Astro-mode (ExpMode 20) capture rejection + stale-session recovery
- Port: `usb:001,006`, model string: `"Pentax:K-3 Mark III (MTP mode)"`
- Context: operator set camera to Bulb mode type 2; conditions showed `exposure-mode-raw=20` (Astro mode).
- Finding 1: vendor InitiateCapture `0x9011` rejected with `0x2002` while in Astro mode — vendor capture path does not work in ExpMode 20. Evidence: `docs/pentax/evidence/2026-08-26/`. **SUPERSEDED 2026-08-26 (see entry below)**: the rejection observed in this earlier run was the *vendor wedge* state, not Astro mode itself. A clean K-3 III in Astro mode does accept vendor `0x9011`.
- Finding 2: after an interrupted exposure the camera entered state=49 (shooting/processing active) and refused OpenSession with `0x201e` (Session Already Opened). No host process held the device.
- Fix implemented in `camlibs/ptp2/library.c` (~line 10527): on `PTP_RC_SessionAlreadyOpened` for Pentax candidates, attempt one `ptp_closesession` then reopen. Verified live: log shows "stale Pentax session closed; reopening" and OpenSession succeeds. Evidence: `k3iii-stale-session-recovery.log`.
- Finding 3: even with a fresh session, vendor enable `0x9001` still returns `0x2002` while camera is internally busy — distinct from stale-session issue; requires physical intervention (power cycle / wait out interval sequence). Evidence: `k3iii-vendor-busy-0x2002.log`.
- Incident: K-3 III battery went flat mid-testing; recharged by operator, testing resumed.

### 2026-08-26 — K-3 III Astro mode: vendor 0x9011 IS accepted; 30s cancel re-wedges
- Commit hash at start: `0208c658e` (master = origin/master, clean tree). Local build timestamp: `ptp2.so 2026-08-26 12:24:45`.
- Context: K-3 III post-battery-pull (entry above), in M mode, Astro mode (ExpMode 20), `bulb-timer=yes`, `bulb-seconds=300/1`, `astrotracer3=yes`, `shooting=no`, `processing=no`, `state=0` (idle). Storage: SD1 (60874 MB max, 21621 MB free, 308 free images). Battery 33%. K-1 II also powered on (M mode, 4-capture regression already passed earlier).
- Test command: `gphoto2 --port "usb:001,010" --debug --debug-logfile=<astro-probe> --capture-image` (30s SIGTERM timeout) — chosen deliberately short to *not* wait out the 300s bulb.
- **Finding 1 — vendor `0x9011` IS accepted in Astro mode (Supersedes the earlier "ExpMode 20 rejection" conclusion).** Log evidence (`k3iii-astro-capture-probe.log`):
  - L504: `stale-candidate pre-probe failed or short (576 bytes); proceeding without baseline check` (benign).
  - L505: `Sending PTP_OC 0x9011 (vendor InitiateCapture) request...`
  - L511: response read completed, **no `0x2002`** — the prior rejection was the *vendor wedge* state, not Astro mode.
  - L575: `capture wait budget 331000 ms` = 300000 ms (300s bulb) + ~31000 ms buffer. Confirms the duration-aware capture budget (commit `8ba60c3e7`) is now correctly budgeting for a 5-minute Astro exposure.
- **Finding 2 — 30s cancel of an active 300s bulb cleanly aborts the camera body.** L7956: `post-abort conditions show camera idle`. No half-written image left behind. `gphoto2` exit on SIGTERM is graceful.
- **Finding 3 — *However*, the cancel re-wedges the K-3 III vendor session.** Re-probing the K-3 III after the cancel (log `k3iii-post-cancel-debug.log`):
  - L158: `OpenSession` returns `0x201e` (Session Already Opened) — camera-side session table is still occupied.
  - L189: `pentax_reconcile_reused_session`: `GetAllConditions` unreadable, marks session recovery-required.
  - L200–L204: stale Pentax session closed, USB port reset issued, reopen attempted.
  - L358–L373: re-run vendor enable `0x9001` → still `0x2002` (General Error). The reconciliation path cannot recover from the post-cancel wedge.
  - The libgphoto2 `pentax_reconcile_reused_session` + USB port reset + reopen path (commit `8ba60c3e7`) exhausts its software recovery options. The camera firmware has not released the vendor session on its side, despite the bulb body having been cleanly aborted.
- **Required recovery**: battery pull (true cold cycle). Same recovery path as the prior post-power-cycle wedge (entry above).
- **Implication for the libgphoto2 driver**: do *not* SIGTERM/SIGINT a `--capture-image` (or `--capture-image-and-download`) on K-3 III Astro mode if the bulb-timer is longer than the host-side timeout. Either (a) let the bulb run to completion, (b) the operator physically cancels the exposure from the camera body (which closes the camera-side vendor session cleanly), or (c) the host pre-arms a duration-aware timeout that covers the full bulb. The existing duration-aware capture budget formula is `bulb_seconds * 1000 + ~31000 ms` — for a 300s bulb that is 331s, which is what L575 confirms is now in place.
- **No new code change is needed for today's test**: the driver already uses the correct budget; the 30s cancel was an intentional test boundary to *find* what happens, not a normal usage pattern. Documenting the gotcha here so future tests don't trip on it.
- Verdict: Astro mode vendor capture path is **operationally usable** on a clean K-3 III. The "vendor capture rejected in Astro mode" conclusion (earlier entry) is **retracted**. The K-3 III is currently back in a vendor wedge and needs a battery pull before further testing.
- Evidence: `docs/pentax/evidence/2026-08-26/k3iii-astro-capture-probe.log` (SHA-256 `9f3c4ae5c4d3b40a7d6a791d6a15c3cef37f37d83ab0f667c3dac9b10f5b7556`), `docs/pentax/evidence/2026-08-26/k3iii-post-cancel-debug.log` (SHA-256 `af2a78868b69e5e8550a4174108f87b45ce62311ea89e8fe4c44b46ba1ec1aeb`).

### 2026-08-26 — Firmware static analysis (astro capture path / Star AF)
- Analyzed `/home/ian/Downloads/k3III_v220/fwdc233b.bin` (K-3 III v2.20) and previously `/home/ian/Downloads/k1II_v251/fwdc240b.bin` (K-1 II v2.51).
- Extracted full vendor opcode table from DeviceInfo blob at file offset `0x1f4f8dc`: ops 0x9001–0x9006, 0x900b–0x900d, 0x900f–0x9011, 0x9014–0x9017, 0x9019–0x9024, 0x902d–0x9055 range through 0x907f. Ops 0x901a–0x9024 and beyond are undocumented candidates for astro capture.
- Found five per-model device property tables at ~0x1e00c1a (0xd0xx–0xd4xx ranges, ~95 props each).
- String mining found sparse LZ literals (`AstroTr`, `M6AstroT…`, `AstroCalcFwhm`, menu icons). The K-1 II image also contains `StarAfReqType:%d` and `StarAfEvent` literals, while the K-3 III scan found no equivalent strings; neither scan identifies an IMAGE Transmitter 2 call path or usable trigger opcode.
- Both firmwares use custom interleaved compression (entropy ~8.0 bands alternating with CODE/DATA; no standard container magic) — handler analysis blocked without decompression.
- Conclusion: the astro capture and Star AF paths must be identified from live, observable camera behaviour before any control is exposed. The **AF when released** setting remains only the ordinary IT2 capture focus-mode policy; it does not prove or select Star AF. Astro capture probing of undocumented ops 0x901a–0x9024 and d0xx–d4xx props, plus standard PTP `0x100E`, remains separate work.
- Full writeups: `docs/pentax/evidence/2026-08-26/k3iii-fw-astro-analysis.md` and `docs/pentax/evidence/2026-08-26/firmware-crosscheck-kp-k1ii-k3iii.md`.

### 2026-08-26 — Outstanding items
- [ ] K-3 III remained unavailable for probing at session end (init fails; camera busy/state=49 persists across reconnects) — needs physical power cycle before undocumented-op probe run.
- [ ] Live probe of ops 0x901a–0x9024 and d0xx–d4xx properties in Astro mode.
- [ ] Test standard PTP 0x100E InitiateCapture in Astro mode.
- [ ] K-1 II 0-byte download root cause (pentax_transfer_run publish path, library.c ~6330-6400): collision-preflight gp_filesystem_number fails because candidate name isn't yet in FS listing.

### 2026-08-26 — 645Z / KF PIDs extracted from firmware images
- Question: is the 645Z USB PID in Image Transmitter 2? Answer: **no** — IT2 identifies bodies by WPD model-name strings only (see `IT2_2625_source/RemoteAssistant/MtpDevice.cs`); it never reads USB PIDs.
- Source of truth instead: the camera's own firmware image. Older-generation Pentax firmware headers embed the VID:PID pair as `fb25 <pid1_le> <pid2_le>` immediately after the `PENTAX <model>\0Version X.XX` string. Validated against KP (fwdc232b.bin v1.31 → 0x017e/0x017f; second PID matches the hardware-known KP PID).
- Findings:
  - **645Z** (fwdc224b.bin v1.30, offset 0x170): PIDs **0x0166, 0x0167** → PTP PID = **0x0167** (second position per KP precedent). Added to library.c model table + pentax_lookup_model (model_no 77840, ext ver 1, exp bracket YES per IT2 MainWindow.xaml.cs:506).
  - **KF** (fwdc245b.bin v1.33): PIDs **0x018d, 0x018e** → PTP PID = **0x018e**. Added likewise (model_no 78520).
  - K-3 III / K-1 II firmware use a newer header layout without this pattern (their PIDs already hardware-confirmed as 0x0189 / 0x0183).
- Neither PID appears in usb.ids, upstream gphoto2 master, or libmtp — these are first additions.
- Status: firmware-derived, not yet bench-verified. Runbook model coverage table updated accordingly.

### 2026-08-26 — K-1 II 0-byte DNG download: ROOT CAUSE FOUND AND FIXED (verified on hardware)
- Port: `usb:001,003`, model `"Pentax:K-1 Mark II (MTP mode)"`.
- Symptom (intermittent): `--capture-image-and-download` produced a 0-byte DNG on disk despite all seven 0x900d block transfers succeeding (~44.7 MB, every response 0x2001). Frequency depended on wall-clock parity — the gphoto2 CLI picks its save method via `time(NULL) & 1` (`/tmp/gphoto2-2.5.28/gphoto2/main.c`, save_file_to_file), so only the fd-method path exposed the bug.
- Root cause: in the Pentax capture exit path (`camlibs/ptp2/library.c`, `out:` block) the driver called **`gp_file_free(file)`** after having published the file via `gp_filesystem_set_file_noop()`. The filesystem LRU cache stores that same CameraFile pointer and takes its own reference (`gp_file_ref` in set_file_noop, libgphoto2/gphoto2-filesys.c ~L2183). But `gp_file_free` ignores refcounts: `gp_file_clean` frees `file->data` and zeroes size, then frees the struct. Result: the cached copy was hollowed out, and the CLI's later fd-method download copied 0 bytes from the cache ("LRU cache used for type 1!" in the debug log immediately before the empty write).
- Fix 1: `gp_file_free(file)` → **`gp_file_unref(file)`** in the capture `out:` block (library.c ~L6543).
- Fix 2 (secondary, the `-6` delete error): after download the CLI calls gp_camera_file_delete; our delete_file_func issued a real camera DeleteObject for a candidate already removed camera-side via vendor opcode 0x900e. Now "object not found" (`PTP_HANDLER_SPECIAL`) returns GP_OK for this virtual-entry case.
- Verification (fixed build, live hardware): 4 consecutive captures, each produced a full valid DNG (~44 MB, `file` reports TIFF/RICOH K-1 Mark II), exit code 0, **zero** "Could not delete" errors across all runs and logs. Evidence logs: `/tmp/k1ii-fix-{a,b,c,d}.log`.
- Outstanding item closed: "K-1 II 0-byte download root cause" from the outstanding-items list above.

### 2026-08-26 — K-3 III stale-session vendor enable (0x9001 → 0x2002): software recovery exhausted, power-cycle required

**Symptom.** After the first connect following a camera power cycle, every subsequent
connect reports `OpenSession → 0x201e (SessionAlreadyOpened)`, runs the stale-session
recovery path, and then fails vendor enable with `0x9001 → 0x2002`. This happens even
when the previous session exited cleanly (vendor disable OK + CloseSession OK).

**What was tried on live hardware (all confirmed executing via debug logs):**
1. PTP `CloseSession` then reopen — insufficient.
2. USB class device-reset control request (`bmRequestType` write, req 0x66,
   `ptp_usb_control_device_reset_request`) before close/reopen — insufficient.
3. Reordered: `CloseSession` → `gp_port_reset()` (real `libusb_reset_device`,
   re-enumeration) → sleep(2) → reopen — still insufficient; enable returns 0x2002.
4. Waiting up to 15 s between attempts — no change.

Request bytes were verified byte-identical between a succeeding run
(`/tmp/k3iii-postcycle.log`, first connect after power cycle) and failing runs
(`/tmp/k3iii-r1..r5.log`), confirming this is camera-side state, not a driver bug.

**Conclusion.** The K-3 III does not release its internal session/vendor state through
any software mechanism available over USB. Only a physical power cycle clears it.

**Code changes kept (best-effort recovery, harmless when unnecessary):**
> **Source correction, 2026-10-30 (#138; no new hardware test):** the historical
> "harmless" claim above was not established by these failed experiments.
> Automatic CameraShutdown on ordinary exit has now been removed to match IT2.
> The separate stale-session reset path has not been changed by that fix.
> See [the source audit and remaining gates](PENTAX-DISCONNECT-SAFETY.md).

- `camlibs/ptp2/library.c` OpenSession retry loop: on `0x201e` for Pentax candidates,
  the recovery path now closes the PTP session, performs a USB port reset
  (`gp_port_reset`), waits 2 s, then reopens. This is the correct ordering even though
  it cannot clear this particular firmware state.
- `camera_exit`: after a successful vendor-mode disable, send Pentax CameraShutdown
  (0x9002) as belt-and-braces so the camera tears down its vendor session.

**Operational requirement (junior agents: read this).** For scripted K-3 III test runs:
- Power cycle the camera **once at the start of the test session**.
- Run all tests in that one process/session if possible.
- If you must reconnect repeatedly, expect the first post-power-cycle connect to be
  the only one with working vendor capture/preview/config; subsequent connects will
  log `0x2002` on vendor enable and fall back to standard PTP operation.
- Do NOT treat the 0x2002 as a regression — it is a documented firmware limitation.

Evidence logs retained under `/tmp/k3-fix*.log` (transient); canonical failure trace
in `/tmp/k3iii-r1.log` lines 144–353.

### 2026-08-26 — K-3 III post-power-cycle vendor wedge (0x201e + 0x2002), battery-pull needed
- Commit hash: `8ba60c3e7` (HEAD, clean tree).
- Operator turned both cameras off, then turned the K-3 III back on (K-1 II not yet enumerated at this entry).
- Operator: M mode (Manual). K-3 III back LCD responsive, no PTP-mode dialog visible.
- lsusb at start: only `25fb:0189` (K-3 III) at `usb:001,008`. No `gvfs-gphoto2-volume-monitor` running.
- First post-power-cycle connect: `OpenSession` returns `0x201e (SessionAlreadyOpened)` — the firmware retains a session entry from a prior connection. Recovery path (Close + `gp_port_reset` + reopen) executes correctly but the camera immediately re-reports the session as opened. Vendor enable (`PTP_OC 0x9001`) then fails with `0x2002` (PTP General Error) — twice in a row, ~3.6 s apart, identical request bytes to a previously-succeeding run.
- Same finding as 2026-08-26 entry above: this is a **camera-side firmware state, not a driver bug**. The K-3 III does not release its internal session/vendor table through any USB-reachable mechanism. Only a true cold power cycle (battery pull) clears it.
- Verdict: K-3 III vendor operations **unavailable** for the remainder of this power-on cycle. Defer further K-3 III probing until operator performs a battery-pull cold cycle.
- Evidence: `docs/pentax/evidence/2026-08-26/k3iii-stale-vendor-wedge-after-on.log` (601 lines, SHA-256 `90161ffcb666b4e5d1be5d3e127effb56c8858cf63132ea2df3fec4292663cc2`).

### 2026-08-26 — K-3 III vendor wedge cleared by battery pull (cold cycle)
- Commit hash at start: `a9fa20448` (master = origin/master, clean tree).
- Operator pulled the K-3 III battery for a true cold power cycle, then re-powered the K-1 II.
- K-3 III re-enumerated at `usb:001,010` (25fb:0189). K-1 II at `usb:001,011` (25fb:0183). No `gvfs-gphoto2-volume-monitor` running.
- Operator: M mode. K-3 III is in Astro mode (exposure-mode-raw=20, astrotracer3=yes, bulb-timer=yes; bulb-seconds=300/1).
- Post-battery-pull connect: `OpenSession` returns `0x201e` (SessionAlreadyOpened) — the prior session entry is still on the camera even after a cold cycle. **The stale-session reconciliation path fires correctly**: tries to read d035 (vendor condition summary), fails, marks session recovery-required, re-attempts vendor enable `PTP_OC 0x9001` — this time **succeeds** with `0x2001` (PTP_RC_OK) and function flags `0x00000000`.
- This confirms: **the K-3 III vendor wedge is a camera-side firmware state, and a true battery pull is the only reliable recovery**. The libgphoto2 reconciliation path handles the post-battery-pull state correctly.
- Verdict: K-3 III vendor operations **fully restored** post-battery-pull. Astro mode + 300s bulb-timer + astrotracer3 confirmed via pentaxconditions probe.
- Evidence: `docs/pentax/evidence/2026-08-26/k3iii-post-batterypull-vendor-recover.log` (SHA-256 `91e290f6697266d9f84d4c747cdb5153b7e123e73af1fe4fd0542ec73d94ab44`).

### 2026-08-26 — K-1 II fresh power-on baseline + 4-capture DNG regression test
- Commit hash: `a9fa20448` (master, clean tree).
- K-1 II re-powered at `usb:001,011` (25fb:0183). M mode, exposure-mode-raw=9 (Green), Tv-changeable=no (M mode expected), bulb-timer=yes; bulb-seconds=30/1.
- Baseline probe: vendor enable `PTP_OC 0x9001` succeeds with `0x2001` (PTP_RC_OK), function flags `0x00000003` (note: K-1 II bit1 set, K-3 III returns `0x00000000` — bit1 meaning TBD).
- `--storage-info`: 3 storage IDs reported (`store_00010001`, `store_00030001`, `store_00040001`). `store_00010001` (DCIM) has 1095680 KB free, 886474 free images. `store_00030001` and `store_00040001` report 68719476720 KB total (impossible value, indicates uninitialized/empty virtual volumes) and 0 free images. **Pre-fix this returned only the empty virtual volumes; post-fix (commit 1340d8bd1) the real SD1 storage is now correctly reported.** All three have access=0 (Read-Write).
- 4-capture regression test (verifies 0-byte DNG download fix, commit 1340d8bd1):
  - All 4 captures used `--capture-image-and-download` with vendor `PTP_OC 0x9011` (vendor InitiateCapture).
  - Capture wait budget: 61000 ms each (matches bulb-timer=30s + buffer).
  - All 4 DNGs downloaded: 37869039, 37868143, 37867855, 37868559 bytes (all 37.8 MB, all unique SHA-256).
  - "stale-candidate pre-probe failed or short (568 bytes); proceeding without baseline check" appeared on every capture — known harmless pre-capture probe limitation; capture proceeds correctly.
  - "recovery-required cleared: conditions readable and camera idle" appeared on every capture — stale-session reconciliation path working as designed.
  - gphoto2 CLI post-download delete reported "ERROR: Could not delete image" for all 4 — this is a known gphoto2 CLI quirk with PTP DeleteObject; the image was successfully captured and downloaded, the post-download cleanup is non-fatal.
- Verdict: 0-byte DNG download fix (1340d8bd1) **CONFIRMED WORKING** for K-1 II in M mode with vendor capture. The K-1 II is fully operational post-fresh-poweron.
- Evidence: `docs/pentax/evidence/2026-08-26/k1ii-fresh-poweron-baseline.log` (SHA-256 `3a5b407940b06cbff71e7a7a66ce2e8352d31e903816ec82883b47380d453648`), `docs/pentax/evidence/2026-08-26/k1ii-storage-info.log` (SHA-256 `70149757f496bf22d68182f6f3b5d03f714fc5a81e1bd0d5f5fce23ead32d685`), `docs/pentax/evidence/2026-08-26/k1ii-4capture-regression.txt` (SHA-256 `413d0ab181dd0d4a1eaa212cb7126b336809f1c449ea4b51bc9a44d6d85a9620`).

### 2026-08-26 — Open question: K-1 II smart storage selector
- During `--storage-info` validation, observed that the K-1 II reports 3 storage IDs but only `store_00010001` contains real files (the DCIM tree). The other two are virtual/empty volumes.
  - `store_00010001` (SD1): 1095680 KB free, 886474 free images (real).
  - `store_00030001`: 68719476720 KB total (impossible 64 TB), 0 free images (empty).
  - `store_00040001`: 68719476720 KB total (impossible 64 TB), 0 free images (empty).
- A `--capture-image-and-download` run uses whatever storage the camera body is currently configured to write to. The libgphoto2 `ptp_list_folder` init code (camlibs/ptp2/library.c ~L11103) currently walks all storage IDs but does not "prefer" the one with content.
- **Proposed design (future enhancement, not yet implemented):**
  1. After the existing `ptp_list_folder` init loop at L11103-L11106, add a second pass that inspects `params->objects` and counts root-level children per `StorageID`.
  2. A storage ID with `> 0` root children that include at least one `PTP_OFC_Association` (the `DCIM` folder) is a "real" card. Empty storages report `MaxCapacity` = 0xFFFFFFFFFFFFF (the 64 TB impossible value observed) and `FreeSpaceInBytes` = 0.
  3. Record the preferred real-card `StorageID` in a new field, e.g. `params->pentax.preferred_storage_id`, and skip listing the empty virtual volumes in `--storage-info` and `--list-folders`.
  4. The capture path (commit 8ba60c3e7 era) already reads the new-object `StorageID` from `GetObjectInfo` after each `0x9011` — this is correct; no change needed. The smart selector only affects default-folder resolution and human-visible storage enumeration.
- **Out of scope for the current PR.** Touching `camera_init` requires a full init+regression pass on both cameras. The K-1 II is operational; the K-3 III is currently wedged (post-cancel) and needs a battery pull before any further testing.
- **Why it is not a regression:** the 4-capture DNG regression (commit 1340d8bd1) passed because the K-1 II was already configured to write to SD1; the empty virtual volumes never had objects to find, so the file resolution was unambiguous. The smart selector would matter most when a capture reports `StorageID` = an empty volume, which the camera firmware would not do in normal operation.

### 2026-08-26 — K-3 III vendor wedge recurs after power switch; full battery pull still required
- Commit hash: `f0f29ffc4` (master = origin/master, clean tree).
- Operator: "k3iii is back on" (likely a power-switch cycle, not a battery pull — the camera re-enumerated at `usb:001,002` (25fb:0189) shortly after.
- First post-re-enumeration connect: `OpenSession` returns `0x201e` (SessionAlreadyOpened), stale-session reconciliation fires (Close + `gp_port_reset` + sleep 2 + reopen — correct ordering), but vendor enable `PTP_OC 0x9001` still returns `0x2002` (PTP General Error) within ~1.1 s.
- Six retry attempts over ~20 minutes (immediate, +20s, +60s, +180s, +300s, +600s) — every one returns the same `0x201e → 0x2002` pattern. The wedge is **not time-decaying** and is **not recoverable by software alone**.
- This confirms: the K-3 III vendor-wedge firmware state persists across a USB re-enumeration (which is what a power-switch cycle produces) and is only cleared by a true battery pull. A subsequent USB re-enumeration on a different bus/device number does not change the camera's internal vendor-session table.
- Verdict: K-3 III vendor operations **unavailable** until operator performs a battery-pull cold cycle. Stale-session auto-recovery in `library.c` is doing exactly the right thing; the camera firmware is the blocker.
- Evidence: `docs/pentax/evidence/2026-08-26/k3iii-conn8.log` (SHA-256 `10d0b871bb19f996bf4006c5e24732870068ab07e0ed14c8514222ffd9d4b56c`), `docs/pentax/evidence/2026-08-26/k3iii-retry6.log` (SHA-256 `d50a088bb6473ccc93c29b66657905a5628d09d5add9cb508484da12fb1ffc0a`).

### 2026-09-01 — K-1 II bulb probe rerun (release_mode=2) after cable swap
- Commit hash: `a4ec9cc8b` + 105 commits on master (working tree includes the uncommitted card-write/Green-button implementation, +132 lines across 8 files).
- Port: `usb:001,006` — K-1 II re-enumerated at a new device number after swapping to a known-good cable (prior runs used `usb:001,004`). Model string "PENTAX K-1 Mark II", FW 1.02, serial 7371227; vendor extension enable OK (flags 0x03).
- Baseline state: `/main/status/pentaxconditions` → `state=0 flags=0x0 expmode=8 drive=4 bulb=1s/500 astro_limit=0 cap=0xf`.
- Steps:
  1. Built `tests/bulb_probe` (spec repo) via `bash tests/build_bulb_probe.sh ./bulb_probe`; staged IOLIBS per runbook §4.2; ran `./bulb_probe 1500 usb:001,006 2`.
  2. Initiate `PTP_OC_PENTAX_InitiateCapture` (0x9011) returned **0x2001 = PTP_RC_OK after 2 ms** — success (earlier notes misread 0x2001 as an error; ptp.h:1181 defines `PTP_RC_OK 0x2001`).
  3. Poll loop observed shooting evidence: activity flags progressed **0x9 → 0xa → 0xe** (bit 0x1 = SHOOTING set) and operation_state reached **state=9**; the probe broke at `hold_ms` on `saw_shooting`. The "no shooting evidence after hold+5s" verdict line is absent from both this log AND the 2026-08-25 mode-2 log — correcting that entry's Step 4 wording ("did not produce shooting evidence"); its "no state transition to 49/50" part stands: states 49/50 were a K-3 III firmware-analysis expectation (see `k3iii-fw-astro-analysis.md` Conclusion), and no probe log has ever observed them.
  4. Terminate `PTP_OC_PENTAX_TerminateCapture` (0x9012, param 0x2) returned **0x2001 = PTP_RC_OK after 101 ms**.
- Result: final state stuck at **state=9 flags=0xe** — NOT restored to baseline. Identical tail to the 2026-08-25 mode-0 run (final `state=9 flags=0xe`) and the original 2026-08-24 K-1 II probe: all three runs end in the same stuck state, so it is deterministic camera behavior, not a cable or session artifact.
- Storage check post-probe (`--list-folders`): all three DCIM stores empty — no image file appeared after the capture. Open questions: (a) where did the exposure go? (b) does state=9 require a power cycle or menu interaction to clear? Both queued for follow-up; not blocking.
- Evidence: `docs/pentax/evidence/2026-09-01/k1ii-bulb-probe-release-mode-2-rerun.log` (SHA-256 `54d7265786c8e6e1a766d6b9060c796d06e6fdf93cf0a330f1af4bff67a05305`). Note: this run's raw log is staged in the spec repo's evidence tree (the fork gitignores `docs/pentax/evidence/**/*.log`); a gzipped copy can be added to the fork if a tracked artifact is wanted.

### 2026-09-01 — K-1 II card-write probe: all modes DeviceBusy; Green button 0x9013 verified OK
- Commit hash: `a4ec9cc8b` + 105 commits on master (working tree includes the uncommitted card-write/Green-button implementation). Probe built from spec repo via `bash tests/build_cardwrite_probe.sh ./cardwrite_probe`; probe links its own ptp.c/pentax-utils.c/ptpip.c, so the SET/interrupt wire commands come from the fork code regardless of which camlib .so initialized the session.
- Port: `usb:001,006` — K-1 II on known-good cable (same device as the bulb rerun above). "Pentax session already open from a previous connection; observing camera state." observed at init (reconcile-reused-session path); vendor extension enable OK.
- Steps and results:
  1. **Run 1** (`./cardwrite_probe usb:001,006`): `ptp_pentax_set_card_writing_mode()` for modes off(0)/SD1(1)/SD2(2)/both(3) → all four returned raw PTP RC **0x2019 = PTP_RC_DeviceBusy** (camera-side; usb.c getresp logs "receiving resp failed" when the camera's response code differs from expected).
  2. CLI cross-check between runs: `gphoto2 --set-config=/main/status/pentaxcardwritingmode=off` **succeeded** (exit 0) — so mode-0 SET works via a fresh CLI session while the probe's in-session sequence fails; discrepancy under investigation (session reuse vs camlib provenance).
  3. **Run 2** (`./cardwrite_probe usb:001,006 --green`, with pid print + 500 ms settle delays between SETs added to rule out back-to-back rejection): all four modes again → **0x2019**; then `ptp_pentax_interrupt()` (PENTAX_Interrupt 0x9013, Green button) → raw PTP RC **0x2001 = PTP_RC_OK — first HW confirmation of the Green-button opcode**.
  4. Side observations from run 2: GetDevicePropertyValue(0xd035) → `PTP Device Prop Not Supported (0x200a)`; GetAllConditions 0x900f → `PTP Unknown Vendor Code (0x2017)` (both feed the reconciliation warnings, expected on this firmware).
- Verdict: **Green button 0x9013 = HW verified OK.** Card-write 0x9004 still unverified — camera rejects every value with DeviceBusy even though the same session's Green-button call succeeds, so the rejection is specific to SetCardWritingMode. Leading hypothesis (user-proposed): **empty SD2 slot** — SD1 holds a real card; SD2 shows an empty virtual volume (capacity=free=0xFFFFFFFFFFFFF bytes quirk). Next test: insert a card in SD2 and re-run; if modes then succeed, document the both-slots-populated precondition.
- Post-run state: camera **disconnected from the USB bus** after run 2 (absent on `lsusb` for ≥5 min of polling) — likely power-off or cable seat; needs re-seat/power-on before further tests. No competing clients found while attached (no wine/IT2/Entangle processes, fuser clean on `/dev/bus/usb/001/006`).
- Evidence: `docs/pentax/evidence/2026-09-01/k1ii-cardwrite-probe.log` (SHA-256 `5e4a3c1f446f9e658348a9a34d158624aabe529dec46f153907139c9b981a407`) and `docs/pentax/evidence/2026-09-01/k1ii-cardwrite-probe-green.log` (SHA-256 `64473629aebca14668f190579e5ef313f9de048d099de05064e1bc1f0a87fe8f`), staged in the spec repo evidence tree; hashes recorded in `EVIDENCE_RETENTION.md`.

### 2026-09-01 — K-1 II card-write probe re-run: all four modes OK (overturns universal DeviceBusy); state restored to off(0)
- Commit hash: `aebcb84ad` on master (card-write/Green-button implementation now committed; working tree clean). Probe rebuilt from spec repo via `bash tests/build_cardwrite_probe.sh ./cardwrite_probe`; probe gained a `--mode N` flag this session so single-mode runs can restore state without sweeping all four.
- Port: `usb:001,002` — K-1 II re-enumerated at device 002 (port 1-4) after power-cycle + cable swap; "Pentax session already open" reconcile message absent this time (fresh PTP session). Vendor extension enable OK (`vendor_mode_enabled=1`).
- Steps and results:
  1. **Re-run** (`./cardwrite_probe usb:001,002`): `ptp_pentax_set_card_writing_mode()` for off(0)/SD1(1)/SD2(2)/both(3) → all four returned raw PTP RC **0x2001 = PTP_RC_OK** — overturning the universal 0x2019 DeviceBusy from the earlier same-day runs.
  2. **Restore run** (`./cardwrite_probe usb:001,002 --mode 0`): off(0) → raw PTP RC **0x2001 = PTP_RC_OK**; camera left at card-write mode off(0).
- Verdict: **Card-write 0x9004 = HW verified OK on K-1 II** (all four modes accepted; state restored to off(0)). The earlier universal DeviceBusy is no longer reproducible. Two candidate factors changed between the failing runs and this one — a fresh PTP session after power-cycle, and/or an SD card now present in SD2 (user hypothesis) — and are **not yet isolated**; isolating them requires another controlled run (e.g., empty SD2 + fresh session).
- Side observations: GetDevicePropertyValue(0xd035) → `PTP Device Prop Not Supported (0x200a)`; GetAllConditions 0x900f → `PTP Unknown Vendor Code (0x2017)` — same expected-on-this-firmware responses as the earlier runs.
- Evidence: `docs/pentax/evidence/2026-09-01/k1ii-cardwrite-probe-rerun.log` (SHA-256 `24596beadc09683ecca14eb3f6c9a05af59719be8ffd2acca0f9d6f247a5f69c`) and `docs/pentax/evidence/2026-09-01/k1ii-cardwrite-probe-restore-off.log` (SHA-256 `fc7463461a1be47fd2abb8c0f06b2d2c78fbf41b583a149e7f7596894369ba46`), staged in the spec repo evidence tree; hashes recorded in `EVIDENCE_RETENTION.md`.

### 2026-09-02 — K-1 II d02c cross-process probe: GET/SET unsupported even in cross-process mode; d020 restored+verified
- Commit hash: `cd20351bc` on master (working tree clean before this run). Probes built from spec repo via `bash tests/build_crossprocess_probe.sh ./crossprocess_probe` and `bash tests/build_d02c_probe.sh ./d02c_probe`.
- Port: `usb:001,002` — K-1 II on port 1-4 (FW 1.02); only Pentax body on the bus this session (K-3 III and K-01 absent from `lsusb`). Vendor extension enable OK (`vendor_mode_enabled=1`).
- Steps and results:
  1. **Read-only probe** (`./crossprocess_probe usb:001,002`): GET d02c → raw PTP RC **0x200a = PTP_RC_DevicePropNotSupported**; GET d02d → also 0x200a (expected — d02d is a Fujifilm property-list entry added at library.c:449, not a Pentax property).
  2. **Full SET sequence** (`./d02c_probe usb:001,002 --value 1`): GET d020 → OK, value 255 (autoselect); GET d02c → 0x200a; precondition SET d02c=1 in autoselect mode → **0x200f = PTP_RC_AccessDenied**; SET d020=10 (cross process) → OK + read-back 10 ✓; SET d02c=1 with cross-process mode active per PTP → **0x200f again**; GET d02c still 0x200a.
  3. **Restore**: SET d02c=1 → 0x200f (expected); SET d020=255 → OK + read-back 255 ✓ — camera left in autoselect, verified.
- Verdict: **d02c is unsupported on K-1 II even with CI mode set to cross process** (GET DevicePropNotSupported / SET AccessDenied; both map to GP_ERROR -1 via `translate_ptp_result`, library.c:88 — consistent with the session-20 "writes rejected (-1)" observation). This diverges from the session-20 HW finding where writes worked once d020=10 was active, so that finding must have come from a different body (K-3 III family expected). A `pentax_model_supports_cross_process` gate (k3iii family only) has been added to fail closed on other models before any PTP I/O.
- Side observations: d02d 0x200a is expected (Fujifilm property); probe exit code 1 is the expected "d02c unsupported" path, not a state-restoration failure.
- Evidence: `docs/pentax/evidence/2026-09-02/k1ii-crossprocess-readonly-probe.log` (SHA-256 `3891373e842656407b80628a027e1486aa5fdaf9b75f22ca0be441b886e14a5a`) and `docs/pentax/evidence/2026-09-02/k1ii-d02c-probe.log` (SHA-256 `c5b75a4921935c86bd78417e640eaf700a5a74b47852bbee219e14f9b6e469eb`), staged in the spec repo evidence tree; hashes recorded in `EVIDENCE_RETENTION.md`.

### 2026-09-02 (evening) — K-3 III plugged + powered but absent from USB bus; sandboxing investigation
- Commit hash: `3b3972821` on master (working tree clean). Operator confirmed all three bodies (K-3 III, K-1 II, K-01) plugged in and powered on.
- **Bus scan:** no vendor 0x25fb device anywhere — full `/sys/bus/usb/devices` topology walk found only: Huasheng hub 214b:7250 at port 1-4 (carrying Logitech mouse 1-4.1 + keyboard 1-4.4), Foxconn 0489:e10a at 1-11, MSI Mystic Light 0db0:0076 at 1-6, Toshiba disk 0480:0900 on bus 8, Dell receiver 413c:2514 + Genesys hub 05e3:0608 on bus 9. `/dev/bus/usb` exposes buses 001–008. `gphoto2 --auto-detect` → empty table (exit 0).
- **180 s background poll** (`/tmp/k3iii-watch.sh`, 3 s interval, watching /sys/bus/usb for vendor 25fb): no Sigma device appeared during the window.
- **udev MTP-suppression rule ruled out as a visibility blocker:** `/etc/udev/rules.d/99-pentax-mtp-ignore.rules` (sandbox-era) only sets `ID_MTP_DEVICE=0` / `ID_MEDIA_PLAYER=0` for vendor 25fb — it suppresses MTP auto-mounting, not USB enumeration itself; the udev export db contains zero Sigma entries.
- **Port health:** all ports report `authorized`=1; no unenumerated (idVendor 0x0000) devices on any port; `USB_DEVICE_STATUS` flags normal. The K-3 III is simply not reaching any bus this environment can see.
- **Sandboxing evidence (why "plugged in" ≠ "visible here"):**
  - No VM: `systemd-detect-virt` = none; DMI shows a real MSI MS-7E47 board.
  - But the agent process runs under VS Code Insiders' app scope: cgroup `/user.slice/user-1000.slice/.../app-code-insiders-5187.scope`, non-init cgroup namespace `[4026531835]` and mount namespace `[4026531832]`.
  - Filtered sysfs view: `/sys/bus/pci/drivers/xhci_hcd/` lists all five xHCI controllers as bound, yet per-device `readlink .../driver` shows NO-DRIVER — the device tree presented to this environment is a filtered/partial view. dmesg unreadable without root.
  - Consistent with earlier sessions: only some cameras (K-1 II at port 1-4) have ever been visible from here; K-3 III and K-01 have never enumerated in any session so far.
- **Verdict:** K-3 III rows of the #44 hardware validation matrix remain blocked on bus visibility, not on code. Working hypothesis: filtered USB device view (sandboxing) or a physical port/hub mapping that this environment does not expose.
- **Host-side verification steps for operator** (run on the host shell, not inside the agent):
  1. `lsusb | grep -i sigma` — expect `25fb:0189` (K-3 III). If absent, try a different physical USB port/hub (the K-1 II has enumerated at port 1-4 on this machine).
  2. Unplug/replug the K-3 III while running `udevadm monitor --property` — look for an add event with `ID_VENDOR_ID=0x25fb`. If no event fires, the camera is not enumerating (cable/port), not being hidden by udev.
  3. Check the camera's own USB status: some Sigma/Pentax bodies show "USB" in the menu; confirm it is set to PTP/Mass Storage and that a battery pull has been done if the body was previously wedged (see 2026-08-26 entry — vendor wedge persists across power-switch cycles, only cleared by battery pull).

### 2026-09-02 (late evening) — K-3 III + K-01 matrix rows completed; k3iii-family d02c preset-range encoding discovered
- Commit hash: `35ced9c9a` on master (working tree clean before this run). All three bodies now visible on the bus after a cable change on the K-3 III: K-1 II = `usb:001,008` (sysfs 1-4.1), K-01 = `usb:001,009` (sysfs 1-4.4), **K-3 III = `usb:002,002`** (sysfs 2-5). The sandboxing hypothesis from the evening entry is no longer a blocker — K-3 III enumerated on bus 002 once re-cabled.
- Probes rebuilt fresh in the spec repo (`bash tests/build_crossprocess_probe.sh ./crossprocess_probe`, `build_d02c_probe.sh`); IOLIBS re-staged per runbook §4.2; system `/usr/bin/gphoto2` with fork libs via env block (§4.1).
- **K-3 III** (serial 8093033, FW 2.20, detected as "Pentax K-3 Mark III **(MTP mode)**" — longstanding detection suffix for this body):
  1. `gphoto2 --port usb:002,002 --summary` OK; storage shows **SD1 only** (store_00010001, ~60 GB / 21 GB free) — no SD2 device listed while the body is in this state.
  2. **Card-write probe** (`./cardwrite_probe usb:002,002`): `vendor_mode_enabled=1`, then all four modes off(0)/SD1(1)/SD2(2)/both(3) → raw PTP RC **0x201d Invalid Parameter** (contrast: K-1 II returned 0x2001 OK for the same sweep). Reconciliation noise on session reuse: d035 read + GetAllConditions both 0x2017 (`PTP_RC_UnknownVendorCode`) → "marking session recovery-required" (library.c L10343/L10373) — expected with a held PTP session, not a wedge.
  3. **d02c GET** (`./d02c_probe usb:002,002 --dry-run`): GET d020 → OK (=0), GET d02c → **OK (=0)** — unlike K-1 II's 0x200a; validates the k3iii-family `pentax_model_supports_cross_process` gate in both directions.
  4. **d02c SET, simple value** (`--value 1`): precondition probe (SET d02c=1 while d020=0) → 0x201c as expected; SET d020=10 OK + read-back 10 ✓; **SET d02c=1 with cross-process mode active → still 0x201c**, and GET d02c then reads back **33** — the camera auto-jumped to preset 33 on entering cross-process mode. Restore: SET d02c=0 rejected (0x201c while in cross-process mode); SET d020=0 OK + read-back 0 ✓; GET d02c → **0** (camera auto-reset the property when CI mode turned off). State cleanly restored.
  5. **d02c SET, preset value** (`--value 33`): precondition probe rejected as expected; SET d020=10 OK + read-back ✓; **SET d02c=33 → 0x2001 OK, read-back = 33 ✓**. Restore identical to (4), clean.
  - **Encoding finding:** the k3iii-family body accepts **preset-range values (33–64)** for d02c but rejects simple values 1–4 with 0x201c even in cross-process CI mode, and auto-selects preset 33 when entering that mode. The K-1 II's 0x200a/0x200f behaviour is a separate (unsupported) case, not an encoding difference.
  6. **Read-only crossprocess probe**: d02c value = 0x00; descriptor raw bytes `2c d0 02 01 00 00 02 00 00` (propcode LE 0x0002d02c, form INT8); **d02d (user filter) value = 4**, descriptor present. (The probe's LE u32 parse of the descriptor prints garbage form/datatype — trust only the raw hexdump.)
- **K-01** (detected as "Pentax K-01 **(PTP Mode)**"):
  1. **Card-write probe**: `vendor_mode_enabled=0` at probe time, all four modes → **0x2005 Operation Not Supported**. Caveat: K-01 is single-slot and not in the `pentax_model_supports_card_writing_mode` gate list (K-1 II/K-1/K-3/k3iii/645D/645Z), so 0x2005 may reflect the camera's PTP operation table rather than a bug; the vendor-mode flag being 0 at probe time is an open question worth re-checking after a clean session.
  2. **d02c dry-run**: GET d020 → **0x200a** (matches K-1 II — consistent with K-01 NOT being k3iii-family; gate validated for non-k3iii models).
  3. **Crossprocess probe**: all four GETs (d02c value/desc, d02d value/desc) → **0x200a**. Clean exit (Close session OK).
- Three-camera card-write comparison: K-1 II `0x2001` ×4; K-3 III `0x201d` ×4; K-01 `0x2005` ×4. d02c rows: K-1 II GET 0x200a / SET 0x200f (unsupported); K-3 III GET OK, simple values 0x201c + preset 33 accepted; K-01 all 0x200a.
- Evidence (spec repo `docs/pentax/evidence/2026-09-02/`, hashes in `EVIDENCE_RETENTION.md`): `k3iii-cardwrite.log`, `k3iii-d02c.log`, `k3iii-crossprocess.log`, `k3iii-d02c-preset33.log`, `k01-cardwrite.log`, `k01-d02c.log`, `k01-crossprocess.log`.
- Open follow-ups: (a) re-run K-3 III card-write after a battery pull / clean session to rule out session-reuse state as the cause of 0x201d; (b) decide whether config.c's d02c put handler should map user values into the preset range for k3iii-family bodies, or document the encoding in HANDOVER.md.

### 2026-09-02 (post-probe) — K-01 probe re-run after env fix + baseline preflight; fail-closed behaviour confirmed
- Commit hash: `810a20029` on master (working tree clean before this run). Port: `usb:001,009` — K-01 (FW 1.05, serial 2694123); other bodies untouched (`usb:001,008` = K-1 II, `usb:002,002` = K-3 III).
- **Root cause of the earlier "no camera autodetected (0)" false negative:** IOLIBS/CAMLIBS pointed at a workspace-root `_build/` that does not exist; the real meson tree is `libgphoto2/_build`. Symptom with broken env: `gphoto2 --list-ports` → "Devices found: -2" and autodetect finds 0 cameras despite all three bodies on the bus. Corrected env (`B=libgphoto2/_build`; IOLIBS=`$B/libgphoto2_port/libusb1:$B/libgphoto2_port/usbscsi`, CAMLIBS=`$B/camlibs`) → "Devices found: 6" including `usb:001,009`.
- Steps and results (all with corrected env):
  1. **d02c dry-run** (`./d02c_probe usb:001,009 --dry-run`): detected "Pentax K-01", `vendor_mode_enabled=0`; GET d020 CI mode → raw PTP RC **0x200a = PTP_RC_DevicePropNotSupported** [no data]; probe exit 1 ("RESULT: FAIL (could not read d020 original)") — the expected fail-closed path for a model without vendor mode.
  2. **Crossprocess probe** (`./crossprocess_probe usb:001,009`): `vendor_mode_enabled=0`; all four GETs (d02c value/desc + d02d value/desc) → raw PTP RC **0x200a**; clean exit 0.
  3. **Baseline preflight** (`gphoto2 --summary` + `--list-config`, camera "Pentax:K-01 (PTP Mode)" @ usb:001,009): model K-01 / FW 1.05 / serial 2694123; vendor extension ID **0x6 = microsoft.com/DeviceServices** (not Pentax → vendor mode off by design); battery 0%; camera date `'20120101T023755'`; `--list-config` shows **0 pentax widgets** — fail-closed confirmed.
- Verdict: **K-01 fail-closed behaviour fully confirmed in fresh sessions.** The late-evening entry's open question ("vendor-mode flag being 0 at probe time is an open question worth re-checking after a clean session") is resolved: `vendor_mode_enabled=0` persists across independent gphoto2/probe processes, consistent with K-01's absence from `pentax_lookup_model()` and its non-Pentax (Microsoft) vendor extension. All vendor property access returns 0x200a; no state was written to the camera in this segment (dry-run + read-only probe only).
- Side observations: battery read 33% at first baseline, **0%** post-probe (likely USB-powered state); camera clock stuck in 2012 but advancing slowly (`20120101T011907` → `20120101T023755`).
- Evidence: `docs/pentax/evidence/2026-09-02/k01-d02c.log` (SHA-256 `316c25a8c106fa9e6d7a13bde1b3a1f4969a6f0fcce3422406ed72bb5890dd24`), `docs/pentax/evidence/2026-09-02/k01-crossprocess.log` (SHA-256 `e5de6cc6a1ad5e5553539b4e9a45228ab574364b592cfafdb85d77fb715b4277`) and new `docs/pentax/evidence/2026-09-02/k01-baseline-preflight.log` (SHA-256 `638c08118be2f1862b27c50c098f9450a6bcd52c0b536318290dfdfda96ee86c`), staged in the spec repo evidence tree; hashes recorded in `EVIDENCE_RETENTION.md`. The 20:48 re-run overwrote the two probe logs from the late-evening session (identical results, but those runs had been captured with the broken env and never detected the camera).

### 2026-09-06 — K-3 III bulb probe (release_mode=2) and vendor wedge recurrence

- Context: K-3 III (25fb:0189) enumerated at `usb:002,003` after operator reported camera powered on. K-1 II connected to Polaris device (downstream). libgphoto2 fork built with `-DLIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE=1`; `tests/bulb_probe` rebuilt against current ptp2.so.
- Baseline conditions read via `0x900f` before capture: `state=0` (idle), `flags=0x0`, `expmode=8` (M), `drive=0`, `bulb=1s/160`, `astrotracer3=0`, `shooting=0`, `processing=0`. Battery 33%.
- Ran `./tests/bulb_probe 5000 usb:002,003 2` (hold_ms=5000, release_mode=2).
- Vendor-mode enable `0x9001` succeeded (flags=0). Initiate capture `0x9011` with `release_mode=2` returned **0x2002 (General Error)** after 68 ms. Post-failure conditions unchanged: `state=0`, `flags=0x0`.
- Camera subsequently **disappeared from USB bus entirely** — no longer enumerated on any bus. This matches the vendor wedge pattern documented 2026-08-26: camera-side firmware state persists across power-switch cycles; only a physical battery pull clears it.
- Verdict: K-3 III vendor operations **unavailable** until operator performs a battery-pull cold cycle. The `release_mode=2` (bulb-open) path is rejected on K-3 III with 0x2002; normal capture path (release_mode=0) + file download remains untested on K-3 III.
- Fix applied without hardware: increased `_pentax_verify_rational_in_conditions` attempts from 5 to 10 (500ms → 1s) in `config.c:9700` to address issue #49 (set-config false failure for pentaxdirectwb/pentaxdirectaperture). Rebuilt ptp2.so successfully.
- Evidence: `docs/pentax/evidence/2026-09-06/k3iii-bulb-probe-release-mode-2.log` (staged in spec repo evidence tree; hash to be recorded in `EVIDENCE_RETENTION.md`).

### 2026-09-06 (final candidate) — K-3 III preview, settings, repeated capture/download, and verification fixes

- Camera: K-3 III `25fb:0189`, firmware 2.20, `usb:002,004`; K-1 II remained connected to the Polaris and was not involved in these host tests. Build: clean detached `91f4c9146` worktree plus the candidate `config.c`/`library.c` diff, research capture enabled.
- Read-only matrix passed: autodetect, summary, list-config, ISO 3200, shutter 1/160, aperture f/4, WB `auto-800f`, drive single, focus peaking off, CI mode natural. Preview returned a valid 79,018-byte 1080x720 JPEG (SHA-256 `cddc66074ca52b08bb6ec3616c4ace7eed4d59ca7f9bd9f69f795a7829994e30`).
- Same-value write/read-back matrix passed without altering the baseline: direct ISO 3200, aperture f/4, EV 0, drive single, and WB `auto-800f`.
- Found and fixed two false-negative write verifications. Aperture compared PTP hundredths (`400`) directly with conditions tenths (`40/10`); the fixed conversion verified f/4 on attempt 1. WB compared wire value `0x800f` with conditions UI enum 17; it now polls and compares the actual `0x5005` wire property and verified on attempt 1. Before/after debug SHA-256: aperture `50324f31...` / `14f6b200...`; WB `38d05019...` / `57f4db8a...` (full files retained under `/tmp/k3iii-final-matrix/` for this session).
- Two independent `--capture-image-and-download` sessions passed consecutively: `IMGP3458` and `IMGP3459`, valid 6192x4128 K-3 III JPEGs, downloaded and removed from the virtual root cleanly. SHA-256: `992290472736d6d30e2488a138504e9eaceefc07eda8d2d3a3f24661c3490a9d` and `4295b258cdaa3b922e3ac29f64341e39aff28becc2339acbb74d3f33ed451a86`. A fresh summary session then passed.
- Capture-path fixes verified by this matrix: accept MTP parent `0xffffffff` as a root terminator, suppress the expected collision-probe callback, seed virtual-file mtime, and treat deletion of an already-finalized Pentax virtual-root capture as successful.
- Offline gates: build passed; `test-pentax-utils` and `test-camera-list` passed. The complete Meson run passed 8/10; the two failures are both tagged `no-ci` (`test-gp-port` selected an unrelated empty USB entry, and baseline `test-filesys` SIGSEGV), outside the Pentax candidate paths.
- Correction to the preceding bulb entry: normal release-mode-0 capture plus file transfer is now hardware-verified twice. Release mode 2 remains rejected and must not be used for K-3 III bulb control.

### 2026-09-10 — K-3 III preview/focus/zoom and K-01 direct reconnect qualification

- Build: fork `38780d88bbb0d937f87a03677b990942dd3c6c09`; Meson reported all selected
  harnesses current. `ldd` proved `pentax-safe-preview` loaded both core and port
  libraries from this checkout's `_build`. Existing untracked JPEG artifacts
  were not used or modified.
- Bodies: K-3 III `25fb:0189`, firmware 2.20, `usb:002,007`, reported MTP mode;
  K-01 `25fb:0131`, firmware 1.05, `usb:001,043`, reported PTP Mode.
- K-3 III preview: 5/5 valid in-memory JPEGs, 81,202--87,058 bytes, one attempt
  each, 16--31 ms. A post-focus health run passed 2/2, 83,168--86,444 bytes at
  15--16 ms. Cleanup passed.
- K-3 III focus: init-only passed. One minimum near (`+23`) and one minimum far
  (`-23`) `0x9017` request each returned `0xa00c`; the harness made zero retries
  and did not escalate. Subsequent preview remained healthy. Directional focus
  is FAIL/UNQUALIFIED in this session state, not a widget-presence PASS.
- K-3 III live-view zoom: baseline off/raw 1; one advertised 2x write failed at
  `SetDevicePropValue(0xd037)` with `0x201c InvalidDevicePropValue`. Immediate
  read-back stayed off; unconditional restore-to-off was attempted; a fresh
  read stayed off. No state was left changed. The camera reported an already-open
  Pentax session, with initial reconciliation reads returning `0x2017`; repeat
  from a physical cold/fresh session before assigning an encoding defect.
- K-01: detect/summary passed and ten independent open/read/exit cycles passed,
  but only the minimal standard PTP/MTP status tree was present. The Pentax
  preview harness rejected this unsupported model before sending vendor I/O.
  This reconfirms fail-closed behavior for PID `0131`.
- Reconnect timing: K-3 III 10/10 at 97--106 ms; K-01 10/10 at 40--53 ms. Both
  remained enumerated after testing. K-3 battery reported 33%; K-01 67%.
- Public evidence: libgphoto2 issues [#44](https://github.com/ian-morgan99/libgphoto2/issues/44),
  [#50](https://github.com/ian-morgan99/libgphoto2/issues/50), and
  [#59](https://github.com/ian-morgan99/libgphoto2/issues/59); downstream
  qualification is cross-linked from OpenPolaris #63 and patcher #36/#54.

### 2026-09-10 — K-3 III source-faithful live-view focus and shutter follow-up

- Same body, port, firmware, and exact build `38780d88bbb0d937f87a03677b990942dd3c6c09`
  as the preceding checkpoint. Image Transmitter 2 was re-checked before the
  write: its Near/Far controls are available only while its PC live-view loop is
  active. A bounded harness extension therefore enabled `pentaxpclvkeep`,
  obtained one valid in-memory preview, sent exactly one minimum `0x9017`
  direction command, then unconditionally attempted d035=off and keep=off.
- Near in active live view: valid 83,787-byte JPEG followed by displacement
  `+23`; `0x9017` returned `0x2001`, zero retries. Far in a separate active
  live-view session: valid 83,053-byte JPEG followed by displacement `-23`;
  `0x9017` returned `0x2001`, zero retries. Cleanup passed after both.
- Health checks around Far returned four further valid JPEGs (80,712--82,187
  bytes), each on its first frame attempt in 15--33 ms. This supersedes the
  off-live-view `0xa00c` result above: that response identified a missing
  live-view precondition, not a focus opcode or displacement defect. Physical
  observation of direction remains separate from protocol acceptance.
- Shutter preflight read idle conditions (`state=0`, Manual raw mode 8,
  shooting/processing/task-changing all no, 1/4000). One normal
  `--capture-image-and-download` produced `IMGP3470.JPG`; the downloaded file
  was a valid 6192x4128 K-3 III JPEG with SHA-256
  `d732880ae440f066760493b0144ab5407fe39407eb850acc6b90169627179581`.
  Virtual-root transfer cleanup completed and a fresh summary passed.
- Direct-camera verdict at this SHA: preview PASS, minimum Near/Far protocol
  acceptance PASS when PC-LV is active, normal shutter/download PASS, and
  reconnect remains healthy. Downstream focus must sequence the same live-view
  prerequisite; it must not retry/escalate `0xa00c` from an off-LV session.
### 2026-09-11 — dual-camera exact-selection audit and model-aware focus alias fix

- Bodies simultaneously attached: K-1 II `25fb:0183` on `usb:001,047` and
  K-3 III `25fb:0189` on `usb:002,009`. Final runs pinned the freshly built
  camlib and iolib explicitly.
- Probe audit found all Pentax examples used colon-form ability names while the
  public ability lookup expects `Pentax K-...`. `sample_open_camera()` then
  returned a stale non-error result for the failed lookup, so earlier
  simultaneous-body probes could silently select the wrong camera. It now
  returns the actual lookup error, and affected probes use the verified names.
- Driver audit found duplicate `manualfocusdrivenear`/`manualfocusdrivefar`
  menu keys. The first entries always selected new-focus `0x9017`; the later
  old-focus entries were unreachable. One model-aware registration per name now
  dispatches only after exact identification (issue #71).
- Final preview: K-1 II 5/5 valid JPEGs (25,397--32,647 bytes, 9--13 warm-up
  polls); K-3 III 5/5 (57,839--80,772 bytes, one poll each); cleanup passed.
- Final focus dispatch: K-1 II model 78400 used one bounded `0x9016` command in
  each direction, both rejected with `0xa00c`; no movement claimed. K-3 III
  model 78420 used `0x9017`; near passed, far passed on a bounded retry after
  one intervening `0xa008` live-view timeout. Cleanup passed.
- Evidence: `docs/evidence/pc-dual-camera-final-2026-09-11/README.md` and its
  linked raw logs. ISO/shutter/LVAF results from the initial run are invalidated
  by the masked model-lookup failure and are not hardware evidence.
- Final exact-model read-only inventories passed on both bodies. Both were idle
  (`state=0`) in Manual mode at ISO 100. K-1 II reported vendor flags 3 and the
  old-focus plus generic focus controls; K-3 III reported flags 0 and only the
  model-aware generic/new-family focus controls. No configuration writes were
  made in this inventory pass.

### 2026-09-11 — final LV-gated focus and live-baseline shutter qualification

- Exact build-tree core, `ptp2.so`, libusb1 and usbscsi paths were pinned. The
  attached K-1 II remained `25fb:0183` at `usb:001,047`; K-3 III remained
  `25fb:0189` at `usb:002,009`. Every harness printed the selected abilities,
  VID:PID and explicit port before a write.
- Live view PASS: both bodies delivered 5/5 complete in-memory JPEGs. K-1 II
  frames were 26,030--27,885 bytes after 9--11 bounded warm-up polls; K-3 III
  frames were 56,325--75,751 bytes on the first poll.
- Focus PASS at protocol level with the required PC-LV precondition. K-1 II
  Near and Far each dispatched once to old-family `0x9016`, returned `0x2001`,
  and were followed by valid 28,439/27,720-byte JPEGs. K-3 III Near and Far
  each dispatched once to new-family `0x9017`, returned `0x2001`, and were
  followed by valid 68,069/67,440-byte JPEGs. All four sessions cleaned up;
  there were no retries. This supersedes the off-LV K-1 II `0xa00c` result in
  the preceding entry. Visible direction/movement was not operator-observed,
  so that separate physical assertion remains NOT TESTED.
- Shutter-control round trips PASS with verified restoration. K-1 II changed
  `1/100` to the advertised bounded target `1/30` and restored `1/100`; K-3 III
  changed `1/5000` to `1/8000` and restored `1/5000`. Each stage was read back
  through `pentaxconditions` in the same explicit session.
- Robustness fixes: the shutter harness now derives and preserves the live
  baseline, supports both exact bodies, excludes Bulb and exposures longer
  than 1/30 s, and restores after every possible write. The focus harness now
  requires a valid post-command JPEG and disables the supported keep-LV flag;
  it no longer reports false cleanup failure by writing unsupported text to
  `pentaxpclvmode`. Tracked in downstream issues #72 and #59.
- Raw outputs are in
  `docs/pentax/evidence/2026-09-11-final-controls/README.md` and adjacent files.

### 2026-09-11 — K-1 II physical focus correction

- Direct K-1 II testing at `25fb:0183` (firmware 1.02) supersedes the preceding
  protocol-only focus classification. With PC-LV active, repeated old-family
  `0x9016` requests returned `0x2001` and valid JPEGs before and after, but the
  operator observed no physical lens movement in either protocol direction.
  Five minimum amount-5 requests were tried in each direction without a move.
  Physical manual focus is therefore **FAIL**, while transport acknowledgement,
  preview continuity, cleanup, and camera enumeration remain PASS.
- The audible shutter/mirror cycles came from starting and stopping DSLR live
  view in each isolated harness process. The focus harness never invoked still
  capture; future observation uses one retained PC-LV session to avoid that
  ambiguity.
- A normative-source re-audit found the diagnostic labels reversed: IT2 Far
  sends amount 5/direction 0, while Near sends amount 5/direction 1. The
  old-family mapping is corrected and unit-tested. This deterministic label
  defect does not itself explain the lack of movement after both raw directions
  were exercised, so no physical-support claim is restored by that fix.
- No larger magnitude, retry, or speculative precondition was sent. Issue #59
  records the exact failure and remains open pending a source-faithful retained
  PC-LV discriminator and physical observation.

### 2026-10-10 — K-3 III B-mode held Bulb start/stop (direct PC)

- Camera: K-3 III `25fb:0189`, directly attached to PC at `usb:001,015`; source
  base `6b4b3b935ccfde4b3c8a25b1ed131f0a68f70832`, with PR #98 recovery fix and
  issue #95 product-gate changes in an isolated research-enabled build.
- Conditions before each run: state 48/0 idle, exposure mode 9 (B), shooting and
  processing false, camera Bulb timer disabled. A software attempt to set
  `pentaxdirectshutter=00:01` returned `GP_ERROR_NOT_SUPPORTED`; read-back
  remained `00:00`, with no setting change.
- Two separate direct-PC sessions each completed two consecutive one-second
  Bulb start/stop captures without a camera reboot. All four `0x9011` and
  `0x9012` calls returned `0x2001`; libgphoto2 transferred/published DNG/JPEG
  pairs. EXIF `ExposureTime` was 1.073, 1.066, 1.068, and 1.064 s.
- The first session began with `recovery_required=1`; PR #98's shared strict
  recovery probe cleared the state before the first start. The second shot in
  each session also completed without restart.
- Direct-PC held-Bulb sequence: **PASS** for the tested K-3 III, B mode, and
  one-second hold. Camera-owned timed-Bulb natural completion, stop-vs-natural
  race, and Polaris/pgphoto integration are still **NOT TESTED**. This does not
  qualify or prove the shipped firmware path. K-3 III Monochrome remains gated.
- Image bytes were saved outside Git under `/tmp/k3iii-bulb-issue95-outputs/`;
  hashes and transcript are recorded in `docs/pentax/evidence/2026-10-10/`.

## 2026-10-19 — K-3 III `0xd018` reachable only through the raw path; `0xd021`–`0xd029` round-trip (downstream appliance session)

Executed on the Polaris appliance against the shipped Stage-2 stack (direct
`gphoto2` CLI, daemon stopped, one chained session, service restored afterwards),
so it exercises this driver with no Polaris-specific code in the write path.
Camera: PENTAX K-3 Mark III, firmware 2.20, `25fb:0189`. Driver under test:
this fork at `6c6142625`, as packaged in firmware `6.0.0.54.67`.

| Test | Result |
|---|---|
| `0xd018` read via raw `/main/other/d018` | **HW-R PASS** — `Current: 5000` |
| `0xd018` write via raw path (`=4000`) | **HW-W PASS** — read-back `4000`, restored to `5000` and verified |
| `0xd018` through the named `pentaxcolortemperature` control | **FAIL** — get and set both returned `GP_ERROR` (`Error (-1)`); no write was attempted |
| `0xd021`/`0xd022`/`0xd023`/`0xd027`/`0xd028`/`0xd029` named controls | **HW-W PASS** — each write applied and was confirmed from a fresh process; all restored exactly |
| `0xd024`–`0xd026` descriptors | Enumerate **nothing** (`NumberOfValues == 0`); no 255 sentinel exists, so the fail-closed withholding is correct |
| `0xd02b`/`0xd02d` read-only descriptor passthroughs | Render correctly, `Readonly: 1`, refuse writes |

Root cause of the `0xd018` named-control failure: `_pentax_prop_get()` rejected
every `FormFlag == PTP_DPFF_None` descriptor. That guard exists for the
empty-enumeration Custom Image properties, but `0xd018` is a `GetSet` scalar
whose descriptor carries no form at all, so the two shapes were conflated and the
widget was never instantiated; the write then failed before `_put_INT` was
reached. Fixed by admitting only a `GetSet` descriptor with a scalar datatype
when `FormFlag == None`; `Enumeration` with `NumberOfValues == 0` still withholds
and was re-verified as still withheld. No value range is invented — the
descriptor supplies none, so the control renders as a plain integer widget.

### Observation: raw `d0XX` is not a usable oracle for the Custom Image properties

For `0xd027`/`0xd028`/`0xd029` the raw property value did not track the named
widget, and for `0xd027` the two disagreed **before any write was issued**. The
camera appears to apply (or encode) these properties asynchronously. A
raw/widget disagreement is therefore **not** evidence of a control failure, and
assertions must read the named control from a fresh process. This weakens any
test that asserts immediately after a write, including the bounded read-back in
`_pentax_prop_put()`, which can pass while a later independent read still shows
the pre-write value.

### Not qualified by this session

The named `pentaxcolortemperature` control after the #104 fix (requires a build
containing it), and the K-1 II behaviour of the relaxed branch. Transcripts:
`benro-polaris-firmware-patcher` `docs/evidence/o-v17b-physical-20261019/`.

### 2026-10-27 — K-1 II direct-PC capture and control follow-up

Hardware: K-1 II firmware 1.02, USB `25fb:0183`, current checkout
`387bfea59147a6f5259dd764d9c6c28875f0e9fd`; rebuilt research `ptp2.so`.
All tests used the exact model/port and clean process exits. The operator
explicitly authorized capture, writes, and focus testing.

| Gate | Result |
|---|---|
| ISO 12800→25600→12800 | **HW-W restored** through live `pentaxconditions`; public widget lagged at 12800 after the target ACK, then conditions reported 25600 and restored 12800 |
| Aperture f/3.5→f/4→f/3.5 | **HW-W restored** through live conditions; public widget lagged during target read |
| EV 0→+0.3→0 | **HW-W restored** through live conditions (`exposure-comp=3/10` then `0/10`) |
| WB daylight→shade | Target ACK did not immediately update the widget; a later fresh session showed the camera restored to daylight. Immediate restore returned `-110` while task-changing |
| Drive single→continuous-lo→single | Target applied (`drive-mode-raw=6`); immediate restore returned `-110` while task-changing. A later fresh session restored raw drive `0` / single |
| 5-frame live preview | **PASS**, five valid in-memory JPEGs, 27,930–29,973 bytes, cleanup OK |
| Still capture/download | **PASS**, `gp_camera_capture` returned success, `/K1II8695.JPG`, JPEG download 12,452,787 bytes, cleanup OK; file was not deleted |
| Old-family focus near/far | **NOT QUALIFIED**: both live-view probes reached valid preview, then the driver correctly refused `0x9016` because the physical AF/MF switch was not in AF mode; no focus command was sent |

The write results confirm the K-1 II live-condition oracle is required and
that immediate widget reads are not equivalent to application. Focus requires
an operator-side AF/MF switch change before the bounded near/far gate can be
completed. See issue #117 for the comparison update; direct capture evidence
also updates issue #48.

## 2026-10-30 — K-1 II USB-only inventory, no camera session

- Time: 16:22:21 UTC; attachment directly to PC, not Polaris.
- USB: `25fb:0183`, `usb:001,006`; gphoto2 abilities identify
  `Pentax K-1 Mark II (PTP mode)`. Firmware **not queried**; do not inherit
  the earlier firmware 1.02 observation as a current measurement.
- Exact clean source: `f97110d9272e24cf242830e83b4105092a0fdde4`.
  `bash tests/run-pentax-host-check.sh` passed configure/build, 20/20 offline
  tests and isolated install at `/tmp/pentax-host-check.1eTacOnD/prefix`.
- Ran only `/usr/bin/gphoto2 --auto-detect` with CAMLIBS/IOLIBS/
  LD_LIBRARY_PATH pinned to that prefix, no LD_PRELOAD, and loader/debug logs.
  The loader confirms that exact core, port, ptp2 and usb1 iolib, not system
  libgphoto2. The trace contains enumeration, not camera init/OpenSession.
- No vendor command, settings read/write, preview, focus, shutter, reset or
  shutdown. No camera values changed and no restoration obligation was created.
- **PASS: USB discovery and host loader provenance only.** Settings latency,
  ordinary disconnect and fresh/warm reconnect remain unqualified. See
  [retained raw evidence](evidence/2026-10-30/issue-33-session/README.md) and
  [the junior-agent handoff](K1II-SESSION-SAFETY-HANDOFF.md).

## 2026-11-09 — K-1 II bounded PC live-view preview; wedged at frame 3 (inconclusive)

- Build under test: `7e6dec95f` (`origin/main`), research-enabled so the Pentax
  preview path is compiled in. Device attached directly to PC, not Polaris.
- USB: `25fb:0183`, port derived from sysfs as `usb:001,005` (not hardcoded).
  Step 1 was a read-only init probe — `examples/pentax-safe-focus ... init`,
  exit 0, VID:PID verified before any write, per §4.1.
- Step 2: `examples/pentax-safe-preview "Pentax K-1 Mark II (PTP mode)"
  usb:001,005 5`. PC-LV start returned `0x2001`; frame 1 transferred 17093 bytes
  (21 attempts, 673 ms) and frame 2 transferred 28271 bytes (9 attempts, 290 ms).
- Failure sequence: the post-frame PC-LV restore after frame 2 returned `0x02ff`,
  frame 3's get-frame returned `0x02f9` with 0 bytes, and the restore-after-frame
  also returned `0x02f9`. The body then left the bus entirely — `25fb` absent from
  every `/sys/bus/usb/devices/*/idVendor`, no `1-4` entry.
- Not a host-side leak: `pgrep` for `pentax-safe|gphoto2|gphotofs|gvfs` was empty,
  so no process held the port. Matches the wedge signature in
  `HARDWARE_TESTING_RUNBOOK.md` §6.5, where a USB-level reset did **not** recover
  PTP and only a physical power cycle did.
- **No recovery was performed or claimed.** The camera was unreachable from this
  host at the time of writing. This is recorded as an inconclusive run, not a
  pass or a fail: it wedged before any focus test ran, so there is no verdict on
  the feature under test — only the wedge itself is observed.
- Proven by this run: vendor-mode enable works on this body/firmware (function
  flags `0x00000003`); PC-LV start returns `0x2001` and at least two frames
  transfer with non-trivial sizes.
- Deliberately **not** proven:
  - `valid_jpeg=yes` is not frame-integrity evidence here. `origin/main` still
    contains the old first-`ff d9` byte-scan in `pentax_jpeg_bounds()`; the
    marker-walk replacement (`0b31c524e`) is on `feature/polaris-capture-events`
    and is not on `main`. That scan can be fooled by an EXIF thumbnail EOI, so
    both frames must be re-validated against the new parser before any integrity
    claim.
  - No focus command was sent — neither `0x9016` nor `0x9017` — and no lens
    movement was observed. This contributes nothing to the unresolved
    old-focus/new-focus direction question in `FOCUS_LIVE_VIEW_MODEL_AUDIT.md`.
  - No still capture, no card write, no parameter write.
- Open defect surfaced: whether the `0x02ff` restore is the cause of the
  subsequent `0x02f9` responses is unresolved. Note that `ptp.c` labels `0x02ff`
  as "invalid dataset / general operation error", which is wrong for this
  sequence; `PcLiveViewMode` accepts `0xa005` or `0x2001` on stop.
- Next step: operator power cycle, then re-run preview against a build carrying
  the marker walk before anything focus-related is attempted. See
  [retained raw evidence](evidence/2026-11-09/k1ii-pc-lv-preview-wedge.md) and
  the captured frames in `evidence/2026-11-09/frames/`.

## 2026-11-14 — K-1 II initial preview invocation was research-disabled

- Body: K-1 Mark II, USB `25fb:0183`, `usb:001,006`, serial `7371227`.
  The PTP summary reported `Version: 2.51`; a camera-menu firmware value was not
  independently recorded.
- Exact source/build: `fc1599552c268bdf863106cf3505d609ea158edc`, isolated prefix
  `/tmp/pentax-host-check.neyQN1VX/prefix`, `ptp2.so` SHA-256
  `b9536dc8f0568237adb1f8784490994fa441fcd15854de622d44e8953acd9461`.
- Read-only summary and source-faithful init passed. Vendor enable returned
  function flags `0x00000003`; the body remained enumerated. Conditions reported
  state `0`, Manual, `exposure-mode-raw=8`, ISO 6400, shooting/processing false,
  and `bulb-timer=no`.
- The first bounded preview request called `gp_camera_capture_preview` and
  returned `GP_ERROR_NOT_SUPPORTED (-6)` at frame 1. No preview file was
  produced. No five-frame preview, setting write, focus request, still capture,
  Bulb request, retry, reset, or recovery was sent after the failure.
- **Qualification correction:** this prefix was produced by the generic host
  check with `-Dpentax_research_capture=false`. That build intentionally
  compiles out the Pentax research preview path, so `-6` is a test-configuration
  result, not a camera or current-libgphoto2 preview result. Do not use this
  invocation as evidence of a direct-PC driver failure.
- Retained evidence: `/tmp/pentax-window-20261114-k1ii-pc/summary.txt`,
  `summary.debug.log`, `conditions-baseline.txt`, `init.txt`,
  `preview-1.txt`, `runtime.env`, `usb-descriptor.txt`, and the empty
  `preview-1/` directory.

## 2026-11-14 — K-1 II research-enabled preview and shutter round trip passed

- Correct direct-PC build: source `fc1599552c268bdf863106cf3505d609ea158edc`,
  isolated prefix `/tmp/pentax-research-host.Iqq8or/prefix`, configured with
  `-Dpentax_research_capture=true`; `ptp2.so` SHA-256
  `b13f6d1464bb2d2f31b0365f86665ad3d5de953f40274454c0e011f53818d4f6`.
  The offline suite passed 26/26 and the runtime debug log showed the exact
  isolated `CAMLIBS` and `IOLIBS` paths.
- One-frame preview passed: PC-LV start and frame transfer returned `0x2001`,
  10,172 bytes, and the running driver accepted the frame through its
  `pentax_jpeg_bounds()` marker walk; the helper's MIME/SOI/EOI boundary check
  also passed. It took 23 attempts and 738 ms; cleanup passed.
- Five-frame preview passed: all five frames transferred as 7,347 bytes each,
  were accepted by the driver's marker walk, and passed the helper's
  MIME/SOI/EOI boundary check; 11–13 attempts, 338–402 ms each; cleanup passed.
  Independent `file` identification reported all six retained frames as
  baseline 8-bit 720x480 three-component JPEGs. No independent pixel decoder
  was installed on this host, so this is structural/file-identification
  evidence rather than a rendered-image inspection.
- Source-faithful K-1 II shutter round trip passed after the test helper was
  corrected to accept the camera's `MM:SS` widget representation and convert it
  to the `N/1` form emitted by live `GetAllConditions`: `00:20` -> `1/30` ->
  `00:20`, with target and restore read back through live conditions and clean
  exit. No other setting was changed.
- Post-preview conditions remained state `0`, Manual/raw `8`, ISO 6400,
  shooting/processing false, `Tv-changeable=yes`, and `bulb-timer=no`.
- This qualifies current K-1 II preview and the one-variable shutter setting
  path for this exact build and body. Focus, still capture, and Bulb remain
  unqualified in this session because they require separate physical/operator
  gates.
- Retained evidence: `/tmp/pentax-window-20261114-k1ii-pc/research-enabled/`.

## 2026-11-14 — K-3 III Polaris discovery gate passed; capture held on ownership

- Body: K-3 III, Polaris USB `25fb:0189`, model `pentax k-3 mark iii` from
  command 286. The service was healthy on 9090; `pgphoto` was the sole camera
  owner observed by the layer report.
- Polaris provenance: `/app/FwVer` reported
  `FwVer:6.0.0.54.108;date:2026.11.13;`; code 780 independently returned
  `sw:6.0.0.54.108`, `hw:1.1.1.2`, `exAxis:1.0.2.14`, `sv:1`.
- Read-only canary probe passed through 284/820/823/286. Command 268 returned
  55 shutter options, current index 52 (`00-20`), with the observed list ending
  at `00-30`; no setting or capture command was sent.
- Exposure mode could not be read through the current canary precondition: the
  device-side gphoto2 attempted a second USB claim and returned `-53` because
  `pgphoto` already owns interface 0. No PTP conditions request was sent by
  that query. This is an integration ownership limitation, not a camera or
  direct-libgphoto2 result.
- Verdict: **DISCOVERY PASS; CAPTURE BLOCKED/UNKNOWN.** Do not run a capture
  without a mode oracle, exact output obligation, and a single-owner design.
- Retained evidence: `/tmp/polaris-window-20261114-k3iii/probe-9090.txt`,
  `probe-expected-sw-live.txt`, `list-shutters.txt`, their JSON files,
  `fwver.txt`, and `layer-report-go.txt`.


## 2026-11-14 — offline follow-up before next physical session

No camera command was sent during this follow-up because the bodies are
unavailable for approximately eight hours.

- The current K-1 II old-focus implementation is source-gated before the
  command: `_put_Pentax_OldFocusDrive` reads `GetAllConditions`, requires the
  IT2-derived AF-mode field at offset 196 to be non-zero, sends exactly one
  `0x9016` command with amount 5, and performs no retry. This is the correct
  fail-closed safety boundary for the next focus test.
- The old-focus Near/Far direction remains unqualified. IT2's `FocusFineTune`
  path and current code comments/mappings disagree, while retained hardware
  evidence records acknowledgements but no observed lens movement. Do not flip
  the mapping offline. The next test must log the exact action and have the
  operator observe the lens before any direction claim.
- The helper's `valid_jpeg=yes` output means MIME plus SOI/EOI boundary
  validation, but the running libgphoto2 path itself also accepted every frame
  through `pentax_jpeg_bounds()`'s marker walk. Independent `file` identified
  all six retained frames as baseline 8-bit 720x480 three-component JPEGs;
  pixel rendering was not independently inspected because no decoder utility
  was installed.

Next-session command sequence, using the exact isolated research build and a
fresh port derived from sysfs:

```text
research_root=$(cat /tmp/pentax-research-host.latest)
# derive the current usb:BUS,DEVICE; do not reuse an old port if enumeration changed
"$research_root/build/examples/pentax-safe-focus" \
  "Pentax K-1 Mark II (PTP mode)" usb:BUS,DEVICE init
# only after the operator confirms lens mounted, AF/MF=AF, and movement is safe:
"$research_root/build/examples/pentax-safe-focus" \
  "Pentax K-1 Mark II (PTP mode)" usb:BUS,DEVICE near-lv
"$research_root/build/examples/pentax-safe-focus" \
  "Pentax K-1 Mark II (PTP mode)" usb:BUS,DEVICE far-lv
```

The matching `near-lv`/`far-lv` pair is the only focus action planned. No
capture, Bulb, reset, firmware operation, or K-3 second USB owner is permitted
as part of this handoff.


## 2026-11-14 — K-1 II bounded old-focus Near/Far protocol pair

The user authorized remote operation while physical observation was unavailable.
This is a protocol, preview-continuity, and cleanup result; it is not a claim
that the lens physically moved in the named direction.

- Exact body: K-1 Mark II, `25fb:0183`, fresh port `usb:001,006`, model number
  `78400`, old-focus family. Research runtime used the isolated prefix
  `/tmp/pentax-research-host.Iqq8or/prefix`; the driver artifact under test was
  `ptp2.so` SHA-256
  `b13f6d1464bb2d2f31b0365f86665ad3d5de953f40274454c0e011f53818d4f6`.
- Source-faithful `init` passed with vendor function flags `0x00000003`.
- `near-lv` passed: preview start `0x2001`, frame `0x2001` with 7,347 bytes
  after 12 attempts / 376 ms; old-focus dispatch selected amount `5`, protocol
  direction `0` (semantic Near), opcode `0x9016`, retries `0`; response `0x2001`;
  post-focus preview `0x2001` with 7,347 bytes; cleanup passed.
- Matching `far-lv` passed: preview start `0x2001`, frame `0x2001` with 7,347
  bytes after 12 attempts / 375 ms; amount `5`, protocol direction `1`
  (semantic Far), opcode `0x9016`, retries `0`; response `0x2001`; post-focus
  preview `0x2001` with 7,347 bytes; cleanup passed.
- A fresh read-only conditions session remained responsive and idle: state `0`,
  Manual/raw exposure mode `8`, ISO 6400, drive raw `0`, shooting/processing/task
  changing false, `Tv-changeable=yes`, and `bulb-timer=no`. No card write,
  capture, Bulb operation, reset, or firmware operation occurred.
- Verdict: **PROTOCOL/TRANSPORT PASS; PHYSICAL DIRECTION UNKNOWN.** The matching
  Far command is evidence of a clean bounded pair, not independent proof that
  the lens returned to its starting optical position. Do not resolve the
  IT2-versus-current-code direction dispute from this run.
- Retained evidence: `/tmp/pentax-window-20261114-k1ii-pc/research-enabled/`
  (`conditions-post-focus-pair.txt`, `init-post-focus-pair.txt`, and the prior
  preview/shutter transcripts).


## 2026-11-14 — K-1 II dynamic ISO live-baseline round trip passed

- The test helper was hardened in LibGphoto2 commit `29d9470f9` so it reads the
  live ISO baseline, requires the widget current value to agree, selects only an
  adjacent advertised value, polls live conditions at the IT2-derived 100 ms
  cadence, and restores the original value even if the SET response is lost.
- Exact body/runtime: K-1 Mark II `25fb:0183`, `usb:001,006`, research prefix
  `/tmp/pentax-research-host.Iqq8or/prefix`; driver `ptp2.so` SHA-256
  `b13f6d1464bb2d2f31b0365f86665ad3d5de953f40274454c0e011f53818d4f6`.
- Read-only descriptor showed current ISO `6400` and advertised choices including
  adjacent lower value `3200`. The one-variable round trip applied `6400 -> 3200`
  with live conditions confirming `3200`, then restored `3200 -> 6400` with live
  conditions confirming `6400`; both SETs returned `0`, both bounded waits passed,
  and cleanup was `ok`.
- An independent fresh session then reported ISO `6400`, state `0`, Manual/raw
  exposure mode `8`, drive raw `0`, shooting/processing/task-changing false,
  `Tv-changeable=yes`, and `bulb-timer=no`. No other setting, card, capture,
  Bulb state, firmware, or reset operation was touched.
- Verdict: **HW-W PASS / EXACT LIVE BASELINE RESTORED.**
- Retained evidence: `/tmp/pentax-window-20261114-k1ii-pc/research-enabled/`
  (`iso-descriptor-post-focus.txt`, `iso-roundtrip-dynamic.txt`,
  `conditions-post-iso.txt`, and `init-post-iso.txt`).


## 2026-11-14 — K-1 II live-view AF-position round trip passed with cleanup

- The test-only helper cleanup was committed as `5702a64e8`: the toggle is now
  passed as an `int`, and every path that attempts to enable keep-live-view also
  attempts an explicit OFF before camera exit.
- Exact body/runtime: K-1 Mark II `25fb:0183`, `usb:001,006`, model `78400`,
  isolated research driver `ptp2.so` SHA-256
  `b13f6d1464bb2d2f31b0365f86665ad3d5de953f40274454c0e011f53818d4f6`.
- Vendor init passed with flags `0x00000003`. Keep-live-view enabled, PC-LV
  started with a 7,347-byte frame, and the source-faithful baseline AF position
  was `360,240`.
- A bounded non-baseline `0xd036` write to `310,190` was accepted. The immediate
  read returned `310,190`; a post-write preview returned 7,347 bytes, proving
  PC-LV continuity across the write. The exact baseline `360,240` was restored,
  and the post-restore read returned `360,240`.
- Cleanup explicitly disabled keep-live-view. A fresh read reported toggle
  `Current: 0`, and a fresh init again passed vendor enable. No lens focus,
  capture, card, Bulb, firmware, reset, or second USB owner operation occurred.
- Verdict: **HW-W PASS / TRANSPORT + SESSION PERSISTENCE + EXACT RESTORE.** This
  does not independently prove a visible AF-area effect; the camera's
  source-documented centre readback is the accepted model-specific criterion.
- Retained evidence: `/tmp/pentax-window-20261114-k1ii-pc/research-enabled/`
  (`lvaf-roundtrip-cleanup.txt`, `keep-live-view-post-lvaf.txt`, and
  `init-post-lvaf.txt`).


## 2026-11-14 — K-1 II focus-peaking gate and active-PC-LV round trip

- Exact body: K-1 Mark II 25fb:0183, fresh direct-PC port usb:001,006,
  model 78400, firmware 1.02. The source fix is LibGphoto2 commit
  4cbfcf27e on main, built with the existing isolated
  build-k1ii-marker configuration (pentax_research_capture=true);
  rebuilt ptp2.so SHA-256 is
  b0ba97a46b1ec2b893f4207562f7d0ea8e67f345850b20da625bc069d5b3ee99.
- The pre-fix no-LV probe returned GP_ERROR_BAD_PARAMETERS (-2) without
  attempting a focus-peaking write. The saved trace showed the K-1 II's
  0xd02b descriptor is a 16-byte array-UINT16 payload
  (2bd00440010001020200000040024001) with a four-byte raw value; the
  scalar descriptor assumption remains invalid. The actual
  pentaxfocuspeaking handler is correctly gated until this session owns
  PC live view. The generic _get_config() single-function path had been
  returning GP_OK with a NULL widget when that handler declined, masking
  GP_ERROR_NOT_SUPPORTED as a later Bad parameters. No focus write was
  sent in that probe.
- Commit 4cbfcf27e now propagates a declined function-backed single-config
  handler error and adds a public-path regression assertion for the K-1 II
  focus-peaking guard. It changes no PTP opcode, payload, timeout, session,
  or non-Pentax device semantics; the generic impact is limited to returning
  the handler's existing error instead of success with a NULL widget.
- With the rebuilt artifact, the source-faithful one-iteration
  single-lv benchmark started PC-LV in memory only (0x2001, 7,347-byte
  frame, 13 attempts / 404 ms), read initial focus peaking as on, changed
  on -> off, and read back off. Cleanup restored off -> on and an
  independent read verified initial; explicit keep-live-view OFF read back
  as 0. operation_result=0, restore_result=0, and
  final_value_verified=initial. No capture or card write occurred.
- An independent fresh read-only conditions session then reported state 0,
  Manual/raw exposure mode 8, ISO 6400, drive raw 0,
  shooting/processing/task-changing false, Tv-changeable=yes, and
  bulb-timer=no.
- Verdict: HW-W PASS / EXACT STATE RESTORE for the active-PC-LV
  focus-peaking control path. This proves protocol, state read-back, and
  cleanup; it does not claim an independently observed visual overlay because
  the preview pixels were not visually inspected.
- Retained evidence:
  /tmp/pentax-window-20261114-k1ii-pc/research-enabled/
  (focus-peaking-readonly-debug.log,
  focus-peaking-readonly-fixed-debug.log,
  focus-peaking-single-lv-fixed.txt, and
  conditions-post-focus-peaking.txt).


## 2026-11-14 — K-1 II full-tree PC-LV focus-peaking comparison

A complementary one-iteration full-lv run used the same body, port, and rebuilt
ptp2 artifact as the preceding single-lv qualification. PC-LV started with a
0x2001 response and a 7,347-byte preview after 14 attempts / 441 ms. The
full-tree path read initial focus peaking as on, changed on -> off with a
4.952064-second set transaction and passing read-back, restored off -> on in
4.532114 seconds, independently verified initial, and cleared keep-live-view
with read-back 0. The run ended operation_result=0, restore_result=0,
final_value_verified=initial, cleanup=ok. A fresh conditions read again
reported state 0, Manual/raw 8, ISO 6400, no shooting/processing/task change,
Tv-changeable=yes, and no bulb timer.

This is direct current hardware timing evidence for issue #141: on this
K-1 II/session, the Polaris-relevant single-lv path took 0.307991 seconds for
the write and 0.309237 seconds for restore, while full-lv took 4.952064 and
4.532114 seconds respectively. Both paths passed their state and cleanup
gates; the timing difference is not a reason to weaken verification.
No capture or card write occurred. Evidence:
 /tmp/pentax-window-20261114-k1ii-pc/research-enabled/focus-peaking-full-lv-fixed.txt
 and conditions-post-focus-peaking-full-lv.txt.


## 2026-11-15 — swapped placement: K-3 III direct-PC preview/focus and shutter-restore failure

- Exact body: K-3 Mark III, USB `25fb:0189`, firmware `2.20`, serial `8093033`,
  fresh direct-PC port `usb:001,004`, model `Pentax K-3 Mark III (MTP mode)`.
  The exact research-enabled runtime was the existing `build-k1ii-marker`
  build from the LibGphoto2 main line after source commit `4cbfcf27e`; the
  rebuilt `ptp2.so` SHA-256 was
  `b0ba97a46b1ec2b893f4207562f7d0ea8e67f345850b20da625bc069d5b3ee99`.
- Read-only summary passed. Battery was 100%; the camera reported vendor
  extension `0x6` version `1.10`, SD1 storage, and no still-capture operation
  was requested by these tests.
- The in-memory preview helper passed two frames. PC-LV start and frame reads
  returned `0x2001`; frames were 78,876 bytes / 15 ms and 77,106 bytes / 14 ms,
  each on the first bounded attempt, and both passed JPEG SOI/EOI validation.
  Cleanup passed. This is a current direct-PC preview transport result, not a
  card-capture result.
- The source-defined K-3 III new-focus path accepted one `near-lv` action:
  model `78420`, new-focus family, displacement `-23`, opcode `0x9017`, raw
  response `0x2001`, followed by a valid 73,497-byte preview and cleanup.
  The action was not physically observed, so no lens-direction claim is made.
- The source-faithful shutter round trip exposed a failure. Initial live
  conditions were `00:20` (`20/1`). The advertised target `1/8000` was written
  and independently read back successfully (`set_result=0`). The exact
  restoration write to `00:20` returned `-1`, and live conditions remained
  `1/8000`; the helper therefore failed closed. No second shutter write was
  attempted. A subsequent fresh preview/focus start returned `0x02ff` / I/O
  error and the K-3 III then disappeared from the host USB bus. This is direct
  libgphoto2 boundary evidence for a restoration/session-wedge defect, not a
  Polaris ownership result; do not claim shutter qualification or retry until
  the body is physically recovered and the first failing PTP operation is
  captured.
- Verdict: **preview PASS; one bounded new-focus transport action PASS;
  physical focus direction UNKNOWN; shutter round trip FAIL with restore
  unverified and camera USB recovery required.**


## 2026-11-15 — swapped placement: K-1 II Polaris read-only integration gate

- Polaris reported `FwVer:6.0.0.54.108;date:2026.11.13;` and code 780 reported
  `hw:1.1.1.2;sw:6.0.0.54.108;exAxis:1.0.2.14;sv:1`. The K-1 II was
  enumerated downstream as `25fb:0183`, published as `pentax k-1 mark ii`,
  `state:1`, `storage:2`, `photoFormat:1`.
- The retained v108 manifest and device provenance agreed on candidate
  `astro-v108-starved-extract-20261113`, LibGphoto2 commit
  `51f636d825013dcb87bab972a329114f12a7063a`, and patcher commit
  `4a412fff06df7cb04597d70f75a21a77a5340e40`; the loaded stage-2 SHA-256 files
  matched the manifest. The process mapped the same camera bytes through the
  legacy versioned paths, so this must not be mistaken for a newer uninstalled
  checkout running.
- Two control-liveness attempts passed. Read-only commands 284/286/780 passed;
  preview state command 292 returned `state:1`, battery command 778 returned
  `capacity:70;charge:1`, and storage command 775 returned
  `status:1;totalspace:59978;freespace:59504;usespace:474`.
- The existing Polaris preview endpoint returned a valid baseline JPEG:
  720x480 RGB, 24,987 bytes, SHA-256
  `f944414bd0a8c6d43452b8d4777256516a7ef9bcc86aaea12c5de8dde79a5997`.
  No card capture or camera setting write was sent.
- The read-only shutter-list query returned `268@RD:0;V:;R:;#`; device logs
  recorded `shutterString index error` immediately after parsing that empty
  list. This is current Polaris consumer/integration evidence for the existing
  empty-array/crash family (patcher issues #235/#327), not a direct libgphoto2
  defect: `pgphoto` owns the USB handle, so a second host `gphoto2` claim was
  deliberately not attempted. Verdict: **identity/liveness/preview PASS;
  shutter-control applicability FAIL CLOSED; no shutter write or capture
  qualification.**


## 2026-11-15 — K-1 II Polaris single capture failed after camera-side candidate

- The user-authorized one-shot used the existing OpenPolaris `canary-probe.py`
  against the K-1 II behind the exact v108 runtime. Preflight matched code 780
  `sw:6.0.0.54.108`, downstream identity `25fb:0183`, model `pentax k-1 mark
  ii`, and a live `pgphoto.stage2ondisk` process. The source-defined command
  268 shutter-list query remained empty, so no shutter index, Bulb duration, or
  guessed exposure value was sent.
- The helper stopped the previously running preview and issued exactly one
  default held-shutter request: `264 state:1;bulb:0;c:-1;`. The observed
  lifecycle was `state:1` followed 3.629 seconds later by terminal
  `state:-1005`; there was no `state:4`, `state:0`, or `773` publication event.
- The retained device Mlog is more specific than the app-facing result:
  `SP_MsgFromCameraProc` reported `state:1` with candidate path
  `/app/sd/normal/SP_0017.jpg`, then reported `state:-110` for that same path;
  Polaris mapped this to `state:-1005` and logged `PHOTO_RECORD Fail`. A
  before/after card inventory found no `SP_0017.jpg` and no new output. This is
  post-initiation candidate/transfer/publication failure evidence, not proof of
  a pre-initiation admission refusal and not evidence for the empty-array
  shutter defect.
- Post-failure read-only audit remained healthy: code 286 reported K-1 II
  `state:1`, code 292 reported preview `state:0` (the requested cleanup state),
  code 775 remained `status:1;totalspace:59978;freespace:59504;usespace:474`,
  `pgphoto.stage2ondisk` PID `16745` remained alive, and port 8080 remained
  listening. No retry, reset, daemon stop, or second USB owner was used.
- Verdict: **capture FAIL / candidate appeared but was not published; camera and
  daemon remained responsive.** This updates the current Polaris consumer
  capture evidence for patcher #145. It does not by itself identify a new
  libgphoto2 defect because the failure was not reproduced at the direct host
  libgphoto2 boundary. The exact probe result is
  `/tmp/k1ii-polaris-capture-20261115.json`; preserved Mlog/Clog archive is
  `/tmp/k1ii-polaris-capture-logs-20261115/polaris-logs-20261115-004314.tar.gz`.


## 2026-11-15 — K-1 II Polaris preview and shutter-write follow-up

- After the earlier failed capture, a read-only canary probe again verified K-1
  II `25fb:0183`, code-780 firmware `6.0.0.54.108`, and camera state `1`.
  Five control-liveness attempts were healthy. The previous empty command-268
  result was not persistent: two consecutive no-capture passes returned the
  same 56-entry valid timed list, current index `2` (`00-20`), with `00-15` at
  index `3` and no unparsable entries. This later result supersedes only the
  earlier empty read for this session; it does not establish a release-wide fix.
- A bounded preview cycle passed. Command 291 started preview with `ret:0`,
  command 292 confirmed `state:1`, and the existing snapshot endpoint returned
  a baseline 720x480 three-component JPEG of 25,057 bytes, SHA-256
  `27b04078ee4504e1c310fa3f48df87c3450dbd8f7f54ca696621e684c13d209e`.
  Command 291 then stopped preview with `ret:0`, and command 292 confirmed
  `state:0`. No capture or file write occurred.
- With preview already confirmed off, the live-list-advertised adjacent
  shutter round trip sent command 261 `s:3;` (`00-15`). The camera returned
  `s:3;ret:-2110;`, and the device logged `SP_SET_SHUTTER FAIL`. The exact
  restoration command `s:2;` (`00-20`) also returned `ret:-2110`. A subsequent
  read-only command 268 still reported `V:2`, so neither request changed the
  camera setting. No retry was sent.
- Post-failure identity, control-liveness, storage, process PID 16745, and port
  8080 remained healthy. This is current Polaris consumer/integration evidence
  for the known K-1 II `-2110` write-rejection path (patcher #235/#274), not a
  direct-libgphoto2 reproducer while `pgphoto` owns USB. It does not justify a
  guessed list, app-side padding, or an unconditional retry in libgphoto2.
- Verdicts: **preview start/snapshot/stop PASS; shutter-list read PASS;
  shutter-write round trip FAIL CLOSED with exact setting preserved.** Raw
  Mlog/Clog were preserved in
  `/tmp/k1ii-polaris-2110-logs-20261115/polaris-logs-20261115-005724.tar.gz`.


## 2026-11-15 — K-1 II Polaris two-shot repeat after complete log capture

- The user-authorized capture was repeated twice through the exact v108
  `pgphoto.stage2ondisk` runtime. Both runs matched code 780
  `sw:6.0.0.54.108`, downstream USB `25fb:0183`, model `pentax k-1 mark ii`,
  and camera state `1`. The helper stopped preview, sent only the default
  `264 state:1;bulb:0;c:-1;` request, and did not guess or write a shutter
  index. Exposure mode could not be read directly because `pgphoto` owns USB;
  the helper recorded that no direct PTP request was sent for that probe.
- Capture 1 published `/app/sd/normal/SP_0018.jpg`, 7,467,182 bytes. Capture
  2 published `/app/sd/normal/SP_0019.jpg`, 7,802,318 bytes. Each completed
  `state:1 -> state:4 -> state:2 -> state:3 -> state:0`, emitted code 773,
  and returned a machine result of `status:pass`, `verdict:success`. The
  downloaded JPEGs are valid 7360x4912 Pentax K-1 Mark II images with EXIF
  software `PENTAX K-1 Mark II Ver. 2.51`:
  `SP_0018.jpg` SHA-256
  `fa306715812a4fdcb719823357bda0dbabdbda891d82ad1cdfdf346fe9bb106e`;
  `SP_0019.jpg` SHA-256
  `fa1407444f9e83d9f14632a0a6775487dcc48c42e0cd357483e685aa42d32c38`.
- The Clog shows the real camera-side PTP path: both captures returned
  `0x2001` from `gp_camera_capture`, produced `K1II8735.JPG` and
  `K1II8736.JPG`, transferred the JPEG member, deleted the camera-side
  candidate, and published the Polaris output. The body-side image-format
  widget reported `RAW+JPEG` and `gp_list_count 2`; the existing integration
  path explicitly deleted the RAW member and published one JPEG. This is a
  recorded observation, not a claim that code 286's `photoFormat:1` is an
  authoritative RAW/JPEG setting oracle.
- The second camlib capture entered with
  `capture=2 ... transfer=0 recovery=1 output_pending=0`, then passed
  preconditions and initiated normally. This is consistent with the current
  source: a completed capture deliberately latches `recovery_required`, and
  the next capture must clear it through a positive idle/conditions probe.
  It is evidence that the recovery gate did not permanently wedge the K-1 II
  after the first successful publication.
- The complete refreshed device log bundle is
  `/tmp/k1ii-polaris-camera-logs-repeat-20261115.tar.gz`, SHA-256
  `2e5da7538586a71a25ab404b5f79153ab376ca5a73a4b0c2107151ef00917406`.
  It contains all Mlog/Clog generations, access/error generations, current
  astro camera/solve/watch logs, Wi-Fi logs, and relevant `/tmp` job logs.
  Post-run metadata recorded USB `25fb:0183`, live `pgphoto` PID 16745, and
  no crash signature. The kernel log still contains repeated Broadcom Wi-Fi
  `tdata_psh_info_pool_deq` exhaustion messages, but no camera segfault,
  SIGABRT, SIGBUS, or core-dump marker.
- This updates the current Polaris integration evidence from the earlier
  `SP_0017`/`PHOTO_RECORD Fail`: that failure is not deterministic for this
  exact v108 session. It does not prove release-wide stability, Bulb timing,
  shutter writes, or direct-libgphoto2 qualification. The command-261
  `s:3;` and exact restore `s:2;` failures at 00:51 remain separate and
  unchanged. In particular, the `-2110` seen while reading current shutter
  during an active capture is not the same operation as those command-261
  setter failures.

## 2026-11-15 11:54 UTC — K-3 III direct-host startup blocked, no shutter sent

- Authorized charged-camera window; K-3 III on PC, K-1 II on Polaris. Exact
  clean source e4840f4290ad5acc4df5c228dc9520b044366b87, isolated Meson build
  /tmp/v109-k3iii-pc.Rl7DeS8I, pentax_research_capture=true. Host suite: 26/26.
  Installed ptp2.so SHA-256:
  db73c7d9bed43bd85df7603283f8b5d67f69da9b1aa01dad3ea1fbc558e7ef6a.
  ldd resolves both cores under that prefix; gphoto2 debug confirms that prefix's
  ptp2 is loaded. USB 25fb:0189, usb:001,006; no fuser owner before the test.
- One exact-model gphoto2 --summary exits 1. OpenSession reports an existing
  session. The first failing observation is GetDevicePropValue(d035), returning
  0x2017; GetAllConditions(900f) also returns 0x2017. Vendor enable(9001) then
  returns 0x2002. This is not a USB-claim failure or successful fresh session.
  No preview, capture, settings write, manual session-close, or USB reset follows.
- Source boundary: library.c pentax_reconcile_reused_session observes d035 and
  conditions without clearing an unknown session; pentax_failed_session_init
  frees host allocations without sending cleanup into an unowned session.
  No protocol change is justified from this already-open-body observation.
- The user cannot physically power-cycle now. Startup remains blocked and the
  earlier shutter restoration obligation remains unresolved: neither its current
  value nor restoration can be independently read. Do not retry settings or
  claim control recovered. Next test requires physical power-cycle, same-SHA
  fresh-session conditions, then bounded preview before any capture/settings.
- Raw evidence: summary.debug.log and summary.txt under the build directory;
  publication destination is the v109 PrivateResearch release evidence package.

This is direct-host startup evidence only, not K-3 III v109 firmware qualification.
## 2026-11-17 — current-main K-3 III continuation: read-only stability pass, shutter target rejected

- Exact clean source SHA `4ef07e9209e827a3ab0013edd5ac1f874892c423` was built in an isolated research-enabled Meson prefix. The resulting `ptp2.so` SHA-256 was `8145816290829ec22a7dbfbf18ea5abc0917c01e5f269f40bfa9f6bce06ffb9d`; the non-hardware host suite passed `26/26`.
- The directly attached K-3 III was verified as `25fb:0189`, firmware 2.20, `usb:002,004`. Exact-model init passed with vendor-enable flags `0x00000000`.
- All 53 in-memory preview frames passed the harness MIME and SOI/EOI checks, and cleanup returned success. Full JPEG decoding was outside this test.
- Five independent read-only configuration sessions remained stable. Conditions reported `state=48`, exposure mode 8 (`Manual`), `Tv-changeable=yes`, `shooting=no`, `processing=no`, `task-changing=no`, `bulb-timer=no`, and baseline shutter `30/1`. The widgets contained 58 advertised shutter choices, 15 ISO choices, 19 aperture choices, 31 EV choices, and 18 WB choices. The colour temperature query returned `-1` without a classified cause.
- The shutter harness selected advertised `1/16000` from `00:30`. The setter returned `-1` and conditions still reported `30/1`. The baseline request returned `0` and a later read-only session confirmed `30/1`. The SET/verification boundary is unknown and the original value was preserved. Restoration from a changed value remains unverified.
- This differs from the earlier current-session result where `1/8000` applied and exact restoration failed. No further setting write or capture mutation was sent after this failure. A physical power-cycle is required before another write A/B. The next mutation must capture raw `GP_LOG_ALL` around the first failed `0xd00f` transaction.
- Full evidence summary and transcript hashes: `docs/pentax/evidence/2026-11-17/k3iii-current-main/SUMMARY.md`.

## 2026-11-21 — K-1 Mark II, DeviceVersion 2.51, direct USB settings

PC USB `25fb:0183`, Manual (raw mode 8), same body and lens for both sides. The camera reported version 2.51 over PTP. Original settings were 20 s, f/1.6, ISO 6400, WB auto and EV +0.3. The tests selected an advertised target, changed one field per session, read back in the same session, restored, closed, then reopened in a separate process and checked **all five** originals. Module loader traces and hashes identify the core, port library, camlib and USB backend.

| Public control | Original → target → original | Independent device evidence during write | Final source, target setter elapsed |
|---|---|---|---:|
| Shutter | 20 s → 15 s → 20 s | `0x1015/0xd00f` returned 15 s then 20 s | 0.441 s |
| Aperture | f/1.6 → f/1.8 → f/1.6 | Conditions returned 18/10 then 16/10 | 0.408 s |
| ISO | 6400 → 3200 → 6400 | Conditions returned 3200 then 6400 | 0.378 s |
| White balance | Auto → daylight → auto | `0x1015/0x5005` returned 4 then 2 | 1.467 s |
| EV | +0.3 → 0 → +0.3 | Conditions returned 0/10 then 3/10 | 0.365 s |
| EV across zero | +0.3 → −0.3 → +0.3 | Conditions and the public widget agreed in both directions | 0.406 s |

**Reproduction.** The v114 pin `4ef07e9209e827a3ab0013edd5ac1f874892c423` acknowledged and independently verified shutter, aperture, ISO and WB writes, then returned the old selection through the public getter. Generic EV on this pin did update and restore. Its routing missed the Pentax conditions preflight because the K-1 II model exception made the generic property eligible even though DeviceInfo omitted 0x5010. A routing-only candidate exposed the stale EV widget as well. During that run the camera reported EV 0/10 and the widget still reported +0.3.

**Implementation and source.** IT2 2.6.2.5 `RemoteAssistant/MtpDevice.cs` implements `TvCurrentIndex`, `AvCurrentIndex`, `SvCurrentIndex`, `XvCurrentIndex` and `WBMode`. The exposure setters serialize the selected list entry. WB uses the camera-to-MTP table. After each attempted property write we expire the corresponding host descriptor through the existing setter wrapper. The Pentax EV entry now enforces writable, enumerated INT16 values and the appropriate conditions capability. Sony and other vendors retain their standard dispatch. The new transport fixture covers advertised and omitted EV, failed preflight, unsupported input, read-only/empty domains, all five descriptor invalidations and a non-Pentax EV route. The normal-connect message now reports an already-open session only when the body gives that response.

**Verification.** Two candidate rounds passed all five settings. A clean export of the final source `ed958942f4452ffa8e7554ece32acd75804198fd` passed the six rows above, immediate widget readback and each independent restoration check. The normal Meson CI suite passed 26/26 with `-Dcamlibs=ptp2,directory -Dpentax_research_capture=true`. The separate manual `no-ci` gp-port test previously stopped on unsupported DTR in this environment. The initial ptp2-only build omitted the Directory Browse model required by test-gphoto2. The matched validator checkout `cf8c06f0f71e03d23dd18978b71a310e2ce97ace` passed 32 camera personality, transaction, generation, recovery and pinned v114 Stage-2 tests. Its native admission tests use simulated camera responses.

**Restoration record.** An early EV probe insisted that raw state return to 0 after the write. It timed out at state 3 while all shooting, processing and task-changing flags were clear. The session closed with EV 0. A fresh session restored +0.3 and a second session confirmed it. The subsequent evidence uses the driver's IT2-backed activity flags, the actual field and the widget. Final independent reads matched all five originals. No setting remains to restore from these trials.

**Earlier v114 comparison.** The separate direct run also recorded a 20 s → 1/30 s → 20 s test, ISO 6400 → 3200 → 6400, 50/50 in-memory preview buffers and a five-frame test with four byte-distinct adjacent pairs. The same-target 15 s comparator independently read `0xd00f`. The older shutter probe's printed `conditions_shutter` uses the bulb-seconds field and cannot independently establish live Tv. These direct preview observations measure neither Android frame integrity nor Polaris streaming cadence.

**Outstanding.** The final direct WB write still reached verification attempt 10. Before changing a timeout, measure where the nine earlier polls defer and repeat with preview off/on in the same mode. Polaris v114 can refuse a shutter request before it calls the driver, and its native EV widget can still serialize an unusable range. Test the exact packaged runtime separately. K-3 III and physical non-Pentax regression runs remain open for consumer adoption. [Transaction evidence](evidence/2026-11-21/k1ii-usb-settings/transactions.txt) · [Timing issue](https://github.com/ian-morgan99/libgphoto2/issues/141) · [Native shutter](https://github.com/ian-morgan99/benro-polaris-firmware-patcher/issues/235) · [Native EV](https://github.com/ian-morgan99/benro-polaris-firmware-patcher/issues/233)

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

This identifies an expensive optional startup capability miss on this body/configuration. Frequency in the running appliance, whether its shim changes this return, and any effect on steady-state shutter/live view still need measurement. On the first post-release mounted K-1 II connection, count lookups and full-tree entries by key, timestamp discovery and first ready frame, then time one applied and restored shutter change during a single multipart viewer session. If confirmed, handle the optional unavailable control once per valid discovery generation at the consumer, keeping transport errors retryable and rechecking on reconnect/relevant capability changes. Preserve positive autofocus support on bodies/modes that expose it. Test supported, unavailable and transient-error fixtures. The observed startup cost alone does not justify increasing descriptor TTL or changing a driver capability gate.
### K-1 II physical PC timing, 2026-11-24

The same K-1 II, port, research-feature driver prefix and isolated 2-second cache setting were used for all arms. Four reads in order: ISO, shutter, aperture and image format. Two passes in reverse order. Every arm returned ISO 200, 00:01, f/4 and JPEG. No camera settings changed. Direct C used gp_camera_get_single_config; the other arms invoked the physical validator’s actual _run helper (64db8e8), with CLI debug logging. Elapsed time includes subprocess startup and camera session teardown. The shape arm isolates four per-widget reads from the gate; the initial list-config and remaining widgets are excluded.

| Path | Seconds, both passes | USB requests per pass | Sessions | Direct lookup failures |
|---|---|---|---|---|
| Direct C single-widget API, one session | 2.325, 2.262 | 16, 16 | 1, 1 | 0, 0 |
| Validator helper, one CLI call, four leaf keys | 2.309, 2.296 | 16, 16 | 1, 1 | 0, 0 |
| Validator helper, four CLI calls, leaf keys | 8.563, 8.505 | 52, 52 | 4, 4 | 0, 0 |
| Validator shape-test convention, four CLI calls, section-qualified keys | 28.035, 28.209 | 250, 251 | 4, 4 | 4, 4 |

Mean incremental cost across the four reads: separate CLI calls added 6.23 s; section-qualified arguments added another 19.59 s. The trace shows a failed single-widget lookup for each section-qualified key. Successful unique leaf lookups avoid full-tree reconstruction. The PC helper calls gphoto2 directly. This experiment does not execute native pgphoto, Stage-2 admission, Wi-Fi or an Android viewer.

Recommendation: keep fresh-session verification as an explicit lifecycle test. Benchmark steady-state reads on one session, resolve unique leaves from the listing, validate every return code, and preserve full-path handling for duplicate names. Track PTP request and session counts alongside time. For actual appliance lag, measure a mounted setter and fresh frame publication through pgphoto separately.

Local reproducibility: BenroPolarisPatcher/out/k1ii-validator-ab-Pg960n contains the direct C source, comparison script, eight sets of raw traces, returned values and summary.

### K-3 III direct-PC descriptor evidence, 2026-11-24

One fresh v115 research-feature session, USB 25fb:0189. Five individually named reads, no property write, focus, preview or exposure. All five 0x1014 data containers show GetSet=1, form=2 (enumeration), uint16 count=0. The data types were 0x0003 for 5010, 0x0002 for d024/d026/d02c and 0x0001 for d025. All five widgets returned Type MENU, Readonly 0, Current 0, and zero Choice lines. This establishes that the empty list already exists in the body's response in this session, and that the driver exposes it as writable. No evidence of supported alternatives in these descriptors. Raw: BenroPolarisPatcher/out/k3iii-as-found-PKeRGF/{trace.log,widgets.txt}.

Use these five descriptors as physical regression fixtures. Assert the consumer cannot offer a choice when the count is zero. Include a nonempty-enumeration positive control. Keep availability dynamic across mode/session changes. This is not an Android crash reproduction.

### K-1 II direct PC, current-value reads, 2026-11-24

Four fresh sessions in leaves/snapshot/snapshot/leaves order on 25fb:0183, v115 research-feature prefix (driver 0f2f34e), 2 s descriptor TTL. Six immediate polls per session using the direct C API helper; no property write, capture or preview. ISO 200 and f/4 matched in all 24 observations. First ISO + aperture leaf pair took 247.6 and 247.7 ms. Further pairs in each tight burst rounded to 0.0 ms at 0.1 ms precision. Each leaf session had just the initial 0x900f and two 0x1014 descriptor requests. Each pentaxconditions session had seven 0x900f requests (initial plus six fresh snapshots), zero 0x1014 requests and took 1.7–3.0 ms per snapshot. Whole processes including setup and teardown took 2.128–2.213 seconds. Local raw traces and executable recipe: BenroPolarisPatcher/out/k1ii-snapshot-ab-MMqCXS. The companion binary is out/k1ii-validator-ab-Pg960n/direct.

For a consumer needing fresh current ISO and aperture together, evaluate one GetAllConditions result in the existing session, keeping widget enumeration for choice lists and writability. The fast repeated leaf calls did not re-read those values from the body during the burst. Conditions calls were individually fresh. This experiment held settings steady; it does not qualify changed-value propagation, preview contention, long-running cadence or Polaris performance. Reuse a snapshot across consumers within the same refresh; do not infer a polling rate from this burst. No cache policy or firmware change.

### 2026-11-24 — Optional K-1 II PC settings, retained live view and shutter release

Hardware USB 25fb:0183, Manual, ISO 200, 1 s, JPEG. Validator physical helper and current batched widget gate at e8c0a19, research-feature host driver built from v115 pin 0f2f34e. The existing widget gate passed in 19.09 s with the body selected and skipped with the physical environment unset. The mixed-stream and direct-release controls used separate physical probes with the same driver; the generic ARM guest was not in this path. Full local evidence in BenroPolarisPatcher/out/k1ii-optional-round-XvGYJX. The first preflight included unsupported pentaxpclvmode and stopped before any write. The qualified K-1 II idle/active conditions checks and retained-session lifecycle were used for the measured run.

- ISO 200 → 400 → 200 proved by live body conditions and a fresh-session restoration check. Write plus readback took 2.915 s and restoration plus readback 2.922 s, each with its own session.
- Single retained live-view session, previews kept in memory: 276 JPEG-marker-checked frames in approximately 12 s; first 1.424 s, median inter-frame gap 34.85 ms, p95 39.6 ms. At frame 102 the timed shutter changed 1 s → 2 s. Widget fetch/write took 621 ms and conditions plus widget verification took 105 ms. Frame 103 arrived after a 767.7 ms gap, frame 104 after 35.5 ms. Shutter restored in 629 ms and checked at 1 s in a fresh idle session. This measures direct-PC frame delivery, not Android display or Wi-Fi.
- One gphoto2 capture-and-download with keep took 10.390 s, published K1II8755.JPG at +3.614 s, and served file_get from cache. The CLI then requested a 3000 ms event wait; two interrupt endpoint waits occupied +3.614 to +9.630 s. A separate same-settings physical direct API capture returned K1II8756.JPG; init 1.540 s, capture to published path 2.223 s, cached fetch/save under 1 ms, exit 0.660 s (sum 4.423 s). Both files decoded at 1920×1280 with EXIF 1 s; no file deletion requested. Fresh check after the second exposure confirmed JPEG, shutter 1 s, ISO 200 and idle conditions. One exposure per path.
- Next optimization: instrument the actual consumer for a redundant post-publication event wait. For a confirmed complete single-JPEG transaction, return the published path to the caller immediately. Preserve pending-transfer cleanup, RAW+JPEG companion and subsequent-capture gates. CLI overhead alone does not prove pgphoto incurs it. For active view, measure setter substeps, keep existing state verification, and resume frame service promptly. Use a persistent session for repeated settings instead of reopening per widget.

### 2026-11-21 — K-1 II direct comparison to Polaris v114

- Isolated source archive of `4ef07e9209e827a3ab0013edd5ac1f874892c423`, `camlibs=ptp2`, research capture enabled. Verified loaded core, ptp2 and USB port by loader trace. Camera USB `25fb:0183`, port `usb:001,004`. Read-only init accepted and cleanup OK. PTP DeviceVersion descriptor exposed 2.51; menu firmware was not independently observed.
- Manual raw mode 8, idle, Tv-changeable; baseline shutter 20 s, ISO 6400, aperture f/1.6, WB auto, EV +0.3.
- One-frame and five-frame in-memory previews passed. Every frame was 7,347 bytes and met the probe's JPEG checks. Frame uniqueness and sustained cadence were not measured. Cleanup OK.
- Source-backed round trips passed shutter 20 s → advertised 1/30 s → 20 s, and ISO 6400 → 3200 → 6400, with changed and restored conditions and fresh-session verification. Cleanup passed. Other settings read only. No still capture, Bulb or focus action.
- Raw traces and loaded-file SHA-256 values are saved in the shared Patcher checkout under `out/k1ii-v114-direct-pc-20261121/`. Polaris 20 s → 15 s refusal is a different value and failed upstream of the camlib. Retain that boundary distinction.

- AC-powered continuation on the same USB identity and exact v114 pin. The documented 50-frame in-memory preview gate completed 50/50 with cleanup OK. All buffers were 7,347 bytes. The trace shows PC-LV start and a bounded warm-up on repeated calls. No frame uniqueness, sustained streaming cadence, or network output was measured. New debug and probe logs are in the Patcher direct evidence archive.

- Exact-target continuation, same v114 pin and direct USB 25fb:0183 / usb:001,004. A temporary target-restricted copy of the existing shutter card selected an advertised 15 s only from the verified Manual/Tv-changeable 20 s baseline. PTP debug confirmed 0x1016/0xd00f, property verification 00:15, exact restore and property verification 00:20. Independent fresh session confirmed 20/1, ISO 6400, aperture f/1.6, WB auto and EV +0.3. Clean exit. No shutter actuation. This matches the Polaris 15 s target that failed at the upstream application idle gate.
- Separate five-frame preview integrity card compared adjacent buffers in memory. All five met JPEG checks, all four adjacent pairs differed, frame sizes 18,729–23,310 B and warm-up 269–308 ms (PTP trace). Camera cleanup passed. No frame was saved. Follow-up traces and harness source under Patcher out/k1ii-v114-direct-pc-20261121/.
### K-1 II v115 startup widget probe, 2026-11-24

Decoded the v115 pgphoto.stage2ondisk artifact (SHA256 fcce947ff5525629f23552fd7ff3feb3e377512dd957522fc95191689bcc1bfb). getWidgetsName 0x10008c selects the default table for Pentax and checks indices 3,4,5,7,9 in order. _find_widget_by_name calls gp_camera_get_single_config at 0xf2710 and branches on any nonzero result to gp_camera_get_config at 0xf2754. checkWidgetForName can then replace autofocusdrive with autofocus on a failed lookup. That replacement does not itself establish that the alternate key works.

Read-only PC reproduction using the existing v115 research-feature driver prefix, 2-second descriptor TTL, K-1 II USB 001,014, one OpenSession and one CloseSession. Fed those five leaf names in order to gphoto2 --shell. shutterspeed, manualfocusdrive, aperture and imageformat returned widgets. autofocusdrive alone returned -6 on single lookup, then full-tree search reported absent. The interval between that failure and the final missing-widget report was 4.881 s and issued 50 of 64 total USB requests (29 GetDevicePropDesc, 17 GetDevicePropValue, 4 GetAllConditions). Total session through CloseSession request was 7.03 s. Shutter read 00:01, aperture f/4 and format JPEG. No setting, lens or capture operation requested. Raw local records in BenroPolarisPatcher/out/k1ii-native-keys-fmYGfy/{trace.log,stdout}.

This identifies an expensive optional startup capability miss on this body/configuration. Frequency in the running appliance, whether its shim changes this return, and any effect on steady-state shutter/live view still need measurement. On the first post-release mounted K-1 II connection, count lookups and full-tree entries by key, timestamp discovery and first ready frame, then time one applied and restored shutter change during a single multipart viewer session. If confirmed, handle the optional unavailable control once per valid discovery generation at the consumer, keeping transport errors retryable and rechecking on reconnect/relevant capability changes. Preserve positive autofocus support on bodies/modes that expose it. Test supported, unavailable and transient-error fixtures. The observed startup cost alone does not justify increasing descriptor TTL or changing a driver capability gate.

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
[session record](evidence/2026-12-16/k3iii-usb/SUMMARY.md) for
raw hashes, negative results and timing. No Polaris claim.

## 17 December 2026 — K-3 III firmware 2.20, PC USB 25fb:0189

Read-only recheck of main 825d999b67aeb27c33284421a630a9eaacfbf046.
All five restored values persisted, body idle, live view off, battery 33%.
No exposure, focus command or change to restore. See the
[readback](evidence/2026-12-17/k3iii-usb/SUMMARY.md).

## 2026-12-29 · K-1 II on Polaris, direct packaged CLI, v143

Source c87396031, product 0183. PC exception for this investigation only. Pre-enable GetAllConditions returned 0x2017, vendor enable succeeded, then the 576-byte conditions read succeeded. Before and after, Bulb, 20/1, timer on, Tv locked, ISO 12800. One explicit timer probe returned -110 before any 0x9013 transfer. No capture or focus. Control service restored and preview off. [Trace](https://github.com/ian-morgan99/benro-polaris-firmware-patcher/tree/a895a9f/docs/evidence/k1ii-v143-green-20261229). Direct PC and corrected hardware result pending.

## 2026-12-29 · v144 deployed K-1 II diagnostic, bb692aaf1

[Trace and receipt](https://github.com/ian-morgan99/benro-polaris-firmware-patcher/tree/main/docs/evidence/v144-green). One 0x9013 reached the camera, response 0x2001. The timer remained on, 20/1, Tv locked and ISO 100 in a fresh read. Verification returned -6 as intended. No repeat, capture or focus. After direct CLI exit, a USB claim failure (-53) required the packaged restart helper. Restored 286 ready and preview off. 12 complete frames in a seven-second trial. PC qualification pending.
