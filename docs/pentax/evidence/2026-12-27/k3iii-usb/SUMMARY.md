# K-3 III 2.20 direct USB, 27 December 2026 UTC

PC 25fb:0189 usb:001,004, Pentax K-3 Mark III (MTP mode), Manual, natural Custom Image. Host driver 34e1bb90f953e1fcc7ee07192103efa8c12c165d (v141 source) then local changes committed as 9243c10e43ef7948ad4c5d6902784de2f10075e0. [Measurements](checks.txt). Private logs and media remain under patcher out/k3-pc-20261227. No restore outstanding.

## Two reproduced failures

1. The 0xd015 descriptor returned the following payload, in hex.

       15 d0 02 00 01 00 14 02 0f 00 32 2f 2b 28 25 21 1e 1b 17 14 11 0d 0a 07 03

   Current 20 means 2.0. First choice 50 means 5.0. Two independent sessions displayed 13.1 and 5.9 instead. In camlibs/ptp2/config.c the bracket-step getter freed the descriptor before iterating its choices. The fix copies the labels first, skips zero entries and frees the descriptor on both paths. The built-driver replay failed on the old code and now matches all 15 entries. Physical reads returned 5.0 first, current 2.0.
2. Patcher #387 reproduced in the generic Other section. The body returned GetSet=1, enumeration count 0 for d024, d025, d026 and d02c. The named property guard did not protect raw widgets. First attempt passed a synthetic Pentax extension ID but still failed physically. DeviceInfo advertises Microsoft MTP 0x00000006. The corrected fixture uses this ID. The fix checks the established Pentax model and active vendor session. Empty descriptors for those four K-3 III properties now present readable text and reject even a forced raw write. No raw writes were sent to the camera.

IT2 2.6.2.5 RemoteAssistant/MtpDevice.cs 547–557, 1678–1684, 2386–2411 and 4747–4758 gate the model, index the byte list, omit zero and refresh after step changes. MainWindow.cs 2031–2033 binds that list. MtpDevice.cs 1427–1557 implements the four CI properties separately. Read-only raw fallback is our safety decision. The exposure controls follow IMAGE_TRANSMITTER_SETTING_PATH.md. WB uses MtpDevice.cs 1186/1230 and capture uses 3667–3715. No opcode or transfer policy changed.

## Checks

- Meson host build with camlibs ptp2,pentax,directory and pentax_research_capture=true. Confirmed loader paths under host/lib with LD_DEBUG=libs. The first unrestricted run included manual no-ci test-gp-port, which failed reading DTR on an unsupported port. Standard meson test --no-suite no-ci passed 37/37 including the actual ptp2 fixture. Generic PTP2 getter and setter changed only for the four empty enums on the supported active colour K-3 III. Same-code Canon fixture preserved the generic menu. No non-Pentax hardware or K-1 II retest.
- Validator 067f257d17ac8ff3db2aee1f9d05d6a511778bed tests/test_pentax_ptp_pc_transport.py with POLARIS_PENTAX_CAMERA=k3iii, POLARIS_PENTAX_DRIVER_PREFIX pointing at host. Selected k3iii and (autodetect or widget_shape or iso_write or aperture_write). Initial 3 pass and one expected failure became 4 passes. No focus drive, format change or Bulb test.
- Manual round trips used advertised values, fresh sessions, idle checks and restoration in finally. Shutter, ISO, aperture and EV matched conditions. WB matched fresh widget readback. The intermediate bracket fix also passed pentax-safe-shutter-roundtrip at 1/16000. All 94 entries checked again after capture. PC live view off. Idle area telemetry varied between 720×480 and 1080×720 across sessions. All actual JPEGs decoded at 1080×720.
- One gphoto2 --capture-image-and-download --keep, autofocus off, internal RAM, single RAW, 1.6 s, f/2.8, ISO 100. LibRaw opened and unpacked 29,387,945 bytes, sensor 6304×4224. No explicit deletion. Operation state changed from 0 to 48, shooting/processing/task-changing stayed clear on subsequent checks. Five previews after capture passed. No second shutter.
- Existing v141 ARM loader replay passed 265 relocations with zero unresolved. It uses the previous driver. The new code is PC-tested only. Next package through the normal release gates, rerun camera matrix and test Benro Connect on device. The two defects do not establish the cause of the iOS crash or USB detection failures.
