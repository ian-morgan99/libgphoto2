#ifndef CAMLIBS_PTP2_PENTAX_UTILS_H
#define CAMLIBS_PTP2_PENTAX_UTILS_H

#include <stddef.h>
#include <stdint.h>

/* pentax_report_storage_info() takes a PTPParams *, so this header is not
 * self-contained without ptp.h. It compiled for months only because every
 * consumer (library.c, config.c) happened to include ptp.h first; the
 * standalone unit test includes this header alone and fails with
 * "unknown type name 'PTPParams'". Same convention as pentax-publication.h. */
#include "ptp.h"

typedef struct {
	unsigned char *data;
	size_t size;
	size_t capacity;
	size_t offset;
} PentaxCaptureBuffer;

typedef struct {
	void *user_data;
	uint32_t max_block_size;
	int (*get_command) (void *user_data, uint8_t *operation,
		int32_t *operation_info);
	int (*get_block) (void *user_data, uint32_t requested,
		unsigned char **data, uint32_t *transferred);
	int (*is_cancelled) (void *user_data);
	int (*is_timed_out) (void *user_data);
} PentaxTransferOps;

/* IMAGE Transmitter 2 vendor-model identifiers. */
#define PENTAX_MODEL_K1_MARK_II 78400U
#define PENTAX_MODEL_K3_MARK_III 78420U
/* IT2 2625 gives the K-3 III Monochrome its own model gate.  It must not be
 * collapsed into the colour K-3 III: colour-temperature support and the
 * held-Bulb qualification gate are product-specific. */
#define PENTAX_MODEL_K3_MARK_III_MONOCHROME 78550U
#define PENTAX_MODEL_KP 78380U
#define PENTAX_MODEL_K70 78370U
#define PENTAX_MODEL_K3 77760U
#define PENTAX_MODEL_K1 77970U
#define PENTAX_MODEL_GR_III 78350U
#define PENTAX_MODEL_645D 77320U
/* IT2 model identifiers: 645Z = 77840, KF = 78520. */
#define PENTAX_MODEL_645Z 77840U
#define PENTAX_MODEL_KF 78520U
/* K-3 II (PID 0x017b) is NOT in IT2: fail-closed, vendor mode stays off.
 * Revisit only with hardware proof or a newer IT2 build that lists it. */

typedef enum {
	PENTAX_FOCUS_FAMILY_OLD = 0,
	PENTAX_FOCUS_FAMILY_NEW = 1
} PentaxFocusFamily;

/* Model metadata shared by the generic Pentax controls. Product-specific
 * gates that cannot be inferred from the IT2 model number (for example the
 * colour K-3 III versus Monochrome held-Bulb distinction) remain explicit and
 * take the USB product as an additional input. Unknown model numbers return
 * NULL and must fail closed. */
typedef struct {
	uint32_t model_no;
	PentaxFocusFamily focus_family;
	int supports_dual_slot;
	int supports_new_transfer;
	int supports_movie;
	int supports_movie_sub_image;
	int supports_tv_bracket;
	int supports_av_bracket;
	int k3iii_family;
	int supports_exp_bracket;
	int supports_composition_adjust;
	int supports_movie_setting;
	int supports_aperture_keep;
	int supports_pc_live_view;
	/* IT2 starts PC live view directly after reading d009 and does not
	 * pre-read d035 on both K-1 bodies. */
	int uses_it2_direct_live_view_start;
	int supports_cross_process;
	int supports_card_writing_mode;
	int supports_writing_file_format;
	int supports_color_temperature;
	int supports_ci_detail;
	int supports_self_timer_continuous_new;
	int supports_remote_continuous_new;
	int supports_slot_change;
	/* Answers GetDevicePropDesc for standard properties it omits from
	 * DeviceInfo.DeviceProps.  The K-1 II advertises only five properties yet
	 * returns fully-populated descriptors for white balance and exposure
	 * compensation, so those controls have to be offered without the usual
	 * advertisement gate. */
	int answers_undeclared_generic_props;
	int is_monochrome;
} PentaxModelCapabilities;

const PentaxModelCapabilities *pentax_model_capabilities (uint32_t model_no);

/* K-1 II drops the standard DeleteObject operation from DeviceInfo after
 * vendor mode is enabled, although the pre-vendor descriptor and the stock
 * stack both prove the operation works. Keep the fallback scoped to that
 * model and to a capability advertised before the transition. */
int pentax_delete_object_is_supported (uint32_t model_no,
	int vendor_mode_enabled, int current_supported,
	int supported_before_vendor);

/* Exposure-mode codes read from conditions offset 184 (exposure_mode).
 *
 * OBSERVED ON ONE BODY, NOT SPECIFICATION.  Only 8 and 9 were measured, both on
 * a single K-1 II (USB 25fb:0183) with the dial position confirmed by the
 * operator; nothing here is a Pentax-published code table, and no other body or
 * mode has been read.  Codes 12 and 20 were never read here at all: they come
 * from the hashed Image Transmitter 2 reference client (ExpMode.cs, recorded in
 * docs/pentax/REFERENCE_CLIENTS.md and IMAGE_TRANSMITTER_CAPABILITY_MATRIX.md
 * as "P 0 ... M 8, B 9, aperture-ring Av/M/B 10/11/12 ... Astro 20").  That
 * source independently agrees with the live reading of 9, which is why 12 and
 * 20 are listed rather than omitted -- but they remain inferred until a live
 * read confirms them.
 *
 *   8  = Manual           (live-confirmed on K-1 II: Tv-changeable=yes, bulb-timer=no)
 *   9  = Bulb             (live-confirmed on K-1 II: Tv-changeable=no, bulb-timer=yes)
 *   12 = aperture-ring B  (IT2-sourced, NOT measured here)
 *   20 = Astro            (IT2-sourced, NOT measured here; separately gated per #101)
 *
 * The K-1 II dial has more positions than these (P, Tv, Av, Sv, TAv, U1-U3,
 * scene modes); every one of them is unmeasured.  Do not use this table to
 * decide whether a shutter write is permitted -- read
 * PENTAX_CONDITION_CAN_CHANGE_TV instead, which is what the body itself reports
 * for the current mode. */
#define PENTAX_EXP_MODE_MANUAL 8U

/* Parsed subset of the Pentax GetAllConditions response.  Mode values
 * deliberately remain raw until each value has been correlated on hardware;
 * see the PENTAX_EXP_MODE_* table above for what is measured and what is not. */
typedef struct {
	uint8_t operation_state;
	uint32_t activity_flags;
	uint32_t exposure_mode;
	uint32_t user_mode;
	uint32_t exposure_step;
	uint32_t bulb_timer_seconds;
	uint32_t bulb_timer_denominator;
	uint32_t aperture_numerator;
	uint32_t aperture_denominator;
	int32_t exposure_comp_numerator;
	uint32_t exposure_comp_denominator;
	uint32_t iso;
	uint32_t open_av_num;
	uint32_t astro_status_flags;
	uint32_t drive_mode;
	uint32_t white_balance;
	uint32_t af_mode;
	uint32_t capability_flags;
	uint32_t astro_limit_seconds;
	int has_astro_limit;
} PentaxConditions;

typedef struct {
	uint16_t area_width;
	uint16_t area_height;
	uint16_t active_width;
	uint16_t active_height;
	uint16_t contrast_af_active_width;
	uint16_t contrast_af_active_height;
	uint16_t contrast_af_spot_width;
	uint16_t contrast_af_spot_height;
} PentaxLiveViewGeometry;

#define PENTAX_CONDITION_ACTIVITY_SHOOTING       0x00000001U
#define PENTAX_CONDITION_ACTIVITY_PROCESSING     0x00000002U
#define PENTAX_CONDITION_ACTIVITY_MOVIE_MODE     0x00000100U
#define PENTAX_CONDITION_ACTIVITY_MOVIE_RECORDING 0x00000200U
#define PENTAX_CONDITION_ACTIVITY_MIRROR_UP_MODE 0x00000400U
#define PENTAX_CONDITION_ACTIVITY_MIRROR_UPPING  0x00000800U
#define PENTAX_CONDITION_ACTIVITY_INTERVAL_MODE  0x00001000U
#define PENTAX_CONDITION_ACTIVITY_MULTI_MODE     0x00004000U
#define PENTAX_CONDITION_ACTIVITY_MULTI_CAPTURE  0x00008000U
#define PENTAX_CONDITION_ACTIVITY_SELF_TIMER     0x00100000U

/* Activity states that make mutating vendor operations unsafe after a
 * reconnect (issue #33). Uses named constants rather than literal bit 0. */
#define PENTAX_CONDITION_ACTIVITY_UNSAFE ( \
	PENTAX_CONDITION_ACTIVITY_SHOOTING       | \
	PENTAX_CONDITION_ACTIVITY_PROCESSING     | \
	PENTAX_CONDITION_ACTIVITY_MOVIE_RECORDING | \
	PENTAX_CONDITION_ACTIVITY_MIRROR_UPPING  | \
	PENTAX_CONDITION_ACTIVITY_INTERVAL_MODE  | \
	PENTAX_CONDITION_ACTIVITY_MULTI_CAPTURE  | \
	PENTAX_CONDITION_ACTIVITY_SELF_TIMER)

#define PENTAX_CONDITION_ASTRO_SHIFT_MODE        0x00000400U
#define PENTAX_CONDITION_ASTRO_APERTURE_KEEP     0x00001000U
#define PENTAX_CONDITION_ASTRO_APERTURE_INHIBIT  0x00002000U
#define PENTAX_CONDITION_ASTRO_MOVEMENT_FAILED   0x00004000U
#define PENTAX_CONDITION_ASTRO_TIME_TOO_LONG     0x00008000U

#define PENTAX_CONDITION_CAN_CHANGE_AV           0x00000001U
#define PENTAX_CONDITION_CAN_CHANGE_TV           0x00000002U
#define PENTAX_CONDITION_CAN_CHANGE_SV           0x00000004U
#define PENTAX_CONDITION_CAN_CHANGE_XV           0x00000008U
#define PENTAX_CONDITION_CAN_AUTO_SV             0x00000010U
#define PENTAX_CONDITION_TASK_CHANGING            0x00000020U
#define PENTAX_CONDITION_BULB_TIMER               0x00000040U
#define PENTAX_CONDITION_GPS_STATE_MASK           0x00000180U
/* The AstroTracer3 capability is a bit in the offset-504 field
 * (capability_flags), not an offset-320 astro status bit.  It says that the
 * body can do Astro Tracer; it is not the current exposure mode. */
#define PENTAX_CONDITION_ASTROTRACER3              0x00000200U

/* IT2 ExpMode.AstroTracer (ExpMode.cs): the exposure-mode-dial value that
 * selects Astro Tracer.  Read from conditions offset 184 (exposure_mode).  This
 * is the signal IT2 uses to switch to the long-exposure / bulb-timer path and is
 * model-agnostic, so it works for the K-1 II (old-focus) as well as the K-3 III. */
#define PENTAX_EXP_MODE_ASTROTRACER 20U
#define PENTAX_EXP_MODE_BULB 9U
#define PENTAX_EXP_MODE_BULB_LENS 12U

/* Short label for an exposure-mode code, for diagnostics only.  Returns NULL
 * for any code not in the table above -- including every mode that has never
 * been read on hardware -- so callers must not treat a NULL as an error or
 * invent a name for it. */
const char *pentax_exposure_mode_name (uint32_t exposure_mode);

/* The standard action is deliberately restricted to the same exposure modes
 * for which Image Transmitter 2 selects release mode 2.  Camera-timed Bulb
 * (capability flag 0x40) is excluded by the caller and remains on the normal
 * timed-capture path. */
int pentax_bulb_action_mode_supported (uint32_t exposure_mode);

/* Release mode 2 is model-gated. Direct-PC tests verify B-mode start/stop on
 * K-3 III PID 0x0189 with its camera timer disabled; PID 0x018f Monochrome
 * remains blocked until separately tested. */
int pentax_bulb_action_model_supported (uint32_t model_no, uint16_t usb_product);

/* Camera-timed Bulb fallback (Polaris issue #239).  pgphoto drives a "Bulb with
 * seconds selected" request by sleeping between its start and stop edges rather
 * than passing a duration, so the requested length is only recoverable from the
 * measured hold.  Round to the nearest second and never return zero: a zero shutter
 * speed is not a valid exposure, and a clock that went backwards must not produce
 * a negative or wrapped duration. */
uint32_t pentax_bulb_hold_to_seconds (uint64_t start_ms, uint64_t now_ms);

/* The public shutter selector must not expose a previous Manual list
 * while K-1 II reports a locked Bulb dial. */
#define PENTAX_SOFTWARE_BULB_CHOICES 64
unsigned int pentax_software_seconds (unsigned int index);
int pentax_software_bulb (uint32_t model, uint16_t product, const PentaxConditions *conditions);
int pentax_locked_bulb (uint32_t model, uint16_t product, const PentaxConditions *conditions);

/* Whole-second timer layout for PTP_DPC_PENTAX_ShutterSpeed, matching
 * _put_Ricoh_ShutterSpeed: numerator in the low 32 bits, denominator in the high
 * 32 bits. */
uint64_t pentax_whole_second_shutter_value (uint32_t seconds);

/* The Bulb/seconds entries the K-3 III offers in its shutter list.  The camera
 * omits them entirely when it is in B mode and offering no JPEG, which leaves
 * the list empty (enum-count=0) and the app with nothing to select -- the
 * condition behind the Benro Connect crash in Bulb non-timed and on a mode-dial
 * change (Polaris issue #241).  These are the values the body itself publishes
 * in a populated list, so synthesising them keeps the list identical to the
 * camera's own rather than inventing new ones. */
#define PENTAX_BULB_LIST_SECONDS_COUNT 13
extern const uint32_t pentax_bulb_list_seconds[PENTAX_BULB_LIST_SECONDS_COUNT];

/* True when a shutter-list value is one of the Bulb/seconds entries. */
int pentax_shutter_value_is_bulb_seconds (uint64_t value);

/* Decide whether a shutter-speed write may be attempted at all, given the
 * capability_flags of the current conditions sample and the wire value the
 * caller is about to send.
 *
 * Shutter speed is a Tv property, so a non-Bulb request requires
 * PENTAX_CONDITION_CAN_CHANGE_TV specifically.  PENTAX_CONDITION_BULB_TIMER on
 * its own only says that a bulb timer exists -- measured on the K-1 II, in Bulb
 * (exposure mode 9) CAN_CHANGE_TV is clear and BULB_TIMER is set, and every
 * shutter write there was refused by the body.  Admitting those requests let the
 * driver issue a doomed write and poll ten times before failing.
 *
 * A Bulb/seconds request is admitted against the exact set of whole-second
 * values the body advertises for 0xd00f -- measured on the K-3 III as an
 * enumeration (form=2) spanning up to 600 seconds, with a 300->600->300 write
 * round trip passing -- and not against the smaller list synthesised when the
 * enumeration comes back empty.  The advertised second-counts are sparse (6 is
 * followed by 8), so membership is exact rather than a min/max bound, which
 * would wrongly admit values the camera never offered.  Pass
 * advertised_count == 0 when no timer domain could be read; the published subset
 * is then used as the fallback domain.
 *
 * Returns 1 when the write may proceed, 0 when it must be rejected as
 * unsupported.  This is a capability decision only: readiness (idle, not task
 * changing, transport) is still the caller's job via the shared preflight. */
int pentax_shutter_write_permitted (uint32_t capability_flags, uint64_t requested,
        const uint32_t *advertised_seconds, unsigned int advertised_count);

/* Whether an empty shutter enumeration may be filled with the Bulb/seconds
 * entries.  Constrained to the one product whose populated list those values
 * were read from: the colour K-3 III.  The Monochrome lookup intentionally
 * shares the K-3 III model number for generic controls, so the USB product is
 * part of this product-specific gate.  A K-1 II, K-01, Monochrome or any other
 * body with a legitimately empty descriptor must NOT be handed shutter choices
 * that were never its own (issue #241 review). */
int pentax_shutter_list_may_synthesise_bulb (uint32_t model_no,
	uint16_t usb_product);

/* Capture-wait budget and transfer-timeout constants. Camera-reported condition
 * values are untrusted protocol input; the timeout is computed in 64-bit and
 * clamped so a corrupt value can never wrap (issue #43 regression coverage). */
#define PENTAX_CAPTURE_TIMEOUT_MS_BASE (60 * 1000)
/* Long exposures (bulb timer, astrotracer) and multi-shot composites
 * (pixel shift = 4 exposures + in-camera processing) need extra wait. */
#define PENTAX_CAPTURE_PROCESSING_MARGIN_MS (30 * 1000)
/* Pixel shift / multi-shot composites require 4x exposure time plus margin. */
#define PENTAX_PIXEL_SHIFT_MULTIPLIER 4
#define PENTAX_CAPTURE_TIMEOUT_MS_MAX (24U * 60 * 60 * 1000)
/* Fallback when conditions are unreadable after InitiateCapture: bounded so a
 * wedged camera cannot pin the caller for up to a day (review #3). */
#define PENTAX_CAPTURE_TIMEOUT_MS_FALLBACK (2U * 60 * 1000)
/* Absolute transfer ceiling and no-progress stall bound (issue #38): a stalled
 * camera trips the short bound, a legitimately huge stream trips the ceiling. */
#define PENTAX_TRANSFER_TIMEOUT_MS (30 * 60 * 1000)
#define PENTAX_TRANSFER_NOPROGRESS_TIMEOUT_MS (60 * 1000)
/* GetAllConditions payloads must carry the full parse range; offset 504
 * (capability_flags) is the final mandatory field, so >=508 bytes is the
 * single validation floor used everywhere (review #5). */
#define PENTAX_CONDITIONS_MIN_SIZE 508

/* Reconciliation decisions for a session that was already open when we
 * connected (issue #33); see pentax_reconcile_conditions(). */
typedef enum PentaxReconcileDecision {
	PENTAX_RECONCILE_IDLE = 0,		/* camera idle; capture may proceed */
	PENTAX_RECONCILE_STALE_CANDIDATE,	/* a prior transfer candidate is pending */
	PENTAX_RECONCILE_UNSAFE,		/* unsafe activity state; refuse capture */
	PENTAX_RECONCILE_UNREADABLE	/* conditions payload unreadable/short */
} PentaxReconcileDecision;

typedef enum {
	PENTAX_ADMISSION_STRICT = 0,
	PENTAX_ADMISSION_OUTPUT_SAFE = 1
} PentaxAdmissionPolicy;

typedef enum {
	PENTAX_ADMISSION_BLOCK_NONE = 0,
	PENTAX_ADMISSION_BLOCK_UNREADABLE,
	PENTAX_ADMISSION_BLOCK_UNSAFE_ACTIVITY,
	PENTAX_ADMISSION_BLOCK_TRANSFER_CANDIDATE_AVAILABLE,
	PENTAX_ADMISSION_BLOCK_SELECTOR_PRESENT,
	PENTAX_ADMISSION_BLOCK_OUTPUT_UNRESOLVED
} PentaxAdmissionBlockReason;

enum {
	PENTAX_CAPTURE_CLEANUP_ABORT = 0,
	PENTAX_CAPTURE_CLEANUP_PRESERVE_CANDIDATE = 1
};

/* Research builds only: the vendor Pentax bodies whose capture flow we
 * exercise. See DEVELOPMENT_PLAN.md R0 and issue #19 (K-3 III Monochrome). */
int pentax_pid_is_research_capable (unsigned int pid);

/* Transfer-timeout decision for the in-flight transfer callback (issue #38):
 * a stalled camera (no bytes for a while) is a different failure from one
 * legitimately streaming a huge image; only the former trips the short bound. */
enum PentaxTransferTimeoutReason {
	PENTAX_TRANSFER_TIMEOUT_OK = 0,	/* within both bounds */
	PENTAX_TRANSFER_TIMEOUT_STALLED,	/* no progress for too long */
	PENTAX_TRANSFER_TIMEOUT_CEILING	/* absolute ceiling exceeded */
};
int pentax_transfer_timeout_reason (unsigned long long total_ms,
	unsigned long long idle_ms);

/* Recovery re-probe predicate: conditions readable and camera idle with no
 * pending candidate; the caller has already checked the PTP result code. */
int pentax_recovery_probe_ok (const unsigned char *data, size_t size);

/* Diagnostic admission-policy comparison for the one remaining K-3 III
 * hardware discriminator. STRICT preserves the broad historical activity
 * predicate. OUTPUT_SAFE requires only a complete conditions frame, no active
 * exposure (+32) and no pending candidate (+36), while still surfacing +104
 * for correlation. OUTPUT_SAFE is telemetry only until physical evidence
 * proves it safe; production admission remains strict. */
int pentax_admission_probe_ok (const unsigned char *data, size_t size,
	PentaxAdmissionPolicy policy);
PentaxAdmissionBlockReason pentax_admission_block_reason (
	const unsigned char *data, size_t size, PentaxAdmissionPolicy policy);
const char *pentax_admission_block_reason_name (PentaxAdmissionBlockReason reason);
const char *pentax_admission_recovery_action (PentaxAdmissionBlockReason reason);
int pentax_recovery_probe_can_clear (PentaxAdmissionBlockReason reason,
	int capture_output_pending);
/* Whether a latched capture_output_pending flag is contradicted by the camera
 * itself: a readable idle frame with no active exposure and no candidate on the
 * body. Without this the flag can only be discharged by a publication that an
 * abandoned capture will never produce, so one timed-out request locks every
 * later shutter for the life of the process. See the definition. */
int pentax_output_obligation_releasable (PentaxAdmissionBlockReason camera_reason,
	int own_capture_in_flight, uint32_t camera_capture,
	uint32_t camera_candidate);
/* Issue #175: whether a candidate-bearing admission block may be claimed as an
 * orphan by the caller. See the comment on the definition for the exact
 * conditions; claiming still requires a proven transfer before deletion. */
int pentax_orphan_candidate_claimable (PentaxAdmissionBlockReason reason,
	int own_capture_in_flight, uint32_t candidate_handle);
/* Issue #176 follow-up: where a claimed orphan is written so it survives the
 * call. Publishing alone keeps the bytes only until the publication list is
 * cleared, so on the appliance the claimed frame was deleted from the camera
 * and then dropped on the floor. Returns 1 and fills out when dir is a usable
 * absolute path and a name can be built from camera_name; returns 0 when no
 * usable recovery directory is configured, which for an orphan means the camera
 * object is left in place (see pentax_orphan_delete_permitted).
 *
 * INTEGRATION SCAFFOLDING, not a libgphoto2 API commitment: the directory comes
 * from OPENPOLARIS_PENTAX_ORPHAN_DIR and defaults to the appliance path. The
 * durable destination and publication policy belong to the caller; the invariant
 * that survives any refactor is that a claimed orphan is never deleted before a
 * durable owner exists. attempt 0 is the first-choice name; a higher attempt is
 * only used when that destination already exists, so a collision produces a
 * unique file instead of overwriting a previously recovered frame. */
int pentax_orphan_recovery_path (const char *dir, const char *camera_name,
	unsigned long long capture_id, char *out, size_t out_len);
int pentax_orphan_recovery_path_unique (const char *dir,
	const char *camera_name, unsigned long long capture_id, int attempt,
	char *out, size_t out_len);
/* Whether the camera-side object may be deleted after a claim. An orphan has no
 * other owner, so deletion requires a positively established durable owner; a
 * disabled, unusable or failed durable handoff must leave the object intact.
 * Non-orphan transfers (the dual-format path) hand the bytes to a live caller
 * and are unaffected. */
int pentax_orphan_delete_permitted (int orphan_claim,
	int durable_owner_established);
int pentax_capture_cleanup_decision (int capture_accepted);
int pentax_candidate_output_published (int transfer_succeeded,
	int filename_known, int filesystem_publication_succeeded);
int pentax_capture_output_obligation_resolved (int capture_accepted,
	int primary_published, int all_expected_outputs_published);
int pentax_capture_initiate_response_ambiguous (uint16_t response);
int pentax_capture_output_contract_known (const unsigned char *data, size_t size);

/* Advisory minimum number of candidates expected after the primary candidate
 * has been finalized, derived from the IT2 WritingFormatSetting value in
 * GetAllConditions at +524. Value 2 (RAW+JPEG) indicates one companion. The
 * capture path must not use a stale advisory as proof that a companion is
 * owed. */
unsigned int pentax_expected_extra_candidates (const unsigned char *data,
	size_t size);

/* Stale-candidate baseline for the pre-capture probe (issue #34): returns
 * the pending transfer handle when one is flagged, else 0. */
uint32_t pentax_stale_candidate_baseline (const unsigned char *data,
	size_t size);

/* Session reconciliation decision tree (issue #33). On STALE_CANDIDATE the
 * pending handle is recorded in *candidate_out; on UNREADABLE it is left
 * untouched. */
PentaxReconcileDecision pentax_reconcile_conditions (const unsigned char *data,
	size_t size, uint32_t *candidate_out);

/* Capture wait budget from camera conditions: long bulb timers, astrotracer
 * limits, or multi-shot composites extend the base timeout so slow captures
 * are not aborted while still in progress. */
unsigned int pentax_capture_timeout_ms (const PentaxConditions *conditions);

/* Phase-specific exposure-duration budget (issue #111): the time the camera
 * needs to complete the exposure itself, before any post-exposure processing
 * or transfer-candidate publication.  For a Bulb timer this is the timer
 * value plus a small settle margin; for multi-shot composites it is the
 * per-shot budget times the shot count.  The result is clamped to the
 * absolute ceiling so a corrupt camera-reported value cannot wrap.  This is
 * deliberately separate from pentax_capture_timeout_ms() which also covers
 * post-exposure processing: a 120 s Bulb must not consume its entire 151 s
 * all-in budget before RAW processing even starts. */
unsigned int pentax_exposure_phase_ms (const PentaxConditions *conditions);

/* Attribute a candidate-publication timeout to the last camera activity state.
 * A zero candidate handle cannot distinguish an exposure still in progress
 * from post-exposure processing, so diagnostics must use +104 instead. */
typedef enum {
	PENTAX_CAPTURE_TIMEOUT_STATE_UNKNOWN = 0,
	PENTAX_CAPTURE_TIMEOUT_STATE_EXPOSING,
	PENTAX_CAPTURE_TIMEOUT_STATE_PROCESSING
} PentaxCaptureTimeoutState;
PentaxCaptureTimeoutState pentax_capture_timeout_state (uint32_t activity_flags);

/* Post-capture readiness tri-state (issue #122 / libgphoto2 #73): only a VALID
 * conditions frame may prove the camera idle.  A failed or short read is
 * UNKNOWN, never IDLE — treating it as idle let Benro fire the next shutter
 * while the camera was still busy, wedging it until a mode toggle + USB reset. */
typedef enum {
	PENTAX_READINESS_IDLE = 0,	/* valid frame: no unsafe activity, no candidate */
	PENTAX_READINESS_BUSY = 1,	/* valid frame: unsafe activity or pending candidate */
	PENTAX_READINESS_UNKNOWN = 2 /* read failed or frame too short to trust */
} PentaxReadiness;

/* Classify a raw conditions frame.  data/size are the GetAllConditions payload
 * (may be NULL/0).  Returns IDLE only when the frame is valid AND proves idle;
 * BUSY when the frame is valid and shows activity or a pending candidate;
 * UNKNOWN when the read failed or the frame is shorter than MIN_SIZE. */
PentaxReadiness pentax_camera_readiness (const unsigned char *data,
		   unsigned int size);

/* Whether the post-capture idle wait applies to this capture (issue #122):
 * multi-shot composites, astro shift/tracer and bulb exposures can still be
 * processing after all candidates are consumed.  Ordinary single-shot JPEG/RAW
 * captures return immediately — Benro regains control through the normal
 * completion path without an invented readiness state machine. */
int pentax_capture_needs_idle_wait (const PentaxConditions *conditions);

/* Issue #122 (TA follow-up): fail-closed post-capture readiness wait.  Polls
 * read_cb (a conditions reader returning 0/PTP_RC_OK on success) until
 * pentax_camera_readiness() reports a POSITIVE IDLE transition, bounded by
 * max_ms.  Returns:
 *   1  when IDLE was actually observed;
 *   0  when the bound is exhausted while the camera is still BUSY or UNKNOWN -
 *      in which case the caller must treat the capture as not-ready
 *      (GP_ERROR_CAMERA_BUSY), never as a successful completion.  A failed read
 *      is UNKNOWN, never IDLE.
 *  -1  when cancel_cb (if non-NULL) reports a cancel while polling, so the wait
 *      exits promptly without consuming the remaining bound and the caller
 *      propagates GP_ERROR_CANCEL.  This preserves capture cancellation across
 *      the refactor to this helper: the pre-refactor inline loop checked
 *      gp_context_cancel() on every iteration (issue #122 follow-up).
 * cancel_cb is invoked once per poll iteration with cancel_user_data and returns
 * non-zero when the operation has been cancelled.  Pass NULL for both cancel
 * parameters to disable cancellation checking. */
int pentax_wait_for_idle (int (*read_cb) (void *user_data, unsigned char **data,
                      unsigned int *size),
              void *user_data,
              int (*cancel_cb) (void *cancel_user_data),
              void *cancel_user_data,
              int max_ms);

/* Whether the camera is currently in Astro Tracer mode, per IT2's own signal:
 * the exposure-mode dial value (offset 184) equals ExpMode.AstroTracer (20).
 * This is the authoritative "in astro mode" test — the offset-504 capability
 * bit (PENTAX_CONDITION_ASTROTRACER3) only says the body CAN do it, and the
 * offset-320 status bits describe shift/aperture sub-states, not the mode.
 * Model-agnostic, so it covers the K-1 II as well as the K-3 III. */
int pentax_conditions_in_astro_mode (const PentaxConditions *conditions);

/* Issue #322: the fixed PTP GetDevicePropDesc header of a Pentax vendor
 * property whose full form the generic unpacker cannot parse.  Only the header
 * is decoded; extension_bytes counts the vendor bytes that follow and those are
 * never interpreted. */
typedef struct {
        uint16_t prop_code;
        uint16_t data_type;      /* as advertised, ARRAY_MASK included */
        uint16_t element_type;   /* data_type with ARRAY_MASK cleared */
        uint8_t getset;          /* 0 read-only, 1 readable/writable */
        uint8_t form_flag;       /* 0 none, 1 range, 2 enum */
        int is_array;
        unsigned int header_bytes;
        unsigned int extension_bytes;
} PentaxDirectPropertyDescriptor;

/* Decode the header of a raw vendor descriptor.  expected_code must match the
 * PropCode the body echoed or the payload is rejected as corrupted. */
int pentax_parse_direct_property_descriptor (uint16_t expected_code,
	const unsigned char *data, size_t size,
	PentaxDirectPropertyDescriptor *parsed);
/* One-line conservative reading of a parsed header, for the widget string. */
const char *pentax_direct_property_descriptor_verdict (
	const PentaxDirectPropertyDescriptor *parsed);

uint32_t pentax_get_u32le (const unsigned char *data);
int pentax_parse_live_view_geometry (const unsigned char *data, size_t size,
	PentaxLiveViewGeometry *geometry);
int pentax_parse_live_view_af_position (const unsigned char *data, size_t size,
	const PentaxLiveViewGeometry *geometry, uint16_t *x, uint16_t *y);
int pentax_encode_live_view_af_position (uint16_t x, uint16_t y,
	unsigned char data[8]);
int pentax_encode_live_view_zoom (uint16_t x, uint16_t y,
	uint8_t magnification, unsigned char data[12]);
int pentax_live_view_stop_response_ok (uint16_t response);
int pentax_live_view_zoom_fallback (uint8_t requested, uint16_t response,
	uint8_t *fallback);
/* Issue #86: should the preview frame fetch be retried?  0xa008 (NoUpdateImage)
 * is always retried within the bounded window.  0x2002 (GeneralError) is retried
 * ONLY when the data phase was zero bytes (the K-1 II empty-frame transition);
 * a non-empty 0x2002 carries a genuine failure context and remains terminal. */
int pentax_live_view_frame_should_retry (uint16_t response,
	unsigned int attempts, unsigned int elapsed_ms,
	unsigned int data_size);
int pentax_preview_retry_invalid_jpeg (uint32_t model_no, int jpeg_result,
	int already_retried, unsigned int attempts, unsigned int elapsed_ms);
int pentax_parse_conditions (const unsigned char *data, size_t size,
	PentaxConditions *conditions);
/* True only when the conditions frame permits a vendor-property write. */
int pentax_conditions_are_idle (const PentaxConditions *conditions);

/* Reproduce IMAGE Transmitter 2's live release-mode selection before an
 * InitiateCapture action.  The AF-only action still uses focus mode 1; this
 * helper supplies the current release mode rather than assuming normal still
 * mode for every exposure/drive state. */
int pentax_it2_release_mode (uint32_t vendor_ext_version,
	const PentaxConditions *conditions, uint32_t *release_mode);
int pentax_minimum_focus_displacement (uint32_t open_av_num, int direction,
	int32_t *displacement);
int pentax_old_focus_protocol_direction (int direction,
	uint32_t *protocol_direction);
/* Magnitude for old-focus opcode 0x9016 derived from a RANGE widget value.
 * Kept out of the widget handler so the scaling rule is testable without a
 * camera (#303). */
int pentax_old_focus_drive_amount (float ui_value, uint32_t *amount);
int pentax_lookup_model (uint16_t usb_vendor, uint16_t usb_product,
	const char *device_model, uint32_t *model_no, uint32_t *extension_version);
int pentax_model_uses_new_focus (uint32_t model_no);
int pentax_model_supports_exp_bracket (uint32_t model_no);
int pentax_model_supports_composition_adjust (uint32_t model_no);
int pentax_model_supports_movie_setting (uint32_t model_no);
int pentax_model_supports_pc_live_view (uint32_t model_no);
/* IMAGE Transmitter 2 starts PC live view directly on these bodies: it reads
 * the live-view geometry, sets d035=1, and does not first GET d035. */
int pentax_model_uses_it2_direct_live_view_start (uint32_t model_no);
/* Format a shutter-speed UINT64 wire value (high 32 = denominator, low 32 =
 * numerator) for display: "Auto", "<n>s" for whole-second timer values
 * (Bulb timer), "1/<n>" and "<a>/<b>" for fractions.  Returns 0 on success. */
int pentax_format_shutter_speed (uint64_t value, char *buf, size_t buflen);
int pentax_parse_shutter_duration (const char *value, uint32_t *seconds);
int pentax_parse_legacy_shutter_denominator (const char *value,
		uint32_t *denominator);
/* Classify the bounded Pentax reconnect failures that require the same
 * close-session + USB port reset sequence as SessionAlreadyOpened. */
int pentax_session_error_needs_close_reset (uint16_t response,
		unsigned int attempt);
int pentax_model_supports_cross_process (uint32_t model_no);
/* True for bodies that answer GetDevicePropDesc for standard properties they
 * do not advertise.  Callers must still confirm the property is one this body
 * is known to honour; never use this to widen the gate generically. */
int pentax_model_answers_undeclared_generic_props (uint32_t model_no);
int pentax_model_supports_color_temperature (uint32_t model_no);
int pentax_color_temperature_value_is_source_valid (uint16_t value);
int pentax_model_supports_ci_detail (uint32_t model_no);
int pentax_model_supports_card_writing_mode (uint32_t model_no);
int pentax_model_supports_writing_file_format (uint32_t model_no);
int pentax_wff_format_byte (const char *value);
int pentax_wff_format_supported (uint32_t model_no, const char *value);
int pentax_wff_raw_kind_byte (const char *value);
const char *pentax_wff_raw_kind_label (uint8_t raw_kind);
int pentax_wff_quality_byte (const char *value);
int pentax_wff_payload_is_valid (const unsigned char *payload, size_t size);
int pentax_wff_set_format (unsigned char *payload, size_t size,
	const char *value);
int pentax_wff_set_raw_kind (unsigned char *payload, size_t size,
	const char *value);
int pentax_capture_buffer_write (PentaxCaptureBuffer *buffer,
	const unsigned char *data, size_t size);
int pentax_capture_buffer_seek (PentaxCaptureBuffer *buffer,
	unsigned int operation, int32_t displacement);
/* Apply the ownership result from an API such as gp_file_set_data_and_size().
 * A successful call owns buffer->data, so the transfer buffer must be cleared
 * before any later operation can fail and before generic cleanup runs.  A
 * failed ownership call leaves the buffer intact for its original owner. */
int pentax_capture_buffer_disown_on_success (PentaxCaptureBuffer *buffer,
	int ownership_result);
int pentax_candidate_filename (const unsigned char *data, uint32_t size,
		char *filename, size_t filename_size);

/* Return non-zero only for a known image-format companion with the same
 * camera-assigned basename as the already transferred primary candidate.
 * Pentax does not expose a request ID in candidate metadata, so this is the
 * deliberately narrow correlation available to the tethered RAW+JPEG path;
 * unknown names and formats remain unowned and are preserved. */
int pentax_candidate_is_same_exposure_companion (const char *primary_name,
		const char *candidate_name);
int pentax_jpeg_bounds (const unsigned char *data, size_t size,
		size_t *offset, size_t *length);
int pentax_transfer_run (PentaxCaptureBuffer *buffer,
	const PentaxTransferOps *operations);

/* Bounded reconciliation of extra transfer candidates from a dual-format
 * exposure (issue #73).  After the primary candidate has been transferred
 * and finalized, this loop detects and consumes any remaining candidates
 * belonging to the same already-initiated exposure so the camera is left
 * ready for the next shutter.
 *
 * The loop is bounded by max_count (number of extra candidates to consume)
 * and max_ms (total wall-clock budget in milliseconds). min_count is an
 * optional explicit obligation supplied by the caller. The loop observes the
 * actual post-capture candidate/lifecycle state; a stale writing-file-format
 * hint must not create an obligation by itself. Each iteration:
 *   1. Reads GetAllConditions via get_conditions. An empty response completes
 *      only after the explicit required count is met and the camera lifecycle
 *      is no longer active.
 *   2. Transfers the pending candidate into a fresh buffer via
 *      transfer_candidate.
 *   3. Finalizes it via delete_candidate.
 *   4. Requires a caller-supplied ownership proof from candidate metadata;
 *      an unowned/ambiguous candidate remains untouched.
 *   5. Records the candidate filename (from get_candidate_info +
 *      pentax_candidate_filename) in names[reconciled_count].
 *
 * On success *reconciled_count is set to the number of extras consumed
 * (0 when none were pending).  On failure the count reflects how many
 * were completed before the error.  The pre-capture stale-candidate
 * barrier (issue #34) is NOT weakened: this function only runs AFTER a
 * successful primary transfer+finalize within the same exposure.
 */
typedef struct {
	void *user_data;
	/* Read GetAllConditions; caller frees *data on GP_OK. */
	int (*get_conditions) (void *user_data, unsigned char **data,
		size_t *size);
	/* Get transfer candidate info (type 0); caller frees *data. */
	int (*get_candidate_info) (void *user_data, unsigned char **data,
		size_t *size);
	/* Return non-zero only when the candidate is positively correlated with
	 * the capture currently being reconciled.  A filename, candidate order,
	 * or expected count alone is not ownership evidence. */
	int (*candidate_is_owned) (void *user_data, uint32_t handle,
		const unsigned char *info, size_t info_size, const char *name);
	/* Transfer the current pending candidate into buffer. */
	int (*transfer_candidate) (void *user_data, PentaxCaptureBuffer *buffer);
	/* Finalize (delete) the current candidate on the camera. */
	int (*delete_candidate) (void *user_data);
	/* Cancellation check; return non-zero to stop. */
	int (*is_cancelled) (void *user_data);
} PentaxReconcileOps;

int pentax_reconcile_extra_candidates (const PentaxReconcileOps *ops,
	int max_count, unsigned int max_ms, unsigned int min_count,
	char (*names)[128], int *reconciled_count);

/* Report the body's storage capacity and free space via GetStorageInfo, logging one
 * line per storage. Used to make PTP_RC_StoreFull attributable: it arrives as GP -8 and
 * pgphoto discards it, so without this an AF or capture failure caused by a full card is
 * indistinguishable from any other -8. Never fails the caller -- a camera that does not
 * implement the operation yields 0. Returns the number of storages logged. (#405) */
int pentax_report_storage_info (PTPParams *params, const char *context);

#endif
