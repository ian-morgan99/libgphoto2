/* Replay K-3 III 2.20 conditions lag in the workstation probe. Only the
 * camera accessors are replaced. Widget handling and the probe are real. */
#define gp_camera_get_single_config fixture_get
#define gp_camera_set_single_config fixture_set
#define main shutter_probe_main
#include "../examples/pentax-safe-shutter-roundtrip.c"
#undef main

static unsigned int reads, writes, stale;
static int set_result;
static const char *conditions;

int
fixture_get (Camera *camera, const char *name, CameraWidget **widget,
	GPContext *context)
{
	const char *value;
	int result;
	(void)camera;
	(void)context;

	if (!strcmp (name, "pentaxdirectshutter"))
		return gp_widget_new (GP_WIDGET_TEXT, name, widget);
	if (strcmp (name, "pentaxconditions"))
		return GP_ERROR_BAD_PARAMETERS;
	value = ++reads <= stale ?
		"Tv-changeable=yes; bulb-timer=no; bulb-seconds=1/16000;" : conditions;
	if (!value)
		return GP_ERROR_IO;
	result = gp_widget_new (GP_WIDGET_TEXT, name, widget);
	return result < GP_OK ? result : gp_widget_set_value (*widget, value);
}

int
fixture_set (Camera *camera, const char *name, CameraWidget *widget,
	GPContext *context)
{
	(void)camera;
	(void)context;
	(void)widget;
	writes++;
	return strcmp (name, "pentaxdirectshutter") ? GP_ERROR_BAD_PARAMETERS : set_result;
}

static int
check (unsigned int lag, const char *final, int written, int expected,
	unsigned int expected_reads)
{
	writes = reads = 0;
	stale = lag;
	conditions = final;
	set_result = written;
	return set_and_check (NULL, NULL, "restore", "00:25") == expected &&
	       reads == expected_reads && writes == 1;
}

int
main (void)
{
	const char *ok = "Tv-changeable=yes; bulb-timer=no; bulb-seconds=25/1;";
	const char *bulb = "Tv-changeable=no; bulb-timer=yes; bulb-seconds=25/1;";

	return !(check (2, ok, GP_OK, GP_OK, 3) &&
	         check (5, ok, GP_OK, GP_ERROR_TIMEOUT, 5) &&
	         check (0, NULL, GP_OK, GP_ERROR_IO, 1) &&
	         check (0, bulb, GP_OK, GP_ERROR_NOT_SUPPORTED, 1) &&
	         check (0, ok, GP_ERROR_IO, GP_ERROR_IO, 1));
}
