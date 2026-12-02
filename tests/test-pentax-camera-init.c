/* camera_init() must refuse to register a body that failed to connect.

 * camera_init() is the real production body, extracted verbatim from
 * camlibs/pentax/library.c by extract-pentax-save-buffer.py. Only pslr_connect()
 * and the filesystem hook are mocked.
 *
 * Two defects are pinned here:
 *
 * 1. pslr_connect()'s return value was discarded, so a camera that answered
 *    garbage or not at all still registered as fully usable. That is not merely a
 *    misleading later error: on failure model stays NULL, and save_buffer()
 *    dereferences ((ipslr_handle_t*)camhandle)->model->id unconditionally, so the
 *    first capture after a failed connect was a null-pointer dereference.
 *
 * 2. The failure test has to be `!= PSLR_OK`, not `< 0`. The pslr_result enum is
 *    POSITIVE (PSLR_DEVICE_ERROR=1, PSLR_SCSI_ERROR=2, ...) and CHECK() propagates
 *    those values verbatim; only the unknown-model path returns -1. A signed test
 *    catches one failure mode out of six and lets the camera register anyway --
 *    which is exactly what a first draft of this fix did, and what the positive
 *    cases below would have missed.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define CHECK_TEST(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expression); \
        failures++; \
    } \
} while (0)

/* ---- stand-ins for the gphoto2 types camera_init() touches ---------------- */

typedef struct { void *lh; } CameraListPriv;
typedef struct { int dummy; } CameraFilesystem;
typedef struct { int dummy; } GPContext;
typedef struct { int dummy; } CameraText;
typedef struct { int dummy; } CameraWidget;
typedef struct { int dummy; } CameraFilePath;
typedef void *GPPort;

typedef struct {
    int (*exit)(void *, void *);
    int (*summary)(void *, void *, void *);
    int (*get_config)(void *, void **, void *);
    int (*set_config)(void *, void *, void *);
    int (*capture)(void *, int, void *, void *);
    int (*trigger_capture)(void *, void *);
    int (*wait_for_event)(void *, int, void *, void **, void *);
} CameraFunctions;

typedef struct {
    GPPort                port;
    void                 *pl;
    CameraFilesystem     *fs;
    CameraFunctions      *functions;
} Camera;

typedef struct { int dummy; } CameraFilesystemFuncs;

/* ---- pslr types, matching the real layout camera_init() relies on --------- */

typedef enum {
    PSLR_OK = 0,
    PSLR_DEVICE_ERROR,
    PSLR_SCSI_ERROR,
    PSLR_COMMAND_ERROR,
    PSLR_READ_ERROR,
    PSLR_NO_MEMORY,
    PSLR_PARAM,
    PSLR_ERROR_MAX
} pslr_result;

typedef void *pslr_handle_t;
typedef int   pslr_buffer_type;
typedef struct { uint32_t addr; uint32_t length; } ipslr_segment_t;
typedef struct { uint32_t id; } ipslr_model_info_t;

/* Two distinct names, easy to confuse:
 *   pslr_handle_t  is `void *` -- the public opaque handle.
 *   ipslr_handle_t is `struct ipslr_handle` -- the real internal struct.
 * _CameraPrivateLibrary.pslr is the STRUCT BY VALUE, which is why cpl->pslr.fd
 * compiles and why the fix casts &cpl->pslr rather than cpl->pslr.
 * MAX_SEGMENTS is 4 in pslr_model.h; mirrored here so layout matches. */
#define MAX_SEGMENTS 4
struct ipslr_handle {
    GPPort fd;
    uint32_t id;
    ipslr_model_info_t *model;
    ipslr_segment_t segments[MAX_SEGMENTS];
    uint32_t segment_count;
    uint32_t offset;
};
typedef struct ipslr_handle ipslr_handle_t;

/* Exactly the camlib's private struct: pslr is ipslr_handle_t, a struct BY VALUE
 * (not the void* pslr_handle_t). */
struct _CameraPrivateLibrary {
    ipslr_handle_t   pslr;
    char            *lastfn;
    int              capcnt;
};
typedef struct _CameraPrivateLibrary CameraPrivateLibrary;

#define GP_OK                     0
#define GP_ERROR                  (-1)
#define GP_ERROR_MODEL_NOT_FOUND  (-53)
#define GP_ERROR_BAD_PARAMETERS   (-52)
#define GP_LOG_DEBUG              1
#define GP_LOG_ERROR              3

/* ---- observable mock state ------------------------------------------------ */

static int   connect_return;
static int   set_funcs_calls;
static void *set_funcs_last_fs;

static void gp_log(int level, const char *cat, const char *fmt, ...) {
    (void)level; (void)cat; (void)fmt;
}

/* Mirrors pslr_connect(): on success it identifies the body and fills in model;
 * on failure it may leave model unset (-1) or propagate a positive PSLR_* error
 * from a failed SCSI command, with model still NULL. */
static int pslr_connect(pslr_handle_t h) {
    ipslr_handle_t *p = (ipslr_handle_t *)h;
    static ipslr_model_info_t identified = { 0x12e76 };   /* K-5 */
    if (connect_return == PSLR_OK) {
        p->model = &identified;
        return PSLR_OK;
    }
    return connect_return;
}

static int gp_filesystem_set_funcs(CameraFilesystem *fs,
                                   CameraFilesystemFuncs *funcs, void *data) {
    (void)funcs; (void)data;
    set_funcs_calls++;
    set_funcs_last_fs = fs;
    return GP_OK;
}

/* Stubs for the driver entry points camera_init() wires up on success. They must
 * carry the exact names the production body assigns, because it takes their
 * addresses. */
static int  camera_exit(void *a, void *b) { (void)a; (void)b; return GP_OK; }
static int  camera_summary(void *a, void *b, void *c) { (void)a; (void)b; (void)c; return GP_OK; }
static int  camera_get_config(void *a, void **b, void *c) { (void)a; (void)b; (void)c; return GP_OK; }
static int  camera_set_config(void *a, void *b, void *c) { (void)a; (void)b; (void)c; return GP_OK; }
static int  camera_capture(void *a, int b, void *c, void *d) { (void)a; (void)b; (void)c; (void)d; return GP_OK; }
static int  camera_trigger_capture(void *a, void *b) { (void)a; (void)b; return GP_OK; }
static int  camera_wait_for_event(void *a, int b, void *c, void **d, void *e) {
    (void)a; (void)b; (void)c; (void)d; (void)e; return GP_OK;
}

static CameraFilesystemFuncs fsfuncs = { 0 };

/* ---- the production code under test --------------------------------------- */

#include "test-pentax-camera-init.inc"

/* ---- helpers -------------------------------------------------------------- */

static int run_init(Camera *cam, CameraFunctions *fn) {
    connect_return = PSLR_OK;
    set_funcs_calls = 0;
    cam->port = NULL;
    cam->pl = NULL;
    cam->fs = (CameraFilesystem *)0x1234;   /* non-NULL, so we can see it reach the hook */
    cam->functions = fn;
    return camera_init(cam, NULL);
}

int main(void) {
    int failures = 0;

    /* pslr_result_to_gp() must never report success for a failed result. */
    CHECK_TEST(pslr_result_to_gp(PSLR_OK) == GP_OK);
    CHECK_TEST(pslr_result_to_gp(PSLR_PARAM) == GP_ERROR_BAD_PARAMETERS);
    CHECK_TEST(pslr_result_to_gp(PSLR_DEVICE_ERROR) != GP_OK);
    CHECK_TEST(pslr_result_to_gp(PSLR_SCSI_ERROR) != GP_OK);

    /* Happy path: connect succeeds, driver is wired up. */
    {
        Camera cam; CameraFunctions fn; memset(&fn, 0, sizeof(fn)); memset(&cam, 0, sizeof(cam));
        CHECK_TEST(run_init(&cam, &fn) == GP_OK);
        CHECK_TEST(cam.pl != NULL);
        CHECK_TEST(set_funcs_calls == 1);
        free(cam.pl);
    }

    /* THE REGRESSION: a positive PSLR error. This is what a dead or unresponsive
     * SCSI transport actually returns, because the enum is positive and CHECK()
     * propagates it verbatim. Discarding the return (the original) or testing
     * `< 0` both let this register as a usable camera. */
    {
        Camera cam; CameraFunctions fn; memset(&fn, 0, sizeof(fn)); memset(&cam, 0, sizeof(cam));
        connect_return = PSLR_DEVICE_ERROR;      /* == 1, positive */
        set_funcs_calls = 0;
        cam.port = NULL; cam.pl = NULL; cam.fs = (CameraFilesystem *)0x1234;
        cam.functions = &fn;
        int ret = camera_init(&cam, NULL);
        CHECK_TEST(ret != GP_OK);
        CHECK_TEST(cam.pl == NULL);              /* no half-initialised session left behind */
        CHECK_TEST(set_funcs_calls == 0);        /* driver not registered */
    }

    /* Same for each other positive failure mode. */
    {
        int modes[] = { PSLR_SCSI_ERROR, PSLR_COMMAND_ERROR, PSLR_READ_ERROR,
                        PSLR_NO_MEMORY, PSLR_PARAM };
        for (size_t i = 0; i < sizeof(modes)/sizeof(modes[0]); i++) {
            Camera cam; CameraFunctions fn;
            memset(&fn, 0, sizeof(fn)); memset(&cam, 0, sizeof(cam));
            connect_return = modes[i];
            set_funcs_calls = 0;
            cam.port = NULL; cam.pl = NULL; cam.fs = (CameraFilesystem *)0x1234;
            cam.functions = &fn;
            CHECK_TEST(camera_init(&cam, NULL) != GP_OK);
            CHECK_TEST(cam.pl == NULL);
            CHECK_TEST(set_funcs_calls == 0);
        }
    }

    /* -1 means identification found no known body, which is a distinct diagnosis
     * from a dead transport. */
    {
        Camera cam; CameraFunctions fn; memset(&fn, 0, sizeof(fn)); memset(&cam, 0, sizeof(cam));
        connect_return = -1;
        set_funcs_calls = 0;
        cam.port = NULL; cam.pl = NULL; cam.fs = (CameraFilesystem *)0x1234;
        cam.functions = &fn;
        CHECK_TEST(camera_init(&cam, NULL) == GP_ERROR_MODEL_NOT_FOUND);
        CHECK_TEST(cam.pl == NULL);
    }

    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("ok: camera_init refuses to register a body that failed to connect\n");
    return 0;
}
