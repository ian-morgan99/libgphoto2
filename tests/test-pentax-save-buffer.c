/* #396-adjacent (legacy Pentax): a truncated buffer download must be an error,
 * not a success carrying a partial byte count.
 *
 * save_buffer() and open_buffer_size() are the real production bodies, extracted
 * verbatim from camlibs/pentax/library.c by extract-pentax-save-buffer.py. Only
 * the transport is mocked, so this exercises the control flow we ship without a
 * camera.
 *
 * Why this exists: pslr_buffer_read() returns 0 both at end-of-buffer and when
 * ipslr_download() fails. The original loop broke out on 0 either way and then
 * returned however many bytes it had fetched. Callers test `length >= GP_OK` and
 * GP_OK is 0, so a partial download read as success: a K-5 that dropped the link
 * mid-frame published a truncated PEF/JPEG, reported it to the client as a
 * completed capture, and never retried. A zero-byte failure returned 0, which
 * also satisfied `>= GP_OK` and ended the retry loop.
 *
 * The fix distinguishes the two cases by comparing against the segment table that
 * pslr_buffer_open() fills in. These tests pin both halves: a short read must be
 * an error, and a complete read must still succeed.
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

/* ---- minimal stand-ins for the camlib types save_buffer() touches ---------- */

typedef void *pslr_handle_t;
typedef int   pslr_buffer_type;
typedef struct { uint32_t addr; uint32_t length; } ipslr_segment_t;
typedef struct { uint32_t id; } ipslr_model_info_t;

#define MAX_SEGMENTS 8
struct ipslr_handle {
    uint32_t id;
    ipslr_model_info_t *model;
    ipslr_segment_t segments[MAX_SEGMENTS];
    uint32_t segment_count;
    uint32_t offset;
};
typedef struct ipslr_handle ipslr_handle_t;

#define PSLR_OK        0
#define PSLR_ERROR     1
#define PSLR_BUF_PEF   2
#define GP_OK          0
#define GP_ERROR       (-1)
#define GP_LOG_DEBUG   1
#define GP_LOG_ERROR   3

typedef struct { char *data; size_t len; } CameraFile;

/* ---- observable mock state ------------------------------------------------ */

static int      open_calls, close_calls;
static uint32_t read_budget_bytes;   /* bytes the mock will hand out before "failing" */
static int      append_should_fail;
static uint32_t appended_bytes;

static void gp_log(int level, const char *cat, const char *fmt, ...) {
    (void)level; (void)cat; (void)fmt;
}

static int pslr_buffer_open(pslr_handle_t h, int bufno, pslr_buffer_type t, int res) {
    (void)bufno; (void)t; (void)res;
    open_calls++;
    ((ipslr_handle_t *)h)->offset = 0;
    return PSLR_OK;
}

static void pslr_buffer_close(pslr_handle_t h) { (void)h; close_calls++; }

/* Mirrors the real contract exactly: advance offset on success, return 0 on
 * failure WITHOUT advancing, and return 0 at end-of-buffer. */
static uint32_t pslr_buffer_read(pslr_handle_t h, uint8_t *buf, uint32_t size) {
    ipslr_handle_t *p = (ipslr_handle_t *)h;
    uint32_t total = 0, i;
    for (i = 0; i < p->segment_count; i++) total += p->segments[i].length;
    if (p->offset >= total) return 0;                 /* genuine end of buffer */
    if (read_budget_bytes == 0) return 0;             /* download failed */
    uint32_t n = size < (total - p->offset) ? size : (total - p->offset);
    if (n > read_budget_bytes) n = read_budget_bytes;
    memset(buf, 0xAB, n);
    p->offset += n;
    read_budget_bytes -= n;
    return n;
}

static int gp_file_append(CameraFile *f, const char *data, unsigned long len) {
    (void)f; (void)data;
    if (append_should_fail) return GP_ERROR;
    appended_bytes += (uint32_t)len;
    return GP_OK;
}

/* ---- the production code under test --------------------------------------- */

#include "test-pentax-save-buffer.inc"

/* ---- helpers -------------------------------------------------------------- */

static ipslr_model_info_t model_other = { 0x12e76 };   /* K-5 */
static ipslr_model_info_t model_k100d = { 0x12b9c };   /* broken-header path */

static void reset(void) {
    open_calls = close_calls = appended_bytes = 0;
    append_should_fail = 0;
    read_budget_bytes = 0xFFFFFFFFu;
}

static void handle(ipslr_handle_t *h, uint32_t seg1, uint32_t seg2,
                   ipslr_model_info_t *m) {
    memset(h, 0, sizeof(*h));
    h->segment_count = seg2 ? 2 : 1;
    h->segments[0].length = seg1;
    if (seg2) h->segments[1].length = seg2;
    h->model = m;
}

int main(void) {
    int failures = 0;
    CameraFile file = { NULL, 0 };

    /* open_buffer_size() sums the segment table. */
    {
        ipslr_handle_t h;
        handle(&h, 100, 250, &model_other);
        CHECK_TEST(open_buffer_size(&h) == 350);
        memset(&h, 0, sizeof(h));
        CHECK_TEST(open_buffer_size(&h) == 0);
    }

    /* A complete download succeeds and appends exactly the whole buffer. */
    {
        ipslr_handle_t h;
        reset(); handle(&h, 70000, 65536, &model_other);
        CHECK_TEST(save_buffer(&h, 0, PSLR_BUF_PEF, 0, &file) == 135536);
        CHECK_TEST(appended_bytes == 135536);
        CHECK_TEST(close_calls == 1);
    }

    /* THE REGRESSION: the link dies after 4000 of 10000 bytes. The original
     * returned 4000, which callers read as success (GP_OK is 0), publishing a
     * truncated file and reporting a completed capture. */
    {
        ipslr_handle_t h;
        reset(); handle(&h, 10000, 0, &model_other);
        read_budget_bytes = 4000;
        CHECK_TEST(save_buffer(&h, 0, PSLR_BUF_PEF, 0, &file) < GP_OK);
        CHECK_TEST(close_calls == 1);
    }

    /* A download that fails immediately used to return 0, which also satisfied
     * `length >= GP_OK` and ended the caller's retry loop with an empty file. */
    {
        ipslr_handle_t h;
        reset(); handle(&h, 10000, 0, &model_other);
        read_budget_bytes = 0;
        CHECK_TEST(save_buffer(&h, 0, PSLR_BUF_PEF, 0, &file) < GP_OK);
        CHECK_TEST(appended_bytes == 0);
        CHECK_TEST(close_calls == 1);
    }

    /* A failed append must not be reported as a complete file. */
    {
        ipslr_handle_t h;
        reset(); handle(&h, 5000, 0, &model_other);
        append_should_fail = 1;
        CHECK_TEST(save_buffer(&h, 0, PSLR_BUF_PEF, 0, &file) < GP_OK);
        CHECK_TEST(close_calls == 1);
    }

    /* The K100D short-header path must close the buffer before returning. The
     * original returned without closing, leaving it open on the camera for the
     * rest of the session. */
    {
        ipslr_handle_t h;
        reset(); handle(&h, 40, 0, &model_k100d);   /* 40 < sizeof(correct_header) */
        CHECK_TEST(save_buffer(&h, 0, PSLR_BUF_PEF, 0, &file) < GP_OK);
        CHECK_TEST(close_calls == 1);
    }

    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("ok: save_buffer reports truncated downloads as errors\n");
    return 0;
}
