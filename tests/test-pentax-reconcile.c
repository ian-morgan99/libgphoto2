#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gphoto2/gphoto2-result.h>

#include "pentax-utils.h"

/* Deterministic tests for pentax_reconcile_extra_candidates() (issue #73):
 * the bounded loop that consumes extra transfer candidates left behind by a
 * dual-format exposure.  All camera behaviour is mocked through the
 * PentaxReconcileOps callbacks, so no wire IO happens. */

#define CHECK(expression) do { \
        if (!(expression)) { \
                fprintf (stderr, "FAIL line %d: %s\n", __LINE__, #expression); \
                return 1; \
        } \
} while (0)

static void
put_u32le (unsigned char *data, size_t offset, uint32_t value)
{
        data[offset] = (unsigned char)value;
        data[offset + 1] = (unsigned char)(value >> 8);
        data[offset + 2] = (unsigned char)(value >> 16);
        data[offset + 3] = (unsigned char)(value >> 24);
}

/* Build a candidate-info payload that pentax_candidate_filename() accepts:
 * bytes 0-2 reserved, byte 3 = UTF-16LE character count, then the name. */
static size_t
make_candidate_info (const char *name, unsigned char *out, size_t out_size)
{
        size_t len = strlen (name), i;

        if (4 + len * 2 > out_size)
                return 0;
        memset (out, 0, 4);
        out[3] = (unsigned char)len;
        for (i = 0; i < len; i++) {
                out[4 + i * 2] = (unsigned char)name[i];
                out[5 + i * 2] = 0;
        }
        return 4 + len * 2;
}

typedef struct {
        /* Candidate handles still pending, consumed one per iteration. */
        uint32_t handles[8];
        int handle_count;
        const char *names[8];
        /* Fault injection. */
        int conditions_fail_first;   /* fail the first N get_conditions calls */
        int short_conditions;        /* successful call with incomplete frame */
        int conditions_empty_first;  /* report empty for the first N reads */
        int active_empty_first;      /* report processing while empty */
		int writing_format;          /* +524: IT2 WritingFormatSetting value */
        int conditions_calls;
        int transfer_error;          /* non-zero: transfer_candidate fails */
        int publication_error;       /* transfer succeeded, file publication failed */
        int delete_error;            /* non-zero: delete_candidate fails */
        int cancel_after;            /* cancel once this many candidates done */
        int info_fail;              /* non-zero: get_candidate_info fails */
        int candidate_owned;        /* explicit exposure ownership proof */
        /* Observations. */
        int transfer_calls;
        int delete_calls;
} MockReconcile;

static int
mock_get_conditions (void *user_data, unsigned char **data, size_t *size)
{
        MockReconcile *mock = user_data;
        unsigned char *blob;

        mock->conditions_calls++;
        if (mock->conditions_fail_first > 0 &&
            mock->conditions_calls <= mock->conditions_fail_first) {
                *data = NULL;
                *size = 0;
                return GP_ERROR_IO;
        }
        size_t blob_size = mock->short_conditions ? PENTAX_CONDITIONS_MIN_SIZE :
                (mock->writing_format ? 576 : 528);
        blob = calloc (1, blob_size);
        if (!blob) {
                *data = NULL;
                *size = 0;
                return GP_ERROR_NO_MEMORY;
        }
        if (mock->handle_count > 0 &&
            mock->conditions_calls > mock->conditions_empty_first) {
                put_u32le (blob, 32, 1);
                put_u32le (blob, 36, mock->handles[0]);
        }
        if (mock->writing_format)
                put_u32le (blob, 524, (uint32_t)mock->writing_format);
        if (mock->active_empty_first > 0 &&
            mock->conditions_calls <= mock->active_empty_first)
                put_u32le (blob, 104, PENTAX_CONDITION_ACTIVITY_PROCESSING);
        *data = blob;
        *size = blob_size;
        return GP_OK;
}

static int
mock_get_candidate_info (void *user_data, unsigned char **data, size_t *size)
{
        MockReconcile *mock = user_data;
        unsigned char *info;
        size_t len;

        if (mock->info_fail) {
                *data = NULL;
                *size = 0;
                return GP_ERROR_IO;
        }
        if (mock->handle_count <= 0) {
                *data = NULL;
                *size = 0;
                return GP_OK;
        }
        info = calloc (1, 256);
        if (!info) {
                *data = NULL;
                *size = 0;
                return GP_ERROR_NO_MEMORY;
        }
        len = make_candidate_info (mock->names[0] ? mock->names[0] :
                "IMG_DEFAULT.JPG", info, 256);
        *data = info;
        *size = len;
        return GP_OK;
}

static int
mock_transfer_candidate (void *user_data, PentaxCaptureBuffer *buffer)
{
        MockReconcile *mock = user_data;

        mock->transfer_calls++;
        if (mock->transfer_error)
                return mock->transfer_error;
        buffer->data = malloc (6);
        if (!buffer->data)
                return GP_ERROR_NO_MEMORY;
        memcpy (buffer->data, "EXTRA", 6);
        buffer->size = 5;
	if (mock->publication_error)
		return mock->publication_error;
        return GP_OK;
}

static int
mock_candidate_is_owned (void *user_data, uint32_t handle,
        const unsigned char *info, size_t info_size, const char *name)
{
        MockReconcile *mock = user_data;

        (void)handle;
        (void)info;
        (void)info_size;
        (void)name;
        return mock->candidate_owned;
}

/* Issue #175: the orphan path decides claimability once, from the admission
 * state, before the loop runs. Its ownership predicate therefore accepts any
 * handle it is asked about -- mirroring pentax_orphan_candidate_is_owned(). */
static int
orphan_always_owned (void *user_data, uint32_t handle,
        const unsigned char *info, size_t info_size, const char *name)
{
        (void)user_data;
        (void)info;
        (void)info_size;
        (void)name;
        return handle != 0;
}

static int
mock_delete_candidate (void *user_data)
{
        MockReconcile *mock = user_data;

        mock->delete_calls++;
        if (mock->delete_error)
                return mock->delete_error;
        /* Consume the pending candidate. */
        memmove (&mock->handles[0], &mock->handles[1],
                (size_t)(--mock->handle_count) * sizeof (uint32_t));
        memmove (&mock->names[0], &mock->names[1],
                (size_t)mock->handle_count * sizeof (const char *));
        return GP_OK;
}

static int
mock_cancelled (void *user_data)
{
        MockReconcile *mock = user_data;

        return mock->cancel_after >= 0 && mock->delete_calls > mock->cancel_after;
}

static void
mock_reset (MockReconcile *mock)
{
        memset (mock, 0, sizeof (*mock));
        mock->cancel_after = -1;
        mock->candidate_owned = 1;
}

int
main (void)
{
        MockReconcile mock;
        PentaxReconcileOps ops;
        char names[4][128];
        int count = -1, ret;

        memset (names, 0, sizeof (names));
        ops.user_data = &mock;
        ops.get_conditions = mock_get_conditions;
        ops.get_candidate_info = mock_get_candidate_info;
        ops.candidate_is_owned = mock_candidate_is_owned;
        ops.transfer_candidate = mock_transfer_candidate;
        ops.delete_candidate = mock_delete_candidate;
        ops.is_cancelled = mock_cancelled;

        /* 1. No pending candidate: immediate success, zero work. */
        mock_reset (&mock);
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_OK);
        CHECK (count == 0);
        CHECK (mock.transfer_calls == 0);
        CHECK (mock.delete_calls == 0);

        /* 2. One pending candidate: consumed and finalized. */
        mock_reset (&mock);
        mock.handles[0] = 100;
        mock.handle_count = 1;
        mock.names[0] = "IMG_9999.ARW";
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_OK);
        CHECK (count == 1);
        CHECK (mock.transfer_calls == 1);
        CHECK (mock.delete_calls == 1);
        CHECK (mock.handle_count == 0);
        CHECK (!strcmp (names[0], "IMG_9999.ARW"));

        /* 3. Two pending candidates: both consumed in order. */
        mock_reset (&mock);
        mock.handles[0] = 200;
        mock.handles[1] = 201;
        mock.handle_count = 2;
        mock.names[0] = "IMG_0001.ARW";
        mock.names[1] = "IMG_0001.JPG";
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_OK);
        CHECK (count == 2);
        CHECK (mock.transfer_calls == 2);
        CHECK (mock.delete_calls == 2);
        CHECK (!strcmp (names[0], "IMG_0001.ARW"));
        CHECK (!strcmp (names[1], "IMG_0001.JPG"));

        /* A delayed companion is not complete while the camera still reports
         * an active processing cycle. The +524 hint is retained only as log
         * evidence and is not the reason this test waits. */
        mock_reset (&mock);
        mock.writing_format = 2;
        mock.conditions_empty_first = 1;
        mock.active_empty_first = 1;
        mock.handles[0] = 202;
        mock.handle_count = 1;
        mock.names[0] = "IMG_0002.DNG";
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_OK);
        CHECK (count == 1);
        CHECK (mock.conditions_calls >= 2);
        CHECK (mock.transfer_calls == 1);
        CHECK (mock.delete_calls == 1);

        /* 4. Transfer failure: error propagates, count reflects completed. */
        mock_reset (&mock);
        mock.handles[0] = 300;
        mock.handle_count = 1;
        mock.transfer_error = GP_ERROR_IO;
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_ERROR_IO);
        CHECK (count == 0);
        CHECK (mock.delete_calls == 0);

	/* A successfully transferred candidate that could not be published is
	 * still camera-owned output: finalization must not delete it. */
	mock_reset (&mock);
	mock.handles[0] = 301;
	mock.handle_count = 1;
	mock.publication_error = GP_ERROR_CORRUPTED_DATA;
	count = -1;
	ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
	CHECK (ret == GP_ERROR_CORRUPTED_DATA);
	CHECK (mock.transfer_calls == 1);
	CHECK (mock.delete_calls == 0);
	CHECK (mock.handle_count == 1);

        /* 5. Delete failure: error propagates after the transfer. */
        mock_reset (&mock);
        mock.handles[0] = 400;
        mock.handle_count = 1;
        mock.delete_error = GP_ERROR_IO;
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_ERROR_IO);
        CHECK (count == 0);
        CHECK (mock.transfer_calls == 1);

        /* 6. Transient conditions failure: retried within the budget. */
        mock_reset (&mock);
        mock.handles[0] = 500;
        mock.handle_count = 1;
        mock.conditions_fail_first = 2;
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_OK);
        CHECK (count == 1);
        CHECK (mock.conditions_calls >= 3);

        /* 7. Bound exhaustion is unresolved output, never successful
         * completion. Preserve the candidate for the next-capture barrier. */
        mock_reset (&mock);
        mock.handles[0] = 600;
        mock.handles[1] = 601;
        mock.handles[2] = 602;
        mock.handle_count = 3;
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 2, 60000, 0, names, &count);
        CHECK (ret == GP_ERROR_TIMEOUT);
        CHECK (count == 2);
        CHECK (mock.handle_count == 1);
        CHECK (mock.handles[0] == 602);

        /* 8. Cancellation: stops after the requested number of deletes. */
        mock_reset (&mock);
        mock.handles[0] = 700;
        mock.handles[1] = 701;
        mock.handle_count = 2;
        /* Cancel once one candidate has been finalized: the next loop
         * iteration's cancellation check stops the loop. */
        mock.cancel_after = 0;
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_ERROR_CANCEL);
        CHECK (count == 1);

        /* 9. Bad parameters: NULL ops or count. */
        count = -1;
        CHECK (pentax_reconcile_extra_candidates (NULL, 4, 60000, 0, names, &count)
                == GP_ERROR_BAD_PARAMETERS);
        CHECK (count == 0);
        CHECK (pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, NULL)
                == GP_ERROR_BAD_PARAMETERS);

        /* 10. A short successful conditions response is not proof of an
         * empty queue. Fail without transferring or deleting anything. */
        mock_reset (&mock);
        mock.handles[0] = 801;
        mock.handle_count = 1;
        mock.short_conditions = 1;
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_ERROR_CORRUPTED_DATA);
        CHECK (count == 0);
        CHECK (mock.transfer_calls == 0);
        CHECK (mock.delete_calls == 0);

        /* A failed candidate-info read is a non-destructive ownership
         * boundary: the candidate remains on the camera. */
        mock_reset (&mock);
        mock.handles[0] = 800;
        mock.handle_count = 1;
        mock.info_fail = 1;
        memset (names, 0, sizeof (names));
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_ERROR_IO);
        CHECK (count == 0);
        CHECK (names[0][0] == '\0');

        /* An unowned candidate must not be transferred or deleted merely
         * because the output count predicts a companion. */
        mock_reset (&mock);
        mock.handles[0] = 802;
        mock.handle_count = 1;
        mock.names[0] = "IMG_0003.JPG";
        mock.candidate_owned = 0;
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_ERROR_CAMERA_BUSY);
        CHECK (count == 0);
        CHECK (mock.transfer_calls == 0);
        CHECK (mock.delete_calls == 0);
        CHECK (mock.handle_count == 1);

        /* 11. A delayed companion is discovered from the capture-cycle
         * lifecycle, not from the possibly stale format hint. */
        mock_reset (&mock);
        mock.handles[0] = 900;
        mock.handle_count = 1;
        mock.names[0] = "IMG_0002.DNG";
        mock.conditions_empty_first = 3;
        mock.active_empty_first = 3;
        mock.writing_format = 2;
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_OK);
        CHECK (count == 1);
        CHECK (mock.conditions_calls >= 4);
        CHECK (mock.transfer_calls == 1);
        CHECK (mock.delete_calls == 1);
        CHECK (!strcmp (names[0], "IMG_0002.DNG"));

        /* A stale RAW+JPEG hint with no actual companion must not hold a
         * RAW-only capture until the reconciliation timeout. Issue #73:
         * the hint still expects an extra, so done requires the idle state
         * to persist across 3 consecutive samples (bounded confirmation,
         * ~600 ms) rather than the first idle sample -- but it must NOT
         * spin to the 60 s timeout. */
        mock_reset (&mock);
        mock.writing_format = 2;
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_OK);
        CHECK (count == 0);
        CHECK (mock.conditions_calls == 3);

        /* Issue #73 idle-gap case: dual-format hint, first sample idle/empty
         * (transient gap), companion appears on the second sample. The
         * reconciler must NOT declare done on the first idle sample; it
         * must keep polling and consume the companion. */
        mock_reset (&mock);
        mock.handles[0] = 901;
        mock.handle_count = 1;
        mock.names[0] = "IMG_0003.JPG";
        mock.conditions_empty_first = 1;   /* sample 1: idle/empty gap */
        mock.writing_format = 2;           /* RAW+JPEG hint */
        count = -1;
        ret = pentax_reconcile_extra_candidates (&ops, 4, 60000, 0, names, &count);
        CHECK (ret == GP_OK);
        CHECK (count == 1);
        CHECK (mock.transfer_calls == 1);
        CHECK (mock.delete_calls == 1);
        CHECK (!strcmp (names[0], "IMG_0003.JPG"));

		/* 12. +524 is the generic WritingFormatSetting: 2=RAW+JPEG, while
		 * 0=JPEG, 1=RAW, and 3=TIFF do not advertise a companion. */
        {
                unsigned char conditions[528] = {0};
                CHECK (pentax_expected_extra_candidates (conditions, 527) == 0);
                put_u32le (conditions, 524, 0);
                CHECK (pentax_expected_extra_candidates (conditions, sizeof (conditions)) == 0);
                put_u32le (conditions, 524, 1);
                CHECK (pentax_expected_extra_candidates (conditions, sizeof (conditions)) == 0);
                put_u32le (conditions, 524, 2);
                CHECK (pentax_expected_extra_candidates (conditions, sizeof (conditions)) == 1);
                put_u32le (conditions, 524, 3);
                CHECK (pentax_expected_extra_candidates (conditions, sizeof (conditions)) == 0);
                put_u32le (conditions, 524, 4);
                CHECK (pentax_expected_extra_candidates (conditions, sizeof (conditions)) == 0);
                put_u32le (conditions, 524, 5);
                CHECK (pentax_expected_extra_candidates (conditions, sizeof (conditions)) == 0);
        }

        /* 13. o-v12m companion UAF regression: exercise the same production
         * ownership helper used immediately after gp_file_set_data_and_size().
         * Success disowns the bytes before any later publication step can
         * fail; failure before transfer leaves cleanup ownership unchanged. */
        {
                PentaxCaptureBuffer owned = {0};
                unsigned char *published;

                owned.data = malloc (6);
                CHECK (owned.data != NULL);
                memcpy (owned.data, "EXTRA", 6);
                owned.size = 5;
                published = owned.data;
                CHECK (pentax_capture_buffer_disown_on_success (&owned, GP_OK) == GP_OK);
                CHECK (owned.data == NULL);
                CHECK (owned.size == 0);
                /* A later filesystem-publication failure must not restore
                 * transfer ownership and therefore cannot double-free. */
                ret = GP_ERROR_IO;
                CHECK (ret == GP_ERROR_IO);
                CHECK (owned.data == NULL);
                CHECK (!memcmp (published, "EXTRA", 5));
                free (published); /* stand-in for CameraFile destruction */

                owned.data = malloc (6);
                CHECK (owned.data != NULL);
                memcpy (owned.data, "EXTRA", 6);
                owned.size = 5;
                published = owned.data;
                CHECK (pentax_capture_buffer_disown_on_success (&owned,
                        GP_ERROR_NO_MEMORY) == GP_ERROR_NO_MEMORY);
                CHECK (owned.data == published);
                CHECK (owned.size == 5);
                free (owned.data);
        }

        /* 14. Issue #175 orphan recovery: the exact call shape
         * pentax_recover_orphan_candidates() uses (min_count 0, an ownership
         * predicate that accepts any handle because claimability was already
         * decided from the admission state). A stale candidate must be claimed
         * and finalized so the next shutter is admitted, and a failed transfer
         * must leave the object on the camera. */
        {
                PentaxReconcileOps orphan_ops = ops;

                orphan_ops.candidate_is_owned = orphan_always_owned;

                /* The SP_0225 case: one orphan present, nothing of ours in
                 * flight. Claimed, published, deleted, queue now empty. */
                mock_reset (&mock);
                mock.handles[0] = 300;
                mock.handle_count = 1;
                mock.names[0] = "SP_0225.RW2";
                memset (names, 0, sizeof (names));
                count = -1;
                ret = pentax_reconcile_extra_candidates (&orphan_ops, 4, 30000,
                        0, names, &count);
                CHECK (ret == GP_OK);
                CHECK (count == 1);
                CHECK (mock.transfer_calls == 1);
                CHECK (mock.delete_calls == 1);
                CHECK (mock.handle_count == 0);

                /* A RAW+JPEG orphan leaves two objects; both are claimed so the
                 * gate is actually cleared rather than re-tripped next call. */
                mock_reset (&mock);
                mock.handles[0] = 301;
                mock.handles[1] = 302;
                mock.handle_count = 2;
                mock.names[0] = "SP_0226.RW2";
                mock.names[1] = "SP_0226.JPG";
                count = -1;
                ret = pentax_reconcile_extra_candidates (&orphan_ops, 4, 30000,
                        0, names, &count);
                CHECK (ret == GP_OK);
                CHECK (count == 2);
                CHECK (mock.delete_calls == 2);

                /* Failed claim: the object must survive (never delete what we
                 * could not download), and the caller keeps the fail-closed
                 * refusal. */
                mock_reset (&mock);
                mock.handles[0] = 303;
                mock.handle_count = 1;
                mock.names[0] = "SP_0227.RW2";
                mock.transfer_error = GP_ERROR_IO;
                count = -1;
                ret = pentax_reconcile_extra_candidates (&orphan_ops, 4, 30000,
                        0, names, &count);
                CHECK (ret < GP_OK);
                CHECK (mock.transfer_calls == 1);
                CHECK (mock.delete_calls == 0);
                CHECK (mock.handle_count == 1);

                /* Nothing pending is a success with zero work: an ordinary
                 * healthy capture must not pay for the recovery. */
                mock_reset (&mock);
                count = -1;
                ret = pentax_reconcile_extra_candidates (&orphan_ops, 4, 30000,
                        0, names, &count);
                CHECK (ret == GP_OK);
                CHECK (count == 0);
                CHECK (mock.transfer_calls == 0);
                CHECK (mock.delete_calls == 0);
        }

        /* 15. Issue #176 review: the durable-owner gate composed with the real
         * reconcile loop. pentax_reconcile_delete_candidate() in library.c
         * refuses the delete unless a durable owner was positively established;
         * a refusal must leave the object on the camera and fail the claim,
         * not let the loop go on to consume it. */
        {
                PentaxReconcileOps gated_ops = ops;

                gated_ops.candidate_is_owned = orphan_always_owned;

                /* Durable owner not established => the production op returns
                 * GP_ERROR_CORRUPTED_DATA without touching the camera. */
                mock_reset (&mock);
                mock.handles[0] = 310;
                mock.handle_count = 1;
                mock.names[0] = "SP_0230.RW2";
                mock.delete_error = GP_ERROR_CORRUPTED_DATA;
                count = -1;
                ret = pentax_reconcile_extra_candidates (&gated_ops, 4, 30000,
                        0, names, &count);
                CHECK (ret < GP_OK);
                CHECK (mock.transfer_calls == 1);
                CHECK (mock.handle_count == 1);
                CHECK (count == 0);

                /* Durable owner established => the delete is allowed and the
                 * gate actually clears. */
                mock_reset (&mock);
                mock.handles[0] = 311;
                mock.handle_count = 1;
                mock.names[0] = "SP_0231.RW2";
                count = -1;
                ret = pentax_reconcile_extra_candidates (&gated_ops, 4, 30000,
                        0, names, &count);
                CHECK (ret == GP_OK);
                CHECK (count == 1);
                CHECK (mock.handle_count == 0);
        }

        printf ("test-pentax-reconcile: all checks passed\n");
        return 0;
}
