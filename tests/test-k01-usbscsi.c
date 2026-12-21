/* No real sysfs, block nodes or SCSI commands. Exercise the production
 * identity checks and open path against the recorded Polaris attributes. */
#define _DEFAULT_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

static int sg_present, opened, busy, wrong_device, closed;
static const char *size = "0", *model = "DSC_K-01        ";
static const char *alias = "usb:v25FBp0130d0105dc00dsc00dp00ic08isc06ip50in00";

static FILE *fixture_attr (const char *path, const char *mode)
{
	const char *value = NULL;
	if (!strcmp (path, "/sys/block/sda/device/../../../modalias")) value = alias;
	if (!strcmp (path, "/sys/block/sda/device/vendor")) value = "PENTAX  ";
	if (!strcmp (path, "/sys/block/sda/device/model")) value = model;
	if (!strcmp (path, "/sys/block/sda/size")) value = size;
	if (!strcmp (path, "/sys/block/sda/dev")) value = "8:0";
	return value ? fmemopen ((void *)value, strlen (value), mode) : NULL;
}

static int fixture_stat (const char *path, struct stat *st)
{
	(void)st;
	assert (!strcmp (path, "/sys/class/scsi_generic"));
	errno = ENOENT;
	return sg_present ? 0 : -1;
}

static int fixture_open (const char *path, int flags)
{
	assert (!strcmp (path, "/dev/sda"));
	assert (flags == (O_RDWR | O_NONBLOCK | O_EXCL | O_NOFOLLOW));
	opened++;
	errno = EBUSY;
	return busy ? -1 : 123;
}

static int fixture_fstat (int fd, struct stat *st)
{
	assert (fd == 123);
	st->st_mode = S_IFBLK;
	st->st_rdev = makedev (8, wrong_device);
	return 0;
}

static int fixture_close (int fd)
{
	assert (fd == 123);
	closed++;
	return 0;
}

#include <sys/file.h>
#include <dirent.h>
#include <gphoto2/gphoto2-port-portability.h>

static struct dirent entries[] = {
	{ .d_name = "sdb" }, { .d_name = "sda1" }, { .d_name = "sda" },
	{ .d_name = "mmcblk0" }
};
static size_t index_next;

static DIR *fixture_opendir (const char *path)
{
	if (!strcmp (path, "/sys/class/scsi_generic")) {
		errno = ENOENT;
		return NULL;
	}
	assert (!strcmp (path, "/sys/block"));
	index_next = 0;
	return (DIR *)&entries;
}

static struct dirent *fixture_readdir (DIR *dir)
{
	assert (dir == (DIR *)&entries);
	return index_next < sizeof (entries) / sizeof (entries[0]) ? &entries[index_next++] : NULL;
}

#define gp_system_opendir fixture_opendir
#define gp_system_readdir fixture_readdir
#define gp_system_closedir(dir) ((void)(dir))
#define stat(path, st) fixture_stat (path, st)
#define fstat fixture_fstat
#define fopen fixture_attr
#define open fixture_open
#define close fixture_close
#define flock(fd, flags) 0
#include "../libgphoto2_port/usbscsi/linux.c"

int main (void)
{
	GPPort *port;
	dev_t id;
	GPPortInfoList *list;
	assert (gp_port_info_list_new (&list) == GP_OK);
	assert (gp_port_library_list (list) == GP_OK);
	assert (gp_port_info_list_count (list) == 1);
	assert (gp_port_info_list_lookup_path (list, "usbscsi:/dev/sda") == 0);
	gp_port_info_list_free (list);
	assert (gp_port_new (&port) == GP_OK);
	assert (gp_port_usbscsi_init (port) == GP_OK);
	strcpy (port->settings.usbscsi.path, "/dev/sda");
	assert (!k01_disk ("sda1", &id) && !k01_disk ("sd../", &id));
	assert (!k01_disk ("sdb", &id));
	sg_present = 1;
	assert (!k01_disk ("sda", &id));
	sg_present = 0;
	size = "2048";
	assert (gp_port_usbscsi_open (port) < 0 && !opened);
	size = "0";
	model = "DSC_645D";
	assert (!k01_disk ("sda", &id));
	model = "DSC_K-01";
	assert (gp_port_usbscsi_find_device (port, 0x25fb, 0x0130) == GP_OK);
	assert (gp_port_usbscsi_find_device (port, 0x25fb, 0x0131) < 0);
	busy = 1;
	assert (gp_port_usbscsi_open (port) < 0);
	busy = 0;
	wrong_device = 1;
	assert (gp_port_usbscsi_open (port) < 0 && closed == 1);
	wrong_device = 0;
	assert (gp_port_usbscsi_open (port) == GP_OK);
	assert (gp_port_usbscsi_close (port) == GP_OK && closed == 2);
	alias = "usb:v25FBp0131d0105dc00dsc00dp00ic08isc06ip50in00";
	assert (!k01_disk ("sda", &id));
	assert (gp_port_usbscsi_exit (port) == GP_OK);
	port->pl = NULL;
	gp_port_free (port);
	return 0;
}
