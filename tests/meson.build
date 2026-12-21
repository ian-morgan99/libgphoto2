gp_test_env = gp_port_test_env + [
  'CAMLIBS=@0@'.format(':'.join(camlib_paths)),
]

test('test-pentax-shutter-readback', executable(
  'test-pentax-shutter-readback',
  'test-pentax-shutter-readback.c',
  '../examples/autodetect.c',
  '../examples/context.c',
  dependencies: libgphoto2_dep,
))

# pentax_report_storage_info() (#405) calls ptp_getstorageids/ptp_getstorageinfo,
# which live in camlibs/ptp2/ptp.c. Every target below compiles pentax-utils.c
# without ptp.c, so they need the inert link stubs or the whole host build fails
# at link. See tests/ptp-storage-stubs.c for why they report no storages.
ptp_storage_stubs_source = files('ptp-storage-stubs.c')

test_ability_collisions = executable(
  'test-ability-pid-collisions',
  'test-ability-pid-collisions.c',
  dependencies: libgphoto2_dep,
)
test('test-ability-pid-collisions', test_ability_collisions, env: gp_test_env)

ptp_context_test = executable(
  'test-ptp-context',
  'test-ptp-context.c',
  '../camlibs/ptp2/ptp-context.c',
  include_directories: include_directories('..', '../camlibs/ptp2'),
  dependencies: [libgphoto2_dep, dependency('threads')],
)

test('test-ptp-context', ptp_context_test)

# Generic PTP/MTP object-parent regression: both the ordinary PTP root and
# the MTP storage-root sentinel terminate folder reconstruction.  This must
# remain independent of Pentax model and capture tests.
test_ptp_folder_root_exe = executable(
  'test-ptp-folder-root',
  'test-ptp-folder-root.c',
  include_directories: include_directories('..', '../camlibs/ptp2'),
  dependencies: libgphoto2_dep,
)

test('test-ptp-folder-root', test_ptp_folder_root_exe)

# Compile the unchanged production cleanup body with mocked transport; never
# open a camera or add a test entry point to the installed camlib ABI.
camera_exit_source = custom_target(
  'test-camera-exit-source',
  input: '../camlibs/ptp2/library.c',
  output: 'test-camera-exit.inc',
  command: [python, files('extract-camera-exit.py'), '@INPUT@', '@OUTPUT@'],
)
test_pentax_camera_exit = executable(
  'test-pentax-camera-exit',
  'test-pentax-camera-exit.c', camera_exit_source,
  include_directories: include_directories('..', '../camlibs/ptp2'),
  dependencies: libgphoto2_dep,
)
test('test-pentax-camera-exit', test_pentax_camera_exit)

# translate_ptp_result decides what every PTP failure looks like to a client.
# Run the extracted production body so a code that used to be reported as a
# generic GP_ERROR cannot silently regress.
ptp_result_mapping_source = custom_target(
  'test-ptp-result-mapping-source',
  input: '../camlibs/ptp2/library.c',
  output: 'test-ptp-result-mapping.inc',
  command: [python, files('extract-ptp-result-mapping.py'), '@INPUT@', '@OUTPUT@'],
)
test_ptp_result_mapping = executable(
  'test-ptp-result-mapping',
  'test-ptp-result-mapping.c', ptp_result_mapping_source,
  include_directories: include_directories('..', '../camlibs/ptp2'),
  dependencies: libgphoto2_dep,
)
test('test-ptp-result-mapping', test_ptp_result_mapping)

pentax_session_source = custom_target(
  'test-pentax-session-source',
  input: '../camlibs/ptp2/library.c',
  output: 'test-pentax-session.inc',
  command: [python, files('extract-pentax-session.py'), '@INPUT@', '@OUTPUT@'],
  depend_files: files('extract-camera-exit.py'),
)
test_pentax_session = executable(
  'test-pentax-session',
  'test-pentax-session.c', pentax_session_source,
  '../camlibs/ptp2/pentax-utils.c', ptp_storage_stubs_source,
  include_directories: include_directories('..', '../camlibs/ptp2'),
  dependencies: libgphoto2_dep,
)
test('test-pentax-session', test_pentax_session)

# Issue #140: the held-Bulb action's cancellation and stop-edge state machine, run
# against a mocked transport. The static contract test only asserts source text, which
# cannot show that a cancel returns GP_ERROR_CANCEL without writing a shutter.
pentax_bulb_action_source = custom_target(
  'test-pentax-bulb-action-source',
  input: '../camlibs/ptp2/library.c',
  output: 'test-pentax-bulb-action.inc',
  command: [python, files('extract-pentax-bulb-action.py'), '@INPUT@', '@OUTPUT@'],
  depend_files: files('extract-camera-exit.py'),
)
test_pentax_bulb_action = executable(
  'test-pentax-bulb-action',
  'test-pentax-bulb-action.c', pentax_bulb_action_source,
  '../camlibs/ptp2/pentax-utils.c', ptp_storage_stubs_source,
  include_directories: include_directories('..', '../camlibs/ptp2'),
  dependencies: libgphoto2_dep,
)
test('test-pentax-bulb-action', test_pentax_bulb_action)

test_pentax_utils_exe = executable(
  'test-pentax-utils',
  'test-pentax-utils.c',
  '../camlibs/ptp2/pentax-utils.c', ptp_storage_stubs_source,
  include_directories: include_directories('../camlibs/ptp2'),
  dependencies: libgphoto2_dep,
)

test(
  'test-pentax-utils',
  test_pentax_utils_exe,
  env: gp_test_env,
)

# Deterministic tests for the dual-format exposure reconciliation loop
# (issue #73): pentax_reconcile_extra_candidates() with mocked camera
# behaviour, covering one/two candidates, transfer/delete failures,
# transient conditions failures, bound exhaustion and cancellation.
test_pentax_reconcile_exe = executable(
  'test-pentax-reconcile',
  'test-pentax-reconcile.c',
  '../camlibs/ptp2/pentax-utils.c', ptp_storage_stubs_source,
  include_directories: include_directories('../camlibs/ptp2'),
  dependencies: libgphoto2_dep,
)

test(
  'test-pentax-reconcile',
  test_pentax_reconcile_exe,
  env: gp_test_env,
)

test_pentax_legacy_parsers_exe = executable(
  'test-pentax-legacy-parsers',
  'test-pentax-legacy-parsers.c',
  '../camlibs/pentax/pslr_utils.c',
  '../camlibs/pentax/pslr_model.c',
  '../camlibs/pentax/pslr_log.c',
  '../camlibs/pentax/js0n.c',
  include_directories: include_directories('../camlibs/pentax'),
  c_args: ['-DPKTDATADIR="/"'],
  dependencies: [libgphoto2_dep, m_dep],
)

test('test-pentax-legacy-parsers', test_pentax_legacy_parsers_exe)

# Truncated-download regression: save_buffer() must report a short read as an
# error rather than returning the partial byte count, which callers read as
# success because GP_OK is 0. The production bodies are extracted verbatim and
# only the transport is mocked, so no camera is involved.
pentax_save_buffer_source = custom_target(
  'test-pentax-save-buffer-source',
  input: '../camlibs/pentax/library.c',
  output: 'test-pentax-save-buffer.inc',
  command: [python, files('extract-pentax-save-buffer.py'), '@INPUT@', '@OUTPUT@'],
  depend_files: files('extract-camera-exit.py'),
)
test_pentax_save_buffer_exe = executable(
  'test-pentax-save-buffer',
  'test-pentax-save-buffer.c', pentax_save_buffer_source,
  include_directories: include_directories('../camlibs/pentax'),
)
test('test-pentax-save-buffer', test_pentax_save_buffer_exe)

# camera_init() must not register a body whose pslr_connect() failed. The pslr
# result enum is positive, so the failure test has to be != PSLR_OK rather than
# < 0 -- a signed test catches one of six failure modes and lets the rest through.
pentax_camera_init_source = custom_target(
  'test-pentax-camera-init-source',
  input: '../camlibs/pentax/library.c',
  output: 'test-pentax-camera-init.inc',
  command: [python, files('extract-pentax-camera-init.py'), '@INPUT@', '@OUTPUT@'],
  depend_files: files('extract-camera-exit.py'),
)
test_pentax_camera_init_exe = executable(
  'test-pentax-camera-init',
  'test-pentax-camera-init.c', pentax_camera_init_source,
  include_directories: include_directories('../camlibs/pentax'),
)
test('test-pentax-camera-init', test_pentax_camera_init_exe)

# Image Quality choices must follow the body's max_jpeg_stars. K-5 and K-01 declare
# 9 but the widget offered a hardcoded 4..1, so stars 5..9 were unreachable and a
# read-back of 9 landed outside the choice list while marking the widget dirty.
# Expected counts come from the real model table, not literals in the test.
pentax_quality_choices_source = custom_target(
  'test-pentax-quality-choices-source',
  input: '../camlibs/pentax/library.c',
  output: 'test-pentax-quality-choices.inc',
  command: [python, files('extract-pentax-quality-choices.py'), '@INPUT@', '@OUTPUT@'],
  depend_files: files('extract-camera-exit.py'),
)
test_pentax_quality_choices_exe = executable(
  'test-pentax-quality-choices',
  'test-pentax-quality-choices.c', pentax_quality_choices_source,
  '../camlibs/pentax/pslr_model.c',
  '../camlibs/pentax/pslr_utils.c',
  '../camlibs/pentax/pslr_log.c',
  '../camlibs/pentax/js0n.c',
  include_directories: include_directories('../camlibs/pentax'),
  c_args: ['-DPKTDATADIR="/"'],
  dependencies: [libgphoto2_dep, m_dep],
)
test('test-pentax-quality-choices', test_pentax_quality_choices_exe)

# camera_exit() must release the RAW+JPEG companion filename it owns. Built with
# AddressSanitizer where available so LeakSanitizer decides the verdict; on
# toolchains without it the functional assertions still run.
pentax_exit_cleanup_source = custom_target(
  'test-pentax-exit-cleanup-source',
  input: '../camlibs/pentax/library.c',
  output: 'test-pentax-exit-cleanup.inc',
  command: [python, files('extract-pentax-exit-cleanup.py'), '@INPUT@', '@OUTPUT@'],
  depend_files: files('extract-camera-exit.py'),
)
pentax_exit_cleanup_args = []
if cc.has_argument('-fsanitize=address') and cc.has_link_argument('-fsanitize=address')
  pentax_exit_cleanup_args = ['-fsanitize=address', '-fno-omit-frame-pointer']
endif
test_pentax_exit_cleanup_exe = executable(
  'test-pentax-exit-cleanup',
  'test-pentax-exit-cleanup.c', pentax_exit_cleanup_source,
  c_args: pentax_exit_cleanup_args,
  link_args: pentax_exit_cleanup_args,
)
test('test-pentax-exit-cleanup', test_pentax_exit_cleanup_exe)

# Source-contract regression: ordinary Manual and camera-timed Bulb must use
# the explicit release=0 route; only the separately gated research action may
# use release=2, and only its explicit stop edge may call TerminateCapture.
test(
  'test-pentax-capture-contract',
  python,
  args: [
    files('test-pentax-capture-contract.py'),
    meson.project_source_root() / 'camlibs/ptp2/library.c',
  ],
)

# Source-contract regression for the K-1 II shutter-speed gate and verification
# (issue #143): non-bulb shutter writes require CAN_CHANGE_TV, and verification
# must read the shutter property over GetDevicePropValue rather than a conditions
# bulb-timer field or a cached descriptor.  Both defects were measured live;
# neither is reachable from a camera-less unit test.
test(
  'test-pentax-shutter-contract',
  python,
  args: [
    files('test-pentax-shutter-contract.py'),
    meson.project_source_root() / 'camlibs/ptp2/config.c',
    meson.project_source_root() / 'camlibs/ptp2/pentax-utils.c',
  ],
)

# Source-contract regression for an empty exposure-compensation enumeration
# publishing a zero-choice widget (patcher #269, measured live on a K-3 III
# 25fb:0189 on 2026-11-05), and an unchecked cache re-fetch in the folder walk
# reached when the body re-announces an object (related to patcher #176; the
# transcript shows that walk failing one step earlier, so the second check is a
# defensive consistency fix).  Neither is reachable from a camera-less unit test.
test(
  'test-pentax-empty-descriptor-contract',
  python,
  args: [
    files('test-pentax-empty-descriptor-contract.py'),
    meson.project_source_root() / 'camlibs/ptp2/config.c',
    meson.project_source_root() / 'camlibs/ptp2/library.c',
  ],
)

# Unit tests use an injected camera API to verify that every failed Bulb path
# stops an opened shutter before cleanup or exits fail-closed without an
# unmatched stop when start was not confirmed.
test_pentax_bulb_lifecycle_exe = executable(
  'test-pentax-bulb-lifecycle',
  'test-pentax-bulb-lifecycle.c',
  'pentax-bulb-lifecycle.c',
  include_directories: include_directories('..'),
  dependencies: libgphoto2_dep,
)

test('test-pentax-bulb-lifecycle', test_pentax_bulb_lifecycle_exe)

# Manual direct-hardware probe only. It is built solely with the Pentax
# research-capture option and is never registered as an automated test.
if get_option('pentax_research_capture')
  executable(
    'pentax-bulb-qualification-probe',
    'pentax-bulb-qualification-probe.c',
    'pentax-bulb-lifecycle.c',
    '../examples/autodetect.c',
    include_directories: include_directories('..', '../camlibs/ptp2', '../examples'),
    c_args: ['-D_GPHOTO2_INTERNAL_CODE'],
    dependencies: libgphoto2_dep,
  )
endif

test_pentax_publication_exe = executable(
  'test-pentax-publication',
  'test-pentax-publication.c',
  '../camlibs/ptp2/pentax-publication.c',
  include_directories: [include_directories('../camlibs/ptp2'), include_directories('..')],
  dependencies: libgphoto2_dep,
)

test(
  'test-pentax-publication',
  test_pentax_publication_exe,
  env: gp_test_env,
)

# Inventory-only regression: the measured iPolar is UVC, while the measured
# 16c0:29a0 StarShoot is vendor-specific USB and must not be advertised as UVC.
test_uvc_device_table_exe = executable(
  'test-uvc-device-table',
  'test-uvc-device-table.c',
)

test(
  'test-uvc-device-table',
  test_uvc_device_table_exe,
)

# Regression test for Pentax generic exposure compatibility aliases.
# Drives the real public config-lookup path: dlopens the built ptp2 camlib via
# CAMLIBS and calls its exported camera_get_single_config("aperture") with a
# hand-built Camera fixture whose PTP state is pre-seeded (Pentax vendor mode +
# FNumber descriptor in the property cache), so no wire IO happens. Needs the
# ptp2 camlib headers for the private-data layout; '..' provides the build root
# for the generated libgphoto2/gphoto2-endian.h that ptp.h includes.
test_pentax_aperture_alias_exe = executable(
  'test-pentax-aperture-alias',
  'test-pentax-aperture-alias.c',
  include_directories: [include_directories('../camlibs/ptp2'), include_directories('..')],
  dependencies: [ libgphoto2_dep ],
)

test(
  'test-pentax-aperture-alias',
  test_pentax_aperture_alias_exe,
  env: gp_test_env,
)

# Regression test for section-qualified configuration names (#369/#389). Same fixture
# approach as the alias test: dlopen the built ptp2 camlib and call the public
# get/set_single_config entry points with pre-seeded PTP state. Name matching happens
# before any request is sent, so an offline fixture covers it exactly -- and a lookup
# that visits a menu entry it should have skipped shows up as an unexpected write.
test_pentax_config_name_path_exe = executable(
  'test-pentax-config-name-path',
  'test-pentax-config-name-path.c',
  include_directories: [include_directories('../camlibs/ptp2'), include_directories('..')],
  dependencies: [ libgphoto2_dep ],
)

test(
  'test-pentax-config-name-path',
  test_pentax_config_name_path_exe,
  env: gp_test_env,
)

# pentaxpclvkeep is a GP_WIDGET_TOGGLE consumed as an int (issue #141 review):
# drive the real get/set_single_config path and prove the toggle round-trips.
test_pentax_keep_live_view_toggle_exe = executable(
  'test-pentax-keep-live-view-toggle',
  'test-pentax-keep-live-view-toggle.c',
  include_directories: [include_directories('../camlibs/ptp2'), include_directories('..')],
  dependencies: [ libgphoto2_dep ],
)

test(
  'test-pentax-keep-live-view-toggle',
  test_pentax_keep_live_view_toggle_exe,
  env: gp_test_env,
)

test_i18n_exe = executable(
  'test-i18n',
  'test-i18n.c',
  dependencies: [ libgphoto2_dep, intl_dep ],
)

test(
  'test-i18n',
  test_i18n_exe,
  env: gp_test_env,
)

test_endian_exe = executable(
  'test-endian',
  'test-endian.c',
  dependencies: libgphoto2_dep,
)

test(
  'test-endian',
  test_endian_exe,
  env: gp_test_env,
)

print_libgphoto2_version_exe = executable(
  'print-libgphoto2-version',
  'print-libgphoto2-version.c',
  dependencies: libgphoto2_dep,
)

test(
  'print-libgphoto2-version',
  print_libgphoto2_version_exe,
  env: gp_test_env,
)

test_gphoto2_exe = executable(
  'test-gphoto2',
  'test-gphoto2.c',
  dependencies: libgphoto2_dep,
)

test(
  'test-gphoto2',
  test_gphoto2_exe,
  env: gp_test_env,
)

test_filesys_exe = executable(
  'test-filesys',
  'test-filesys.c',
  dependencies: libgphoto2_dep,
)

test(
  'test-filesys',
  test_filesys_exe,
  env: gp_test_env,
)

test_polaris_capture_events_exe = executable(
  'test-polaris-capture-events',
  'test-polaris-capture-events.c',
  dependencies: libgphoto2_dep,
)

test(
  'test-polaris-capture-events',
  test_polaris_capture_events_exe,
  env: gp_test_env,
)

test_camera_list_exe = executable(
  'test-camera-list',
  'test-camera-list.c',
  dependencies: libgphoto2_dep,
)

test(
  'test-camera-list',
  test_camera_list_exe,
  env: gp_test_env,
)

test_init_localedir_exe = executable(
  'test-init-localedir',
  'test-init-localedir.c',
  dependencies: libgphoto2_dep,
)

test(
  'test-init-localedir',
  test_init_localedir_exe,
  env: gp_test_env,
)

# Source-contract regression for issue #164: a form-less writable scalar is
# admitted only when its IT2 value domain is known, and validation precedes
# the device-property write.
test(
  'test-pentax-formless-property-contract',
  python,
  args: [
    files('test-pentax-formless-property-contract.py'),
    meson.project_source_root() / 'camlibs/ptp2/config.c',
  ],
)

# Source-contract regression for the K-1 II capture-delivery wedge: every return
# after CHECK_INIT must run CAMERA_UNUSED (or CR), because a leaked pc->used makes
# every guarded entry point return GP_ERROR_CAMERA_BUSY (-110) for the rest of the
# session. gp_camera_get_extra_capture_files leaked on both paths; it runs after
# every capture, so delivery and all later control calls were refused forever.
test(
  'test-camera-used-contract',
  python,
  args: [
    files('test-camera-used-contract.py'),
  ],
)

test('test-k01-config', executable(
  'test-k01-config', 'test-k01-config.c',
  '../camlibs/pentax/pslr.c', '../camlibs/pentax/pslr_model.c',
  '../camlibs/pentax/pslr_enum.c', '../camlibs/pentax/pslr_log.c',
  '../camlibs/pentax/pslr_lens.c', '../camlibs/pentax/pslr_utils.c',
  '../camlibs/pentax/js0n.c',
  c_args: ['-DLIBGPHOTO2', '-DPKTDATADIR="/"', '-UNDEBUG'],
  dependencies: [libgphoto2_dep, m_dep],
))

if host_machine.system() == 'linux' and 'usbscsi' in get_option('iolibs')
  test('test-k01-usbscsi', executable(
    'test-k01-usbscsi', 'test-k01-usbscsi.c',
    c_args: ['-UNDEBUG'],
    dependencies: libgphoto2_port_dep,
  ))
endif
