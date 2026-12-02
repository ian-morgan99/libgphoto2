/* Image Quality must expose the choices the body actually supports.

 * add_jpeg_quality_choices() is the real production body, extracted verbatim from
 * camlibs/pentax/library.c. The widget is mocked; the model rows are the REAL
 * ones from pslr_model.c via pslr_find_model_by_id(), so the expected counts are
 * not invented here.

 * The choices used to be hardcoded 4,3,2,1 for every body. 25 of the 35 legacy
 * models declare max_jpeg_stars = 3, so three quarters of them offered a "4"
 * that camera_set_config() rejects with GP_ERROR_BAD_PARAMETERS -- a UI choice
 * that can never be applied. Deriving the list from the model removes it.
 *
 * Worth recording: this is NOT the widely-reported "nine quality levels" issue.
 * No model in camera_models[] declares max_jpeg_stars above 4 (verified by
 * scanning the whole table), so stars 5..9 were never reachable and deriving the
 * list from the table loses nothing. The 9-star cases below exercise the helper's
 * generality, not a claim about any shipped model.
 */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* Real model table and accessor, so the expected star counts below are read from
 * the shipped data rather than typed in here. Mirrors how
 * test-pentax-legacy-parsers.c gets at the same structures. */
#include "pslr_model.h"

/* File-scope because CHECK_TEST is also used from the helpers below. */
static int failures = 0;

#define CHECK_TEST(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expression); \
        failures++; \
    } \
} while (0)

/* ---- minimal stand-ins ---------------------------------------------------- */

typedef struct { int dummy; } CameraWidget;

#define MAX_CHOICES 32
static const char *recorded[MAX_CHOICES];
static int         recorded_count;

static void gp_widget_add_choice(CameraWidget *w, const char *choice) {
    (void)w;
    if (recorded_count < MAX_CHOICES)
        recorded[recorded_count++] = strdup(choice);
}

/* ---- the production code under test --------------------------------------- */

#include "test-pentax-quality-choices.inc"

/* ---- helpers -------------------------------------------------------------- */

static void reset(void) {
    for (int i = 0; i < recorded_count; i++) free((void *)recorded[i]);
    recorded_count = 0;
}

static int count_for(int max_stars) { return max_stars < 1 ? 4 : max_stars; }

/* Highest first, matching the previous 4,3,2,1 ordering. */
static void expect_descending(int max_stars) {
    int n = count_for(max_stars);
    CHECK_TEST(recorded_count == n);
    for (int i = 0; i < recorded_count && i < n; i++) {
        char want[20];
        sprintf(want, "%d", max_stars - i);
        CHECK_TEST(recorded[i] != NULL && strcmp(recorded[i], want) == 0);
    }
}

int main(void) {
    /* `failures` is file-scope; reset in case a helper accumulated earlier hits. */
    failures = 0;

    /* A hypothetical 9-star body would get all nine, highest first.
     * No shipped model needs this today; it pins the helper's contract so adding
     * a higher-star body later cannot silently re-introduce a truncated list. */
    reset();
    add_jpeg_quality_choices(NULL, 9);
    CHECK_TEST(recorded_count == 9);
    expect_descending(9);
    /* Guarded: a body that records fewer choices must report a failure here, not
     * dereference an unset slot. */
    if (recorded_count > 0)
        CHECK_TEST(strcmp(recorded[0], "9") == 0);
    if (recorded_count == 9)
        CHECK_TEST(strcmp(recorded[8], "1") == 0);

    /* A 4-star body is unchanged from the old hardcoded list. */
    reset();
    add_jpeg_quality_choices(NULL, 4);
    expect_descending(4);

    /* THE REAL REGRESSION: a 3-star body (*ist DS, K10D, GX10, K-x, K200D, K-r,
     * K-2000, K-m and 17 others) must not offer a "4" that set_config rejects. */
    reset();
    add_jpeg_quality_choices(NULL, 3);
    CHECK_TEST(recorded_count == 3);
    expect_descending(3);
    for (int i = 0; i < recorded_count; i++)
        CHECK_TEST(strcmp(recorded[i], "4") != 0);

    /* Degenerate max must still yield a usable widget. */
    reset();
    add_jpeg_quality_choices(NULL, 0);
    CHECK_TEST(recorded_count == 4);
    reset();
    add_jpeg_quality_choices(NULL, -5);
    CHECK_TEST(recorded_count == 4);

    /* Cross-check against the REAL model table, not numbers typed in here. */
    {
        /* Values read out of the shipped table, not inferred from column order. */
        struct { uint32_t id; const char *name; int expect; } models[] = {
            { 0x12e76, "K-5",     4 },
            { 0x12ef8, "K-01",    3 },
            { 0x12cd2, "K20D",    4 },
            { 0x12aa2, "*ist DS", 3 },
        };
        for (size_t i = 0; i < sizeof(models)/sizeof(models[0]); i++) {
            ipslr_model_info_t *m = pslr_find_model_by_id(models[i].id);
            if (!m) { fprintf(stderr, "FAIL: model %s not found\n", models[i].name); failures++; continue; }
            CHECK_TEST(m->max_jpeg_stars == models[i].expect);
            reset();
            add_jpeg_quality_choices(NULL, m->max_jpeg_stars);
            CHECK_TEST(recorded_count == models[i].expect);
        }
    }

    reset();
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("ok: Image Quality choices follow the model's max_jpeg_stars\n");
    return 0;
}
