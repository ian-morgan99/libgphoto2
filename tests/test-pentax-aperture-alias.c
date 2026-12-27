/* test-pentax-aperture-alias.c
 *
 * Regression test for Pentax generic exposure compatibility aliases
 * (issue #53, umbrella #52). Drives the REAL public config-lookup path:
 * it dlopens the built ptp2 camlib and calls its exported
 * camera_get_single_config("aperture"), which routes through _get_config ->
 * have_prop/vendor matching -> widget construction -> GET. This proves the
 * alias is reachable through the public API with correct value semantics, not
 * merely that a menu entry points at the expected handlers.
 *
 * The test builds a Camera fixture (core gp_camera_new + ptp2's private-data
 * layout) whose PTP state is pre-seeded so no wire IO happens:
 *   - Pentax vendor id + pentax.vendor_mode_enabled  -> alias gate passes
 *   - FNumber descriptor pre-populated in the property cache -> GET resolves
 *     from the seeded value (no device needed)
 * and a second, non-Pentax fixture to confirm the alias stays fail-closed.
 */

#include "config.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <gphoto2/gphoto2-library.h>

/* ptp2 camlib private layout: PTPParams + the FNumber descriptor we seed. */
#include "ptp.h"
#include "ptp-private.h"
#include "pentax-utils.h"

typedef int (*cam_get_single_config_fn)(Camera *camera, const char *confname,
                                       CameraWidget **widget, GPContext *context);

#define CHECK(expression) do { \
        if (!(expression)) { \
                fprintf (stderr, "FAIL line %d: %s\n", __LINE__, #expression); \
                return 1; \
        } \
} while (0)

/* The transport can supply idle conditions or reject the preflight.
 * Reject all writes so both error paths can be exercised offline. */
static uint16_t first_request;
static int write_requests;
static uint16_t written_property;
static int allow_conditions;

static uint16_t
reject_request (PTPParams *params, PTPContainer *request, int phase)
{
	(void) params;
	(void) phase;
	if (!first_request)
		first_request = request->Code;
	if (allow_conditions && request->Code == PTP_OC_PENTAX_GetAllConditions)
		return PTP_RC_OK;
	if (request->Code == PTP_OC_SetDevicePropValue) {
		write_requests++;
		written_property = request->Param1;
	}
	return PTP_RC_GeneralError;
}

static uint16_t
send_idle_conditions (PTPParams *params, PTPContainer *request, PTPDataHandler *handler)
{
	unsigned char conditions[PENTAX_CONDITIONS_MIN_SIZE] = {0};
	(void) request;
	conditions[184] = 8; /* Manual */
	conditions[504] = 15; /* Av, Tv, ISO and EV changeable */
	return handler->putfunc (params, handler->priv, sizeof (conditions), conditions);
}

/* K-3 III 2.20, 0xd015, USB 2026-12-27. Only the two reads are allowed. */
static uint16_t
bracket_request (PTPParams *params, PTPContainer *request, int phase)
{
	(void) params;
	(void) phase;
	return request->Param1 == PTP_DPC_PENTAX_ExposureBracketingStep &&
		(request->Code == PTP_OC_GetDevicePropDesc ||
		 request->Code == PTP_OC_GetDevicePropValue) ? PTP_RC_OK : PTP_RC_GeneralError;
}

static uint16_t
bracket_data (PTPParams *params, PTPContainer *request, PTPDataHandler *handler)
{
	unsigned char desc[] = {0x15, 0xd0, 2, 0, 1, 0, 20, 2, 15, 0,
		50, 47, 43, 40, 37, 33, 30, 27, 23, 20, 17, 13, 10, 7, 3};
	if (request->Code == PTP_OC_GetDevicePropDesc)
		return handler->putfunc (params, handler->priv, sizeof (desc), desc);
	return handler->putfunc (params, handler->priv, 1, desc + 6);
}

static uint16_t
respond_ok (PTPParams *params, PTPContainer *response)
{
	(void) params;
	response->Code = PTP_RC_OK;
	return PTP_RC_OK;
}

/* Locate and dlopen the built ptp2 camlib via CAMLIBS (set by meson). */
static void *
load_ptp2 (void)
{
	const char *camlibs = getenv ("CAMLIBS");
	char *candidate;
	void *handle = NULL;

	if (!camlibs || !*camlibs) {
		fprintf (stderr, "SKIP: CAMLIBS not set\n");
		return NULL;
	}
	for (char *entry = strtok (strdup (camlibs), ":"); entry;
	     entry = strtok (NULL, ":")) {
		candidate = malloc (strlen (entry) + strlen ("/ptp2.so") + 1);
		if (!candidate)
			return NULL;
		strcpy (candidate, entry);
		strcat (candidate, "/ptp2.so");
		handle = dlopen (candidate, RTLD_NOW | RTLD_LOCAL);
		free (candidate);
		if (handle)
			break;
	}
	if (!handle) {
		fprintf (stderr, "SKIP: no ptp2.so under CAMLIBS=%s (%s)\n",
			 camlibs, dlerror());
		return NULL;
	}
	return handle;
}

/* Seed a PTPParams block for the fixture. */
static void
seed_pentax_params (PTPParams *params, int pentax, int advertise_ops)
{
	memset (params, 0, sizeof (*params));
	params->byteorder = PTP_DL_LE;
	params->cachetime = 2;

	if (pentax) {
		params->deviceinfo.VendorExtensionID = PTP_VENDOR_PENTAX;
		params->pentax.supported_model = 1;
		params->pentax.vendor_mode_enabled = 1;
	} else {
		params->deviceinfo.VendorExtensionID = PTP_VENDOR_CANON;
		params->pentax.supported_model = 0;
		params->pentax.vendor_mode_enabled = 0;
	}

	/* The generic property opcodes must be advertised so the opcode-based
	 * menu entries pass have_prop(). */
	if (advertise_ops) {
		uint16_t *ops = malloc (3 * sizeof (*ops));
		if (ops) {
			ops[0] = PTP_OC_GetDevicePropDesc;
			ops[1] = PTP_OC_GetDevicePropValue;
			/* The public Pentax autofocus widget is command-gated. */
			ops[2] = PTP_OC_PENTAX_InitiateCapture;
			params->deviceinfo.Operations = ops;
			params->deviceinfo.Operations_len = 3;
		}
	}

	/* Pre-seed the FNumber descriptor in the property cache so GET
	 * resolves from this value with no wire IO (cache-hit path). */
	PTPDevicePropDesc *dpd = calloc (6, sizeof (*dpd));
	if (dpd) {
		memset (dpd, 0, sizeof (*dpd));
		dpd->DevicePropCode = PTP_DPC_FNumber;
		dpd->DataType       = PTP_DTC_UINT16;
		dpd->GetSet         = PTP_DPGS_GetSet;
		dpd->FormFlag       = PTP_DPFF_Range;
		dpd->FORM.Range.MinValue.u16   = 400;   /* f/4.0 */
		dpd->FORM.Range.MaxValue.u16   = 2200;  /* f/22.0 */
		dpd->FORM.Range.StepSize.u16   = 100;
		dpd->CurrentValue.u16          = 800;   /* f/8.0 */
		dpd->timestamp                = time (NULL);
		dpd[1].DevicePropCode = PTP_DPC_PENTAX_ShutterSpeed;
		dpd[1].DataType       = PTP_DTC_UINT64;
		dpd[1].GetSet         = PTP_DPGS_GetSet;
		dpd[1].FormFlag       = PTP_DPFF_Enumeration;
		dpd[1].FORM.Enum.NumberOfValues = 2;
		dpd[1].FORM.Enum.SupportedValue = calloc (2, sizeof (PTPPropValue));
		if (dpd[1].FORM.Enum.SupportedValue) {
			dpd[1].FORM.Enum.SupportedValue[0].u64 = ((uint64_t)125 << 32) | 1;
			dpd[1].FORM.Enum.SupportedValue[1].u64 = ((uint64_t)500 << 32) | 1;
		}
		dpd[1].CurrentValue.u64 = ((uint64_t)125 << 32) | 1;
		dpd[1].timestamp = time (NULL);
		dpd[2].DevicePropCode = PTP_DPC_PENTAX_ExtendedISO;
		dpd[2].DataType       = PTP_DTC_UINT32;
		dpd[2].GetSet         = PTP_DPGS_GetSet;
		dpd[2].FormFlag       = PTP_DPFF_Enumeration;
		dpd[2].FORM.Enum.NumberOfValues = 2;
		dpd[2].FORM.Enum.SupportedValue = calloc (2, sizeof (PTPPropValue));
		if (dpd[2].FORM.Enum.SupportedValue) {
			dpd[2].FORM.Enum.SupportedValue[0].u32 = 200;
			dpd[2].FORM.Enum.SupportedValue[1].u32 = 400;
		}
		dpd[2].CurrentValue.u32 = 200;
		dpd[2].timestamp = time (NULL);
		dpd[3].DevicePropCode = PTP_DPC_PENTAX_ColorTemperature;
		dpd[3].DataType       = PTP_DTC_UINT16;
		dpd[3].GetSet         = PTP_DPGS_GetSet;
		dpd[3].FormFlag       = PTP_DPFF_None;
		dpd[3].CurrentValue.u16 = 5000;
		dpd[3].timestamp = time (NULL);
		dpd[4].DevicePropCode = PTP_DPC_WhiteBalance;
		dpd[4].DataType       = PTP_DTC_UINT16;
		dpd[4].GetSet         = PTP_DPGS_GetSet;
		dpd[4].FormFlag       = PTP_DPFF_Enumeration;
		dpd[4].FORM.Enum.NumberOfValues = 2;
		dpd[4].FORM.Enum.SupportedValue = calloc (2, sizeof (PTPPropValue));
		if (dpd[4].FORM.Enum.SupportedValue) {
			dpd[4].FORM.Enum.SupportedValue[0].u16 = 2;
			dpd[4].FORM.Enum.SupportedValue[1].u16 = 32783;
		}
		dpd[4].CurrentValue.u16 = 32783;
		dpd[4].timestamp = time (NULL);
		dpd[5].DevicePropCode = PTP_DPC_ExposureBiasCompensation;
		dpd[5].DataType       = PTP_DTC_INT16;
		dpd[5].GetSet         = PTP_DPGS_GetSet;
		dpd[5].FormFlag       = PTP_DPFF_Enumeration;
		dpd[5].FORM.Enum.NumberOfValues = 3;
		dpd[5].FORM.Enum.SupportedValue = calloc (3, sizeof (PTPPropValue));
		if (dpd[5].FORM.Enum.SupportedValue) {
			dpd[5].FORM.Enum.SupportedValue[0].i16 = -1000;
			dpd[5].FORM.Enum.SupportedValue[1].i16 = 0;
			dpd[5].FORM.Enum.SupportedValue[2].i16 = 1000;
		}
		dpd[5].CurrentValue.i16 = 0;
		dpd[5].timestamp = time (NULL);
		params->dpd_cache.val = dpd;
		params->dpd_cache.len = 6;
	}
}

/* Build a Camera fixture with the given PTP state attached as private data. */
static int
build_fixture (Camera **out, GPContext *context, int pentax, int advertise_ops)
{
	Camera *camera;
	int ret = gp_camera_new (&camera);
	if (ret < GP_OK) {
		fprintf (stderr, "gp_camera_new failed: %s\n",
			 gp_result_as_string (ret));
		return 1;
	}

	CameraAbilities ab;
	memset (&ab, 0, sizeof (ab));
	ab.port = GP_PORT_USB;
	ab.usb_vendor = 0x25fb; /* Ricoh/Pentax */
	gp_camera_set_abilities (camera, ab);

	camera->pl = calloc (1, sizeof (CameraPrivateLibrary));
	if (!camera->pl) {
		fprintf (stderr, "out of memory for pl\n");
		return 1;
	}
	seed_pentax_params (&camera->pl->params, pentax, advertise_ops);

	/* The public camlib operation installs its context in the current thread. */
	camera->pl->params.data = calloc (1, sizeof (PTPData));
	if (!camera->pl->params.data) {
		fprintf (stderr, "out of memory for PTPData\n");
		return 1;
	}
	(void)context;

	*out = camera;
	return 0;
}

int
main (void)
{
	void *handle = load_ptp2 ();
	if (!handle)
		return 77; /* skip */

	cam_get_single_config_fn get_single;
	{
		union { void *p; cam_get_single_config_fn f; } u;
		u.p = dlsym (handle, "camera_get_single_config");
		get_single = u.f;
	}
	if (!get_single) {
		fprintf (stderr, "FAIL: camera_get_single_config not exported (%s)\n",
			 dlerror());
		return 1;
	}

	GPContext *context = gp_context_new ();
	CHECK (context);

	/* --- Positive: Pentax fixture resolves "aperture" via public API. --- */
	Camera *cam = NULL;
	CHECK (!build_fixture (&cam, context, /*pentax=*/1, /*advertise_ops=*/1));
	CameraWidget *widget = NULL;
	int ret = get_single (cam, "aperture", &widget, context);
	CHECK (ret == GP_OK);
	CHECK (widget != NULL);

	const char *name = NULL;
	CHECK (gp_widget_get_name (widget, &name) == GP_OK);
	CHECK (name && !strcmp (name, "aperture"));

	/* Value semantics: the seeded FNumber range descriptor must flow into
	 * a RANGE widget whose value is CurrentValue/100.0 (f/8.0). */
	CameraWidgetType wtype;
	CHECK (gp_widget_get_type (widget, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RANGE);
	float fval = 0.0f;
	CHECK (gp_widget_get_value (widget, &fval) == GP_OK);
	if (fval < 7.95f || fval > 8.05f) {
		fprintf (stderr, "FAIL: aperture value %f not ~8.0 (seeded f/8)\n", fval);
		return 1;
	}

	/* The generic shutter name must resolve through the Pentax direct
	 * descriptor path even though the property is absent from DeviceInfo. */
	CameraWidget *shutter = NULL;
	ret = get_single (cam, "shutterspeed", &shutter, context);
	CHECK (ret == GP_OK);
	CHECK (shutter != NULL);
	CHECK (gp_widget_get_name (shutter, &name) == GP_OK);
	CHECK (name && !strcmp (name, "shutterspeed"));
	CHECK (gp_widget_get_type (shutter, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RADIO);
	char *shutter_value = NULL;
	CHECK (gp_widget_get_value (shutter, &shutter_value) == GP_OK);
	CHECK (shutter_value && !strcmp (shutter_value, "1/125"));

	/* ExtendedISO has the same discovery characteristic: the generic name
	 * must reach the direct descriptor handler without a DeviceInfo entry. */
	CameraWidget *iso = NULL;
	ret = get_single (cam, "iso", &iso, context);
	CHECK (ret == GP_OK);
	CHECK (iso != NULL);
	CHECK (gp_widget_get_name (iso, &name) == GP_OK);
	CHECK (name && !strcmp (name, "iso"));
	CHECK (gp_widget_get_type (iso, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RADIO);
	char *iso_value = NULL;
	CHECK (gp_widget_get_value (iso, &iso_value) == GP_OK);
	CHECK (iso_value && !strcmp (iso_value, "200"));

	/* Benro Connect asks for the standard libgphoto2 name.  The K-1 II
	 * descriptor is seeded with its camera-advertised INT16 enumeration; the
	 * public alias must expose that list rather than returning an empty config. */
	CameraWidget *ev = NULL;
	ret = get_single (cam, "exposurecompensation", &ev, context);
	CHECK (ret == GP_OK && ev != NULL);
	CHECK (gp_widget_get_name (ev, &name) == GP_OK);
	CHECK (name && !strcmp (name, "exposurecompensation"));
	CHECK (gp_widget_get_type (ev, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RADIO);
	CHECK (gp_widget_count_choices (ev) == 3);
	char *ev_value = NULL;
	CHECK (gp_widget_get_value (ev, &ev_value) == GP_OK);
	CHECK (ev_value && !strcmp (ev_value, "0"));

	/* #169: test the exact K-1 II model exception as well as a body that
	 * advertises EV. Neither may bypass a failed GetAllConditions. */
	union {
		void *p;
		int (*set) (Camera *, const char *, CameraWidget *, GPContext *);
	} setter;
	setter.p = dlsym (handle, "camera_set_single_config");
	CHECK (setter.set);
	uint16_t advertised_ev = PTP_DPC_ExposureBiasCompensation;
	PTPParams *params = &cam->pl->params;
	params->pentax.model_no = PENTAX_MODEL_K1_MARK_II;
	params->sendreq_func = reject_request;
	for (int advertised = 0; advertised <= 1; advertised++) {
		params->deviceinfo.DeviceProps = &advertised_ev;
		params->deviceinfo.DeviceProps_len = advertised;
		first_request = 0;
		write_requests = 0;
		CHECK (gp_widget_set_value (ev, "1") == GP_OK);
		ret = setter.set (cam, "exposurecompensation", ev, context);
		CHECK (first_request == PTP_OC_PENTAX_GetAllConditions);
		CHECK (write_requests == 0);
		CHECK (ret < GP_OK);
	}
	/* A caller can supply its own widget. Check descriptor access and exact
	 * enum membership before even trying the readiness transaction. */
	PTPDevicePropDesc *ev_desc = &params->dpd_cache.val[5];
	CameraWidget *supplied = NULL;
	CHECK (gp_widget_new (GP_WIDGET_TEXT, "EV", &supplied) == GP_OK);
	CHECK (gp_widget_set_value (supplied, "0.7") == GP_OK);
	first_request = 0;
	CHECK (setter.set (cam, "exposurecompensation", supplied, context) < GP_OK);
	CHECK (!first_request);
	CHECK (gp_widget_set_value (supplied, "1") == GP_OK);
	ev_desc->GetSet = PTP_DPGS_Get;
	CHECK (setter.set (cam, "exposurecompensation", supplied, context) < GP_OK);
	CHECK (!first_request);
	ev_desc->GetSet = PTP_DPGS_GetSet;
	ev_desc->FormFlag = PTP_DPFF_None;
	CameraWidget *readback = NULL;
	int readonly = 0;
	CHECK (get_single (cam, "exposurecompensation", &readback, context) == GP_OK);
	CHECK (gp_widget_get_readonly (readback, &readonly) == GP_OK && readonly);
	CHECK (setter.set (cam, "exposurecompensation", supplied, context) < GP_OK);
	CHECK (!first_request);
	gp_widget_free (readback);
	gp_widget_free (supplied);
	ev_desc->FormFlag = PTP_DPFF_Enumeration;

	params->deviceinfo.DeviceProps = NULL;
	params->deviceinfo.DeviceProps_len = 0;
	/* Each attempted setter must expire its own descriptor. Even when the
	 * write transport fails, the caller cannot rely on the previous value. */
	static const struct {
		const char *key;
		unsigned int cache_index;
	} settings[] = {
		{ "aperture", 0 }, { "shutterspeed", 1 }, { "iso", 2 },
		{ "whitebalance", 4 }, { "exposurecompensation", 5 }
	};
	params->cachetime = 60;
	params->getdata_func = send_idle_conditions;
	params->getresp_func = respond_ok;
	allow_conditions = 1;
	for (unsigned int i = 0; i < sizeof (settings)/sizeof (settings[0]); i++) {
		PTPDevicePropDesc *cached = &params->dpd_cache.val[settings[i].cache_index];
		CameraWidget *control = NULL;
		cached->timestamp = time (NULL);
		CHECK (get_single (cam, settings[i].key, &control, context) == GP_OK && control);
		CHECK (gp_widget_set_changed (control, 1) == GP_OK);
		write_requests = 0;
		CHECK (setter.set (cam, settings[i].key, control, context) < GP_OK);
		CHECK (write_requests == 1 && written_property == cached->DevicePropCode);
		CHECK (cached->timestamp == 0);
		cached->timestamp = time (NULL);
		gp_widget_free (control);
	}
	allow_conditions = 0;
	params->pentax.model_no = PENTAX_MODEL_K3_MARK_III;
	params->sendreq_func = bracket_request;
	params->getdata_func = bracket_data;
	{
		CameraWidget *step = NULL;
		const char *label;
		static const char *expected[] = {
			"5.0", "4.7", "4.3", "4.0", "3.7", "3.3", "3.0", "2.7",
			"2.3", "2.0", "1.7", "1.3", "1.0", "0.7", "0.3"
		};
		CHECK (get_single (cam, "pentaxbracketstep", &step, context) == GP_OK && step);
		CHECK (gp_widget_count_choices (step) == 15);
		for (int i = 0; i < 15; ++i) {
			CHECK (gp_widget_get_choice (step, i, &label) == GP_OK);
			CHECK (!strcmp (label, expected[i]));
		}
		CHECK (gp_widget_get_value (step, &label) == GP_OK && !strcmp (label, "2.0"));
		gp_widget_free (step);
	}
	/* Empty CI descriptors still surface via /main/other. Simulate the
	 * K-3 III response and a non-Pentax device with the same numeric ID. */
	{
		uint16_t code = PTP_DPC_PENTAX_CustomImageFilterEffect;
		PTPDevicePropDesc saved = params->dpd_cache.val[0];
		PTPDevicePropDesc empty = {0};
		empty.DevicePropCode = code;
		empty.DataType = PTP_DTC_UINT8;
		empty.FormFlag = PTP_DPFF_Enumeration;
		empty.GetSet = PTP_DPGS_GetSet;
		empty.timestamp = time (NULL);
		params->dpd_cache.val[0] = empty;
		params->deviceinfo.DeviceProps = &code;
		params->deviceinfo.DeviceProps_len = 1;
		for (int pentax = 0; pentax <= 1; ++pentax) {
			CameraWidget *raw = NULL;
			int ro;
			const char *current;
			/* The physical K-3 III reports Microsoft's MTP extension ID. */
			params->deviceinfo.VendorExtensionID = pentax ? PTP_VENDOR_MICROSOFT : PTP_VENDOR_CANON;
			params->pentax.supported_model = pentax;
			params->pentax.vendor_mode_enabled = pentax;
			CHECK (get_single (cam, "d024", &raw, context) == GP_OK && raw);
			CHECK (gp_widget_get_type (raw, &wtype) == GP_OK);
			CHECK (wtype == (pentax ? GP_WIDGET_TEXT : GP_WIDGET_MENU));
			CHECK (gp_widget_get_readonly (raw, &ro) == GP_OK && ro == pentax);
			CHECK (gp_widget_get_value (raw, &current) == GP_OK && !strcmp (current, "0"));
			if (pentax) {
				CHECK (gp_widget_set_value (raw, "1") == GP_OK);
				CHECK (setter.set (cam, "d024", raw, context) == GP_ERROR_NOT_SUPPORTED);
			}
			gp_widget_free (raw);
		}
		params->deviceinfo.DeviceProps = NULL;
		params->deviceinfo.DeviceProps_len = 0;
		params->dpd_cache.val[0] = saved;
		params->deviceinfo.VendorExtensionID = PTP_VENDOR_PENTAX;
	}
	params->sendreq_func = reject_request;
	params->getdata_func = send_idle_conditions;
	params->pentax.model_no = 0;

	/* K-1 II firmware can omit 0x5005 from DeviceInfo.  The public
	 * "whitebalance" name must nevertheless resolve through the Pentax direct
	 * handler and expose the complete IT2 list-index contract. */
	CameraWidget *whitebalance = NULL;
	ret = get_single (cam, "whitebalance", &whitebalance, context);
	CHECK (ret == GP_OK && whitebalance != NULL);
	CHECK (gp_widget_get_name (whitebalance, &name) == GP_OK);
	CHECK (name && !strcmp (name, "whitebalance"));
	CHECK (gp_widget_get_type (whitebalance, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RADIO);
	CHECK (gp_widget_count_choices (whitebalance) == 18);
	CHECK (gp_widget_get_value (whitebalance, &iso_value) == GP_OK);
	CHECK (iso_value && !strcmp (iso_value, "multi-auto"));
	{
		const char *choice = NULL;
		CHECK (gp_widget_get_choice (whitebalance, 0, &choice) == GP_OK);
		CHECK (choice && !strcmp (choice, "auto"));
		CHECK (gp_widget_get_choice (whitebalance, 1, &choice) == GP_OK);
		CHECK (choice && !strcmp (choice, "multi-auto"));
		CHECK (gp_widget_get_choice (whitebalance, 8, &choice) == GP_OK);
		CHECK (choice && !strcmp (choice, "fluorescent-l"));
		CHECK (gp_widget_get_choice (whitebalance, 11, &choice) == GP_OK);
		CHECK (choice && !strcmp (choice, "cte"));
		CHECK (gp_widget_get_choice (whitebalance, 17, &choice) == GP_OK);
		CHECK (choice && !strcmp (choice, "color-temp-3"));
	}

	/* The generic capturetarget name must resolve on a Pentax dual-slot
	 * model (issue #59): the Polaris app polls it every ~5 s and mapped
	 * GP_ERROR_NOT_SUPPORTED to a dead control.  Seed the K-1 II model so
	 * the card-writing-mode gate passes; with an empty session cache the
	 * widget must report "Internal RAM". */
	cam->pl->params.pentax.model_no = PENTAX_MODEL_K1_MARK_II;
	CameraWidget *capturetarget = NULL;
	ret = get_single (cam, "capturetarget", &capturetarget, context);
	CHECK (ret == GP_OK);
	CHECK (capturetarget != NULL);
	CHECK (gp_widget_get_name (capturetarget, &name) == GP_OK);
	CHECK (name && !strcmp (name, "capturetarget"));
	CHECK (gp_widget_get_type (capturetarget, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RADIO);
	char *ct_value = NULL;
	CHECK (gp_widget_get_value (capturetarget, &ct_value) == GP_OK);
	CHECK (ct_value && !strcmp (ct_value, "Internal RAM"));

	/* The generic capture-policy widget is virtual state consumed by the
	 * capture path; it must be discoverable independently of immediate AF or
	 * manual lens movement. */
	CameraWidget *autofocus_policy = NULL;
	ret = get_single (cam, "autofocus", &autofocus_policy, context);
	CHECK (ret == GP_OK && autofocus_policy != NULL);
	CHECK (gp_widget_get_type (autofocus_policy, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RADIO);
	CHECK (gp_widget_count_choices (autofocus_policy) == 2);

	/* The K-1 is a separate old-focus model, but shares this virtual policy
	 * surface with the K-1 II and must not require a live AF command. */
	cam->pl->params.pentax.model_no = PENTAX_MODEL_K1;
	autofocus_policy = NULL;
	ret = get_single (cam, "autofocus", &autofocus_policy, context);
	CHECK (ret == GP_OK && autofocus_policy != NULL);
	CHECK (gp_widget_get_type (autofocus_policy, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RADIO);

	/* The same public generic manual-focus widget must be present on both
	 * focus families.  The handler chooses 0x9016 or 0x9017 only when the
	 * action is written; this fixture checks the model-gated widget surface
	 * without issuing a focus command. */
	CameraWidget *manual_focus = NULL;
	ret = get_single (cam, "manualfocusdrive", &manual_focus, context);
	CHECK (ret == GP_OK && manual_focus != NULL);
	CHECK (gp_widget_get_type (manual_focus, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RANGE);

	/* K-1 is a separate old-focus model, not an accidental K-1 II alias. */
	cam->pl->params.pentax.model_no = PENTAX_MODEL_K1;
	manual_focus = NULL;
	ret = get_single (cam, "manualfocusdrivenear", &manual_focus, context);
	CHECK (ret == GP_OK && manual_focus != NULL);
	CHECK (gp_widget_get_type (manual_focus, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_TOGGLE);
	/* pgphoto's updateCameraAutoFocus() resolves the widget literally named
	 * "autofocusdrive" for every non-Sony body -- verified in pgphoto.stock,
	 * where .rodata 0x29c7ec holds that string on the branch taken when
	 * checkCameraVerdor(CAM_VENDOR_SONY) returns 0, which it does for Pentax.
	 * It requires GP_WIDGET_TOGGLE and rejects readonly widgets, so an old-focus
	 * body must expose exactly that or AF reports -1 with no other diagnostic.
	 * The previous assertion here demanded absence on the K-1 family, which is
	 * what made #359 unfixable from inside the driver: it pinned the gate that
	 * hid the widget.  Verified on a physical K-1 II at usb:001,010:
	 * /main/actions/autofocusdrive now enumerates as TOGGLE and writing 1 sends
	 * PTP_OC 0x9011 and returns GP_OK. */
	CameraWidget *autofocus_drive = NULL;
	ret = get_single (cam, "autofocusdrive", &autofocus_drive, context);
	CHECK (ret == GP_OK && autofocus_drive != NULL);
	CHECK (gp_widget_get_type (autofocus_drive, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_TOGGLE);

	/* K-3 III and its Monochrome product share the new-focus generic surface;
	 * the independent product gate is exercised by the utility tests. */
	cam->pl->params.pentax.model_no = PENTAX_MODEL_K3_MARK_III;
	manual_focus = NULL;
	ret = get_single (cam, "manualfocusdrivenear", &manual_focus, context);
	CHECK (ret == GP_OK && manual_focus != NULL);
	CHECK (gp_widget_get_type (manual_focus, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_TOGGLE);
	autofocus_drive = NULL;
	ret = get_single (cam, "autofocusdrive", &autofocus_drive, context);
	CHECK (ret == GP_OK && autofocus_drive != NULL);
	CHECK (gp_widget_get_type (autofocus_drive, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_TOGGLE);
	/* The colour K-3 III has the IT2 colour-temperature control. */
	CameraWidget *colour_temperature = NULL;
	ret = get_single (cam, "pentaxcolortemperature", &colour_temperature,
		context);
	CHECK (ret == GP_OK && colour_temperature != NULL);
	autofocus_policy = NULL;
	ret = get_single (cam, "autofocus", &autofocus_policy, context);
	CHECK (ret == GP_OK && autofocus_policy != NULL);
	CHECK (gp_widget_get_type (autofocus_policy, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RADIO);
	cam->pl->params.pentax.usb_product = 0x018f;
	cam->pl->params.pentax.model_no = PENTAX_MODEL_K3_MARK_III_MONOCHROME;
	autofocus_policy = NULL;
	ret = get_single (cam, "autofocus", &autofocus_policy, context);
	CHECK (ret == GP_OK && autofocus_policy != NULL);
	CHECK (gp_widget_get_type (autofocus_policy, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_RADIO);
	autofocus_drive = NULL;
	ret = get_single (cam, "autofocusdrive", &autofocus_drive, context);
	CHECK (ret == GP_OK && autofocus_drive != NULL);
	CHECK (gp_widget_get_type (autofocus_drive, &wtype) == GP_OK);
	CHECK (wtype == GP_WIDGET_TOGGLE);
	/* IT2 2625 explicitly disables colour temperature for the Monochrome,
	 * despite the shared operation/property code. */
	colour_temperature = NULL;
	ret = get_single (cam, "pentaxcolortemperature", &colour_temperature,
		context);
	CHECK (ret != GP_OK || colour_temperature == NULL);

	/* --- Negative: non-Pentax fixture (no generic property opcodes) stays
	 * fail-closed. Without the vendor match and without the advertised ops,
	 * have_prop() rejects every PENTAX-gated entry, so "aperture" is not even
	 * considered and the lookup misses. --- */
	Camera *cam2 = NULL;
	CHECK (!build_fixture (&cam2, context, /*pentax=*/0, /*advertise_ops=*/0));
	CameraWidget *widget2 = NULL;
	int ret2 = get_single (cam2, "aperture", &widget2, context);
	/* The direct-aperture handler refuses when vendor mode is off, so the
	 * single-config lookup must not yield a usable widget. */
	if (ret2 == GP_OK && widget2 != NULL) {
		fprintf (stderr, "FAIL: non-Pentax fixture unexpectedly exposed 'aperture'\n");
		return 1;
	}

	/* A non-Pentax body with an advertised standard EV property still
	 * uses SetDevicePropValue without any Pentax conditions request. */
	Camera *standard = NULL;
	CHECK (!build_fixture (&standard, context, 0, 1));
	PTPParams *standard_params = &standard->pl->params;
	standard_params->deviceinfo.DeviceProps = &advertised_ev;
	standard_params->deviceinfo.DeviceProps_len = 1;
	standard_params->sendreq_func = reject_request;
	CameraWidget *standard_ev = NULL;
	CHECK (get_single (standard, "exposurecompensation", &standard_ev, context) == GP_OK);
	CHECK (standard_ev);
	CHECK (gp_widget_set_value (standard_ev, "1") == GP_OK);
	first_request = 0;
	write_requests = 0;
	(void) setter.set (standard, "exposurecompensation", standard_ev, context);
	CHECK (first_request == PTP_OC_SetDevicePropValue && write_requests == 1);
	gp_widget_free (standard_ev);

	/* --- #69: menu-name uniqueness via the public list-config path. A
	 * duplicate registration would surface as two identical names in the
	 * camera_list_config output; assert exactly one occurrence on Pentax and
	 * none on a non-Pentax fixture (no new production export needed). */
	uint16_t advertised_whitebalance = PTP_DPC_WhiteBalance;
	cam->pl->params.deviceinfo.DeviceProps = &advertised_whitebalance;
	cam->pl->params.deviceinfo.DeviceProps_len = 1;
	typedef int (*cam_list_config_fn)(Camera *camera, CameraList *list,
	                                  GPContext *context);
	{
		union { void *p; cam_list_config_fn f; } u;
		u.p = dlsym (handle, "camera_list_config");
		if (!u.f) {
			fprintf (stderr, "FAIL: camera_list_config not exported (%s)\n",
				 dlerror());
			return 1;
		}

		CameraList *list = NULL;
		CHECK (gp_list_new (&list) == GP_OK);
		CHECK (u.f (cam, list, context) == GP_OK);
		int count = gp_list_count (list);
		int occurrences = 0;
		int autofocus_occurrences = 0;
		int staraf_occurrences = 0;
		int whitebalance_occurrences = 0;
		for (int i = 0; i < count; i++) {
			const char *nm = NULL;
			if (gp_list_get_name (list, i, &nm) == GP_OK &&
			    nm && !strcmp (nm, "pentaxliveviewafposition"))
				occurrences++;
			if (nm && !strcmp (nm, "autofocus"))
				autofocus_occurrences++;
			if (nm && (!strcmp (nm, "staraf") ||
				!strcmp (nm, "starafmode") ||
				!strcmp (nm, "starafdrive") ||
				!strcmp (nm, "afwithliveview")))
				staraf_occurrences++;
			if (nm && !strcmp (nm, "whitebalance"))
				whitebalance_occurrences++;
		}
		CHECK (occurrences == 1);
		CHECK (autofocus_occurrences == 1);
		CHECK (whitebalance_occurrences == 1);
		/* IT2 exposes AF-when-released/TouchAF policy, but no identified
		 * StarAF command.  Do not publish a speculative StarAF widget. */
		CHECK (staraf_occurrences == 0);
		gp_list_free (list);

		/* A non-Pentax fixture must not surface the entry at all: vendor
		 * matching fails, so have_prop() rejects the PENTAX-gated entry.
		 */
		CHECK (gp_list_new (&list) == GP_OK);
		CHECK (u.f (cam2, list, context) == GP_OK);
		count = gp_list_count (list);
		occurrences = 0;
		autofocus_occurrences = 0;
		for (int i = 0; i < count; i++) {
			const char *nm = NULL;
			if (gp_list_get_name (list, i, &nm) == GP_OK &&
			    nm && !strcmp (nm, "pentaxliveviewafposition"))
				occurrences++;
			if (nm && !strcmp (nm, "autofocus"))
				autofocus_occurrences++;
		}
		CHECK (occurrences == 0);
		CHECK (autofocus_occurrences == 0);
		gp_list_free (list);
	}

	printf ("OK: public generic aperture, shutter, ISO and autofocus controls resolve seeded "
	       "Pentax descriptors, stay fail-closed for "
	       "non-Pentax, and Pentax-only controls are registered exactly once (#69)\n");
	return 0;
}
