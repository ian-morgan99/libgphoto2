#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <gphoto2/gphoto2-result.h>
#include <gphoto2/gphoto2-port-log.h>

#include "array.h"
#include "ptp.h"
#include "pentax-utils.h"

#define PENTAX_CAPTURE_MAX_FILE_SIZE_DEFAULT ((size_t)2U * 1024U * 1024U * 1024U)
#define PENTAX_CAPTURE_MIN_FILE_SIZE ((size_t)1U * 1024U * 1024U)

int
pentax_delete_object_is_supported (uint32_t model_no,
	int vendor_mode_enabled, int current_supported,
	int supported_before_vendor)
{
	if (current_supported)
		return 1;
	return model_no == PENTAX_MODEL_K1_MARK_II &&
		vendor_mode_enabled && supported_before_vendor;
}

int
pentax_session_error_needs_close_reset (uint16_t response,
	unsigned int attempt)
{
	/* 0x02fa is the K-3 III response observed when a killed appliance
	 * process leaves its PTP session resident.  The generic transport errors
	 * have the same ownership ambiguity.  Recovery is deliberately bounded:
	 * the third failure is returned to the caller instead of reset-looping. */
	return attempt < 3 &&
		(response == 0x02fa || response == 0x02fd || response == 0x02ff);
}

/* Capture budget is configurable for hosts with constrained storage
 * (issue #36); parsed once and cached. */
static size_t
pentax_capture_max_file_size (void)
{
	static int cached;
	static size_t budget = PENTAX_CAPTURE_MAX_FILE_SIZE_DEFAULT;
	const char *env;

	if (cached)
		return budget;
	cached = 1;
	env = getenv ("LIBGPHOTO2_PENTAX_MAX_CAPTURE_SIZE");
	if (env && *env) {
		char *end = NULL;
		unsigned long long value = strtoull (env, &end, 10);

		if (end && *end == '\0' && value >= PENTAX_CAPTURE_MIN_FILE_SIZE &&
		    value <= SIZE_MAX) {
			budget = (size_t)value;
			GP_LOG_D ("capture size budget from environment: %llu bytes",
				value);
		} else {
			GP_LOG_E ("invalid LIBGPHOTO2_PENTAX_MAX_CAPTURE_SIZE '%s'; "
				"using default %zu bytes", env,
				PENTAX_CAPTURE_MAX_FILE_SIZE_DEFAULT);
		}
	}
	return budget;
}

uint32_t
pentax_get_u32le (const unsigned char *data)
{
	return ((uint32_t)data[0]) |
	       ((uint32_t)data[1] << 8) |
	       ((uint32_t)data[2] << 16) |
	       ((uint32_t)data[3] << 24);
}

const char *
pentax_exposure_mode_name (uint32_t exposure_mode)
{
	/* Diagnostics only.  The names below carry the same provenance as the
	 * PENTAX_EXP_MODE_* table in pentax-utils.h: 8 and 9 were read live on a
	 * single K-1 II, 12 and 20 come from the hashed Image Transmitter 2
	 * reference client and have never been read here.  Anything else is
	 * unknown -- deliberately NULL rather than a guess, because inventing a
	 * name for an unmeasured code is how a bare integer becomes a false
	 * authority. */
	switch (exposure_mode) {
	case PENTAX_EXP_MODE_MANUAL:      return "Manual";
	case PENTAX_EXP_MODE_BULB:        return "Bulb";
	case PENTAX_EXP_MODE_BULB_LENS:   return "aperture-ring B (IT2-sourced)";
	case PENTAX_EXP_MODE_ASTROTRACER: return "Astro (IT2-sourced)";
	default:                          return NULL;
	}
}

/* Host presets, not camera properties. 1..30, 35..120, 150..600. */
unsigned int
pentax_software_seconds (unsigned int index)
{
	if (index < 30) return index + 1;
	if (index < 48) return 35 + (index - 30) * 5;
	if (index < PENTAX_SOFTWARE_BULB_CHOICES) return 150 + (index - 48) * 30;
	return 0;
}

int
pentax_software_bulb (uint32_t model, uint16_t product, const PentaxConditions *conditions)
{
#ifdef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
	return model == PENTAX_MODEL_K1_MARK_II && product == 0x0183 &&
		(conditions->exposure_mode == PENTAX_EXP_MODE_BULB ||
		 conditions->exposure_mode == PENTAX_EXP_MODE_BULB_LENS) &&
		!(conditions->capability_flags & (PENTAX_CONDITION_BULB_TIMER |
		 PENTAX_CONDITION_TASK_CHANGING));
#else
	(void) model; (void) product; (void) conditions;
	return 0;
#endif
}

int
pentax_locked_bulb (uint32_t model, uint16_t product, const PentaxConditions *conditions)
{
	return model == PENTAX_MODEL_K1_MARK_II && product == 0x0183 &&
		(conditions->exposure_mode == PENTAX_EXP_MODE_BULB ||
		 conditions->exposure_mode == PENTAX_EXP_MODE_BULB_LENS) &&
		!(conditions->capability_flags & PENTAX_CONDITION_CAN_CHANGE_TV);
}

int
pentax_shutter_write_permitted (uint32_t capability_flags, uint64_t requested,
        const uint32_t *advertised_seconds, unsigned int advertised_count)
{
        /* A bulb timer existing does not mean arbitrary shutter values are
         * writable.  On the K-1 II, Bulb clears CAN_CHANGE_TV but sets BULB_TIMER:
         * the old OR gate therefore admitted the mode, the body refused the write,
         * and verification burned ten cycles before failing.  Require the bit that
         * actually describes the property being written -- Tv -- for every value
         * that is not a Bulb/seconds timer entry.
         *
         * Bulb/seconds entries keep the BULB_TIMER path: that domain was proven
         * writable on the K-3 III, and #101 warns that the camera-owned timer must
         * not be assumed to work on our direct B path either, so those requests
         * still go through and are judged honestly by the post-write read-back
         * rather than being refused or accepted here.
         *
         * The timer domain is the exact set of whole-second values the body
         * advertises for 0xd00f, not the 13-entry list synthesised for an empty
         * enumeration.  Measured on the K-3 III in B the descriptor is an
         * enumeration (form=2) spanning up to 600 seconds with a 300->600->300
         * write round trip passing, so 300 and 600 are values the camera accepts
         * even though they are absent from the synthesis subset.  It is an
         * enumeration rather than a Range, and its second-counts are sparse --
         * 6 is followed by 8, with no 7 -- so membership must be exact: a min/max
         * bound would wrongly admit 7.  advertised_count == 0 means the descriptor
         * advertised no timer domain (the empty B-mode enumeration of #241) and
         * the published subset is used instead. */
        uint32_t denominator = (uint32_t)(requested >> 32);
        uint32_t numerator = (uint32_t)requested;
        unsigned int i;

        if (capability_flags & PENTAX_CONDITION_CAN_CHANGE_TV)
                return 1;
        if (!(capability_flags & PENTAX_CONDITION_BULB_TIMER))
                return 0;
        /* Only the whole-second timer layout is a Bulb/seconds entry: denominator
         * 1.  A plain "1/N" shutter speed has numerator 1 and a large
         * denominator, so it never matches here. */
        if (denominator != 1 || numerator == 0)
                return 0;
        if (advertised_count == 0 || !advertised_seconds)
                return pentax_shutter_value_is_bulb_seconds (requested);
        for (i = 0; i < advertised_count; i++)
                if (advertised_seconds[i] == numerator)
                        return 1;
        return 0;
}

int
pentax_bulb_action_mode_supported (uint32_t exposure_mode)
{
	/* Image Transmitter 2's release-mode selection uses 2 for B, lens-B
	 * and Astro Tracer when the camera-timed Bulb flag is clear.  Keep this
	 * predicate small and explicit: the generic action must never send a
	 * held-shutter command in an ordinary M/Tv/Av mode. */
	return exposure_mode == PENTAX_EXP_MODE_BULB ||
	       exposure_mode == PENTAX_EXP_MODE_BULB_LENS ||
	       exposure_mode == PENTAX_EXP_MODE_ASTROTRACER;
}

uint32_t
pentax_bulb_hold_to_seconds (uint64_t start_ms, uint64_t now_ms)
{
	/* A monotonic clock should never go backwards, but the caller supplies both
	 * values and a wrapped or zeroed start timestamp must not turn into a huge
	 * or negative duration. */
	uint64_t hold_ms = now_ms > start_ms ? now_ms - start_ms : 0;
	uint32_t seconds = (uint32_t) ((hold_ms + 500) / 1000);

	return seconds < 1 ? 1 : seconds;
}

uint64_t
pentax_whole_second_shutter_value (uint32_t seconds)
{
	return ((uint64_t) 1 << 32) | seconds;
}

/* The exact second-counts the K-3 III publishes in a populated shutter list,
 * read from the device's own list payload:
 *   RD:0;V:55;R:...,00-01,00-02,00-03,00-04,00-05,00-06,00-08,00-10,00-13,
 *        00-15,00-20,00-25,00-30,...
 * The device renders these as "00-NN"; libgphoto2's own formatter renders the
 * same wire values as "MM:SS". */
const uint32_t pentax_bulb_list_seconds[PENTAX_BULB_LIST_SECONDS_COUNT] = {
	1, 2, 3, 4, 5, 6, 8, 10, 13, 15, 20, 25, 30
};

int
pentax_shutter_list_may_synthesise_bulb (uint32_t model_no,
	uint16_t usb_product)
{
	/* Only the colour K-3 III: the published second-counts were read from its
	 * own populated list.  The Monochrome has a distinct IT2 model number and
	 * remains outside this hardware-derived synthesis gate. */
	return model_no == PENTAX_MODEL_K3_MARK_III && usb_product == 0x0189;
}

int
pentax_shutter_value_is_bulb_seconds (uint64_t value)
{
	uint32_t denominator = (uint32_t)(value >> 32);
	uint32_t numerator = (uint32_t)value;
	unsigned int i;

	/* Only the whole-second timer layout counts: denominator 1 with a
	 * numerator in the published set.  A plain "1/N" shutter speed has
	 * numerator 1 and a large denominator, which must not match. */
	if (denominator != 1)
		return 0;
	for (i = 0; i < PENTAX_BULB_LIST_SECONDS_COUNT; i++)
		if (pentax_bulb_list_seconds[i] == numerator)
			return 1;
	return 0;
}

int
pentax_bulb_action_model_supported (uint32_t model_no, uint16_t usb_product)
{
	/* The standard K-3 III passed two direct-PC B-mode start/stop captures.
	 * Keep the Monochrome out until it has its own hardware pass.  The later
	 * IT2 2625 model gate gives it model 78550, so do not let the generic
	 * capability fallback accidentally enable the action. */
	if (model_no == PENTAX_MODEL_K3_MARK_III)
		return usb_product == 0x0189;
	if (model_no == PENTAX_MODEL_K3_MARK_III_MONOCHROME)
		return 0;
	return pentax_model_capabilities (model_no) != NULL;
}

unsigned int
pentax_expected_extra_candidates (const unsigned char *data, size_t size)
{
	/* IMAGE Transmitter 2 WritingFormatSetting: value 2 is RAW+JPEG and
	 * advertises a second output.  This remains a diagnostic/advisory helper;
	 * the capture path must reconcile actual candidates rather than trust a
	 * stale condition. */
	if (!data || size < 528)
		return 0;
	return pentax_get_u32le (data + 524) ==
		PTP_PENTAX_WRITING_FORMAT_RAW_JPEG ? 1U : 0U;
}

int
pentax_capture_cleanup_decision (int capture_accepted)
{
	return capture_accepted ? PENTAX_CAPTURE_CLEANUP_PRESERVE_CANDIDATE :
		PENTAX_CAPTURE_CLEANUP_ABORT;
}

int
pentax_capture_output_obligation_resolved (int capture_accepted,
	int primary_published, int all_expected_outputs_published)
{
	return !capture_accepted || (primary_published && all_expected_outputs_published);
}

int
pentax_candidate_output_published (int transfer_succeeded, int filename_known,
	int filesystem_publication_succeeded)
{
	return transfer_succeeded && filename_known && filesystem_publication_succeeded;
}

int
pentax_capture_initiate_response_ambiguous (uint16_t response)
{
	return response >= 0x02f9 && response <= 0x02ff;
}

int
pentax_capture_output_contract_known (const unsigned char *data, size_t size)
{
	uint32_t format;
	if (!data || size < 528)
		return 0;
	format = pentax_get_u32le (data + 524);
	return format <= PTP_PENTAX_WRITING_FORMAT_TIFF;
}

PentaxAdmissionBlockReason
pentax_admission_block_reason (const unsigned char *data, size_t size,
	PentaxAdmissionPolicy policy)
{
	uint32_t activity, capture, candidate;
	if (!data || size < 508)
		return PENTAX_ADMISSION_BLOCK_UNREADABLE;
	activity = pentax_get_u32le(data + 104);
	capture = pentax_get_u32le(data + 32);
	candidate = pentax_get_u32le(data + 36);
	if (policy == PENTAX_ADMISSION_STRICT &&
	    (activity & PENTAX_CONDITION_ACTIVITY_UNSAFE))
		return PENTAX_ADMISSION_BLOCK_UNSAFE_ACTIVITY;
	if (capture == 1)
		return PENTAX_ADMISSION_BLOCK_TRANSFER_CANDIDATE_AVAILABLE;
	if (candidate)
		return PENTAX_ADMISSION_BLOCK_SELECTOR_PRESENT;
	return PENTAX_ADMISSION_BLOCK_NONE;
}

int
pentax_admission_probe_ok (const unsigned char *data, size_t size,
	PentaxAdmissionPolicy policy)
{
	return pentax_admission_block_reason(data, size, policy) ==
		PENTAX_ADMISSION_BLOCK_NONE;
}

const char *
pentax_admission_block_reason_name (PentaxAdmissionBlockReason reason)
{
	switch (reason) {
	case PENTAX_ADMISSION_BLOCK_NONE: return "none";
	case PENTAX_ADMISSION_BLOCK_UNREADABLE: return "conditions-unreadable";
	case PENTAX_ADMISSION_BLOCK_UNSAFE_ACTIVITY: return "unsafe-activity";
	case PENTAX_ADMISSION_BLOCK_TRANSFER_CANDIDATE_AVAILABLE:
		return "transfer-candidate-available";
	case PENTAX_ADMISSION_BLOCK_SELECTOR_PRESENT: return "selector-present";
	case PENTAX_ADMISSION_BLOCK_OUTPUT_UNRESOLVED:
		return "output-obligation-unresolved";
	}
	return "unknown";
}

int
pentax_recovery_probe_can_clear (PentaxAdmissionBlockReason reason,
	int capture_output_pending)
{
	return reason == PENTAX_ADMISSION_BLOCK_NONE && !capture_output_pending;
}

/* A capture_output_pending flag only records that this process once sent a
 * shutter it did not see fully published. It is bookkeeping, not a measurement
 * of the camera, so on its own it can never discharge: an abandoned request
 * (a capture-wait timeout, a cancelled wait, a transport error after the
 * response was lost) leaves it set forever and every later shutter is refused
 * with output-obligation-unresolved until the process restarts.
 *
 * Device evidence, Clog_000250 on o-v15r, 2026-10-06: capture 4 was a normal
 * Manual request that timed out after 66 s while the camera went on to write
 * and report SP_0240.jpg as a success. Captures 5 and 6 were then refused
 * pre-shutter with field32=0x00000000 field36=0x00000000 - the camera owed
 * nothing at all. The block was produced entirely by our own stale flag.
 *
 * This decides when the camera itself positively contradicts that flag, so the
 * caller can release it. Only a complete and readable idle frame with no active
 * exposure (+32) and no candidate on the body (+36) counts as that
 * contradiction; anything ambiguous keeps the obligation latched, which is the
 * fail-closed behaviour the gate was built for. A frame that really did land
 * without being downloaded still shows up as a candidate, so it is claimed as an
 * orphan by pentax_orphan_candidate_claimable rather than silently dropped. */
int
pentax_output_obligation_releasable (PentaxAdmissionBlockReason camera_reason,
	int own_capture_in_flight, uint32_t camera_capture,
	uint32_t camera_candidate)
{
	/* A capture we are still serving owns whatever the camera might owe. */
	if (own_capture_in_flight)
		return 0;
	/* Unreadable conditions, an active camera operation or a candidate still
	 * on the body are all reasons to keep waiting, not to forget. */
	if (camera_reason != PENTAX_ADMISSION_BLOCK_NONE)
		return 0;
	/* Require the explicit zero the camera reports, rather than relying on
	 * which non-zero values the admission predicate happens to single out. */
	if (camera_capture || camera_candidate)
		return 0;
	return 1;
}

/* Issue #175: "recover-output-with-ownership" was printed for every
 * candidate-bearing block, but nothing ever claimed the candidate, so a single
 * lost frame latched the gate for the rest of the session. This is the policy
 * half of that recovery: it says only whether an orphan may be claimed, never
 * how. A candidate is claimable when
 *
 *   - the block is specifically about a pending/selected output (not unreadable
 *     conditions and not an active camera operation), and
 *   - this process has no capture of its own in flight, so the object cannot
 *     belong to a request we are still serving, and
 *   - a concrete handle was actually observed.
 *
 * The caller still has to prove ownership by transferring and publishing the
 * object before deleting it; a failed claim must leave the fail-closed
 * behaviour untouched. */
int
pentax_orphan_candidate_claimable (PentaxAdmissionBlockReason reason,
	int own_capture_in_flight, uint32_t candidate_handle)
{
	if (own_capture_in_flight)
		return 0;
	if (!candidate_handle)
		return 0;
	/* OUTPUT_UNRESOLVED is deliberately absent: it is only ever derived from
	 * our own capture_output_pending flag, which is the in-flight test above. */
	switch (reason) {
	case PENTAX_ADMISSION_BLOCK_TRANSFER_CANDIDATE_AVAILABLE:
	case PENTAX_ADMISSION_BLOCK_SELECTOR_PRESENT:
		return 1;
	case PENTAX_ADMISSION_BLOCK_NONE:
	case PENTAX_ADMISSION_BLOCK_UNREADABLE:
	case PENTAX_ADMISSION_BLOCK_UNSAFE_ACTIVITY:
	case PENTAX_ADMISSION_BLOCK_OUTPUT_UNRESOLVED:
		break;
	}
	return 0;
}

/* Issue #176 review: the camera object may be deleted if and only if a durable
 * owner has been positively established. An orphan has no other owner, so a
 * disabled destination, an unusable one and a failed write must all leave the
 * object on the camera; otherwise configuration alone switches the original
 * data-loss bug back on. The dual-format path is not an orphan claim: there the
 * bytes are handed to a live caller, so deletion stays allowed. */
int
pentax_orphan_delete_permitted (int orphan_claim, int durable_owner_established)
{
	if (!orphan_claim)
		return 1;
	return !!durable_owner_established;
}

/* Issue #176 follow-up: build the on-disk destination for a claimed orphan.
 * Kept as a pure function so the naming rule is unit-testable without a
 * camera. The camera-side name is sanitised to a single path component so a
 * hostile object name cannot escape the recovery directory, and the capture id
 * makes collisions between separate claims distinguishable. attempt 0 is the
 * first choice; a higher attempt is used only when the destination already
 * exists, so a collision yields a unique durable file instead of overwriting a
 * previously recovered frame (issue #176 review). */
int
pentax_orphan_recovery_path (const char *dir, const char *camera_name,
	unsigned long long capture_id, char *out, size_t out_len)
{
	return pentax_orphan_recovery_path_unique (dir, camera_name, capture_id,
		0, out, out_len);
}

int
pentax_orphan_recovery_path_unique (const char *dir, const char *camera_name,
	unsigned long long capture_id, int attempt, char *out, size_t out_len)
{
	char leaf[96];
	char retry[32];
	size_t j = 0;
	const char *dot;
	const char *base;

	if (!dir || !dir[0] || !camera_name || !camera_name[0] || !out ||
		out_len < 16)
		return 0;
	if (dir[0] != '/')
		return 0;

	/* Use only the final path component, then keep it to safe characters. */
	base = strrchr (camera_name, '/');
	base = base ? base + 1 : camera_name;
	for (; *base && j < sizeof (leaf) - 1; base++) {
		unsigned char c = (unsigned char)*base;

		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			(c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
			c = '_';
		leaf[j++] = (char)c;
	}
	leaf[j] = '\0';
	/* A name consisting only of dots would produce a shared prefix (and, for
	 * "..", a path that is not a new file at all), so strip them and fall
	 * back to a fixed stem if nothing survives. */
	while (j > 0 && leaf[j - 1] == '.')
		leaf[--j] = '\0';
	if (j == 0) {
		snprintf (leaf, sizeof (leaf), "unknown");
		j = strlen (leaf);
	}

	/* Keep the extension last so the recovered file is still openable:
	 * IMGP3794.DNG -> IMGP3794-orphan-<id>.DNG
	 * A repeated claim of the same frame within one capture appends the
	 * attempt so a second recovery cannot overwrite the first. */
	if (attempt > 0) {
		if (snprintf (retry, sizeof (retry), "-retry-%d", attempt) >=
		    (int)sizeof (retry))
			return 0;
	} else {
		retry[0] = '\0';
	}
	dot = strrchr (leaf, '.');
	if (dot && dot != leaf) {
		if (snprintf (out, out_len, "%s/%.*s-orphan-%llu%s%s", dir,
			(int)(dot - leaf), leaf, capture_id, retry, dot) >=
		    (int)out_len)
			return 0;
	} else if (snprintf (out, out_len, "%s/%s-orphan-%llu%s", dir, leaf,
		capture_id, retry) >= (int)out_len) {
		return 0;
	}
	return 1;
}

const char *
pentax_admission_recovery_action (PentaxAdmissionBlockReason reason)
{
	switch (reason) {
	case PENTAX_ADMISSION_BLOCK_NONE: return "";
	case PENTAX_ADMISSION_BLOCK_UNREADABLE: return "re-probe-before-retry";
	case PENTAX_ADMISSION_BLOCK_UNSAFE_ACTIVITY:
		return "hold-shutter; wait-for-idle-without-timed-retry";
	case PENTAX_ADMISSION_BLOCK_TRANSFER_CANDIDATE_AVAILABLE:
	case PENTAX_ADMISSION_BLOCK_SELECTOR_PRESENT:
		return "recover-output-with-ownership";
	case PENTAX_ADMISSION_BLOCK_OUTPUT_UNRESOLVED:
		return "keep-shutter-blocked; recover-output-with-ownership";
	}
	return "fail-closed";
}

static uint16_t
pentax_get_u16le (const unsigned char *data)
{
	return (uint16_t)(data[0] | ((uint16_t)data[1] << 8));
}

/* Issue #322: 0xd02b (focus peaking) and 0xd035 (PC live view) return payloads
 * the generic GetDevicePropDesc unpacker rejects, so _get_Pentax_DirectProperty
 * fell through to "descriptor-parse=failed" plus raw hex.  Both are decoded
 * here only as far as the PTP descriptor header is provable; the vendor bytes
 * that follow are reported verbatim and never interpreted.
 *
 * H1.11 (docs/pentax/evidence/2026-08-21/H1.11/README.md) measured both on a
 * K-1 II fw 1.02, twice, byte-for-byte identical, and ruled that they "must not
 * be normalized, guessed, or exposed as writable widgets".  These parsers honour
 * that: they name the datatype and access the body actually advertises, which
 * is what a caller needs to decide whether a scalar UINT8 assumption is safe,
 * and they stop there.
 *
 * Measured samples:
 *   0xd02b 16 bytes 2bd00440010001020200000040024001
 *     propcode 0xd02b, datatype 0x4004 = ARRAY_MASK|UINT16, getset 0x01,
 *     form 0x00, then 10 vendor bytes.
 *   0xd035  6 bytes 35d000000000
 *     propcode 0xd035, datatype 0x0000 = UNDEF, getset 0x00, form 0x00.
 */
int
pentax_parse_direct_property_descriptor (uint16_t expected_code,
		const unsigned char *data, size_t size,
		PentaxDirectPropertyDescriptor *parsed)
{
	if (!data || !parsed)
		return GP_ERROR_BAD_PARAMETERS;
	/* PropCode, DataType, GetSet and FormFlag are the fixed PTP header.  A
	 * shorter payload has no header to report, so it stays unparsed. */
	if (size < 6)
		return GP_ERROR_CORRUPTED_DATA;
	memset (parsed, 0, sizeof (*parsed));
	parsed->prop_code = pentax_get_u16le (data);
	/* A descriptor naming a different property than was asked for is not this
	 * property's descriptor; reporting it would misattribute the payload. */
	if (parsed->prop_code != expected_code)
		return GP_ERROR_CORRUPTED_DATA;
	parsed->data_type = pentax_get_u16le (data + 2);
	parsed->getset = data[4];
	parsed->form_flag = data[5];
	parsed->is_array = (parsed->data_type & PTP_DTC_ARRAY_MASK) != 0;
	parsed->element_type = parsed->data_type & ~PTP_DTC_ARRAY_MASK;
	parsed->header_bytes = 6;
	/* Everything past the header is vendor-specific and unmeasured.  Keep the
	 * count so a caller can see it exists, but do not decode it. */
	parsed->extension_bytes = (unsigned int)(size - 6);
	return GP_OK;
}

const char *
pentax_direct_property_descriptor_verdict (
		const PentaxDirectPropertyDescriptor *parsed)
{
	if (!parsed)
		return "not-parsed";
	/* 0xd035 advertises datatype 0x0000 with no form: a null placeholder, not
	 * a scalar.  IT2 starts PC live view without a preliminary GET for exactly
	 * this reason (IMAGE_TRANSMITTER_CAPABILITY_MATRIX.md row 0xd035). */
	if (parsed->data_type == PTP_DTC_UNDEF)
		return "null-placeholder; not-a-scalar; use-source-defined-path";
	/* 0xd02b advertises an array of UINT16.  IT2 assumes a UINT8 scalar, so
	 * the assumption is provably wrong on this body and the property must not
	 * be exposed as a writable scalar widget. */
	if (parsed->is_array)
		return "array-payload; scalar-assumption-invalid; withheld";
	return "scalar-descriptor; header-parsed";
}

int
pentax_parse_live_view_geometry (const unsigned char *data, size_t size,
		PentaxLiveViewGeometry *geometry)
{
	PentaxLiveViewGeometry parsed;

	if (!data || !geometry)
		return GP_ERROR_BAD_PARAMETERS;
	if (size < 20)
		return GP_ERROR_CORRUPTED_DATA;
	parsed.area_width = pentax_get_u16le (data + 4);
	parsed.area_height = pentax_get_u16le (data + 6);
	parsed.active_width = pentax_get_u16le (data + 8);
	parsed.active_height = pentax_get_u16le (data + 10);
	parsed.contrast_af_active_width = pentax_get_u16le (data + 12);
	parsed.contrast_af_active_height = pentax_get_u16le (data + 14);
	parsed.contrast_af_spot_width = pentax_get_u16le (data + 16);
	parsed.contrast_af_spot_height = pentax_get_u16le (data + 18);
	if (!parsed.area_width || !parsed.area_height ||
	    (parsed.active_width > parsed.area_width) ||
	    (parsed.active_height > parsed.area_height) ||
	    (parsed.contrast_af_active_width > parsed.area_width) ||
	    (parsed.contrast_af_active_height > parsed.area_height) ||
	    (parsed.contrast_af_spot_width > parsed.contrast_af_active_width) ||
	    (parsed.contrast_af_spot_height > parsed.contrast_af_active_height))
		return GP_ERROR_CORRUPTED_DATA;
	*geometry = parsed;
	return GP_OK;
}

int
pentax_parse_live_view_af_position (const unsigned char *data, size_t size,
		const PentaxLiveViewGeometry *geometry, uint16_t *x, uint16_t *y)
{
	uint16_t parsed_x, parsed_y;

	if (!data || !geometry || !x || !y)
		return GP_ERROR_BAD_PARAMETERS;
	/* Only the exact 8-byte coordinate form is accepted (issue #26).
	 * Longer payloads are rejected: the trailing bytes' meaning is
	 * Unknown-hardware, so accepting 12/16-byte responses would let an
	 * arbitrary frame pass as a coordinate.  Byte 0 must carry the
	 * encoder tag 2 used by pentax_encode_live_view_af_position. */
	if (size != 8)
		return GP_ERROR_CORRUPTED_DATA;
	if (data[0] != 2)
		return GP_ERROR_CORRUPTED_DATA;
	parsed_x = pentax_get_u16le (data + 4);
	parsed_y = pentax_get_u16le (data + 6);
	if ((parsed_x >= geometry->area_width) ||
	    (parsed_y >= geometry->area_height))
		return GP_ERROR_CORRUPTED_DATA;
	*x = parsed_x;
	*y = parsed_y;
	return GP_OK;
}

int
pentax_encode_live_view_af_position (uint16_t x, uint16_t y,
		unsigned char data[8])
{
	if (!data)
		return GP_ERROR_BAD_PARAMETERS;
	memset (data, 0, 8);
	data[0] = 2;
	data[4] = (unsigned char)x;
	data[5] = (unsigned char)(x >> 8);
	data[6] = (unsigned char)y;
	data[7] = (unsigned char)(y >> 8);
	return GP_OK;
}

int
pentax_encode_live_view_zoom (uint16_t x, uint16_t y,
		uint8_t magnification, unsigned char data[12])
{
	if (!data || !magnification)
		return GP_ERROR_BAD_PARAMETERS;
	memset (data, 0, 12);
	data[0] = 4;
	data[4] = (unsigned char)x;
	data[5] = (unsigned char)(x >> 8);
	data[6] = (unsigned char)y;
	data[7] = (unsigned char)(y >> 8);
	data[8] = magnification;
	return GP_OK;
}

int
pentax_live_view_stop_response_ok (uint16_t response)
{
	return (response == 0x2001) || (response == 0xa005);
}

int
pentax_live_view_zoom_fallback (uint8_t requested, uint16_t response,
		uint8_t *fallback)
{
	if (!fallback)
		return GP_ERROR_BAD_PARAMETERS;
	if ((requested != 16) || (response != 0x201c))
		return 0;
	*fallback = 10;
	return 1;
}

static int
pentax_preview_retry_in_budget (unsigned int attempts, unsigned int elapsed_ms)
{
	return attempts < 30 && elapsed_ms < 1500;
}

int
pentax_preview_retry_invalid_jpeg (uint32_t model_no, int jpeg_result,
		int already_retried, unsigned int attempts, unsigned int elapsed_ms)
{
	/* A K-1 II returned 0x2001 and 32428 bytes with no JPEG SOI. IT2
	 * discards an undecodable frame and keeps polling in the same session.
	 * Allow one replacement inside the existing frame acquisition budget. */
	return model_no == PENTAX_MODEL_K1_MARK_II &&
		jpeg_result == GP_ERROR_CORRUPTED_DATA && !already_retried &&
		pentax_preview_retry_in_budget (attempts, elapsed_ms);
}

int
pentax_live_view_frame_should_retry (uint16_t response,
		unsigned int attempts, unsigned int elapsed_ms,
		unsigned int data_size)
{
	/* IT2 identifies 0xa008 as NoUpdateImage.  Thirty attempts at its 33 ms
	 * cadence are permitted, with an independent 1.5 second wall-time cap.
	 *
	 * Issue #86: the K-1 II also returns PTP_RC_GeneralError (0x2002) with a
	 * zero-byte data phase when PC live view has no fresh frame to hand over
	 * (the observed "valid 0x2001 frames -> 0x2002 with 0 bytes" transition).
	 * Treating that as terminal tore the live view down immediately, which is
	 * what took the camera off USB.  Retry it within the same bounded window so
	 * a transient empty frame does not poison the session; a genuinely stuck
	 * stream still times out at the 30-attempt / 1.5 s bound and only then is
	 * the live view restored. */
	if ((response == 0xa008) ||
	    ((response == 0x2002) && (data_size == 0)))
		return pentax_preview_retry_in_budget (attempts, elapsed_ms);
	/* A non-empty 0x2002 (genuine GeneralError with a data phase) is NOT
	 * the K-1 II empty-frame transition; it remains terminal. */
	return 0;
}

int
pentax_model_uses_it2_direct_live_view_start (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);

	/* This is a model capability, not a second runtime implementation.  The
	 * table records the shared IT2 K-1/K-1 II path; all other models remain on
	 * the observed-state path until their own source contract says otherwise. */
	return capabilities && capabilities->uses_it2_direct_live_view_start;
}

int
pentax_parse_conditions (const unsigned char *data, size_t size,
		PentaxConditions *conditions)
{
	PentaxConditions parsed;

	if (!data || !conditions)
		return GP_ERROR_BAD_PARAMETERS;
	/* capability_flags at 504 is the final mandatory field. */
	if (size < PENTAX_CONDITIONS_MIN_SIZE)
		return GP_ERROR_CORRUPTED_DATA;
	memset (&parsed, 0, sizeof (parsed));
	parsed.operation_state = (uint8_t)pentax_get_u32le (data + 24);
	parsed.activity_flags = pentax_get_u32le (data + 104);
	parsed.exposure_step = pentax_get_u32le (data + 168);
	parsed.exposure_mode = pentax_get_u32le (data + 184);
	parsed.user_mode = pentax_get_u32le (data + 40);
	parsed.bulb_timer_seconds = pentax_get_u32le (data + 272);
	parsed.bulb_timer_denominator = pentax_get_u32le (data + 276);
	parsed.aperture_numerator = pentax_get_u32le (data + 280);
	parsed.aperture_denominator = pentax_get_u32le (data + 284);
	parsed.exposure_comp_numerator = (int32_t)pentax_get_u32le (data + 288);
	parsed.exposure_comp_denominator = pentax_get_u32le (data + 292);
	parsed.iso = pentax_get_u32le (data + 312);
	parsed.astro_status_flags = pentax_get_u32le (data + 320);
	parsed.open_av_num = pentax_get_u32le (data + 328);
	parsed.drive_mode = pentax_get_u32le (data + 492);
	/* IT2 offset 120: white balance mode (issue #27). */
	parsed.white_balance = pentax_get_u32le (data + 120);
	/* IT2 offset 196: AF mode; 0 = MF, >0 = an AF mode. */
	parsed.af_mode = pentax_get_u32le (data + 196);
	parsed.capability_flags = pentax_get_u32le (data + 504);
	if (size >= 532) {
		parsed.astro_limit_seconds = pentax_get_u32le (data + 528);
		parsed.has_astro_limit = 1;
	}
	*conditions = parsed;
	return GP_OK;
}

int
pentax_conditions_are_idle (const PentaxConditions *conditions)
{
	if (!conditions)
		return 0;
	return !(conditions->capability_flags & PENTAX_CONDITION_TASK_CHANGING) &&
		!(conditions->activity_flags &
		 (PENTAX_CONDITION_ACTIVITY_SHOOTING |
		  PENTAX_CONDITION_ACTIVITY_PROCESSING));
}

int
pentax_it2_release_mode (uint32_t vendor_ext_version,
	const PentaxConditions *conditions, uint32_t *release_mode)
{
	uint32_t mode;

	if (!conditions || !release_mode)
		return GP_ERROR_BAD_PARAMETERS;
	/* IT2 leaves the release mode at its initial value for extension version
	 * zero (the 645D branch).  The later models derive it from live conditions
	 * before CamAutoFocus and CamRelease send 0x9011. */
	if (vendor_ext_version == 0) {
		*release_mode = 0;
		return GP_OK;
	}
	if (((conditions->exposure_mode == 9) ||
	     (conditions->exposure_mode == 12) ||
	     (conditions->exposure_mode == PENTAX_EXP_MODE_ASTROTRACER)) &&
	    !(conditions->capability_flags & PENTAX_CONDITION_BULB_TIMER))
		mode = 2;
	else if (conditions->activity_flags & PENTAX_CONDITION_ACTIVITY_MOVIE_MODE)
		mode = 3;
	else
		mode = 0;
	/* IT2's continuous-drive cases override the exposure/movie selection. */
	if ((conditions->drive_mode == 4) ||
	    (conditions->drive_mode == 5) ||
	    (conditions->drive_mode == 6))
		mode = 1;
	*release_mode = mode;
	return GP_OK;
}

int
pentax_minimum_focus_displacement (uint32_t open_av_num, int direction,
		int32_t *displacement)
{
	uint64_t magnitude;

	if (!displacement || ((direction != -1) && (direction != 1)))
		return GP_ERROR_BAD_PARAMETERS;
	/* Image Transmitter 2 uses (int)(openAvNum * 2.5 / 3.0).  The
	 * protocol sign convention is inverted relative to the UI: positive
	 * displacement drives the lens toward Far, negative toward Near.
	 * (Re-verified on K-3 III real hardware 2026-09-14: the original
	 * mapping had Near/Far swapped.) */
	magnitude = ((uint64_t)open_av_num * 5U) / 6U;
	if (!magnitude || (magnitude > INT32_MAX))
		return GP_ERROR_CORRUPTED_DATA;
	*displacement = direction > 0 ? -(int32_t)magnitude : (int32_t)magnitude;
	return GP_OK;
}

int
pentax_old_focus_protocol_direction (int direction,
		uint32_t *protocol_direction)
{
	if (!protocol_direction || ((direction != -1) && (direction != 1)))
		return GP_ERROR_BAD_PARAMETERS;
	/* IT2 FocusFineTune (old-focus, opcode 0x9016): protocol direction 0
	 * drives the lens toward Near and 1 toward Far.  The public helper
	 * follows the newer focus helper's semantic convention: +1 is Near and
	 * -1 is Far.  (Re-verified on real hardware 2026-09-14: the 5e5585002
	 * mapping had the two reversed, so MF moved in the wrong sense while AF
	 * was unaffected.) */
	*protocol_direction = direction > 0 ? 0U : 1U;
	return GP_OK;
}

/* #303: the manualfocusdrive widget is a RANGE of -7..7 step 1, so it carries a
 * real magnitude. The old-focus path discarded it and always sent amount=5, which
 * made every slider position move the lens by the same minimum step. IT2
 * FocusFineTune scales the old-path amount by the absolute UI value (amount =
 * |UI value| * 5), so -7 and -1 must not produce the same command.
 *
 * The magnitude is clamped to the widget's own documented span rather than passed
 * through: 0x9016 has a confirmed wedge history on the K-1 II (REAL_HARDWARE_TEST_LOG
 * .md, 2026-08-24), so an out-of-range value from a client must not reach the body
 * as an arbitrarily large amount. */
int
pentax_old_focus_drive_amount (float ui_value, uint32_t *amount)
{
	float magnitude;
	long steps;

	if (!amount)
		return GP_ERROR_BAD_PARAMETERS;
	/* Range is -7..7 step 1; anything wider is a client bug, not a request. */
	if (!(ui_value >= -7.0f) || !(ui_value <= 7.0f))
		return GP_ERROR_BAD_PARAMETERS;
	magnitude = ui_value < 0.0f ? -ui_value : ui_value;
	steps = (long) (magnitude + 0.5f);
	if (steps < 1)
		return GP_ERROR_BAD_PARAMETERS;
	/* The bounds above already cap this at 7, so the amount is 5..35. */
	*amount = (uint32_t) steps * 5U;
	return GP_OK;
}

int
pentax_lookup_model (uint16_t usb_vendor, uint16_t usb_product,
		const char *device_model, uint32_t *model_no, uint32_t *extension_version)
{
	if (!model_no || !extension_version)
		return 0;
	*model_no = 0;
	*extension_version = 0;
	if (!device_model || (usb_vendor != 0x25fb))
		return 0;
	if ((usb_product == 0x0189) &&
	    !strcmp (device_model, "PENTAX K-3 Mark III")) {
		*model_no = PENTAX_MODEL_K3_MARK_III;
		*extension_version = 1;
		return 1;
	}
	/* IT2 2625 checks the more specific Monochrome prefix before the colour
	 * K-3 III prefix and assigns model 78550.  The older local decompile used
	 * only the shorter prefix; retaining that historical result would expose
	 * colour-only controls such as WB colour temperature. */
	if ((usb_product == 0x018f) &&
	    !strncmp (device_model, "PENTAX K-3 Mark III Monochrome",
		strlen ("PENTAX K-3 Mark III Monochrome"))) {
		*model_no = PENTAX_MODEL_K3_MARK_III_MONOCHROME;
		*extension_version = 1;
		return 1;
	}
	if ((usb_product == 0x017f) &&
	    !strncmp (device_model, "PENTAX KP", strlen ("PENTAX KP"))) {
		*model_no = PENTAX_MODEL_KP;
		*extension_version = 1;
		return 1;
	}
	if ((usb_product == 0x017d) &&
	    !strncmp (device_model, "PENTAX K-70", strlen ("PENTAX K-70"))) {
		*model_no = PENTAX_MODEL_K70;
		*extension_version = 1;
		return 1;
	}
	/* The K-1 II declares two product IDs in its own firmware image
	 * (fwdc240b.bin v2.51, offset 0x95f7c): 0x0182 is its mass-storage ID
	 * and 0x0183 its PTP ID, the same split as every other Pentax body (see
	 * the table comment in library.c).  Both have been seen on hardware:
	 * 0x0183 bound correctly, 0x0182 matched nothing and the host fell back
	 * to hardcoded K-3 III abilities (issue #179).
	 *
	 * Accept either so the model resolves from the PTP-reported name rather
	 * than the USB ID alone.  In practice a MSC-mode body either has no PTP
	 * interface at all (we never get here) or reports the same
	 * "PENTAX K-1 Mark II" string, so this is a safety net, not the fix --
	 * the fix is the camera's USB mode setting. */
	if (((usb_product == 0x0183) || (usb_product == 0x0182)) &&
	    !strcmp (device_model, "PENTAX K-1 Mark II")) {
		*model_no = PENTAX_MODEL_K1_MARK_II;
		*extension_version = 1;
		return 1;
	}
	/* IT2 Model setter: 645D uses StartsWith("645D"), model 77320, and is
	 * the only IT2 model with vendor extension version 0.  IT2's IsSupported
	 * matches the bare string "645D" (its manufacturer field is "PENTAX",
	 * not "RICOH IMAGING COMPANY, LTD."), so accept both forms. */
	if ((usb_product == 0x0130) &&
	    (!strcmp (device_model, "645D") ||
	     !strncmp (device_model, "PENTAX 645D", strlen ("PENTAX 645D")))) {
		*model_no = PENTAX_MODEL_645D;
		*extension_version = 0;
		return 1;
	}
	/* IT2 Model setter: 645Z = 77840, StartsWith("645Z"), ext version 1,
	 * isNewTransferMode=false, exp bracket YES, movie NO.  PID from its
	 * own firmware image (fwdc224b.bin v1.30 header). */
	if ((usb_product == 0x0167) &&
	    (!strcmp (device_model, "645Z") ||
	     !strncmp (device_model, "PENTAX 645Z", strlen ("PENTAX 645Z")))) {
		*model_no = PENTAX_MODEL_645Z;
		*extension_version = 1;
		return 1;
	}
	/* IT2 Model setter: KF = 78520.  PID from fwdc245b.bin v1.33 header
	 * (same fb25 <pid> <pid> pattern as KP/645Z). */
	if ((usb_product == 0x018e) &&
	    !strncmp (device_model, "PENTAX KF", strlen ("PENTAX KF"))) {
		*model_no = PENTAX_MODEL_KF;
		*extension_version = 1;
		return 1;
	}
	/* K-3 II is NOT in IT2, so we have no normative reference for it.
	 * Fail-closed: assume the older K-3-generation architecture (old
	 * transfer, old focus 0x9016) until proven otherwise on hardware or
	 * via a newer IT2 build.  Not listed here, so vendor mode stays off. */
	/* IT2 Model setter: K-3 (77760), K-1 (77970), GR III (78350) all use
	 * vendor extension version 1. */
	if ((usb_product == 0x0165) &&
	    !strncmp (device_model, "PENTAX K-3", strlen ("PENTAX K-3"))) {
		*model_no = PENTAX_MODEL_K3;
		*extension_version = 1;
		return 1;
	}
	if ((usb_product == 0x0179) &&
	    !strncmp (device_model, "PENTAX K-1", strlen ("PENTAX K-1"))) {
		*model_no = PENTAX_MODEL_K1;
		*extension_version = 1;
		return 1;
	}
	if ((usb_product == 0x210f) &&
	    !strncmp (device_model, "RICOH GR III", strlen ("RICOH GR III"))) {
		*model_no = PENTAX_MODEL_GR_III;
		*extension_version = 1;
		return 1;
	}
	return 0;
}

int
pentax_model_uses_new_focus (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);

	return capabilities &&
		capabilities->focus_family == PENTAX_FOCUS_FAMILY_NEW;
}

/* IT2 capability gates for the properties below.  IT2's UI only exposes
 * these controls when the per-model flag is set; on other models the
 * property exists in the protocol but the camera answers with an OK
 * response and an EMPTY data phase (verified on K-1 II hardware), which
 * surfaces as GP_ERROR_CORRUPTED_DATA.  Fail closed instead.
 *
 * Exposure bracketing (0xd014/0xd015): _isExpBracketSupport is set only
 * for K-3 III family and 645Z.  The capability table has a 645Z entry
 * (PID 0x0167), so both are covered.  Composition adjustment (0xd02a) is
 * source-authorised only for the K-3 III family and KP.
 * Movie mode setting (0xd039): _isMovieSettingSupported only for the
 * K-3 III family; IsMovieSupported alone also covers bodies that accept
 * the movie *state* but not remote movie *settings*.
 * PC live view (0xd035) is source-authorised only for the K-3 III family. */

/* IT2 capability metadata for the generic controls below. Keep the matrix in
 * one place so adding a model is a data change rather than another scattered
 * model-number branch. The source-only flags mirror the IT2 2625 model
 * setter; the existing runtime predicates still fail closed until each
 * operation has independent qualification. */
static const PentaxModelCapabilities pentax_model_capability_table[] = {
	{ .model_no = PENTAX_MODEL_K1_MARK_II,
	  .focus_family = PENTAX_FOCUS_FAMILY_OLD,
	  .supports_dual_slot = 1,
	  .supports_new_transfer = 1,
	  .supports_movie = 1,
	  .uses_it2_direct_live_view_start = 1,
	  .supports_card_writing_mode = 1,
	  .supports_writing_file_format = 1,
	  .answers_undeclared_generic_props = 1 },
	{ .model_no = PENTAX_MODEL_K3_MARK_III,
	  .focus_family = PENTAX_FOCUS_FAMILY_NEW,
	  .supports_dual_slot = 1,
	  .supports_new_transfer = 1,
	  .supports_movie = 1,
	  .supports_movie_sub_image = 1,
	  .supports_tv_bracket = 1,
	  .supports_av_bracket = 1,
	  .k3iii_family = 1,
	  .supports_exp_bracket = 1,
	  .supports_composition_adjust = 1,
	  .supports_movie_setting = 1,
	  .supports_aperture_keep = 1,
	  .supports_pc_live_view = 1,
	  .supports_cross_process = 1,
	  .supports_card_writing_mode = 1,
	  .supports_writing_file_format = 1,
	  .supports_color_temperature = 1,
	  .supports_ci_detail = 1,
	  .supports_self_timer_continuous_new = 1,
	  .supports_remote_continuous_new = 1,
	  .supports_slot_change = 1 },
	{ .model_no = PENTAX_MODEL_K3_MARK_III_MONOCHROME,
	  .focus_family = PENTAX_FOCUS_FAMILY_NEW,
	  .supports_dual_slot = 1,
	  .supports_new_transfer = 1,
	  .supports_movie = 1,
	  .supports_movie_sub_image = 1,
	  .supports_tv_bracket = 1,
	  .supports_av_bracket = 1,
	  .k3iii_family = 1,
	  .supports_exp_bracket = 1,
	  .supports_composition_adjust = 1,
	  .supports_movie_setting = 1,
	  .supports_aperture_keep = 1,
	  .supports_pc_live_view = 1,
	  .supports_card_writing_mode = 1,
	  .supports_writing_file_format = 1,
	  .supports_ci_detail = 1,
	  .supports_self_timer_continuous_new = 1,
	  .supports_remote_continuous_new = 1,
	  .supports_slot_change = 1,
	  .is_monochrome = 1 },
	{ .model_no = PENTAX_MODEL_KP,
	  .focus_family = PENTAX_FOCUS_FAMILY_NEW,
	  .supports_new_transfer = 1,
	  .supports_tv_bracket = 1,
	  .supports_av_bracket = 1,
	  .supports_movie = 1,
	  .supports_composition_adjust = 1 },
	{ .model_no = PENTAX_MODEL_K70,
	  .focus_family = PENTAX_FOCUS_FAMILY_OLD,
	  .supports_new_transfer = 1,
	  .supports_movie = 1 },
	{ .model_no = PENTAX_MODEL_K3,
	  .focus_family = PENTAX_FOCUS_FAMILY_OLD,
	  .supports_dual_slot = 1,
	  .supports_card_writing_mode = 1 },
	{ .model_no = PENTAX_MODEL_K1,
	  .focus_family = PENTAX_FOCUS_FAMILY_OLD,
	  .supports_dual_slot = 1,
	  .supports_new_transfer = 1,
	  .supports_movie = 1,
	  .uses_it2_direct_live_view_start = 1,
	  .supports_card_writing_mode = 1,
	  .supports_writing_file_format = 1 },
	{ .model_no = PENTAX_MODEL_GR_III,
	  .focus_family = PENTAX_FOCUS_FAMILY_NEW,
	  .supports_new_transfer = 1,
	  .supports_tv_bracket = 1,
	  .supports_av_bracket = 1,
	  .supports_movie = 1 },
	{ .model_no = PENTAX_MODEL_645D,
	  .focus_family = PENTAX_FOCUS_FAMILY_OLD,
	  .supports_dual_slot = 1,
	  .supports_card_writing_mode = 1 },
	{ .model_no = PENTAX_MODEL_645Z,
	  .focus_family = PENTAX_FOCUS_FAMILY_OLD,
	  .supports_dual_slot = 1,
	  .supports_exp_bracket = 1,
	  .supports_card_writing_mode = 1 },
	{ .model_no = PENTAX_MODEL_KF,
	  .focus_family = PENTAX_FOCUS_FAMILY_OLD,
	  .supports_new_transfer = 1,
	  .supports_movie = 1 }
};

const PentaxModelCapabilities *
pentax_model_capabilities (uint32_t model_no)
{
	unsigned int i;

	for (i = 0; i < ARRAYSIZE (pentax_model_capability_table); i++)
		if (pentax_model_capability_table[i].model_no == model_no)
			return &pentax_model_capability_table[i];
	return NULL;
}

int
pentax_model_supports_exp_bracket (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);
	return capabilities && capabilities->supports_exp_bracket;
}

int
pentax_model_supports_composition_adjust (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);
	return capabilities && capabilities->supports_composition_adjust;
}

int
pentax_model_supports_movie_setting (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);
	return capabilities && capabilities->supports_movie_setting;
}

int
pentax_model_supports_pc_live_view (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);
	return capabilities && capabilities->supports_pc_live_view;
}

/* The K-1 II advertises only five entries in DeviceInfo.DeviceProps
 * (5001, 5011, d303, d406, d407) where the K-3 III advertises thirty-five, so
 * every generic control libgphoto2 builds from that list is missing on this
 * body.  Direct GetDevicePropDesc reads prove several of them are in fact
 * present and settable: 0x5010 (exposure compensation) returns INT16,
 * GETANDSET, form=Enumeration with enum-count=31, and 0x5005 (white balance)
 * returns UINT16, GETANDSET, form=Enumeration with enum-count=18 (evidence:
 * docs/evidence/benro-connect-crash-20261010/raw/Clog_000276.txt, K-1 II
 * segments, our pentaxprop5005/pentaxprop5010 audit widgets).  The omission is
 * therefore a declaration gap rather than a hardware limitation.  Callers must
 * still name the specific properties this body is known to honour. */
int
pentax_model_answers_undeclared_generic_props (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);
	return capabilities && capabilities->answers_undeclared_generic_props;
}

/* Cross process (d02c): the HW finding that writes work once CI mode d020 is
 * set to cross process came from a K-3 III family body.  On a K-1 II the
 * property GET returns PTP_RC_DevicePropNotSupported and SET returns
 * PTP_RC_AccessDenied even with d020=10 (evidence: docs/pentax/evidence/
 * 2026-09-02/k1ii-d02c-probe.log), so fail closed on the k3iii family only. */
int
pentax_model_supports_cross_process (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);
	return capabilities && capabilities->supports_cross_process;
}

/* Card writing mode (0x9004): the source model matrix marks _isDualSlot
 * true for the K-1 family, K-3 family and 645D/645Z, and false for KP,
 * K-70, GR III and G900SE.  The SD-writing-mode UI is only
 * reachable on dual-slot bodies; fail closed on the single-slot set. */
int
pentax_model_supports_card_writing_mode (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);
	return capabilities && capabilities->supports_card_writing_mode;
}

/* Writing file format (0xd01b): the IT2 payload layout for the K-1 / K-1 II /
 * K-3 III family is the 10-byte form (byte 0 = 6, bytes 4/5 = file format,
 * byte 7 = JPEG quality, byte 8 = RAW kind, byte 9 = card slot).  The KP
 * uses a different 11-byte layout and the K-3 II is not in IT2 at all, so
 * fail closed on this source-authorised family only (issues #54 and #55). */
int
pentax_model_supports_writing_file_format (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);
	return capabilities && capabilities->supports_writing_file_format;
}

/* Color-temperature white-balance value (0xd018): the source capability
 * matrix authorises it only for the colour K-3 III model (78420).  The
 * Monochrome model 78550 explicitly disables this control. The property is a
 * plain UINT16 device-property write.
 * Fail closed on the k3iii family only (issue #102). */
int
pentax_model_supports_color_temperature (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);
	return capabilities && capabilities->supports_color_temperature;
}

/* IMAGE Transmitter 2's ColorTempDlgWindow is a Slider with
 * Minimum=2500, Maximum=10000, and SmallChange=10 (the same values are
 * recovered from the 2.6.2.5 BAML).  The MtpDevice.WBColorTemp setter
 * serializes the selected value as a UINT16 for 0xd018.  Keep this domain
 * explicit because the device descriptor is form-less and cannot validate
 * an arbitrary text-widget value. */
int
pentax_color_temperature_value_is_source_valid (uint16_t value)
{
	return value >= 2500U && value <= 10000U && (value % 10U) == 0U;
}

/* Detailed Custom Image parameters (0xd021-0xd029): the source capability
 * matrix authorises them for the K-3 III family, including model 78550. Each
 * is a single-byte device-property write with camera-defined signedness. Fail
 * closed on other model families (issue #67). */
int
pentax_model_supports_ci_detail (uint32_t model_no)
{
	const PentaxModelCapabilities *capabilities =
		pentax_model_capabilities (model_no);
	return capabilities && capabilities->supports_ci_detail;
}

/* Map imageformat labels to the 0xd01b bytes 4/5 values defined by the IT2
 * WritingFormatSetting contract.  PEF/DNG are not choices in this control:
 * IT2 selects that raw container independently through RawKind (payload byte
 * 8 / conditions offset 144). */
int
pentax_wff_format_byte (const char *value)
{
	if (!value)
		return -1;
	if (!strcmp (value, "JPEG"))
		return PTP_PENTAX_WRITING_FORMAT_JPEG;
	if (!strcmp (value, "RAW"))
		return PTP_PENTAX_WRITING_FORMAT_RAW;
	if (!strcmp (value, "RAW+JPEG"))
		return PTP_PENTAX_WRITING_FORMAT_RAW_JPEG;
	if (!strcmp (value, "TIFF"))
		return PTP_PENTAX_WRITING_FORMAT_TIFF;
	return -1;
}

/* The source-defined TIFF value belongs to the WritingFormatSetting enum,
 * but the current modern-family widget contract deliberately exposes only
 * JPEG, RAW and RAW+JPEG.  Keep that model-and-value gate testable outside
 * config.c so a future control alias cannot accidentally re-enable TIFF or
 * collapse the K-5 II legacy path into the IT2 path. */
int
pentax_wff_format_supported (uint32_t model_no, const char *value)
{
	int format;

	if (!pentax_model_supports_writing_file_format (model_no))
		return 0;
	format = pentax_wff_format_byte (value);
	return format == PTP_PENTAX_WRITING_FORMAT_JPEG ||
		format == PTP_PENTAX_WRITING_FORMAT_RAW ||
		format == PTP_PENTAX_WRITING_FORMAT_RAW_JPEG;
}

/* RawKind is the source-defined PEF/DNG selector in 0xd01b byte 8.  Do not
 * accept ShootingFormat values here: those are a different enum domain. */
int
pentax_wff_raw_kind_byte (const char *value)
{
	if (!value)
		return -1;
	if (!strcmp (value, "PEF"))
		return PTP_PENTAX_RAW_KIND_PEF;
	if (!strcmp (value, "DNG"))
		return PTP_PENTAX_RAW_KIND_DNG;
	return -1;
}

const char *
pentax_wff_raw_kind_label (uint8_t raw_kind)
{
	switch (raw_kind) {
	case PTP_PENTAX_RAW_KIND_PEF: return "PEF";
	case PTP_PENTAX_RAW_KIND_DNG: return "DNG";
	default: return NULL;
	}
}

/* Validate the two forms observed for the IT2 0xd01b compound payload.
 * Ten bytes carry the ordinary fields; eleven bytes add current-slot state.
 * The first byte is the source-defined payload marker, and the format and
 * JPEG-quality fields must be in the source-defined domains.  Unrelated
 * fields are deliberately not interpreted here and are preserved verbatim by
 * the caller. */
int
pentax_wff_payload_is_valid (const unsigned char *payload, size_t size)
{
	if (!payload || (size != 10 && size != 11))
		return 0;
	if (payload[0] != (unsigned char)(size - 4))
		return 0;
	if (payload[4] > PTP_PENTAX_WRITING_FORMAT_TIFF ||
		payload[5] > PTP_PENTAX_WRITING_FORMAT_TIFF)
		return 0;
	if (payload[7] > 2)
		return 0;
	return 1;
}

/* Apply one IT2 field change to an already validated compound payload.  These
 * helpers make the preservation rule explicit and unit-testable: generic
 * imageformat changes touch only bytes 4/5, while raw-container changes touch
 * only byte 8. */
int
pentax_wff_set_format (unsigned char *payload, size_t size, const char *value)
{
	int format;

	if (!pentax_wff_payload_is_valid (payload, size))
		return -1;
	format = pentax_wff_format_byte (value);
	if (format < 0)
		return -1;
	payload[4] = (unsigned char)format;
	payload[5] = (unsigned char)format;
	return 0;
}

int
pentax_wff_set_raw_kind (unsigned char *payload, size_t size,
	const char *value)
{
	int raw_kind;

	if (!pentax_wff_payload_is_valid (payload, size))
		return -1;
	raw_kind = pentax_wff_raw_kind_byte (value);
	if (raw_kind < 0)
		return -1;
	payload[8] = (unsigned char)raw_kind;
	return 0;
}

/* Map the generic imagequality label to the 0xd01b byte-7 JPEG-quality value
 * defined by the IT2 writing-file-format contract:
 *   0 = fine (3-star), 1 = normal (2-star), 2 = basic (1-star).
 * Returns -1 for an unknown label so callers can fail closed.  Centralised
 * here (rather than inlined in config.c) so the encoding is unit-testable and
 * cannot drift from the documented intent (issue #71 / #55). */
int
pentax_wff_quality_byte (const char *value)
{
	if (!value)
		return -1;
	if (!strcmp (value, "fine"))
		return 0;
	if (!strcmp (value, "normal"))
		return 1;
	if (!strcmp (value, "basic"))
		return 2;
	return -1;
}

static int
pentax_capture_buffer_reserve (PentaxCaptureBuffer *buffer, size_t required)
{
	size_t capacity;
	unsigned char *data;

	if (required > pentax_capture_max_file_size())
		return GP_ERROR_FIXED_LIMIT_EXCEEDED;
	if (required <= buffer->capacity)
		return GP_OK;
	capacity = buffer->capacity ? buffer->capacity : 1024U * 1024U;
	while (capacity < required) {
		if (capacity > pentax_capture_max_file_size() / 2) {
			capacity = pentax_capture_max_file_size();
			break;
		}
		capacity *= 2;
	}
	data = realloc (buffer->data, capacity);
	if (!data)
		return GP_ERROR_NO_MEMORY;
	buffer->data = data;
	buffer->capacity = capacity;
	return GP_OK;
}

int
pentax_capture_buffer_write (PentaxCaptureBuffer *buffer,
		const unsigned char *data, size_t size)
{
	size_t end;
	int ret;

	if (!buffer || (!data && size))
		return GP_ERROR_BAD_PARAMETERS;
	if (size > pentax_capture_max_file_size() - buffer->offset)
		return GP_ERROR_FIXED_LIMIT_EXCEEDED;
	end = buffer->offset + size;
	ret = pentax_capture_buffer_reserve (buffer, end);
	if (ret < GP_OK)
		return ret;
	if (buffer->offset > buffer->size)
		memset (buffer->data + buffer->size, 0, buffer->offset - buffer->size);
	if (size)
		memcpy (buffer->data + buffer->offset, data, size);
	buffer->offset = end;
	if (end > buffer->size)
		buffer->size = end;
	return GP_OK;
}

int
pentax_capture_buffer_seek (PentaxCaptureBuffer *buffer, unsigned int operation,
		int32_t displacement)
{
	int64_t base, destination;

	if (!buffer)
		return GP_ERROR_BAD_PARAMETERS;
	switch (operation) {
	case 4: base = 0; break;
	case 5: base = (int64_t)buffer->offset; break;
	case 6: base = (int64_t)buffer->size; break;
	default: return GP_ERROR_BAD_PARAMETERS;
	}
	destination = base + displacement;
	if ((destination < 0) || ((uint64_t)destination > pentax_capture_max_file_size()))
		return GP_ERROR_BAD_PARAMETERS;
	buffer->offset = (size_t)destination;
	return GP_OK;
}

int
pentax_candidate_filename (const unsigned char *data, uint32_t size,
		char *filename, size_t filename_size)
{
	size_t characters, i, output = 0;

	if (!data || (size < 4) || !filename || (filename_size < 2))
		return GP_ERROR_BAD_PARAMETERS;
	characters = data[3];
	if ((characters > (size - 4) / 2) || !characters)
		return GP_ERROR_CORRUPTED_DATA;
	for (i = 0; i < characters; i++) {
		uint16_t character = data[4 + i * 2] | ((uint16_t)data[5 + i * 2] << 8);
		if (!character)
			break;
		if ((character < 0x20) || (character > 0x7e) ||
		    (character == '/') || (character == '\\'))
			return GP_ERROR_CORRUPTED_DATA;
		if (output + 1 >= filename_size)
			return GP_ERROR_FIXED_LIMIT_EXCEEDED;
		filename[output++] = (char)character;
	}
	if (!output)
		return GP_ERROR_CORRUPTED_DATA;
	filename[output] = '\0';
	if (!strcmp (filename, ".") || !strcmp (filename, ".."))
		return GP_ERROR_CORRUPTED_DATA;
	return GP_OK;
}

static int
pentax_image_extension_equal (const char *left, size_t left_size,
	const char *right, size_t right_size)
{
	size_t i;

	if (left_size != right_size)
		return 0;
	for (i = 0; i < left_size; i++)
		if (tolower ((unsigned char)left[i]) !=
		    tolower ((unsigned char)right[i]))
			return 0;
	return 1;
}

static int
pentax_known_image_extension (const char *extension, size_t size)
{
	static const char *known[] = {".jpg", ".jpeg", ".dng", ".pef", ".raw"};
	unsigned int i;

	for (i = 0; i < sizeof (known) / sizeof (known[0]); i++) {
		size_t known_size = strlen (known[i]);
		if (size == known_size &&
		    pentax_image_extension_equal (extension, size,
			known[i], known_size))
			return 1;
	}
	return 0;
}

int
pentax_candidate_is_same_exposure_companion (const char *primary_name,
	const char *candidate_name)
{
	const char *primary_dot;
	const char *candidate_dot;
	size_t primary_stem_size;
	size_t candidate_stem_size;
	size_t primary_extension_size;
	size_t candidate_extension_size;

	if (!primary_name || !candidate_name || !*primary_name || !*candidate_name)
		return 0;
	primary_dot = strrchr (primary_name, '.');
	candidate_dot = strrchr (candidate_name, '.');
	if (!primary_dot || !candidate_dot || primary_dot == primary_name ||
		candidate_dot == candidate_name)
		return 0;
	primary_stem_size = (size_t)(primary_dot - primary_name);
	candidate_stem_size = (size_t)(candidate_dot - candidate_name);
	primary_extension_size = strlen (primary_dot);
	candidate_extension_size = strlen (candidate_dot);
	if (primary_stem_size != candidate_stem_size ||
		memcmp (primary_name, candidate_name, primary_stem_size) != 0)
		return 0;
	if (strcmp (primary_name, candidate_name) == 0)
		return 0;
	if (!pentax_known_image_extension (primary_dot, primary_extension_size) ||
		!pentax_known_image_extension (candidate_dot, candidate_extension_size))
		return 0;
	/* Two candidates with the same format are not the RAW+JPEG companion
	 * obligation; leave that case untouched rather than guessing. */
	return !pentax_image_extension_equal (primary_dot, primary_extension_size,
		candidate_dot, candidate_extension_size);
}

int
pentax_jpeg_bounds (const unsigned char *data, size_t size,
		size_t *offset, size_t *length)
{
	size_t start, p;

	if (!data || !offset || !length)
		return GP_ERROR_BAD_PARAMETERS;
	*offset = 0;
	*length = 0;
	for (start = 0; start + 1 < size; start++)
		if ((data[start] == 0xff) && (data[start + 1] == 0xd8))
			break;
	if (start + 1 >= size)
		return GP_ERROR_CORRUPTED_DATA;

	/* Walk markers instead of byte-scanning for FF D9.  A raw scan stops at the
	 * first FF D9 anywhere in the buffer, which is not necessarily this frame's
	 * terminator: an EXIF APP1 segment may embed a thumbnail carrying its own
	 * SOI/EOI pair, and that inner EOI sits inside the APP1 payload.  The scan
	 * then returns GP_OK with a length ending at the thumbnail, so the caller in
	 * library.c appends that prefix, sets the MIME type and reports success; a
	 * decoder given those bytes renders only the rows that arrived and garbage
	 * below them.  Skipping every length-bearing segment whole finds the
	 * terminator that actually ends this frame; entropy data is scanned for the
	 * next real marker, honouring FF 00 (a stuffed FF, which per ITU-T T.81 must
	 * always follow FF inside a scan so a bare FF D9 cannot occur there) and FF
	 * D0..D7 restart markers.  offset/length keep the original contract: offset
	 * is the SOI position and length runs from that SOI to the EOI, inclusive. */
	p = start + 2;
	while (p + 1 < size) {
		unsigned char marker;

		while ((p < size) && (data[p] != 0xff))
			p++;
		while ((p + 1 < size) && (data[p] == 0xff) && (data[p + 1] == 0xff))
			p++;
		if (p + 1 >= size)
			return GP_ERROR_CORRUPTED_DATA;
		marker = data[p + 1];

		if (marker == 0xd9) {
			*offset = start;
			*length = p + 2 - start;
			return GP_OK;
		}
		/* Another top-level SOI before EOI means the first frame was
		 * incomplete. APP segments (including EXIF thumbnails) are
		 * skipped by length and cannot reach this branch. */
		if (marker == 0xd8)
			return GP_ERROR_CORRUPTED_DATA;
		if ((marker == 0x01) ||
		    ((marker >= 0xd0) && (marker <= 0xd7))) {
			p += 2;
			continue;
		}
		if (marker == 0xda) {
			size_t len;

			if (p + 3 >= size)
				return GP_ERROR_CORRUPTED_DATA;
			len = ((size_t) data[p + 2] << 8) | data[p + 3];
			if ((len < 2) || (p + 2 + len > size))
				return GP_ERROR_CORRUPTED_DATA;
			p += 2 + len;
			/* Entropy data: FF 00 is a stuffed FF, FF Dn is a restart marker
			 * and repeated FF are fill bytes.  Any other FF xx is a real
			 * marker and the loop below re-reads it as one. */
			while (p + 1 < size) {
				if (data[p] != 0xff) {
					p++;
					continue;
				}
				if (data[p + 1] == 0x00) {
					p += 2;
					continue;
				}
				if ((data[p + 1] >= 0xd0) && (data[p + 1] <= 0xd7)) {
					p += 2;
					continue;
				}
				if (data[p + 1] == 0xff) {
					p++;
					continue;
				}
				break;
			}
			continue;
		}
		/* Every remaining marker is length-bearing: skip the whole segment so
		 * an embedded thumbnail's own EOI is never seen as a terminator. */
		{
			size_t len;

			if (p + 3 >= size)
				return GP_ERROR_CORRUPTED_DATA;
			len = ((size_t) data[p + 2] << 8) | data[p + 3];
			if ((len < 2) || (p + 2 + len > size))
				return GP_ERROR_CORRUPTED_DATA;
			p += 2 + len;
		}
	}
	return GP_ERROR_CORRUPTED_DATA;
}

int
pentax_capture_buffer_disown_on_success (PentaxCaptureBuffer *buffer,
		int ownership_result)
{
	if (!buffer)
		return GP_ERROR_BAD_PARAMETERS;
	if (ownership_result < GP_OK)
		return ownership_result;
	buffer->data = NULL;
	buffer->size = 0;
	return ownership_result;
}

static int
pentax_transfer_interrupted (const PentaxTransferOps *operations)
{
	if (operations->is_cancelled &&
	    operations->is_cancelled (operations->user_data))
		return GP_ERROR_CANCEL;
	if (operations->is_timed_out &&
	    operations->is_timed_out (operations->user_data))
		return GP_ERROR_TIMEOUT;
	return GP_OK;
}

int
pentax_transfer_run (PentaxCaptureBuffer *buffer,
		const PentaxTransferOps *operations)
{
	unsigned int command_count = 0;
	int ret;

	if (!buffer || !operations || !operations->get_command ||
	    !operations->get_block || !operations->max_block_size)
		return GP_ERROR_BAD_PARAMETERS;
	for (;;) {
		uint8_t operation = 0;
		int32_t operation_info = 0;

		if (++command_count > 100000U)
			return GP_ERROR_FIXED_LIMIT_EXCEEDED;
		ret = pentax_transfer_interrupted (operations);
		if (ret < GP_OK)
			return ret;
		ret = operations->get_command (operations->user_data, &operation,
			&operation_info);
		if (ret < GP_OK)
			return ret;
		if (command_count == 1) {
			if (operation != 1)
				return GP_ERROR_CORRUPTED_DATA;
			continue;
		}
		if (operation == 1)
			return GP_ERROR_CORRUPTED_DATA;
		if (operation == 2)
			return buffer->size ? GP_OK : GP_ERROR_CORRUPTED_DATA;
		if (operation == 3) {
			uint32_t remaining;

			if (operation_info <= 0)
				return GP_ERROR_CORRUPTED_DATA;
			remaining = (uint32_t)operation_info;
			while (remaining) {
				unsigned char *data = NULL;
				uint32_t request = remaining;
				uint32_t transferred = 0;

				ret = pentax_transfer_interrupted (operations);
				if (ret < GP_OK)
					return ret;
				if (request > operations->max_block_size)
					request = operations->max_block_size;
				ret = operations->get_block (operations->user_data, request,
					&data, &transferred);
				if (ret < GP_OK) {
					free (data);
					return ret;
				}
				if (!data || !transferred || (transferred > request)) {
					free (data);
					return GP_ERROR_CORRUPTED_DATA;
				}
				ret = pentax_capture_buffer_write (buffer, data, transferred);
				free (data);
				if (ret < GP_OK)
					return ret;
				remaining -= transferred;
				if (transferred < request) {
					/* A short block inside a declared
					 * segment leaves the operation
					 * incomplete; the camera will not
					 * resend the missing bytes, so the
					 * image would be silently truncated
					 * (issue #35). */
					return GP_ERROR_CORRUPTED_DATA;
				}
			}
			continue;
		}
		if ((operation >= 4) && (operation <= 6)) {
			ret = pentax_capture_buffer_seek (buffer, operation, operation_info);
			if (ret < GP_OK)
				return ret;
			continue;
		}
		return GP_ERROR_NOT_SUPPORTED;
	}
}

/* Research builds only: the vendor Pentax bodies whose capture flow is
 * authorised by the IMAGE Transmitter 2 model path. Hardware qualification
 * remains a separate gate in the Pentax hardware log; adding a PID here does
 * not turn an untested body into an upstream support claim. See
 * DEVELOPMENT_PLAN.md R0 and issue #19 (K-3 III Monochrome).
 *
 * K-1 (0x0179) is included because IT2 has an exact model gate for model
 * 77970, extension 1, new-transfer mode and the old-focus family. It shares
 * the bounded generic capture path but has not yet had direct hardware
 * qualification in this fork.
 * 0x0182 is the K-1 II's mass-storage product ID (issue #179). It is kept
 * out of this PTP research-capability list because the ability row is
 * intentionally empty; only the PTP product ID 0x0183 may advertise these
 * controls. */
int
pentax_pid_is_research_capable (unsigned int pid)
{
	return (pid == 0x0179) || /* K-1 */
	       (pid == 0x0183) || /* K-1 II PTP mode */
	       (pid == 0x0189) || /* K-3 III */
	       (pid == 0x018f);   /* K-3 III Monochrome */
}

/* A stalled camera (no bytes for a while) is a different failure from one
 * legitimately streaming a huge image for a long time; only the former should
 * trip the short bound (issue #38). The stall check must run before the
 * ceiling so a wedged stream cannot hide behind the absolute budget. */
int
pentax_transfer_timeout_reason (unsigned long long total_ms, unsigned long long idle_ms)
{
	if (idle_ms >= PENTAX_TRANSFER_NOPROGRESS_TIMEOUT_MS)
		return PENTAX_TRANSFER_TIMEOUT_STALLED;
	if (total_ms >= PENTAX_TRANSFER_TIMEOUT_MS)
		return PENTAX_TRANSFER_TIMEOUT_CEILING;
	return PENTAX_TRANSFER_TIMEOUT_OK;
}

/* A recovery probe is only meaningful when the conditions blob is complete,
 * no unsafe activity flag is set, and the camera reports it is not in a
 * capture (field 32 != 1). Short-circuiting on size makes this safe to call
 * with (NULL, 0) after an unreadable probe. */
int
pentax_recovery_probe_ok (const unsigned char *data, size_t size)
{
	return pentax_admission_probe_ok (data, size, PENTAX_ADMISSION_STRICT);
}

/* The stale-candidate baseline is the transfer candidate handle recorded in a
 * pre-capture conditions probe: only valid when the blob is complete and the
 * camera reports an active capture (field 32 == 1). A zero result means "no
 * usable baseline", which callers treat as "proceed without the check"
 * (issue #34). */
uint32_t
pentax_stale_candidate_baseline (const unsigned char *data, size_t size)
{
	if (!data || (size < PENTAX_CONDITIONS_MIN_SIZE))
		return 0;
	if (pentax_get_u32le (data + 32) != 1)
		return 0;
	return pentax_get_u32le (data + 36);
}

/* Decision for a reused session whose camera state we can only observe, not
 * control: unreadable/short blobs and unsafe activity both force recovery;
 * a non-zero candidate handle means the previous capture's transfer is still
 * pending and must be recovered or refused before capturing (issue #33). */
PentaxReconcileDecision
pentax_reconcile_conditions (const unsigned char *data, size_t size, uint32_t *candidate_out)
{
	if (!data || (size < PENTAX_CONDITIONS_MIN_SIZE))
		return PENTAX_RECONCILE_UNREADABLE;
	uint32_t activity = pentax_get_u32le (data + 104);
	uint32_t candidate = pentax_get_u32le (data + 36);
	if (activity & PENTAX_CONDITION_ACTIVITY_UNSAFE)
		return PENTAX_RECONCILE_UNSAFE;
	if (candidate) {
		if (candidate_out)
			*candidate_out = candidate;
		return PENTAX_RECONCILE_STALE_CANDIDATE;
	}
	return PENTAX_RECONCILE_IDLE;
}

/* No capture may exceed the absolute ceiling, whatever the mode math says. */
static unsigned int
pentax_clamp_timeout_ms (uint64_t ms, const char *source)
{
	if (ms > PENTAX_CAPTURE_TIMEOUT_MS_MAX) {
		GP_LOG_E ("Pentax capture budget from %s (%llu ms) exceeds clamp; using %u ms.",
			source, (unsigned long long) ms,
			(unsigned int) PENTAX_CAPTURE_TIMEOUT_MS_MAX);
		return (unsigned int) PENTAX_CAPTURE_TIMEOUT_MS_MAX;
	}
	return (unsigned int) ms;
}

/* Post-exposure processing allowance in milliseconds.
 *
 * This is the time the camera still needs AFTER the shutter closes: RAW
 * conversion, candidate publication, and - when long-exposure noise reduction is
 * enabled - a dark frame of its own, which takes approximately as long again as
 * the exposure. A flat margin cannot cover that. The conditions blob exposes no
 * noise-reduction flag (see the note in the K-3 III capture-budget investigation),
 * so the allowance is sized for the noise-reduction-ON case: one dark frame per
 * exposure, plus the flat margin for conversion and transfer.
 *
 * Over-budgeting is cheap and under-budgeting is not. The capture wait loop
 * returns as soon as the candidate appears, so a generous deadline costs nothing
 * observable on a successful capture; a tight one discards a real photograph.
 * Both observed failures were budget-bound this way: a 70 s bulb gave up at
 * 107.4 s against a 101 s budget, and a 40 s bulb at 71.6 s against 71 s, while
 * the exposure plus dark frame needed roughly twice the exposure. The only real
 * cost is that a genuinely wedged camera takes longer to be declared failed,
 * bounded by the absolute ceiling above.
 *
 * known_exposure_ms is the exposure duration when the conditions actually report
 * one, and zero when the caller is falling back to the base timeout as a proxy.
 * A proxy must not be scaled: doubling a guess would widen the budget for a
 * short pixel-shift composite that needs no such allowance. */
static uint64_t
pentax_processing_allowance_ms (uint64_t known_exposure_ms)
{
        if (known_exposure_ms == 0)
                return PENTAX_CAPTURE_PROCESSING_MARGIN_MS;
        return known_exposure_ms + PENTAX_CAPTURE_PROCESSING_MARGIN_MS;
}

/* Capture timeout budget in milliseconds for the current conditions. The base
 * covers a normal exposure plus processing margin; each special mode widens
 * it, and every result is clamped to the absolute ceiling so no mode can hang
 * the caller for 24 hours. */
unsigned int
pentax_capture_timeout_ms (const PentaxConditions *conditions)
{
	uint64_t timeout = PENTAX_CAPTURE_TIMEOUT_MS_BASE;

	/* Astro shift: honour the camera's own limit when it reports one,
	 * otherwise fall back to base + margin below. */
	if (conditions->astro_status_flags & PENTAX_CONDITION_ASTRO_SHIFT_MODE) {
		uint64_t limit_ms = conditions->has_astro_limit ?
			((uint64_t) conditions->astro_limit_seconds + 1) * 1000 : 0;
		if (limit_ms > timeout)
			timeout = limit_ms;
		/* The camera-reported limit IS the exposure duration, so it can carry a
		 * dark frame; without a reported limit there is no known exposure to
		 * scale and the flat margin still applies. */
		timeout += pentax_processing_allowance_ms (conditions->has_astro_limit ?
			limit_ms : 0);
		timeout = pentax_clamp_timeout_ms (timeout, "astro limit");
	}

	/* Bulb: the timer value, plus an allowance scaled to that same duration.
	 * The timer is the exposure, and long-exposure noise reduction would then
	 * add a dark frame of about the same length again. */
	if (conditions->bulb_timer_seconds > 0) {
		uint64_t bulb_ms = ((uint64_t) conditions->bulb_timer_seconds + 1) * 1000;
		bulb_ms += pentax_processing_allowance_ms (bulb_ms);
		bulb_ms = pentax_clamp_timeout_ms (bulb_ms, "bulb timer");
		if (bulb_ms > timeout)
			timeout = bulb_ms;
	}

	/* Multi-shot: each shot needs its own budget. Base timeout is 60s, so
	 * for pixel shift: 60s * 4 + 30s margin = 270s. */
	if (conditions->activity_flags &
	    (PENTAX_CONDITION_ACTIVITY_MULTI_MODE | PENTAX_CONDITION_ACTIVITY_MULTI_CAPTURE)) {
		uint64_t multi_ms;
		uint64_t known_exposure_ms = 0;
		if (conditions->bulb_timer_seconds > 0) {
			known_exposure_ms = (((uint64_t) conditions->bulb_timer_seconds + 1) *
				1000) * PENTAX_PIXEL_SHIFT_MULTIPLIER;
			multi_ms = known_exposure_ms;
		} else {
			multi_ms = (uint64_t) PENTAX_CAPTURE_TIMEOUT_MS_BASE *
				PENTAX_PIXEL_SHIFT_MULTIPLIER;
		}
		/* Each frame can carry its own dark frame, so the allowance scales with
		 * the total known exposure, not once for the whole composite. */
		multi_ms += pentax_processing_allowance_ms (known_exposure_ms);
		multi_ms = pentax_clamp_timeout_ms (multi_ms, "multi-shot composite");
		if (multi_ms > timeout)
			timeout = multi_ms;
	}

	/* Astro Tracer without a shift limit: honour the camera's own
	 * AstroTracerTimeLimit when it reports one, otherwise base + margin.
	 *
	 * IT2 parity: the "in astro mode"
	 * signal is the exposure-mode dial value (offset 184) == ExpMode.AstroTracer
	 * (20), and the long-exposure budget comes from AstroTracerTimeLimit
	 * (offset 528).  The offset-504 capability bit (PENTAX_CONDITION_ASTROTRACER3)
	 * only says the body CAN do astro; it is not a live-mode indicator, so it
	 * must not gate this budget.  This is model-agnostic and therefore covers
	 * the K-1 II (old-focus) as well as the K-3 III. */
	if (pentax_conditions_in_astro_mode (conditions) &&
	    !(conditions->astro_status_flags & PENTAX_CONDITION_ASTRO_SHIFT_MODE)) {
		uint64_t astro_ms;
		if (conditions->has_astro_limit) {
			astro_ms = ((uint64_t) conditions->astro_limit_seconds + 1) * 1000;
			astro_ms += pentax_processing_allowance_ms (astro_ms);
		} else {
			/* No reported duration: the base is a proxy, not a known exposure. */
			astro_ms = (uint64_t) PENTAX_CAPTURE_TIMEOUT_MS_BASE;
			astro_ms += PENTAX_CAPTURE_PROCESSING_MARGIN_MS;
		}
		astro_ms = pentax_clamp_timeout_ms (astro_ms, "astro tracer");
		if (astro_ms > timeout)
			timeout = astro_ms;
	}

	return (unsigned int) timeout;
}

/* Exposure-phase budget in milliseconds (issue #111): how long the camera
 * needs to complete the exposure itself, before any post-exposure processing
 * or transfer-candidate publication.  This is deliberately separate from
 * pentax_capture_timeout_ms(), which also budgets the post-exposure
 * processing margin: a 120 s Bulb must not spend its entire all-in budget
 * before RAW processing even starts.  The result is clamped to the absolute
 * ceiling so a corrupt camera-reported value cannot wrap. */
unsigned int
pentax_exposure_phase_ms (const PentaxConditions *conditions)
{
	uint64_t exposure_ms = PENTAX_CAPTURE_TIMEOUT_MS_BASE;

	/* Bulb: the timer value is the exposure duration itself.  Add one
	 * second of settle so the candidate is not polled before the shutter
	 * has actually closed.  This is the exposure phase only — post-exposure
	 * processing (RAW conversion, candidate publication) is budgeted
	 * separately by pentax_capture_timeout_ms().
	 *
	 * Issue #120: the camera's own conditions report bulb_timer_seconds as the
	 * exposure duration (offset 272, whole seconds; offset 276 is the TV
	 * denominator, not a timer fraction — confirmed against IT2 which builds a
	 * TimeSpan from offset 272 directly).  The observed "countdown then a short
	 * exposure" symptom in some modes is the camera/app treating the value as a
	 * pre-shot delay; that is firmware behaviour outside this wait budget, so
	 * the budget here correctly sizes to the full timer value. */
	if (conditions->bulb_timer_seconds > 0) {
		uint64_t bulb_ms = ((uint64_t) conditions->bulb_timer_seconds + 1) * 1000;

		bulb_ms = pentax_clamp_timeout_ms (bulb_ms, "bulb exposure");
		if (bulb_ms > exposure_ms)
			exposure_ms = bulb_ms;
	}

	/* Multi-shot: each shot needs its own exposure budget.  Pixel shift is
	 * 4 shots, so the exposure phase is the per-shot budget times the shot
	 * count.  Post-exposure processing is budgeted separately. */
	if (conditions->activity_flags &
	    (PENTAX_CONDITION_ACTIVITY_MULTI_MODE | PENTAX_CONDITION_ACTIVITY_MULTI_CAPTURE)) {
		uint64_t multi_ms;

		if (conditions->bulb_timer_seconds > 0)
			multi_ms = (((uint64_t) conditions->bulb_timer_seconds + 1) * 1000) *
				PENTAX_PIXEL_SHIFT_MULTIPLIER;
		else
			multi_ms = (uint64_t) PENTAX_CAPTURE_TIMEOUT_MS_BASE *
				PENTAX_PIXEL_SHIFT_MULTIPLIER;
		multi_ms = pentax_clamp_timeout_ms (multi_ms, "multi-shot exposure");
		if (multi_ms > exposure_ms)
			exposure_ms = multi_ms;
	}

	/* Astro Tracer: the exposure itself can run up to the camera's own
	 * AstroTracerTimeLimit (offset 528), which IT2 caps the bulb timer at.
	 * Honour that limit so a long astro exposure is not aborted before the
	 * shutter closes.  Model-agnostic (K-1 II and K-3 III alike). */
	if (pentax_conditions_in_astro_mode (conditions)) {
		uint64_t astro_ms;

		if (conditions->has_astro_limit)
			astro_ms = ((uint64_t) conditions->astro_limit_seconds + 1) * 1000;
		else
			astro_ms = (uint64_t) PENTAX_CAPTURE_TIMEOUT_MS_BASE;
		astro_ms = pentax_clamp_timeout_ms (astro_ms, "astro tracer exposure");
		if (astro_ms > exposure_ms)
			exposure_ms = astro_ms;
	}

	return (unsigned int) exposure_ms;
}

PentaxCaptureTimeoutState
pentax_capture_timeout_state (uint32_t activity_flags)
{
	/* Prefer PROCESSING if both bits are present: it proves the camera has
	 * reached the post-exposure phase, whereas the absent candidate merely
	 * says publication has not completed. */
	if (activity_flags & PENTAX_CONDITION_ACTIVITY_PROCESSING)
		return PENTAX_CAPTURE_TIMEOUT_STATE_PROCESSING;
	if (activity_flags & PENTAX_CONDITION_ACTIVITY_SHOOTING)
		return PENTAX_CAPTURE_TIMEOUT_STATE_EXPOSING;
	return PENTAX_CAPTURE_TIMEOUT_STATE_UNKNOWN;
}

PentaxReadiness
pentax_camera_readiness (const unsigned char *data, unsigned int size)
{
	if ((data == NULL) || (size < PENTAX_CONDITIONS_MIN_SIZE))
		return PENTAX_READINESS_UNKNOWN;
	{
		uint32_t activity = pentax_get_u32le (data + 104);
		uint32_t candidate = pentax_get_u32le (data + 36);
		if ((activity & PENTAX_CONDITION_ACTIVITY_UNSAFE) == 0 && !candidate)
			return PENTAX_READINESS_IDLE;
		return PENTAX_READINESS_BUSY;
	}
}

int
pentax_conditions_in_astro_mode (const PentaxConditions *conditions)
{
	if (conditions == NULL)
		return 0;
	/* IT2's authoritative "in astro mode" signal is the exposure-mode dial
	 * value (offset 184) == ExpMode.AstroTracer (20).  The offset-320 shift
	 * sub-state bit is also a live indicator of an in-progress astro pixel-shift,
	 * so treat either as "in astro mode".  The offset-504 capability bit is
	 * deliberately NOT used here: it only says the body CAN do astro. */
	if (conditions->exposure_mode == PENTAX_EXP_MODE_ASTROTRACER)
		return 1;
	if (conditions->astro_status_flags & PENTAX_CONDITION_ASTRO_SHIFT_MODE)
		return 1;
	return 0;
}

int
pentax_capture_needs_idle_wait (const PentaxConditions *conditions)
{
	if (conditions == NULL)
		return 0;
	/* Multi-shot composites (pixel shift, DNR) and astro modes keep processing
	 * after the last candidate is consumed; bulb exposures run a long timer.
	 * Ordinary single-shot captures do not need the wait (issue #122). */
	if (conditions->activity_flags &
	    (PENTAX_CONDITION_ACTIVITY_MULTI_MODE | PENTAX_CONDITION_ACTIVITY_MULTI_CAPTURE))
		return 1;
	if (pentax_conditions_in_astro_mode (conditions))
		return 1;
	if (conditions->bulb_timer_seconds > 0)
		return 1;
	return 0;
}

/* Bounded reconciliation of extra transfer candidates from a dual-format
 * exposure (issue #73).  After the primary candidate has been transferred
 * and finalized, this loop detects and consumes any remaining candidates
 * belonging to the same already-initiated exposure so the camera is left
 * ready for the next shutter.
 *
 * The loop is bounded by max_count (number of extra candidates to consume)
 * and max_ms (total wall-clock budget in milliseconds). min_count is an
 * explicit minimum companion obligation supplied by the caller. The live
 * writing-file-format field is diagnostic only here: a stale format hint must
 * not turn a successfully completed RAW-only capture into a phantom RAW+JPEG
 * obligation. Each iteration:
 *   1. Reads GetAllConditions via get_conditions. An empty response completes
 *      only after min_count candidates have been finalized and the camera's
 *      capture/processing state is no longer active.
 *   2. Transfers the pending candidate into a fresh buffer via
 *      transfer_candidate.
 *   3. Finalizes it via delete_candidate.
 *   4. Records the candidate filename in names[reconciled_count].
 *
 * On success *reconciled_count is set to the number of extras consumed
 * (0 when none were pending).  On failure the count reflects how many
 * were completed before the error.  The pre-capture stale-candidate
 * barrier (issue #34) is NOT weakened: this function only runs AFTER a
 * successful primary transfer+finalize within the same exposure.
 */
int
pentax_reconcile_extra_candidates (const PentaxReconcileOps *ops,
	int max_count, unsigned int max_ms, unsigned int min_count,
	char (*names)[128], int *reconciled_count)
{
	struct timespec start, now;
	int count = 0;
	int ret = GP_OK;
	unsigned int required_count = min_count;
	/* Idle-confirmation streak (issue #73): a dual-format capture can show a
	 * transient idle/empty gap before its companion candidate appears.
	 * Declaring done on the first idle sample would clear the output
	 * obligation and admit the next shutter before the companion exists.
	 * When the format hint (+524) expects more extras than reconciled so
	 * far, require the idle state to persist across several consecutive
	 * samples before done. When the hint expects nothing more (RAW-only),
	 * one idle sample suffices -- preserving the stale-+524 fix. */
	int idle_streak = 0;
	unsigned int hinted_count = 0;

	if (!ops || !reconciled_count) {
		if (reconciled_count)
			*reconciled_count = 0;
		return GP_ERROR_BAD_PARAMETERS;
	}
	if (max_count < 1)
		max_count = 4; /* default bound: at most 4 extras */
	if (max_ms == 0)
		max_ms = 60000; /* default: 60 s total budget */

	*reconciled_count = 0;
	clock_gettime (CLOCK_MONOTONIC, &start);

	for (;;) {
		unsigned char *cdata = NULL, *cinfo = NULL;
		size_t csize = 0, cisize = 0;
		PentaxCaptureBuffer extra = {0};
		uint32_t handle;
		int iteration_error = GP_OK;
		int done = 0;

		/* Check cancellation. */
		if (ops->is_cancelled && ops->is_cancelled (ops->user_data)) {
			ret = GP_ERROR_CANCEL;
			goto out;
		}

		/* Read conditions to check if a candidate is still pending. */
		ret = ops->get_conditions (ops->user_data, &cdata, &csize);
		if (ret < GP_OK) {
			/* Transient failure: bounded retry within the time budget. */
			clock_gettime (CLOCK_MONOTONIC, &now);
			if ((now.tv_sec - start.tv_sec) * 1000 +
			    (now.tv_nsec - start.tv_nsec) / 1000000 >= (long)max_ms) {
				ret = GP_ERROR_TIMEOUT;
				goto out;
			}
			usleep (200 * 1000);
			continue;
		}
		/* A successful transport call is not sufficient evidence of an empty
		 * output queue. The output-format obligation (+524) and candidate
		 * handle (+36) must come from a complete conditions frame. */
		if (!cdata || csize < 528) {
			free (cdata);
			cdata = NULL;
			GP_LOG_E ("reconciliation received a short conditions frame (%lu bytes)",
				(unsigned long)csize);
			ret = GP_ERROR_CORRUPTED_DATA;
			goto out;
		}

		/* Log the format hint alongside the actual output lifecycle. The hint is
		 * useful evidence, but is deliberately not promoted into a hard output
		 * obligation: a stale +524 value was the cause of a valid RAW-only
		 * capture being held until timeout. */
		{
			unsigned int reported_count =
				pentax_expected_extra_candidates (cdata, csize);
			hinted_count = reported_count;
			GP_LOG_D ("pentax reconciliation conditions +524=%u "
				"format-extra-hint=%u explicit-required=%u field32=0x%08x "
				"field36=0x%08x field104=0x%08x cycle-active=%d",
				pentax_get_u32le (cdata + 524), reported_count,
				required_count, pentax_get_u32le (cdata + 32),
				pentax_get_u32le (cdata + 36), pentax_get_u32le (cdata + 104),
				(pentax_get_u32le (cdata + 32) != 0) ||
				(pentax_get_u32le (cdata + 36) != 0) ||
				((pentax_get_u32le (cdata + 104) &
				  PENTAX_CONDITION_ACTIVITY_UNSAFE) != 0));
		}
		handle = 0;
		if (csize >= PENTAX_CONDITIONS_MIN_SIZE &&
		    pentax_get_u32le (cdata + 32) == 1)
			handle = pentax_get_u32le (cdata + 36);
		{
			uint32_t capture_state = pentax_get_u32le (cdata + 32);
			uint32_t candidate_state = pentax_get_u32le (cdata + 36);
			uint32_t activity = pentax_get_u32le (cdata + 104);
			int cycle_active = capture_state != 0 || candidate_state != 0 ||
				(activity & PENTAX_CONDITION_ACTIVITY_UNSAFE) != 0;

			free (cdata);
			cdata = NULL;

			if (!handle) {
				/* The post-capture probe is driven by the camera's actual
				 * lifecycle. A stale +524=RAW+JPEG is not enough to keep a
				 * RAW-only capture spinning, but an active/processing camera is
				 * not yet proof that all candidates have been published. */
				if ((unsigned int)count >= required_count && !cycle_active) {
					/* Idle-gap guard (issue #73): if the format hint still
					 * expects extras we have not reconciled, one idle sample
					 * may be a transient gap before the companion appears.
					 * Require 3 consecutive idle samples (~600 ms at the
					 * 200 ms poll) before declaring done in that case. */
					int need_confirm = ((unsigned int)count < hinted_count) ? 3 : 1;
					idle_streak++;
					if (idle_streak >= need_confirm) {
						done = 1;
						goto out;
					}
					GP_LOG_D ("reconciliation idle sample %d/%d while format "
						"hint expects %u extras (%d reconciled); confirming",
						idle_streak, need_confirm, hinted_count, count);
				} else {
					idle_streak = 0;
				}
				clock_gettime (CLOCK_MONOTONIC, &now);
				if ((now.tv_sec - start.tv_sec) * 1000 +
				    (now.tv_nsec - start.tv_nsec) / 1000000 >= (long)max_ms) {
					GP_LOG_E ("reconciliation timed out waiting for actual output "
						"lifecycle (%d/%u; active=%d)", count,
						required_count, cycle_active);
					ret = GP_ERROR_TIMEOUT;
					goto out;
				}
				usleep (200 * 1000);
				continue;
			}
		}

		/* Bound on candidate count. */
		if (count >= max_count) {
			GP_LOG_E ("reconciliation bound reached (%d extras); "
				"candidate %u remains pending", max_count, handle);
			ret = GP_ERROR_TIMEOUT;
			goto out;
		}

		/* Check time budget. */
		clock_gettime (CLOCK_MONOTONIC, &now);
		if ((now.tv_sec - start.tv_sec) * 1000 +
		    (now.tv_nsec - start.tv_nsec) / 1000000 >= (long)max_ms) {
			GP_LOG_E ("reconciliation time budget (%u ms) exhausted; "
				"candidate %u remains pending", max_ms, handle);
			ret = GP_ERROR_TIMEOUT;
			goto out;
		}

		/* A visible candidate is not automatically owned by this exposure.
		 * Candidate order, the expected companion count, and a filename are
		 * insufficient: a stale candidate can otherwise be transferred and
		 * deleted as if it belonged to the just-initiated shutter (issue #73).
		 * Require a caller-supplied correlation proof before touching it. */
		if (!ops->get_candidate_info || !ops->candidate_is_owned) {
			GP_LOG_E ("reconciliation found candidate %u without an ownership "
				"proof; preserving it", handle);
			ret = GP_ERROR_CAMERA_BUSY;
			goto out;
		}
		iteration_error = ops->get_candidate_info (ops->user_data, &cinfo,
			&cisize);
		if (iteration_error < GP_OK || !cinfo || cisize == 0) {
			GP_LOG_E ("reconciliation could not read metadata for candidate %u; "
				"preserving it", handle);
			ret = iteration_error < GP_OK ? iteration_error :
				GP_ERROR_CORRUPTED_DATA;
			goto out;
		}
		{
			char candidate_name[128] = {0};
			iteration_error = pentax_candidate_filename (cinfo, cisize,
				candidate_name, sizeof (candidate_name));
			if (iteration_error < GP_OK ||
				!ops->candidate_is_owned (ops->user_data, handle, cinfo,
					cisize, candidate_name)) {
				GP_LOG_E ("candidate %u (%s) is not proven to belong to the "
					"current exposure; preserving it", handle,
					candidate_name[0] ? candidate_name : "unknown");
				ret = iteration_error < GP_OK ? iteration_error :
					GP_ERROR_CAMERA_BUSY;
				goto out;
			}
			if (names)
				snprintf (names[count], 128, "%s", candidate_name);
		}

		/* Transfer the extra candidate. */
		iteration_error = ops->transfer_candidate (ops->user_data, &extra);
		if (iteration_error < GP_OK) {
			GP_LOG_E ("reconciliation transfer of extra candidate %u "
				"failed (%d)", handle, iteration_error);
			ret = iteration_error;
			goto out;
		}

		/* Finalize (delete) the candidate on the camera. */
		iteration_error = ops->delete_candidate (ops->user_data);
		if (iteration_error < GP_OK) {
			GP_LOG_E ("reconciliation delete of extra candidate %u "
				"failed (%d)", handle, iteration_error);
			ret = iteration_error;
			goto out;
		}

		count++;
		idle_streak = 0;
		*reconciled_count = count;
		GP_LOG_D ("reconciled extra candidate %u (%s) [%d/%d]",
			handle, names ? names[count - 1] : "?", count, max_count);

out:
		free (cdata);
		free (cinfo);
		free (extra.data);
		if (done || ret < GP_OK)
			break;
	}

	*reconciled_count = count;
	return ret;
}

/* Format a Pentax/Ricoh shutter-speed UINT64 wire value for display.
 * Wire layout: high 32 bits = denominator, low 32 bits = numerator.
 * A zero value is the "Auto" sentinel.  When the denominator is 1 the
 * value is a whole-second timer (Bulb timer or 1 s shutter speed).  Keep the
 * total seconds intact and use the Benro-compatible MM:SS spelling: the
 * proprietary Polaris UI parses the label back to a value and otherwise
 * truncates "1m10s" to 60 seconds.  Returns 0 on success, -1 if buf is too
 * small. */
int
pentax_format_shutter_speed (uint64_t value, char *buf, size_t buflen)
{
	int written;

	if (!buf || buflen < 4)
		return -1;
	if (value == 0) {
		written = snprintf (buf, buflen, "Auto");
		return written >= 0 && (size_t)written < buflen ? 0 : -1;
	}
	uint32_t denominator = (uint32_t)(value >> 32);
	uint32_t numerator = (uint32_t)value;
	if (denominator == 1) {
		uint32_t minutes = numerator / 60;
		uint32_t seconds = numerator % 60;
		written = snprintf (buf, buflen, "%02u:%02u", minutes, seconds);
		return written >= 0 && (size_t)written < buflen ? 0 : -1;
	}
	if (numerator == 1) {
		written = snprintf (buf, buflen, "1/%u", denominator);
		return written >= 0 && (size_t)written < buflen ? 0 : -1;
	}
	written = snprintf (buf, buflen, "%u/%u", numerator, denominator);
	return written >= 0 && (size_t)written < buflen ? 0 : -1;
}

/* Parse the whole-second labels emitted above.  Keep this beside the formatter
 * so a displayed radio choice always maps back to its exact wire value.
 * Accept the old unit-bearing spellings as input for compatibility with
 * existing callers and saved configurations, but emit only MM:SS.
 *
 * MM-SS is accepted as an input alias.  pgphoto builds the app-facing shutter
 * list with its own "%02u-%02u" emitter, so the label the user actually picks
 * (for example "00-02", seen in SP_GetCameraPara) is the hyphen spelling of a
 * value we formatted as "00:02".  Without this alias the label matches no
 * branch here and also fails pentax_parse_legacy_shutter_denominator, because
 * strtoull stops at the separator and *end != '\0'; the write is then rejected
 * and the seconds entry silently never applies.  Emitting stays on MM:SS so
 * the wire spelling we advertise does not change. */
int
pentax_parse_shutter_duration (const char *value, uint32_t *seconds)
{
	char *end;
	unsigned long long first, remainder = 0;

	if (!value || !seconds || value[0] < '0' || value[0] > '9')
		return -1;
	errno = 0;
	first = strtoull (value, &end, 10);
	if (end == value || errno == ERANGE)
		return -1;
	if (*end == ':' || *end == '-') {
		char *seconds_end;
		if (end[1] < '0' || end[1] > '9')
			return -1;
		errno = 0;
		remainder = strtoull (end + 1, &seconds_end, 10);
		if (seconds_end == end + 1 || errno == ERANGE ||
			*seconds_end != '\0' || remainder >= 60)
			return -1;
		if (first > (UINT32_MAX - remainder) / 60)
			return -1;
		*seconds = (uint32_t)(first * 60 + remainder);
		return 0;
	}
	if (*end == 's' && end[1] == '\0') {
		if (first > UINT32_MAX)
			return -1;
		*seconds = (uint32_t)first;
		return 0;
	}
	if (*end != 'm')
		return -1;
	end++;
	if (*end) {
		char *seconds_end;
		/* "1m-10s" stays invalid: the seconds part must be a bare number. */
		if (end[0] < '0' || end[0] > '9')
			return -1;
		errno = 0;
		remainder = strtoull (end, &seconds_end, 10);
		if (seconds_end == end || errno == ERANGE || *seconds_end != 's' || seconds_end[1] != '\0' || remainder >= 60)
			return -1;
	}
	if (first > (UINT32_MAX - remainder) / 60)
		return -1;
	*seconds = (uint32_t)(first * 60 + remainder);
	return 0;
}

/* Parse the legacy plain-integer shutter spelling (for example "30" means
 * 1/30 s).  This deliberately requires the complete input to be a positive
 * decimal integer.  In particular, a rejected unit-bearing duration must not
 * fall through to a prefix-only sscanf conversion and silently become a
 * different shutter speed. */
int
pentax_parse_legacy_shutter_denominator (const char *value,
		uint32_t *denominator)
{
	char *end;
	unsigned long long parsed;

	if (!value || !denominator || value[0] < '0' || value[0] > '9')
		return -1;
	errno = 0;
	parsed = strtoull (value, &end, 10);
	if (end == value || *end != '\0' || errno == ERANGE ||
	    parsed == 0 || parsed > UINT32_MAX)
		return -1;
	*denominator = (uint32_t)parsed;
	return 0;
}

/* Issue #122 (TA follow-up): fail-closed post-capture readiness wait.
 *
 * The capture path must only return success when the camera has POSITIVELY
 * reported IDLE.  A timer expiring while the camera is still BUSY or UNKNOWN
 * is NOT equivalent to an observed IDLE transition, so the caller must treat
 * exhaustion as "camera busy" (GP_ERROR_CAMERA_BUSY), not as a successful
 * completion.  This helper centralises that policy so it is deterministic and
 * unit-testable: it polls read_cb until pentax_camera_readiness() returns
 * IDLE, and reports whether that positive transition was observed before the
 * bound.  read_cb returns 0 (PTP_RC_OK) on a successful conditions read and
 * non-zero otherwise; a failed read is UNKNOWN, never IDLE.
 *
 * Cancellation (issue #122 follow-up): the pre-refactor inline loop checked
 * gp_context_cancel() on every iteration so a user/app cancel could not be
 * swallowed by the full 15 s / 60 s bound.  This helper preserves that: if
 * cancel_cb is non-NULL it is polled at the top of each iteration and, when it
 * reports a cancel, the wait returns -1 promptly (without consuming the
 * remaining bound) so the caller propagates GP_ERROR_CANCEL.  Cancellation is
 * distinct from "not idle": a cancel exits immediately, whereas bound
 * exhaustion on BUSY/UNKNOWN still returns 0 (camera busy). */
int
pentax_wait_for_idle (int (*read_cb) (void *user_data, unsigned char **data,
                                      unsigned int *size),
                      void *user_data,
                      int (*cancel_cb) (void *cancel_user_data),
                      void *cancel_user_data,
                      int max_ms)
{
        int waited_ms = 0;

        while (waited_ms < max_ms) {
                unsigned char *idata = NULL;
                unsigned int isize = 0;
                PentaxReadiness readiness;

                if (cancel_cb && cancel_cb (cancel_user_data)) {
                        GP_LOG_D ("post-capture idle wait cancelled after %d ms", waited_ms);
                        return -1;       /* cancelled: exit promptly, do not consume the bound */
                }

                if (read_cb (user_data, &idata, &isize) != 0) {
                        /* A failed/short read is UNKNOWN, never IDLE: keep polling. */
                        free (idata);
                        usleep (500 * 1000);
                        waited_ms += 500;
                        continue;
                }
                readiness = pentax_camera_readiness (idata, isize);
                free (idata);
                if (readiness == PENTAX_READINESS_IDLE) {
                        GP_LOG_D ("camera idle after capture (waited %d ms)", waited_ms);
                        return 1;        /* positive IDLE observed */
                }
                /* BUSY or UNKNOWN: keep polling within the bound. */
                usleep (500 * 1000);
                waited_ms += 500;
        }
        GP_LOG_E ("camera still busy/unknown after %d ms post-capture wait", waited_ms);
        return 0;        /* bound exhausted without a positive IDLE */
}

/* Report the body's storage capacity and free space. (#405)
 *
 * PTP_RC_StoreFull (0x200c) is translated by translate_ptp_result() to
 * GP_ERROR_FIXED_LIMIT_EXCEEDED, which pgphoto then discards: an AF request or a
 * capture comes back with nothing in the log saying why. The body only sends
 * StoreFull when its own card cannot accept the file, so the missing fact is how
 * much room the card actually has.
 *
 * Be precise about measured versus inferred. translate_ptp_result() yields -8 for
 * 0x200c, and nothing in camlibs/ptp2 or libgphoto2 returns GP_ERROR_NO_SPACE
 * (-115); the -115 seen on the rig is produced downstream, since pgphoto passes
 * gphoto2 codes through as the capture state and carries the string
 * "GP_ERROR_NO_SPACE -115". The step that turns a full card into -115 rather than
 * -8 has not been traced. Either way the operator-visible fact is unchanged, and
 * it is the fact this function supplies: docs/issue-capture-delivery-camera-busy.md
 * records 0x200c followed by -115 being resolved by freeing space on the card.
 *
 * Measured on the rig 2026-12-03: 40 AF drives succeeded between 14:54 and 16:50
 * with zero StoreFull, a capture landed at 15:37, and from 19:36 onward every
 * InitiateCapture -- AF and normal alike -- was refused with 0x200c. That is the
 * shape of a card filling up.
 *
 * This queries GetStorageInfo and reports per-storage figures. It never fails the
 * caller: a camera that does not implement the operation, or answers with an error,
 * simply yields 0 storages. Callers log the result and continue.
 *
 * Returns the number of storages reported (0 if none), or a GP_ERROR_* on a local
 * failure such as allocation.
 */
int
pentax_report_storage_info (PTPParams *params, const char *context)
{
	PTPStorageIDs sids;
	PTPStorageInfo info;
	int reported = 0;
	uint32_t i;

	if (!params)
		return GP_ERROR_BAD_PARAMETERS;
	if (!ptp_operation_issupported (params, PTP_OC_GetStorageIDs) ||
	    !ptp_operation_issupported (params, PTP_OC_GetStorageInfo)) {
		GP_LOG_D ("pentax-storage[%s]: body does not implement "
			  "GetStorageIDs/GetStorageInfo", context ? context : "-");
		return 0;
	}

	array_init (&sids);
	if (ptp_getstorageids (params, &sids) != PTP_RC_OK) {
		GP_LOG_D ("pentax-storage[%s]: GetStorageIDs failed",
			  context ? context : "-");
		return 0;
	}
	if (sids.len == 0) {
		GP_LOG_D ("pentax-storage[%s]: body reports no storages",
			  context ? context : "-");
		free_array (&sids);
		return 0;
	}

	for (i = 0; i < sids.len; i++) {
		uint16_t res;

		memset (&info, 0, sizeof (info));
		res = ptp_getstorageinfo (params, sids.val[i], &info);
		if (res != PTP_RC_OK) {
			GP_LOG_D ("pentax-storage[%s]: GetStorageInfo(0x%08x) "
				  "failed 0x%04x", context ? context : "-",
				  (unsigned int) sids.val[i], res);
			continue;
		}
		/* MB rather than bytes: these lines are read by a human correlating
		 * them against a Clog, and gigabyte-scale byte counts are unreadable. */
		GP_LOG_E ("pentax-storage[%s]: id=0x%08x type=0x%04x "
			  "total=%llu MB free=%llu MB free_images=%u used=%llu MB",
			  context ? context : "-", (unsigned int) sids.val[i],
			  info.StorageType,
			  (unsigned long long) (info.MaxCapability / 1024ULL / 1024ULL),
			  (unsigned long long) (info.FreeSpaceInBytes / 1024ULL / 1024ULL),
			  (unsigned int) info.FreeSpaceInImages,
			  (unsigned long long) ((info.MaxCapability > info.FreeSpaceInBytes)
					      ? (info.MaxCapability - info.FreeSpaceInBytes)
					        / 1024ULL / 1024ULL
					      : 0ULL));
		free (info.StorageDescription);
		free (info.VolumeLabel);
		reported++;
	}
	free_array (&sids);
	return reported;
}
