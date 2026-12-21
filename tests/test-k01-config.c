/* Real legacy config, parser and X18 routing. Only the SCSI boundary is fake. */
#define gp_port_send_scsi_cmd fixture_cmd
#include "../camlibs/pentax/library.c"
#include <assert.h>

static unsigned writes, reads, op, sub;
static int fail_poll, apply, fail_identify, fail_command;
static uint8_t status_bytes[452], args[12];

int fixture_cmd (GPPort *port, int to_dev, char *cmd, int len, char *sense,
		 int sense_size, char *data, int size)
{
	uint8_t *c = (uint8_t *)cmd, *d = (uint8_t *)data;
	(void)port;
	(void)sense;
	(void)sense_size;
	assert (len == 8 && c[0] == 0xf0);
	switch (c[1]) {
	case 0x4f:
		assert (to_dev && size > 0 && (unsigned)size <= sizeof (args));
		memcpy (args, d, size);
		break;
	case 0x24:
		op = c[2];
		sub = c[3];
		if (op == 0x18) {
			writes++;
			assert (sub == 0x15 || sub == 0x16 || sub == 0x17);
			assert (c[4] == (sub == 0x16 ? 8 : 12));
			if (!apply)
				break;
			if (sub == 0x15) {
				memcpy (status_bytes + 0x68, args, 4);
				memcpy (status_bytes + 0x134, args, 4);
			} else {
				memcpy (status_bytes + (sub == 0x16 ? 0x34 : 0x3c), args, 8);
				memcpy (status_bytes + (sub == 0x16 ? 0x10c : 0x114), args, 8);
			}
		} else
			assert ((!op && (sub == 0 || sub == 1 || sub == 4 || sub == 8 || sub == 9)) ||
				(op == 0x10 && sub == 0x0a));
		break;
	case 0x26:
		assert (!to_dev && size == 8);
		if (fail_poll || (fail_command && op == 0x18))
			return GP_ERROR_IO;
		memset (d, 0, 8);
		if (!op && (sub == 1 || sub == 4 || sub == 8)) {
			if (sub == 4 && fail_identify)
				return GP_ERROR_IO;
			set_uint32_le (sub == 1 ? 28 : sub == 4 ? 8 : sizeof (status_bytes), d);
			d[6] = 1;
		}
		break;
	case 0x49:
		assert (!to_dev && !op);
		if (sub == 1) {
			assert (size == 28);
			memset (d, 0, size);
			break;
		}
		if (sub == 4) {
			static const uint8_t id[] = { 0, 1, 0x2e, 0xf8, 0, 0, 2, 0x0b };
			assert (size == sizeof (id));
			memcpy (d, id, size);
			break;
		}
		assert (sub == 8 && size == sizeof (status_bytes));
		reads++;
		memcpy (d, status_bytes, size);
		break;
	default:
		assert (0);
	}
	return GP_OK;
}

static int change (Camera *camera, GPContext *context, const char *name, const char *value)
{
	CameraWidget *root, *widget;
	int ret;
	assert (camera_get_config (camera, &root, context) == GP_OK);
	assert (gp_widget_get_child_by_name (root, name, &widget) == GP_OK);
	assert (gp_widget_set_value (widget, value) == GP_OK);
	ret = camera_set_config (camera, root, context);
	gp_widget_free (root);
	return ret;
}

int main (void)
{
	Camera camera = {0};
	CameraPrivateLibrary pl = {0};
	ipslr_handle_t *p = &pl.pslr;
	CameraWidget *root, *widget;
	ipslr_model_info_t other;
	char *value;
	int readonly;
	GPContext *context = gp_context_new ();

	camera.pl = &pl;
	/* Same short status and identification sizes as the K-01 PC trace. */
	fail_identify = 1;
	assert (pslr_connect (p) != PSLR_OK && !p->model && !reads);
	fail_identify = 0;
	assert (pslr_connect (p) == PSLR_OK && reads == 3);
	assert (p->model && p->model->id == 0x12ef8);
	assert (pslr_disconnect (p) == PSLR_OK);
	memset (p, 0, sizeof (*p));
	assert (pslr_connect (p) == PSLR_OK && reads == 6);
	other = *p->model;
	other.id = 1;
	assert (pslr_status_mode (&other, 9) == 7);
	other.need_exposure_mode_conversion = false;
	assert (pslr_status_mode (&other, 9) == 9);
	set_uint32_be (800, status_bytes + 0x68);
	set_uint32_be (800, status_bytes + 0x134);
	set_uint32_be (9, status_bytes + 0xb4);
	assert (camera_get_config (&camera, &root, context) == GP_OK);
	assert (gp_widget_get_child_by_name (root, "shootingmode", &widget) == GP_OK);
	assert (gp_widget_get_value (widget, &value) == GP_OK && !strcmp (value, "B"));
	assert (gp_widget_get_child_by_name (root, "iso", &widget) == GP_OK);
	assert (gp_widget_count_choices (widget) == 9);
	assert (gp_widget_get_child_by_name (root, "shutterspeed", &widget) == GP_OK);
	assert (gp_widget_get_readonly (widget, &readonly) == GP_OK && readonly);
	assert (gp_widget_get_value (widget, &value) == GP_OK && !strcmp (value, "B"));
	gp_widget_set_readonly (widget, 0);
	gp_widget_set_value (widget, "1/125");
	assert (camera_set_config (&camera, root, context) == GP_ERROR_NOT_SUPPORTED);
	assert (!writes);
	gp_widget_free (root);

	set_uint32_be (8, status_bytes + 0xb4);
	set_uint32_be (PSLR_CUSTOM_SENSITIVITY_STEPS_AS_EV, status_bytes + 0xa8);
	assert (camera_get_config (&camera, &root, context) == GP_OK);
	assert (gp_widget_get_child_by_name (root, "shootingmode", &widget) == GP_OK);
	assert (gp_widget_get_value (widget, &value) == GP_OK && !strcmp (value, "M"));
	assert (gp_widget_get_child_by_name (root, "iso", &widget) == GP_OK);
	assert (gp_widget_count_choices (widget) == 25);
	assert (gp_widget_get_child_by_name (root, "shutterspeed", &widget) == GP_OK);
	assert (gp_widget_get_readonly (widget, &readonly) == GP_OK && !readonly);
	gp_widget_free (root);
	set_uint32_be (0, status_bytes + 0xa8);
	assert (change (&camera, context, "iso", "640") < 0 && !writes);
	/* Reproduce 800 -> 400 acknowledged but unchanged. */
	assert (change (&camera, context, "iso", "400") < 0 && writes == 1);
	apply = 1;
	assert (change (&camera, context, "iso", "400") == GP_OK);
	assert (get_uint32_be (status_bytes + 0x68) == 400);
	assert (change (&camera, context, "shutterspeed", "1/125") == GP_OK);
	assert (get_uint32_be (status_bytes + 0x38) == 125);
	assert (change (&camera, context, "aperture", "6.3") == GP_OK);
	assert (get_uint32_be (status_bytes + 0x3c) == 63);
	/* Equivalent fractions must pass, but not stale or invalid values. */
	apply = 0;
	set_uint32_be (1, status_bytes + 0x34);
	set_uint32_be (2, status_bytes + 0x38);
	set_uint32_be (1, status_bytes + 0x10c);
	set_uint32_be (2, status_bytes + 0x110);
	assert (change (&camera, context, "shutterspeed", "0.5") == GP_OK);
	assert (change (&camera, context, "shutterspeed", "1/125") < 0);
	set_uint32_be (110, status_bytes + 0x3c);
	set_uint32_be (10, status_bytes + 0x40);
	assert (change (&camera, context, "aperture", "11") == GP_OK);
	assert (change (&camera, context, "aperture", "13") < 0);
	set_uint32_be (0, status_bytes + 0x34);
	set_uint32_be (0, status_bytes + 0x38);
	assert (change (&camera, context, "shutterspeed", "1/125") < 0);
	unsigned count = writes;
	assert (change (&camera, context, "iso", "51200") < 0 && writes == count);
	assert (change (&camera, context, "shutterspeed", "1/8000") < 0 && writes == count);
	/* A failed command status must fail even if readback would match. */
	fail_command = 1;
	apply = 1;
	assert (change (&camera, context, "iso", "800") < 0);
	assert (get_uint32_be (status_bytes + 0x134) == 800);
	fail_command = 0;
	fail_poll = 1;
	unsigned before = reads;
	assert (camera_get_config (&camera, &root, context) < 0 && reads == before);
	CameraText summary;
	assert (camera_summary (&camera, &summary, context) == GP_ERROR_IO);
	fail_poll = 0;
	assert (pslr_disconnect (p) == PSLR_OK);
	gp_context_unref (context);
	return 0;
}
