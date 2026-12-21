/* Compile the real config callbacks with synthetic status and no USB device. */
#define pslr_get_status fixture_status
#define pslr_set_shutter fixture_shutter
#include "../camlibs/pentax/library.c"
#include <assert.h>

static int writes;

int fixture_status (pslr_handle_t h, pslr_status *status)
{
	*status = ((ipslr_handle_t *)h)->status;
	return PSLR_OK;
}

int fixture_shutter (pslr_handle_t h, pslr_rational_t value)
{
	(void)h;
	(void)value;
	writes++;
	return PSLR_PARAM;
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
	p->id = 0x12ef8;
	p->model = pslr_find_model_by_id (p->id);
	assert (p->model);
	other = *p->model;
	other.id = 1;
	assert (pslr_status_mode (&other, 9) == 7);
	other.need_exposure_mode_conversion = false;
	assert (pslr_status_mode (&other, 9) == 9);
	p->status.current_iso = 800;
	p->status.jpeg_quality = 3;
	p->status.exposure_mode = pslr_status_mode (p->model, 9);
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

	p->status.exposure_mode = pslr_status_mode (p->model, 8);
	p->status.custom_sensitivity_steps = PSLR_CUSTOM_SENSITIVITY_STEPS_AS_EV;
	assert (camera_get_config (&camera, &root, context) == GP_OK);
	assert (gp_widget_get_child_by_name (root, "shootingmode", &widget) == GP_OK);
	assert (gp_widget_get_value (widget, &value) == GP_OK && !strcmp (value, "M"));
	assert (gp_widget_get_child_by_name (root, "iso", &widget) == GP_OK);
	assert (gp_widget_count_choices (widget) == 25);
	assert (gp_widget_get_child_by_name (root, "shutterspeed", &widget) == GP_OK);
	assert (gp_widget_get_readonly (widget, &readonly) == GP_OK && !readonly);
	gp_widget_free (root);
	gp_context_unref (context);
	return 0;
}
