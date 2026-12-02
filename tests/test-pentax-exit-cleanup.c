/* camera_exit() must release the RAW+JPEG companion filename.

 * camera_exit() is the real production body, extracted verbatim from
 * camlibs/pentax/library.c. Built with AddressSanitizer: the test itself asserts
 * nothing about memory, it just exercises the path and LeakSanitizer decides.

 * camera_capture() stores the RAW+JPEG companion name in camera->pl->lastfn so
 * camera_wait_for_event() can pick it up on the next call. If the client never
 * calls wait_for_event -- or exits before the event arrives -- that strdup is
 * still owned by the private library, and the original camera_exit() freed only
 * the struct, leaking one filename per RAW+JPEG capture for the life of the
 * process. A long-lived pgphoto worker that repeatedly opens and closes a K-5 in
 * RAW+JPEG grows without bound.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef struct { int dummy; } GPContext;
typedef void *GPPort;

/* Layout must match the camlib's private struct: pslr is ipslr_handle_t, a struct
 * BY VALUE, which is why camera_exit() can write &camera->pl->pslr. */
typedef struct { uint32_t id; } ipslr_model_info_t;
#define MAX_SEGMENTS 4
typedef struct { uint32_t addr; uint32_t length; } ipslr_segment_t;
struct ipslr_handle {
    GPPort fd;
    uint32_t id;
    ipslr_model_info_t *model;
    ipslr_segment_t segments[MAX_SEGMENTS];
    uint32_t segment_count;
    uint32_t offset;
};
typedef struct ipslr_handle ipslr_handle_t;

struct _CameraPrivateLibrary {
    ipslr_handle_t   pslr;
    char            *lastfn;
    int              capcnt;
};
typedef struct _CameraPrivateLibrary CameraPrivateLibrary;

/* Camera.pl is a typed pointer in the real header, not void*: camera_exit()
 * dereferences camera->pl->pslr directly. */
typedef struct {
    GPPort                 port;
    CameraPrivateLibrary  *pl;
} Camera;

#define GP_OK 0

static int disconnect_calls;
static void pslr_disconnect(ipslr_handle_t *p) { (void)p; disconnect_calls++; }

/* ---- the production code under test --------------------------------------- */

#include "test-pentax-exit-cleanup.inc"

int main(void) {
    int failures = 0;

    /* The leak case: a RAW+JPEG capture left a companion filename behind and the
     * client exits without consuming it. LeakSanitizer reports this if camera_exit
     * forgets lastfn. */
    {
        Camera cam;
        memset(&cam, 0, sizeof(cam));
        cam.pl = calloc(1, sizeof(CameraPrivateLibrary));
        ((CameraPrivateLibrary *)cam.pl)->lastfn = strdup("capt0000.jpg");
        if (camera_exit(&cam, NULL) != GP_OK) {
            fprintf(stderr, "FAIL: camera_exit did not return GP_OK\n");
            failures++;
        }
        if (disconnect_calls != 1) {
            fprintf(stderr, "FAIL: pslr_disconnect called %d times\n", disconnect_calls);
            failures++;
        }
        /* cam.pl must have been cleared; reading it afterwards would be UAF. */
        if (cam.pl != NULL) {
            fprintf(stderr, "FAIL: camera_exit left camera->pl dangling\n");
            failures++;
        }
    }

    /* Exit after the event was consumed: lastfn is already NULL, so this must not
     * double-free or crash. */
    {
        Camera cam;
        memset(&cam, 0, sizeof(cam));
        cam.pl = calloc(1, sizeof(CameraPrivateLibrary));
        ((CameraPrivateLibrary *)cam.pl)->lastfn = NULL;
        if (camera_exit(&cam, NULL) != GP_OK) {
            fprintf(stderr, "FAIL: camera_exit with no pending lastfn failed\n");
            failures++;
        }
    }

    /* Defensive: a half-initialised session (camera_init failed before assigning
     * pl) must not be dereferenced. */
    {
        Camera cam;
        memset(&cam, 0, sizeof(cam));
        cam.pl = NULL;
        if (camera_exit(&cam, NULL) != GP_OK) {
            fprintf(stderr, "FAIL: camera_exit on null pl failed\n");
            failures++;
        }
    }

    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("ok: camera_exit releases the companion filename\n");
    return 0;
}
