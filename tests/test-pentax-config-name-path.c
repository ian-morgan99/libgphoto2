/* test-pentax-config-name-path.c
 *
 * Regression test for section-qualified configuration names (issues #369/#389).
 *
 * Callers hand back the widget paths their tooling reports -- "/main/imgsettings/iso" --
 * but _get_config() and _set_config() compared the request against a bare submenu name,
 * so a qualified name matched nothing.  A failed single lookup returns without touching
 * the wire, and the caller then re-reads the whole tree: on a K-1 II that is 63 PTP
 * transactions and ~8 s for a property that costs 13 transactions and ~2 s by leaf name.
 *
 * Drives the REAL public config path: dlopens the built ptp2 camlib via CAMLIBS and calls
 * its exported camera_get_single_config()/camera_set_single_config() with a hand-built
 * Camera fixture whose PTP state is pre-seeded, so no wire IO is needed to resolve a name.
 * That matters here: the bug is about which menu entries get visited before anything is
 * sent, so an offline fixture exercises exactly the code under test.
 *
 * Asserts, in order of how easily a "just strip the prefix" fix would pass them and fail
 * the real requirement:
 *   1. bare names still resolve            -- no behaviour change for existing callers
 *   2. qualified names resolve             -- the fix
 *   3. a qualified name whose section does not own the leaf is still rejected
 *                                          -- the section is honoured, not discarded; two
 *                                             menus sharing a leaf name cannot be confused
 *   4. malformed and non-widget paths are left alone rather than reinterpreted
 *   5. the setter accepts the same form
 */

#include "config.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <gphoto2/gphoto2-library.h>

/* ptp2 camlib private layout: PTPParams + the descriptors we seed. */
#include "ptp.h"
#include "ptp-private.h"
#include "pentax-utils.h"

typedef int (*cam_get_single_config_fn)(Camera *camera, const char *confname,
                                       CameraWidget **widget, GPContext *context);
typedef int (*cam_set_single_config_fn)(Camera *camera, const char *confname,
                                       CameraWidget *widget, GPContext *context);

#define CHECK(expression) do { \
        if (!(expression)) { \
                fprintf (stderr, "FAIL line %d: %s\n", __LINE__, #expression); \
                return 1; \
        } \
} while (0)

/* A property no menu row claims, so it is reachable only through the generic "other"
 * section -- which names its entries by hex code rather than by submenu name. The K-1 II
 * really does advertise this one. */
#define GENERIC_PROP 0xd406

static int wire_requests;
#ifdef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
static int unsafe_sample, condition_reads;
static int bulb_fixture, timer_enabled, green_count, apply_green, unexpected;
#endif

/* Reject writes so the setter path can be exercised without a body. Reads resolve from the
 * seeded descriptor cache and never get here. */
static uint16_t
reject_write (PTPParams *params, PTPContainer *request, int phase)
{
        (void) params;
        (void) request;
        (void) phase;
        wire_requests++;
#ifdef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
        if (bulb_fixture) {
                if (request->Code == PTP_OC_PENTAX_GetAllConditions)
                        return PTP_RC_OK;
                if (request->Code == PTP_OC_PENTAX_InterruptFunction && !request->Nparam) {
                        green_count++;
                        if (apply_green)
                                timer_enabled = 0;
                        return PTP_RC_OK;
                }
                unexpected++;
        }
#endif
        return PTP_RC_GeneralError;
}

/* Idle conditions: nothing shooting, and Av/Tv/ISO/EV all changeable, so the Pentax
 * setter's preflight reaches the write instead of stopping at the gate. */
static uint16_t
send_idle_conditions (PTPParams *params, PTPContainer *request, PTPDataHandler *handler)
{
        unsigned char conditions[PENTAX_CONDITIONS_MIN_SIZE] = {0};
        (void) request;
        conditions[184] = 8; /* Manual */
        conditions[504] = 15; /* Av, Tv, ISO and EV changeable */
#ifdef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
        if (bulb_fixture) {
                conditions[24] = 3;
                conditions[184] = 9;
                conditions[504] = timer_enabled ? 0x40 : 0;
                conditions[272] = 20;
                conditions[276] = 1;
                if (++condition_reads == unsafe_sample)
                        conditions[36] = 1; /* outstanding candidate */
        }
#endif
        return handler->putfunc (params, handler->priv, sizeof (conditions), conditions);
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

/* Seed a Pentax K-1 II-shaped PTPParams block.
 *
 * iso      -> imgsettings menu, resolved through the direct Pentax descriptor, which is
 *             deliberately absent from DeviceInfo (that is how the body actually behaves).
 * 0xd406   -> "other" menu, driven by DeviceProps and named by hex code.
 * Both descriptors carry a fresh timestamp so lookups resolve from the property cache. */
static void
seed_pentax_params (PTPParams *params)
{
        memset (params, 0, sizeof (*params));
        params->byteorder = PTP_DL_LE;
        params->cachetime = 60;

        params->deviceinfo.VendorExtensionID = PTP_VENDOR_PENTAX;
        params->pentax.supported_model = 1;
        params->pentax.vendor_mode_enabled = 1;
        params->pentax.model_no = PENTAX_MODEL_K1_MARK_II;

        /* Generic property opcodes advertised so opcode-gated entries pass have_prop(). */
        uint16_t *ops = malloc (2 * sizeof (*ops));
        if (ops) {
                ops[0] = PTP_OC_GetDevicePropDesc;
                ops[1] = PTP_OC_GetDevicePropValue;
                params->deviceinfo.Operations = ops;
                params->deviceinfo.Operations_len = 2;
        }

        /* The generic section is driven by DeviceProps, so advertise the unclaimed code there. */
        static uint16_t props[1];
        props[0] = GENERIC_PROP;
        params->deviceinfo.DeviceProps = props;
        params->deviceinfo.DeviceProps_len = 1;

        PTPDevicePropDesc *dpd = calloc (2, sizeof (*dpd));
        if (!dpd)
                return;
        dpd[0].DevicePropCode = PTP_DPC_PENTAX_ExtendedISO;
        dpd[0].DataType       = PTP_DTC_UINT32;
        dpd[0].GetSet         = PTP_DPGS_GetSet;
        dpd[0].FormFlag       = PTP_DPFF_Enumeration;
        /* K-1 II full-stop list in the v137 code 265 reply. */
        dpd[0].FORM.Enum.NumberOfValues = 12;
        dpd[0].FORM.Enum.SupportedValue = calloc (12, sizeof (PTPPropValue));
        if (dpd[0].FORM.Enum.SupportedValue) {
                unsigned int i;
                for (i = 0; i < 12; ++i)
                        dpd[0].FORM.Enum.SupportedValue[i].u32 = 100U << i;
        }
        dpd[0].CurrentValue.u32 = 200;
        dpd[0].timestamp = time (NULL);

        dpd[1].DevicePropCode = GENERIC_PROP;
        dpd[1].DataType       = PTP_DTC_UINT16;
        dpd[1].GetSet         = PTP_DPGS_GetSet;
        dpd[1].FormFlag       = PTP_DPFF_None;
        dpd[1].CurrentValue.u16 = 50;
        dpd[1].timestamp = time (NULL);

        params->dpd_cache.val = dpd;
        params->dpd_cache.len = 2;
}

/* Build a Camera fixture with the given PTP state attached as private data. */
static int
build_fixture (Camera **out)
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
        ab.usb_product = 0x0183; /* K-1 II */
        gp_camera_set_abilities (camera, ab);

        camera->pl = calloc (1, sizeof (CameraPrivateLibrary));
        if (!camera->pl) {
                fprintf (stderr, "out of memory for pl\n");
                return 1;
        }
        seed_pentax_params (&camera->pl->params);

        camera->pl->params.data = calloc (1, sizeof (PTPData));
        if (!camera->pl->params.data) {
                fprintf (stderr, "out of memory for PTPData\n");
                return 1;
        }
        camera->pl->params.sendreq_func = reject_write;
        camera->pl->params.getresp_func = respond_ok;
        camera->pl->params.getdata_func = send_idle_conditions;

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
        cam_set_single_config_fn set_single;
        {
                union { void *p; cam_get_single_config_fn f; } u1;
                union { void *p; cam_set_single_config_fn f; } u2;
                u1.p = dlsym (handle, "camera_get_single_config");
                get_single = u1.f;
                u2.p = dlsym (handle, "camera_set_single_config");
                set_single = u2.f;
        }
        if (!get_single || !set_single) {
                fprintf (stderr, "FAIL: config entry points not exported (%s)\n", dlerror());
                return 1;
        }

        GPContext *context = gp_context_new ();
        CHECK (context);

        Camera *cam = NULL;
        CHECK (!build_fixture (&cam));

        const char *name = NULL;
        CameraWidgetType wtype;

        /* --- 1. Bare names keep working exactly as before. --- */
        CameraWidget *iso = NULL;
        CHECK (get_single (cam, "iso", &iso, context) == GP_OK);
        CHECK (iso != NULL);
        CHECK (gp_widget_get_name (iso, &name) == GP_OK);
        CHECK (name && !strcmp (name, "iso"));
        CHECK (gp_widget_get_type (iso, &wtype) == GP_OK);
        CHECK (wtype == GP_WIDGET_RADIO);
        char *iso_value = NULL;
        CHECK (gp_widget_get_value (iso, &iso_value) == GP_OK);
        CHECK (iso_value && !strcmp (iso_value, "200"));
        {
                const char *choice = NULL;
                CHECK (gp_widget_count_choices (iso) == 12);
                CHECK (gp_widget_get_choice (iso, 6, &choice) == GP_OK && !strcmp (choice, "6400"));
                CHECK (gp_widget_get_choice (iso, 7, &choice) == GP_OK && !strcmp (choice, "12800"));
                CHECK (gp_widget_get_choice (iso, 11, &choice) == GP_OK && !strcmp (choice, "204800"));
        }

        /* --- 2. Section-qualified names resolve without walking the tree. --- */
        CameraWidget *iso_q = NULL;
        CHECK (get_single (cam, "/main/imgsettings/iso", &iso_q, context) == GP_OK);
        CHECK (iso_q != NULL);
        CHECK (gp_widget_get_name (iso_q, &name) == GP_OK);
        CHECK (name && !strcmp (name, "iso"));
        char *iso_q_value = NULL;
        CHECK (gp_widget_get_value (iso_q, &iso_q_value) == GP_OK);
        CHECK (iso_q_value && !strcmp (iso_q_value, "200"));

        /* The generic section names entries by hex property code, so the qualified form has
         * to work there too -- that branch compares a formatted buffer, not a menu name. */
        CameraWidget *other_q = NULL;
        CHECK (get_single (cam, "/main/other/d406", &other_q, context) == GP_OK);
        CHECK (other_q != NULL);

        /* --- 3. The section is honoured, not discarded. --- */
        /* "iso" lives in imgsettings. Asking for it under capturesettings must fail: if the
         * section were ignored this would resolve, and a caller with a mistyped path would
         * silently get a widget from somewhere else. */
        CameraWidget *wrong = NULL;
        CHECK (get_single (cam, "/main/capturesettings/iso", &wrong, context)
               == GP_ERROR_BAD_PARAMETERS);
        CHECK (wrong == NULL);

        /* Likewise a section that does not exist at all. */
        CameraWidget *bogus = NULL;
        CHECK (get_single (cam, "/main/nosuchsection/iso", &bogus, context)
               == GP_ERROR_BAD_PARAMETERS);
        CHECK (bogus == NULL);

        /* --- 4. Things that are not widget paths are left alone. --- */
        /* Malformed: nothing after the final slash. Must not be read as "every leaf". */
        CameraWidget *malformed = NULL;
        CHECK (get_single (cam, "/main/", &malformed, context) == GP_ERROR_BAD_PARAMETERS);
        CHECK (malformed == NULL);

        /* A leading slash that is not our window is not a path we produced. */
        CameraWidget *other_root = NULL;
        CHECK (get_single (cam, "/other/iso", &other_root, context) == GP_ERROR_BAD_PARAMETERS);
        CHECK (other_root == NULL);

        /* --- 5. The setter accepts the same form. --- */
        /* The transport rejects the write, so this cannot succeed end to end. What matters is
         * that it does not come back "not found": BAD_PARAMETERS from _set_config is the
         * name-matching failure, and it is what previously forced callers into a full-tree
         * set. Any other error means the entry was located and reached the property. */
        CameraWidget *to_set = NULL;
        CHECK (gp_widget_new (GP_WIDGET_RADIO, "ISO Speed", &to_set) == GP_OK);
        CHECK (gp_widget_set_name (to_set, "iso") == GP_OK);
        CHECK (gp_widget_set_value (to_set, "400") == GP_OK);
        CHECK (gp_widget_set_changed (to_set, 1) == GP_OK);

        wire_requests = 0;
        int set_ret = set_single (cam, "/main/imgsettings/iso", to_set, context);
        if (set_ret == GP_ERROR_BAD_PARAMETERS) {
                fprintf (stderr, "FAIL: setter rejected a section-qualified name it must\n"
                                 "      accept (%s)\n", gp_result_as_string (set_ret));
                return 1;
        }

#ifdef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
        /* Run through the built ptp2 public config handlers, with just
         * the PTP wire replaced. No timer property writes are permitted. */
        {
                CameraWidget *tv = NULL, *probe = NULL;
                PTPParams *params = &cam->pl->params;
                int rd, on = 1;
                const char *label = NULL;
                uint16_t *ops = realloc (params->deviceinfo.Operations, 4 * sizeof (*ops));
                CHECK (ops);
                ops[2] = PTP_OC_PENTAX_GetAllConditions;
                ops[3] = PTP_OC_PENTAX_InterruptFunction;
                params->deviceinfo.Operations = ops;
                params->deviceinfo.Operations_len = 4;
                params->pentax.usb_product = 0x0183;
                bulb_fixture = timer_enabled = 1;
                CHECK (get_single (cam, "shutterspeed", &tv, context) == GP_OK);
                CHECK (gp_widget_count_choices (tv) == 1);
                CHECK (gp_widget_get_readonly (tv, &rd) == GP_OK && rd);
                CHECK (gp_widget_get_value (tv, &label) == GP_OK && !strcmp (label, "00:20"));
                gp_widget_free (tv);
                CHECK (get_single (cam, "pentaxbulbtimerprobe", &probe, context) == GP_OK);
                CHECK (gp_widget_set_value (probe, &on) == GP_OK);
                CHECK (set_single (cam, "pentaxbulbtimerprobe", probe, context) < GP_OK);
                CHECK (timer_enabled && green_count == 1);
                /* v143: unreadable before vendor enable. A generic recovery
                 * flag alone must never grant a Green attempt. */
                params->pentax.recovery_required = 1;
                params->pentax.recovery_conditions_unreadable = 1;
                CHECK (gp_widget_set_changed (probe, 1) == GP_OK);
                CHECK (set_single (cam, "pentaxbulbtimerprobe", probe, context) == GP_ERROR_CAMERA_BUSY);
                CHECK (green_count == 1);
                params->pentax.green_pre_enable_unknown = 1;
                params->pentax.capture_output_pending = 1;
                CHECK (gp_widget_set_changed (probe, 1) == GP_OK);
                CHECK (set_single (cam, "pentaxbulbtimerprobe", probe, context) == GP_ERROR_CAMERA_BUSY);
                params->pentax.capture_output_pending = 0;
                params->pentax.green_pre_enable_unknown = 1;
                params->inliveview = 1;
                CHECK (gp_widget_set_changed (probe, 1) == GP_OK);
                CHECK (set_single (cam, "pentaxbulbtimerprobe", probe, context) == GP_ERROR_CAMERA_BUSY);
                params->inliveview = 0;
                params->pentax.green_pre_enable_unknown = 1;
                unsafe_sample = 2;
                condition_reads = 0;
                CHECK (gp_widget_set_changed (probe, 1) == GP_OK);
                CHECK (set_single (cam, "pentaxbulbtimerprobe", probe, context) == GP_ERROR_CAMERA_BUSY);
                CHECK (green_count == 1 && condition_reads == 2);
                CHECK (!params->pentax.green_pre_enable_unknown);
                unsafe_sample = 0;
                params->pentax.green_pre_enable_unknown = 1;
                apply_green = 1;
                CHECK (gp_widget_set_changed (probe, 1) == GP_OK);
                CHECK (set_single (cam, "pentaxbulbtimerprobe", probe, context) == GP_OK);
                CHECK (!timer_enabled && green_count == 2);
                CHECK (params->pentax.recovery_required && !params->pentax.green_pre_enable_unknown);
                CHECK (gp_widget_set_changed (probe, 1) == GP_OK);
                CHECK (set_single (cam, "pentaxbulbtimerprobe", probe, context) < GP_OK);
                gp_widget_free (probe);
                tv = NULL;
                CHECK (get_single (cam, "shutterspeed", &tv, context) == GP_OK);
                CHECK (gp_widget_get_readonly (tv, &rd) == GP_OK && !rd);
                CHECK (gp_widget_count_choices (tv) == 64);
                CHECK (gp_widget_get_choice (tv, 0, &label) == GP_OK && !strcmp (label, "00:01"));
                CHECK (gp_widget_get_choice (tv, 63, &label) == GP_OK && !strcmp (label, "10:00"));
                CHECK (gp_widget_set_value (tv, "10:00") == GP_OK);
                CHECK (set_single (cam, "shutterspeed", tv, context) == GP_OK);
                CHECK (params->pentax.software_bulb_seconds == 600);
                gp_widget_free (tv);
                tv = NULL;
                CHECK (get_single (cam, "shutterspeed", &tv, context) == GP_OK);
                CHECK (gp_widget_get_value (tv, &label) == GP_OK && !strcmp (label, "10:00"));
                gp_widget_free (tv);
                CHECK (green_count == 2 && !unexpected);
                puts ("PASS: simulated K-1 II timer readback, Green and software presets");
        }
#endif
        gp_widget_free (iso);
        gp_widget_free (iso_q);
        gp_widget_free (other_q);
        gp_widget_free (to_set);
        gp_camera_free (cam);
        gp_context_unref (context);

        printf ("PASS: section-qualified config names resolve; a mismatched section is still rejected\n");
        return 0;
}
