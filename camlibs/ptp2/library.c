/* library.c
 *
 * Copyright (C) 2001-2005 Mariusz Woloszyn <emsi@ipartners.pl>
 * Copyright (C) 2003-2026 Marcus Meissner <marcus@jet.franken.de>
 * Copyright (C) 2005 Hubert Figuiere <hfiguiere@teaser.fr>
 * Copyright (C) 2009-2024 Axel Waggershauser <awagger@web.de>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301  USA
 */

#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#include "config.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <time.h>
#include <sys/time.h>
#if defined(HAVE_ICONV) && defined(HAVE_LANGINFO_H)
#include <langinfo.h>
#endif
#include <unistd.h>

#include <gphoto2/gphoto2-library.h>
#include <gphoto2/gphoto2-port-log.h>
#include <gphoto2/gphoto2-setting.h>

#include "libgphoto2/i18n.h"

#include "ptp.h"
#include "ptp-bugs.h"
#include "ptp-private.h"
#include "olympus-wrap.h"
#include "pentax-utils.h"
#include "pentax-publication.h"

#ifdef HAVE_LIBWS232
#include <winsock2.h>
#endif

#define USB_START_TIMEOUT 8000
#define USB_CANON_START_TIMEOUT 1500	/* 1.5 seconds (0.5 was too low) */
#define USB_NORMAL_TIMEOUT 20000
static int normal_timeout = USB_NORMAL_TIMEOUT;
#define USB_TIMEOUT_CAPTURE 100000
static int capture_timeout = USB_TIMEOUT_CAPTURE;

#define	SET_CONTEXT(camera, ctx) ptp_context_set ((PTPData *) camera->pl->params.data, ctx)
#define	SET_CONTEXT_P(p, ctx) ptp_context_set ((PTPData *) (p)->data, ctx)

#define STORAGE_FOLDER_PREFIX		"store_"

typedef int (*getfunc_t)(CameraFilesystem*, const char*, const char *, CameraFileType, CameraFile *, void *, GPContext *);
typedef int (*putfunc_t)(CameraFilesystem*, const char*, CameraFile*, void*, GPContext*);

typedef struct {
	const char	*name;
	getfunc_t	getfunc;
	putfunc_t	putfunc;
} special_file;

static ARRAY_OF(special_file) special_files;

static int
add_special_file (const char* name, getfunc_t getfunc, putfunc_t putfunc)
{
	/* name is a string constant that does not need to be duplicated or freed*/
	special_file sf = {name, getfunc, putfunc};
	array_push_back(&special_files, sf);
	return GP_OK;
}

int
translate_ptp_result (uint16_t result)
{
	switch (result) {
	case PTP_RC_OK:				return GP_OK;
	case PTP_RC_ParameterNotSupported:	return GP_ERROR_BAD_PARAMETERS;
	case PTP_RC_OperationNotSupported:	return GP_ERROR_NOT_SUPPORTED;
	case PTP_RC_DeviceBusy:			return GP_ERROR_CAMERA_BUSY;
	case PTP_ERROR_NODEVICE:		return GP_ERROR_IO_USB_FIND;
	case PTP_ERROR_TIMEOUT:			return GP_ERROR_TIMEOUT;
	case PTP_ERROR_CANCEL:			return GP_ERROR_CANCEL;
	case PTP_ERROR_BADPARAM:		return GP_ERROR_BAD_PARAMETERS;
	/* Standard PTP error codes that used to fall through to the default branch and
	 * be reported as a generic GP_ERROR, with only a debug line naming the code. A
	 * client then sees -1 for every one of them and cannot tell an unsupported
	 * property from a bad value from a full card. Observed live on a K-1 II:
	 * GetDevicePropDesc answered PTP_RC_DevicePropNotSupported (0x200a) and the log
	 * said "unmapped PTP result code 0x200a reported as generic error".
	 *
	 * Only codes with an unambiguous GP equivalent are mapped here. Protocol-level
	 * codes (SessionNotOpen, SessionAlreadyOpened, InvalidTransactionID) and
	 * PTP_RC_CaptureAlreadyTerminated keep their existing handling, because the
	 * Pentax session-recovery logic depends on those paths. */
	case PTP_RC_DevicePropNotSupported:
	case PTP_RC_InvalidObjectFormatCode:
	case PTP_RC_InvalidCodeFormat:
	case PTP_RC_SpecificationByFormatUnsupported:
	case PTP_RC_SpecificationOfDestinationUnsupported:
	case PTP_RC_NoStreamEnabled:		return GP_ERROR_NOT_SUPPORTED;
	case PTP_RC_InvalidStorageId:
	case PTP_RC_InvalidObjectHandle:
	case PTP_RC_InvalidParentObject:
	case PTP_RC_InvalidDevicePropFormat:
	case PTP_RC_InvalidDevicePropValue:
	case PTP_RC_InvalidParameter:
	case PTP_RC_InvalidEnumHandle:
	case PTP_RC_InvalidDataSet:
	case PTP_RC_NoValidObjectInfo:		return GP_ERROR_BAD_PARAMETERS;
	case PTP_RC_StoreFull:			return GP_ERROR_FIXED_LIMIT_EXCEEDED;
	case PTP_RC_StoreNotAvailable:
	case PTP_RC_StoreReadOnly:
	case PTP_RC_AccessDenied:			return GP_ERROR_IO;
	case PTP_ERROR_IO:
	case PTP_ERROR_DATA_EXPECTED:
	case PTP_ERROR_RESP_EXPECTED:		return GP_ERROR_IO;
	default: {
		/* If result is actually a GP_ERROR code (see gphoto2-port-result.h), then we simply pass it through as is.
		 * This works because those two value ranges have no overlap:
		 *   - PTP errors are either 0x0..., 0x2.... or 0xA....
		 *   - GP errors (as uint16_t) are 0xF...
		 */
		int int_res = (int16_t)result;
		if (-99 <= int_res && int_res <= 0)
			return int_res;
		if (result == PTP_RC_CaptureAlreadyTerminated)
			return GP_OK;
		GP_LOG_E ("unmapped PTP result code 0x%04x reported as generic error",
			result);
		return GP_ERROR;
	}
	}
}

uint16_t
translate_gp_result_to_ptp (int gp_result)
{
	switch (gp_result) {
	case GP_OK:				return PTP_RC_OK;
	case GP_ERROR_BAD_PARAMETERS:		return PTP_RC_ParameterNotSupported;
	case GP_ERROR_NOT_SUPPORTED:		return PTP_RC_OperationNotSupported;
	case GP_ERROR_CAMERA_BUSY:		return PTP_RC_DeviceBusy;
	case GP_ERROR_IO_USB_FIND:		return PTP_ERROR_NODEVICE;
	case GP_ERROR_TIMEOUT:			return PTP_ERROR_TIMEOUT;
	case GP_ERROR_CANCEL:			return PTP_ERROR_CANCEL;
	case GP_ERROR_IO:			return PTP_ERROR_IO;
	default:				return PTP_RC_GeneralError;
	}
}

static void
print_debug_deviceinfo (PTPParams *params, PTPDeviceInfo *di)
{
	unsigned int i;

	GP_LOG_D ("Device info:");
	GP_LOG_D ("Manufacturer: %s",di->Manufacturer);
	GP_LOG_D ("  Model: %s", di->Model);
	GP_LOG_D ("  device version: %s", di->DeviceVersion);
	GP_LOG_D ("  serial number: '%s'",di->SerialNumber);
	GP_LOG_D ("Vendor extension ID: 0x%08x",di->VendorExtensionID);
	GP_LOG_D ("Vendor extension version: %d",di->VendorExtensionVersion);
	GP_LOG_D ("Vendor extension description: %s",di->VendorExtensionDesc);
	GP_LOG_D ("Functional Mode: 0x%04x",di->FunctionalMode);
	GP_LOG_D ("PTP Standard Version: %d",di->StandardVersion);
	GP_LOG_D ("Supported operations:");
	for (i=0; i<di->Operations_len; i++)
		GP_LOG_D ("  0x%04x (%s)", di->Operations[i], ptp_get_opcode_name (params, di->Operations[i]));
	GP_LOG_D ("Events Supported:");
	for (i=0; i<di->Events_len; i++)
		GP_LOG_D ("  0x%04x (%s)", di->Events[i], ptp_get_event_code_name (params, di->Events[i]));
	GP_LOG_D ("Device Properties Supported:");
	for (i=0; i<di->DeviceProps_len; i++) {
		const char *ptpname = ptp_get_property_description (params, di->DeviceProps[i]);
		GP_LOG_D ("  0x%04x (%s)", di->DeviceProps[i], ptpname ? ptpname : "Unknown DPC code");
	}
}

static int
waiting_for_timeout (int *current_wait, struct timeval start, int timeout) {
#ifndef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
	int time_to_timeout = timeout - time_since (start);

	if (time_to_timeout <= 0) /* we timed out already ... */
		return 0;
	*current_wait += 50; /* increase sleep time by 50ms per cycle */
	if (*current_wait > 200)
		*current_wait = 200; /* 200ms is the maximum sleep time */
	if (*current_wait > time_to_timeout)
		*current_wait = time_to_timeout; /* never sleep 'into' the timeout */
	if (*current_wait > 0)
		usleep (*current_wait * 1000);
	return *current_wait > 0;
#else
	/* Wait always timeout during fuzzing! */
	return 0;
#endif
}

/* Changes the ptp deviceinfo with additional hidden information available,
 * or stuff that requires special tricks
 */
int
fixup_cached_deviceinfo (Camera *camera, PTPDeviceInfo *di) {
	CameraAbilities a;
	PTPParams	*params = &camera->pl->params;

	gp_camera_get_abilities(camera, &a);

	/* Panasonic GH5, GC9 */
	if (    (di->VendorExtensionID == PTP_VENDOR_PANASONIC) &&
		(camera->port->type == GP_PORT_USB) &&
		(a.usb_product == 0x2382)
	) {
		C_MEM (di->Operations = realloc(di->Operations,sizeof(di->Operations[0])*(di->Operations_len + 9)));
		di->Operations[di->Operations_len+0] = PTP_OC_PANASONIC_GetProperty;
		di->Operations[di->Operations_len+1]  = PTP_OC_PANASONIC_SetProperty;
		di->Operations[di->Operations_len+2]  = PTP_OC_PANASONIC_ListProperty;
		di->Operations[di->Operations_len+3]  = PTP_OC_PANASONIC_InitiateCapture;
		di->Operations[di->Operations_len+4]  = PTP_OC_PANASONIC_Liveview;
		di->Operations[di->Operations_len+5]  = PTP_OC_PANASONIC_LiveviewImage;
		di->Operations[di->Operations_len+6]  = PTP_OC_PANASONIC_MovieRecControl;
		di->Operations[di->Operations_len+7]  = PTP_OC_PANASONIC_GetLiveViewParameters;
		di->Operations[di->Operations_len+8]  = PTP_OC_PANASONIC_SetLiveViewParameters;
		di->Operations_len += 9;
	}

	/* Panasonic hack */
	if (	(di->VendorExtensionID == PTP_VENDOR_MICROSOFT) &&
		(camera->port->type == GP_PORT_USB) &&
		(a.usb_vendor == 0x04da)
	) {
		PTPPropValue propval;
		/* Panasonic changes its device info if the MTP Initiator
		 * is set, and e.g. adds DeleteObject.
		 * (found in Windows USB traces) */

		if (!ptp_property_issupported(params, PTP_DPC_MTP_SessionInitiatorInfo))
			return GP_OK;

		propval.str = "Windows/6.2.9200 MTPClassDriver/6.2.9200.16384";

		C_PTP (ptp_setdevicepropvalue (params, PTP_DPC_MTP_SessionInitiatorInfo, &propval, PTP_DTC_STR));
		C_PTP (ptp_getdeviceinfo (params, di));
		return GP_OK;
	}
	/* SIGMA FP */
	if (	(di->VendorExtensionID == PTP_VENDOR_MICROSOFT) &&
		(camera->port->type == GP_PORT_USB) &&
		(a.usb_vendor == 0x1003)
	) {
		di->VendorExtensionID = PTP_VENDOR_GP_SIGMAFP;
		return GP_OK;
	}

	/* XML style Olympus E series control. internal deviceInfos is encoded in XML. */
	if (	di->Manufacturer && !strcmp(di->Manufacturer,"OLYMPUS") &&
		(params->device_flags & DEVICE_FLAG_OLYMPUS_XML_WRAPPED)
	) {
		PTPDeviceInfo	ndi, newdi, *outerdi;
		unsigned int	i;

		C_PTP (ptp_getdeviceinfo (params, &params->outer_deviceinfo));
		outerdi = &params->outer_deviceinfo;

		C_PTP (ptp_olympus_getdeviceinfo (&camera->pl->params, &ndi));

		/* Now merge the XML (inner) and outer (PictBridge) Deviceinfo. */
		memcpy (&newdi, outerdi, sizeof(PTPDeviceInfo));

		/* dup the strings */
		if (outerdi->VendorExtensionDesc)	C_MEM (newdi.VendorExtensionDesc = strdup (outerdi->VendorExtensionDesc));
		if (outerdi->Manufacturer)		C_MEM (newdi.Manufacturer = strdup (outerdi->Manufacturer));
		if (outerdi->Model)			C_MEM (newdi.Model = strdup (outerdi->Model));
		if (outerdi->DeviceVersion)		C_MEM (newdi.DeviceVersion = strdup (outerdi->DeviceVersion));
		if (outerdi->SerialNumber)		C_MEM (newdi.SerialNumber = strdup (outerdi->SerialNumber));

		/* Dup and merge the lists */
#define DI_MERGE(x) \
		C_MEM (newdi.x = calloc((ndi.x##_len + outerdi->x##_len), sizeof(outerdi->x[0]))); \
		for (i = 0; i < outerdi->x##_len ; i++)			\
			newdi.x[i] = outerdi->x[i];						\
		for (i = 0; i < ndi.x##_len ; i++)						\
			newdi.x[i+outerdi->x##_len] = ndi.x[i];					\
		newdi.x##_len = ndi.x##_len + outerdi->x##_len;

		DI_MERGE(Operations);
		DI_MERGE(Events);
		DI_MERGE(DeviceProps);
		DI_MERGE(CaptureFormats);
		DI_MERGE(ImageFormats);

		/* libgphoto2 specific for usage in config trees */
		newdi.VendorExtensionID = PTP_VENDOR_GP_OLYMPUS;

		GP_LOG_D ("Dumping Olympus Deviceinfo");


		print_debug_deviceinfo (params, &newdi);
		ptp_free_deviceinfo (di);
		memcpy (di, &newdi, sizeof(newdi));
		return GP_OK;
	}

	/* for USB class matches on unknown cameras that were matches with PTP generic... */
	if (!a.usb_vendor && di->Manufacturer) {
		if (strstr (di->Manufacturer,"Canon"))
			a.usb_vendor = 0x4a9;
		if (strstr (di->Manufacturer,"Nikon"))
			a.usb_vendor = 0x4b0;
		if (strstr (di->Manufacturer,"FUJIFILM"))
			a.usb_vendor = 0x4cb;
		if (strstr (di->Manufacturer,"LEICA"))
			a.usb_vendor = 0x1a98;
	}
	/* Switch the PTP vendor, so that the vendor specific sets become available. */
	if (	(di->VendorExtensionID == PTP_VENDOR_MICROSOFT) &&
		di->Manufacturer
	) {
		if (strstr (di->Manufacturer,"Canon"))
			di->VendorExtensionID = PTP_VENDOR_CANON;
		if (strstr (di->Manufacturer,"Nikon"))
			di->VendorExtensionID = PTP_VENDOR_NIKON;
	}

	/* Newer Canons say that they are MTP devices. Restore Canon vendor extid. */
	if (	(	(di->VendorExtensionID == PTP_VENDOR_MICROSOFT)  ||
			(di->VendorExtensionID == PTP_VENDOR_MTP)
		) &&
		(	(camera->port->type == GP_PORT_USB) ||
			(camera->port->type == GP_PORT_PTPIP)
		) &&
		(a.usb_vendor == 0x4a9)
	) {
		/*camera->pl->bugs |= PTP_MTP;*/
		di->VendorExtensionID = PTP_VENDOR_CANON;
	}

	/* Newer Nikons (D40) say that they are MTP devices. Restore Nikon vendor extid. */
	if (	(	(di->VendorExtensionID == PTP_VENDOR_MICROSOFT) ||
			(di->VendorExtensionID == PTP_VENDOR_MTP)
		) &&
		(	(camera->port->type == GP_PORT_USB) ||
			(camera->port->type == GP_PORT_PTPIP)
		) &&
		(a.usb_vendor == 0x4b0)
	) {
		/*camera->pl->bugs |= PTP_MTP;*/
		di->VendorExtensionID = PTP_VENDOR_NIKON;
	}

	/* LEICA */
	if (    ((!di->VendorExtensionID) || (di->VendorExtensionID == PTP_VENDOR_MICROSOFT)) &&
		(camera->port->type == GP_PORT_USB) &&
		(a.usb_vendor == 0x1a98)
	) {
		di->VendorExtensionID = PTP_VENDOR_GP_LEICA;
	}

	/* Fuji S5 Pro mostly, make its vendor set available. */
	if (	(di->VendorExtensionID == PTP_VENDOR_MICROSOFT) &&
		(camera->port->type == GP_PORT_USB) &&
		(a.usb_vendor == 0x4cb) &&
		strstr(di->VendorExtensionDesc,"fujifilm.co.jp: 1.0;")
	) {
		/*camera->pl->bugs |= PTP_MTP;*/
		di->VendorExtensionID = PTP_VENDOR_FUJI;
	}

	/* Olympus seems to use OMSYSTEM as manufacturer for the OM-1 */
	if (    di->Manufacturer &&
		(	!strcmp(di->Manufacturer,"OLYMPUS")  || !strcmp(di->Manufacturer,"OMSYSTEM")) &&
		(	!strncmp(di->Model,"E-M",3) || !strncmp(di->Model,"OM-",3))
	) {
		GP_LOG_D ("Setting Olympus VendorExtensionID to PTP_VENDOR_GP_OLYMPUS_OMD");
		di->VendorExtensionID = PTP_VENDOR_GP_OLYMPUS_OMD;
	}

	/* Canon EOS */
	if (	di->VendorExtensionID == PTP_VENDOR_CANON &&
		ptp_operation_issupported(params, PTP_OC_CANON_EOS_GetDeviceInfoEx) &&
		params->eos_captureenabled
	) {
		PTPCanonEOSDeviceInfo x;

		if (PTP_RC_OK == LOG_ON_PTP_E (ptp_canon_eos_getdeviceinfo (params, &x))) {
			C_MEM (di->DeviceProps = realloc(di->DeviceProps,
				(di->DeviceProps_len + x.DeviceProps_len) * sizeof(di->DeviceProps[0])));
			for (unsigned i=0;i<x.DeviceProps_len;i++)
				di->DeviceProps[di->DeviceProps_len + i] = x.DeviceProps[i];
			di->DeviceProps_len += x.DeviceProps_len;
			ptp_canon_eos_free_deviceinfo (&x);
		}

		LOG_ON_PTP_E (ptp_check_eos_events(params));
	}

	if (di->VendorExtensionID == PTP_VENDOR_FUJI) {
		C_MEM (di->DeviceProps = realloc(di->DeviceProps,sizeof(di->DeviceProps[0])*(di->DeviceProps_len + 72)));
		di->DeviceProps[di->DeviceProps_len+0] = PTP_DPC_ExposureTime;
		di->DeviceProps[di->DeviceProps_len+1] = PTP_DPC_FNumber;
		di->DeviceProps[di->DeviceProps_len+2] = 0xd38c;	/* PC Mode */
		di->DeviceProps[di->DeviceProps_len+3] = 0xd171;	/* Focus control */
		di->DeviceProps[di->DeviceProps_len+4] = 0xd21c;	/* Needed for X-T2? */
		di->DeviceProps[di->DeviceProps_len+5] = 0xd347;	/* Focus Position */
		di->DeviceProps[di->DeviceProps_len+6] = PTP_DPC_FUJI_LensZoomPos;
		di->DeviceProps[di->DeviceProps_len+7] = 0xd242;
		di->DeviceProps[di->DeviceProps_len+8] = PTP_DPC_FUJI_LiveViewImageSize; /* xt3 confirmed */
		di->DeviceProps[di->DeviceProps_len+9] = 0xd168; /* video out on/off (unconfirmed) */
		di->DeviceProps[di->DeviceProps_len+10] = PTP_DPC_FUJI_LiveViewImageQuality; /* xt3 confirmed */
		di->DeviceProps[di->DeviceProps_len+11] = PTP_DPC_FUJI_ForceMode; /* on xt3 set by webcam app to 1 */
		di->DeviceProps[di->DeviceProps_len+12] = 0xd16e; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+13] = 0xd372; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+14] = 0xd020; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+15] = 0xd022; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+16] = 0xd023; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+17] = 0xd024; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+18] = 0xd025; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+19] = 0xd026; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+20] = 0xd027; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+21] = 0xd029; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+22] = 0xd16f; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+23] = 0xd02f; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+24] = 0xd395; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+25] = 0xd320; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+26] = 0xd321; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+27] = 0xd322; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+28] = 0xd323; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+29] = 0xd346; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+30] = 0xd34a; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+31] = 0xd34b; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+32] = 0xd34d; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+33] = 0xd351; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+34] = 0xd35e; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+35] = 0xd173; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+36] = 0xd365; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+37] = 0xd366; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+38] = 0xd374; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+39] = 0xd310; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+40] = 0xd359; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+41] = 0xd375; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+42] = 0xd376; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+43] = 0xd36e; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+44] = 0xd33f; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+45] = 0xd364; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+46] = 0xd34e; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+47] = 0xd02e; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+48] = 0xd36d; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+49] = 0xd38a; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+50] = 0xd36a; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+51] = 0xd36b; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+52] = 0xd36f; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+53] = 0xd370; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+54] = 0xd222; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+55] = 0xd223; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+56] = 0xd38c; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+57] = 0xd38d; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+58] = 0xd38e; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+59] = 0xd17b; /* seen on xt3 */
		di->DeviceProps[di->DeviceProps_len+60] = PTP_DPC_ExposureBiasCompensation;
		di->DeviceProps[di->DeviceProps_len+61] = 0xd028;
		di->DeviceProps[di->DeviceProps_len+62] = 0xd02a;
		di->DeviceProps[di->DeviceProps_len+63] = 0xd02b;
		di->DeviceProps[di->DeviceProps_len+64] = 0xd02d;
		di->DeviceProps[di->DeviceProps_len+65] = 0xd156;
		di->DeviceProps[di->DeviceProps_len+66] = 0xd16b;
		di->DeviceProps[di->DeviceProps_len+67] = 0xd176;
		di->DeviceProps[di->DeviceProps_len+68] = 0xd17b;
		di->DeviceProps[di->DeviceProps_len+69] = 0xd17f;
		di->DeviceProps[di->DeviceProps_len+70] = 0xd208;
		di->DeviceProps[di->DeviceProps_len+71] = 0xd21c;

		di->DeviceProps_len += 72;

		if (ptp_operation_issupported(&camera->pl->params, PTP_OC_FUJI_GetDeviceInfo)) {
			uint16_t	*props;
			unsigned int	numprops;

			C_PTP (ptp_fuji_getdeviceinfo (params, &props, &numprops));
			free (di->DeviceProps);

			di->DeviceProps		= props;
			di->DeviceProps_len	= numprops;
		}

	}

	/* Nikon DSLR hide its newer opcodes behind another vendor specific query,
	 * do that and merge it into the generic PTP deviceinfo. */
	if (di->VendorExtensionID == PTP_VENDOR_NIKON) {
		unsigned int i;
		/* Initialise so a failed parse (sscanf returns 0 or EOF) leaves a
		 * value outside every D3xxx/D32xx/D33xx range check below. */
		unsigned int nikond = 0;

		/* Nikon V* and J* advertise the new Nikon stuff, but only do the generic
		 * PTP capture. FIXME: could use flags. */
		if (params->deviceinfo.Model && (
			(params->deviceinfo.Model[0]=='J') ||
			(params->deviceinfo.Model[0]=='V') ||
			((params->deviceinfo.Model[0]=='S') && strlen(params->deviceinfo.Model) < 3)	/* S1 - S2 currently */
				/* but not S7000 */
			)
		) {
			if (!NIKON_1(&camera->pl->params)) {
				GP_LOG_E ("if camera is Nikon 1 series, camera should probably have flag NIKON_1 set. report that to the libgphoto2 project");
				camera->pl->params.device_flags |= PTP_NIKON_1;
			}
			C_MEM (di->Operations = realloc(di->Operations,sizeof(di->Operations[0])*(di->Operations_len + 3)));
			/* Nikon J5 does not advertise the PTP_OC_NIKON_InitiateCaptureRecInMedia cmd ... gnh */
			/* logic: If we have one 0x920x command, we will probably have 0x9207 too. and getvendorpropcodes ... */

			/* Marcus note: GetVendorPropCodes crashes at least the V1, the J1 and J2.
			 * but it works on the J3, J4...
			 * V1: crashes protocol flow
			 * J1: crashes protocol flow
			 * J2: crashes protocol flow
			 * J3: works
			 * J4: works
			 * J5: reports invalid opcode
			 */
			if (	!ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_InitiateCaptureRecInMedia) &&
				 ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_StartLiveView)
			) {
				di->Operations[di->Operations_len+0] = PTP_OC_NIKON_InitiateCaptureRecInMedia;
				di->Operations_len++;
			}

			if (ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_InitiateCaptureRecInMedia)) {
				di->Operations[di->Operations_len+0] = PTP_OC_NIKON_GetVendorPropCodes;
				di->Operations_len++;
			}

			/* V1 and J1 are a less reliable then the newer 1 versions, no changecamera mode, no getevent, no initiatecapturerecinsdram */
			if (	!strcmp(params->deviceinfo.Model,"V1") ||
				!strcmp(params->deviceinfo.Model,"S1") ||
				!strcmp(params->deviceinfo.Model,"J1") ||
				!strcmp(params->deviceinfo.Model,"J3") ||
				!strcmp(params->deviceinfo.Model,"J4")
			) {
				/* on V1 and J1 even the 90c7 getevents does not work */
				/* V1: see https://github.com/gphoto/libgphoto2/issues/569 */
				/* J1: see https://github.com/gphoto/libgphoto2/issues/716 */
				/* S1: see https://github.com/gphoto/libgphoto2/issues/845 */
				for (i=0;i<di->Operations_len;i++) {
					if (di->Operations[i] == PTP_OC_NIKON_GetEvent) {
						GP_LOG_D("On Nikon S1/J1/V1: disable NIKON_GetEvent as its unreliable");
						di->Operations[i] = PTP_OC_GetDeviceInfo; /* overwrite */
					}
					if (di->Operations[i] == PTP_OC_NIKON_InitiateCaptureRecInSdram) {
						GP_LOG_D("On Nikon S1/J1/V1: disable NIKON_InitiateCaptureRecInSdram as its unreliable");
						di->Operations[i] = PTP_OC_InitiateCapture; /* overwrite */
					}
					if ((	!strcmp(params->deviceinfo.Model,"S1") ||
						!strcmp(params->deviceinfo.Model,"J3") ||
						!strcmp(params->deviceinfo.Model,"J4")) &&
						(di->Operations[i] == PTP_OC_NIKON_InitiateCaptureRecInMedia))
					{
						GP_LOG_D("On Nikon S1: disable NIKON_InitiateCaptureRecInMedia as its unreliable");
						di->Operations[i] = PTP_OC_InitiateCapture; /* overwrite */
					}
				}
			} else {
				di->Operations[di->Operations_len+0] = PTP_OC_NIKON_ChangeCameraMode;
				di->Operations_len++;
			}
		}
		if (params->deviceinfo.Model && !strcmp(params->deviceinfo.Model,"COOLPIX A")) {
			/* The A also hides some commands from us ... */
			if (!ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_GetVendorPropCodes)) {
				C_MEM (di->Operations = realloc(di->Operations,sizeof(di->Operations[0])*(di->Operations_len + 10)));
				di->Operations[di->Operations_len+0] = PTP_OC_NIKON_GetVendorPropCodes;
				di->Operations[di->Operations_len+1]  = PTP_OC_NIKON_GetEvent;
				di->Operations[di->Operations_len+2]  = PTP_OC_NIKON_AfDrive;
				di->Operations[di->Operations_len+3]  = PTP_OC_NIKON_ChangeCameraMode;
				di->Operations[di->Operations_len+4]  = PTP_OC_NIKON_DeviceReady;
				di->Operations[di->Operations_len+5]  = PTP_OC_NIKON_StartLiveView;
				di->Operations[di->Operations_len+6] = PTP_OC_NIKON_EndLiveView;
				di->Operations[di->Operations_len+7] = PTP_OC_NIKON_GetLiveViewImg;
				di->Operations[di->Operations_len+8] = PTP_OC_NIKON_ChangeAfArea;
				di->Operations[di->Operations_len+9] = PTP_OC_NIKON_InitiateCaptureRecInMedia;
				di->Operations_len += 10;
			}
		}
		if (params->deviceinfo.Model && (sscanf(params->deviceinfo.Model,"D%d", &nikond) == 1))
		{
			if ((nikond >= 3000) && (nikond < 3199)) {
				GP_LOG_D("The D3xxx series hides commands from us ... ");
				/* Most commands we guessed do not work (anymore). One user searched for those, remove the ones we do not have.
				 * https://github.com/gphoto/libgphoto2/issues/140
				 */
				if (!ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_GetVendorPropCodes)) {
					C_MEM (di->Operations = realloc(di->Operations,sizeof(di->Operations[0])*(di->Operations_len + 6)));
					di->Operations[di->Operations_len+0]  = PTP_OC_NIKON_AfDrive;
					di->Operations[di->Operations_len+1]  = PTP_OC_NIKON_DeviceReady;
					di->Operations[di->Operations_len+2]  = PTP_OC_NIKON_GetPreviewImg;
					di->Operations[di->Operations_len+3] = PTP_OC_NIKON_MfDrive;
					di->Operations[di->Operations_len+4] = PTP_OC_NIKON_ChangeAfArea;
					di->Operations[di->Operations_len+5] = PTP_OC_NIKON_AfDriveCancel;
					di->Operations_len += 6;
				}
			}
			if ((nikond >= 3200) && (nikond < 3299)) {
				GP_LOG_D("The D3200 hides commands from us ... adding some D7100 ones");
				if (!ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_GetVendorPropCodes)) {
					/* see https://github.com/gphoto/gphoto2/issues/331 and https://github.com/gphoto/gphoto2/issues/332 */
					C_MEM (di->Operations = realloc(di->Operations,sizeof(di->Operations[0])*(di->Operations_len + 14)));
					di->Operations[di->Operations_len+0]  = PTP_OC_NIKON_GetEvent;
					di->Operations[di->Operations_len+1]  = PTP_OC_NIKON_InitiateCaptureRecInSdram;
					di->Operations[di->Operations_len+2]  = PTP_OC_NIKON_AfDrive;
					di->Operations[di->Operations_len+3]  = PTP_OC_NIKON_ChangeCameraMode;
					di->Operations[di->Operations_len+4]  = PTP_OC_NIKON_DeviceReady;
					di->Operations[di->Operations_len+5]  = PTP_OC_NIKON_AfCaptureSDRAM;
					di->Operations[di->Operations_len+6]  = PTP_OC_NIKON_DelImageSDRAM;

					di->Operations[di->Operations_len+7]  = PTP_OC_NIKON_GetPreviewImg;
					di->Operations[di->Operations_len+8]  = PTP_OC_NIKON_StartLiveView;
					di->Operations[di->Operations_len+9]  = PTP_OC_NIKON_EndLiveView;
					di->Operations[di->Operations_len+10] = PTP_OC_NIKON_GetLiveViewImg;	/* confirmed works */
					di->Operations[di->Operations_len+11] = PTP_OC_NIKON_ChangeAfArea;
					di->Operations[di->Operations_len+12] = PTP_OC_NIKON_InitiateCaptureRecInMedia;	/* works to some degree */
					di->Operations[di->Operations_len+13] = PTP_OC_NIKON_AfDriveCancel;
					/* probably more */
					di->Operations_len += 14;

				}
			}
			if ((nikond >= 3300) && (nikond < 3999)) {
				GP_LOG_D("The D3xxx series hides commands from us ... adding all D7100 ones");
				if (!ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_GetVendorPropCodes)) {
					C_MEM (di->Operations = realloc(di->Operations,sizeof(di->Operations[0])*(di->Operations_len + 19)));
					di->Operations[di->Operations_len+0]  = PTP_OC_NIKON_GetVendorPropCodes;
					di->Operations[di->Operations_len+1]  = PTP_OC_NIKON_GetEvent;
					di->Operations[di->Operations_len+2]  = PTP_OC_NIKON_InitiateCaptureRecInSdram;
					di->Operations[di->Operations_len+3]  = PTP_OC_NIKON_AfDrive;
					di->Operations[di->Operations_len+4]  = PTP_OC_NIKON_ChangeCameraMode;
					di->Operations[di->Operations_len+5]  = PTP_OC_NIKON_DeviceReady;
					di->Operations[di->Operations_len+6]  = PTP_OC_NIKON_AfCaptureSDRAM;
					di->Operations[di->Operations_len+7]  = PTP_OC_NIKON_DelImageSDRAM;

					di->Operations[di->Operations_len+8]  = PTP_OC_NIKON_GetPreviewImg;
					di->Operations[di->Operations_len+9]  = PTP_OC_NIKON_StartLiveView;
					di->Operations[di->Operations_len+10] = PTP_OC_NIKON_EndLiveView;
					di->Operations[di->Operations_len+11] = PTP_OC_NIKON_GetLiveViewImg;
					di->Operations[di->Operations_len+12] = PTP_OC_NIKON_MfDrive;
					di->Operations[di->Operations_len+13] = PTP_OC_NIKON_ChangeAfArea;
					di->Operations[di->Operations_len+14] = PTP_OC_NIKON_InitiateCaptureRecInMedia;
					di->Operations[di->Operations_len+15] = PTP_OC_NIKON_AfDriveCancel;
					di->Operations[di->Operations_len+16] = PTP_OC_NIKON_StartMovieRecInCard;
					di->Operations[di->Operations_len+17] = PTP_OC_NIKON_EndMovieRec;
					di->Operations[di->Operations_len+18] = PTP_OC_NIKON_TerminateCapture;
					/* probably more */
					di->Operations_len += 19;

				}
			}
		}

		if (ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_GetVendorPropCodes)) {
			uint16_t  	*xprops;
			unsigned int	xsize;

			if (PTP_RC_OK == LOG_ON_PTP_E (ptp_nikon_get_vendorpropcodes (&camera->pl->params, &xprops, &xsize))) {
				di->DeviceProps = realloc(di->DeviceProps,sizeof(di->DeviceProps[0])*(di->DeviceProps_len + xsize));
				if (!di->DeviceProps) {
					free (xprops);
					C_MEM (di->DeviceProps);
				}
				for (i=0;i<xsize;i++)
					di->DeviceProps[i+di->DeviceProps_len] = xprops[i];
				di->DeviceProps_len += xsize;
				free (xprops);
			}
		}

		if (ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_GetVendorCodes)) {
			uint32_t  	*xprops;
			unsigned int	xsize;

			if (PTP_RC_OK == LOG_ON_PTP_E (ptp_nikon_get_vendorcodes (&camera->pl->params, &xprops, &xsize))) {
				di->DeviceProps = realloc(di->DeviceProps,sizeof(di->DeviceProps[0])*(di->DeviceProps_len + xsize));
				if (!di->DeviceProps) {
					free (xprops);
					C_MEM (di->DeviceProps);
				}
				for (i=0;i<xsize;i++)
					di->DeviceProps[i+di->DeviceProps_len] = xprops[i];
				di->DeviceProps_len += xsize;
				free (xprops);
			}
		}


		/* For nikon 1 j5, they have blanked this space */
		if (camera->pl->params.device_flags & PTP_NIKON_1) {
			for (i=0;i<di->DeviceProps_len;i++)
				if ((di->DeviceProps[i] & 0xf000) == 0xf000)
					break;
			/* The J5 so far goes up to 0xf01c */
#define NIKON_1_ADDITIONAL_DEVPROPS 29
			if (i==di->DeviceProps_len) {
				C_MEM (di->DeviceProps = realloc(di->DeviceProps,sizeof(di->DeviceProps[0])*(di->DeviceProps_len + NIKON_1_ADDITIONAL_DEVPROPS+3)));
				for (i=0;i<NIKON_1_ADDITIONAL_DEVPROPS;i++)
					di->DeviceProps[i+di->DeviceProps_len] = 0xf000 | i;

				/* is returned by the J5, but readonly */
				di->DeviceProps[di->DeviceProps_len+NIKON_1_ADDITIONAL_DEVPROPS] = PTP_DPC_NIKON_ExposureTime;	// OKAY in J5
				di->DeviceProps[di->DeviceProps_len+NIKON_1_ADDITIONAL_DEVPROPS+1] = PTP_DPC_NIKON_LiveViewProhibitCondition;	// hack
				di->DeviceProps[di->DeviceProps_len+NIKON_1_ADDITIONAL_DEVPROPS+2] = PTP_DPC_NIKON_LiveViewStatus;	// hack

				di->DeviceProps_len += NIKON_1_ADDITIONAL_DEVPROPS + 3;
			}
		}

#if 0
		if (!ptp_operation_issupported(&camera->pl->params, 0x9207)) {
			C_MEM (di->Operations = realloc(di->Operations,sizeof(di->Operations[0])*(di->Operations_len + 2)));
			di->Operations[di->Operations_len+0] = PTP_OC_NIKON_InitiateCaptureRecInSdram;
			di->Operations[di->Operations_len+1] = PTP_OC_NIKON_AfCaptureSDRAM;
			di->Operations_len+=2;
		}
#endif
	}

	/* Mostly for PTP/IP mode */
	if (di->VendorExtensionID == PTP_VENDOR_MTP && di->Manufacturer && !strcmp(di->Manufacturer,"Sony Corporation")) {
		di->VendorExtensionID = PTP_VENDOR_SONY;
	}

	/* Sony DSLR also hide its newer opcodes behind another vendor specific query,
	 * do that and merge it into the generic PTP deviceinfo. */
	if (di->VendorExtensionID == PTP_VENDOR_SONY) {
		unsigned int i;

		if (ptp_operation_issupported(&camera->pl->params, PTP_OC_SONY_SDIO_GetExtDeviceInfo)) {
			int opcodes = 0, propcodes = 0, events = 0, j,k,l;
			uint16_t  	*xprops;
			unsigned int	xsize = 0;
			unsigned int	tries = 20;
			PTPPropValue propval;

			C_PTP (ptp_sony_sdioconnect (&camera->pl->params, 1, 0, 0));
			C_PTP (ptp_sony_sdioconnect (&camera->pl->params, 2, 0, 0));

			while ((xsize == 0) && (tries--)) {
				C_PTP (ptp_sony_get_vendorpropcodes (&camera->pl->params, &xprops, &xsize));
			}

			for (i=0;i<xsize;i++) {
				switch (xprops[i] & 0x7000) {
				case 0x1000: opcodes++; break;
				case 0x4000: events++; break;
				case 0x5000: propcodes++; break;
				default:
					GP_LOG_E ("ptp_sony_get_vendorpropcodes() unknown opcode %x", xprops[i]);
					break;
				}
			}
			C_MEM (di->DeviceProps = realloc(di->DeviceProps, sizeof(di->DeviceProps[0])*(di->DeviceProps_len + propcodes)));
			C_MEM (di->Operations  = realloc(di->Operations,  sizeof(di->Operations[0])*(di->Operations_len + opcodes)));
			C_MEM (di->Events      = realloc(di->Events,      sizeof(di->Events[0])*(di->Events_len + events)));
			j = 0; k = 0; l = 0;
			for (i=0;i<xsize;i++) {
				GP_LOG_D ("sony code: %x", xprops[i]);
				switch (xprops[i] & 0x7000) {
				case 0x1000: di->Operations [(k++)+di->Operations_len]  = xprops[i]; break;
				case 0x4000: di->Events     [(l++)+di->Events_len]      = xprops[i]; break;
				case 0x5000: di->DeviceProps[(j++)+di->DeviceProps_len] = xprops[i]; break;
				default:
					break;
				}
			}
			di->DeviceProps_len += propcodes;
			di->Events_len += events;
			di->Operations_len += opcodes;
			free (xprops);
			C_PTP (ptp_sony_sdioconnect (&camera->pl->params, 3, 0, 0));

			propval.i8 = 1; /* application */
			LOG_ON_PTP_E (ptp_sony_setdevicecontrolvaluea (params, PTP_DPC_SONY_PriorityMode, &propval, PTP_DTC_INT8));

			/* remember for sony zv-1 hack */
			params->starttime = time_now();
		}
		/* Sony QX */
		if (ptp_operation_issupported(&camera->pl->params, PTP_OC_SONY_QX_Connect)) {
			int opcodes = 0, propcodes = 0, events = 0, j,k,l;
			uint16_t  	*xprops;
			unsigned int	xsize;

			C_PTP (ptp_sony_qx_connect (&camera->pl->params, 1, 0xda01, 0xda01));
			C_PTP (ptp_sony_qx_connect (&camera->pl->params, 2, 0xda01, 0xda01));

			C_PTP (ptp_sony_qx_get_vendorpropcodes (&camera->pl->params, &xprops, &xsize));

			for (i=0;i<xsize;i++) {
				switch (xprops[i] & 0x7000) {
				case 0x1000: opcodes++; break;
				case 0x4000: events++; break;
				case 0x5000: propcodes++; break;
				default:
					GP_LOG_E ("ptp_qx_sony_get_vendorpropcodes() unknown opcode %x", xprops[i]);
					break;
				}
			}
			C_MEM (di->DeviceProps = realloc(di->DeviceProps, sizeof(di->DeviceProps[0])*(di->DeviceProps_len + propcodes)));
			C_MEM (di->Operations  = realloc(di->Operations,  sizeof(di->Operations[0])*(di->Operations_len + opcodes)));
			C_MEM (di->Events      = realloc(di->Events,      sizeof(di->Events[0])*(di->Events_len + events)));
			j = 0; k = 0; l = 0;
			for (i=0;i<xsize;i++) {
				GP_LOG_D ("sony code: %x", xprops[i]);
				switch (xprops[i] & 0x7000) {
				case 0x1000: di->Operations [(k++)+di->Operations_len]  = xprops[i]; break;
				case 0x4000: di->Events     [(l++)+di->Events_len]      = xprops[i]; break;
				case 0x5000: di->DeviceProps[(j++)+di->DeviceProps_len] = xprops[i]; break;
				default:
					break;
				}
			}
			di->DeviceProps_len += propcodes;
			di->Events_len += events;
			di->Operations_len += opcodes;
			free (xprops);
			C_PTP (ptp_sony_qx_connect (&camera->pl->params, 3, 0xda01, 0xda01));

			C_PTP (ptp_sony_qx_getalldevicepropdesc (&camera->pl->params));
		}
	}
#if 0 /* Marcus: not regular ptp properties, not queryable via getdevicepropertyvalue */
	if (di->VendorExtensionID == PTP_VENDOR_CANON) {
		if (ptp_operation_issupported(&camera->pl->params, PTP_OC_CANON_EOS_GetDeviceInfoEx)) {
			PTPCanonEOSDeviceInfo  	eosdi;
			int i;

			C_PTP (ptp_canon_eos_getdeviceinfo (&camera->pl->params, &eosdi));
			C_MEM (di->DeviceProps = realloc(di->DeviceProps,sizeof(di->DeviceProps[0])*(di->DeviceProps_len + eosdi.DeviceProps_len)));
			for (i=0;i<eosdi.DeviceProps_len;i++)
				di->DeviceProps[i+di->DeviceProps_len] = eosdi.DeviceProps[i];
			di->DeviceProps_len += eosdi.DeviceProps_len;
		}
	}
#endif
	return GP_OK;
}

static uint16_t
nikon_wait_busy(PTPParams *params, int waitms, int timeout) {
	uint16_t	res;
	int		tries;

	/* wait either 1 second, or 50 tries */
	if (waitms)
		tries=timeout/waitms;
	else
		tries=50;

	do {
		res = ptp_nikon_device_ready(params);
		if (    (res != PTP_RC_DeviceBusy) &&
			(res != PTP_RC_NIKON_Bulb_Release_Busy)
		) {
			if (res == PTP_RC_NIKON_Silent_Release_Busy)	/* seems to mean something like "not relevant" ... will repeat forever */
				return PTP_RC_OK;
			return res;
		}
		if (waitms) usleep(waitms*1000)/*wait a bit*/;
	} while (tries--);
	return res;
}


static struct {
	const char *model;
	unsigned short usb_vendor;
	unsigned short usb_product;
	unsigned long device_flags;
} models[] = {
#ifndef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
	/*
	 * The very first PTP camera (with special firmware only), also
	 * called "PTP Prototype", may report non PTP interface class
	 */
	{"Kodak:DC240 (PTP mode)",  0x040a, 0x0121, 0},
	/*
	 * Old DC-4800 firmware reported custom interface class, so we have
	 * to detect it by product/vendor IDs
	 */
	{"Kodak:DC4800", 0x040a, 0x0160, 0},
	/* Below other camers known to be detected by interface class */

	{"Kodak:DX3900", 0x040a, 0x0170, 0},
	{"Kodak:MC3",    0x040a, 0x0400, 0},
	/* reported by Ken Moffat */
	{"Kodak:Z7590",  0x040a, 0x0403, 0},
	{"Kodak:DX3500", 0x040a, 0x0500, 0},
	{"Kodak:DX3600", 0x040a, 0x0510, 0},
	{"Kodak:DX3215", 0x040a, 0x0525, 0},
	{"Kodak:DX3700", 0x040a, 0x0530, 0},
	{"Kodak:CX4230", 0x040a, 0x0535, 0},
	{"Kodak:LS420",  0x040a, 0x0540, 0},
	{"Kodak:DX4900", 0x040a, 0x0550, 0},
	{"Kodak:DX4330", 0x040a, 0x0555, 0},
	{"Kodak:CX4200", 0x040a, 0x0560, 0},
	{"Kodak:CX4210", 0x040a, 0x0560, 0},
	{"Kodak:LS743",  0x040a, 0x0565, 0},
	/* both above with different product IDs
	   normal/retail versions of the same model */
	{"Kodak:CX4300", 0x040a, 0x0566, 0},
	{"Kodak:CX4310", 0x040a, 0x0566, 0},
	{"Kodak:LS753",  0x040a, 0x0567, 0},
	{"Kodak:LS443",  0x040a, 0x0568, 0},
	{"Kodak:LS663",  0x040a, 0x0569, 0},
	{"Kodak:DX6340", 0x040a, 0x0570, 0},
	{"Kodak:CX6330", 0x040a, 0x0571, 0},
	{"Kodak:DX6440", 0x040a, 0x0572, 0},
	{"Kodak:CX6230", 0x040a, 0x0573, 0},
	{"Kodak:CX6200", 0x040a, 0x0574, 0},
	{"Kodak:DX6490", 0x040a, 0x0575, 0},
	{"Kodak:DX4530", 0x040a, 0x0576, 0},
	{"Kodak:DX7630", 0x040a, 0x0577, 0},
	{"Kodak:CX7300", 0x040a, 0x0578, 0},
	{"Kodak:CX7310", 0x040a, 0x0578, 0},
	{"Kodak:CX7220", 0x040a, 0x0579, 0},
	{"Kodak:CX7330", 0x040a, 0x057a, 0},
	{"Kodak:CX7430", 0x040a, 0x057b, 0},
	{"Kodak:CX7530", 0x040a, 0x057c, 0},
	{"Kodak:DX7440", 0x040a, 0x057d, 0},
	/* c300 Pau Rodriguez-Estivill <prodrigestivill@yahoo.es> */
	{"Kodak:C300",   0x040a, 0x057e, 0},
	{"Kodak:DX7590", 0x040a, 0x057f, 0},
	{"Kodak:Z730",   0x040a, 0x0580, 0},
	{"Kodak:CX6445", 0x040a, 0x0584, 0},
	/* Francesco Del Prete <italyanker@gmail.com> */
	{"Kodak:M893 IS",0x040a, 0x0585, 0},
	{"Kodak:CX7525", 0x040a, 0x0586, 0},
	/* a sf bugreporter */
	{"Kodak:Z700",   0x040a, 0x0587, 0},
	/* EasyShare Z740, Benjamin Mesing <bensmail@gmx.net> */
	{"Kodak:Z740",   0x040a, 0x0588, 0},
	/* EasyShare C360, Guilherme de S. Pastore via Debian */
	{"Kodak:C360",   0x040a, 0x0589, 0},
	/* Giulio Salani <ilfunambolo@gmail.com> */
	{"Kodak:C310",   0x040a, 0x058a, 0},
	/* Brandon Sharitt */
	{"Kodak:C330",   0x040a, 0x058c, 0},
	/* c340 Maurizio Daniele <hayabusa@portalis.it> */
	{"Kodak:C340",   0x040a, 0x058d, 0},
	{"Kodak:V530",   0x040a, 0x058e, 0},
	/* v550 Jon Burgess <jburgess@uklinux.net> */
	{"Kodak:V550",   0x040a, 0x058f, 0},
	/* https://sourceforge.net/tracker/?func=detail&atid=358874&aid=1618878&group_id=8874 */
	{"Kodak:V570",   0x040a, 0x0591, 0},
	{"Kodak:P850",   0x040a, 0x0592, 0},
	{"Kodak:P880",   0x040a, 0x0593, 0},
	/* Илья Розановский <rozanovskii.ilia@gmail.com> */
	{"Kodak:Z8612 IS",0x040a, 0x0595, 0},
	/* https://launchpad.net/distros/ubuntu/+source/libgphoto2/+bug/67532 */
	{"Kodak:C530",   0x040a, 0x059a, 0},
	/* Ivan Baldo, http://bugs.debian.org/cgi-bin/bugreport.cgi?bug=387998 */
	{"Kodak:CD33",   0x040a, 0x059c, 0},
	/* https://sourceforge.net/tracker/?func=detail&atid=208874&aid=1565144&group_id=8874 */
	{"Kodak:Z612",   0x040a, 0x059d, 0},
	/* David D. Huff Jr. <David.Huff@computer-critters.com> */
	{"Kodak:Z650",   0x040a, 0x059e, 0},
	/* Sonja Krause-Harder */
	{"Kodak:M753",   0x040a, 0x059f, 0},
	/* irc reporter */
	{"Kodak:V603",   0x040a, 0x05a0, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1547142&group_id=8874&atid=358874 */
	{"Kodak:C533",   0x040a, 0x05a2, 0},
	/* Marc Santhoff <M.Santhoff@t-online.de> */
	{"Kodak:C643",   0x040a, 0x05a7, 0},
	/* Eric Kibbee <eric@kibbee.ca> */
	{"Kodak:C875",   0x040a, 0x05a9, 0},
	/* https://launchpad.net/bugs/64146 */
	{"Kodak:C433",   0x040a, 0x05aa, 0},
	/* https://launchpad.net/bugs/64146 */
	{"Kodak:V705",   0x040a, 0x05ab, 0},
	/* https://launchpad.net/bugs/67532 */
	{"Kodak:V610",   0x040a, 0x05ac, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1861193&group_id=8874&atid=358874 */
	{"Kodak:M883",   0x040a, 0x05ad, 0},
	/* from Thomas <tomtechguy@gmail.com> */
	{"Kodak:C743",   0x040a, 0x05ae, 0},
	/* via IRC */
	{"Kodak:C653",   0x040a, 0x05af, 0},
	/* "William L. Thomson Jr." <wlt@obsidian-studios.com> */
	{"Kodak:Z710",	 0x040a, 0x05b3, 0},
	/* Nicolas Brodu <nicolas.brodu@free.fr> */
	{"Kodak:Z712 IS",0x040a, 0x05b4, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1904224&group_id=8874&atid=358874 */
	{"Kodak:Z812 IS",0x040a, 0x05b5, 0},
	/* */
	{"Kodak:C613",   0x040a, 0x05b7, 0},
	/* msp@debian.org https://bugs.kde.org/show_bug.cgi?id=190795 */
	{"Kodak:V803",   0x040a, 0x05b8, 0},
	/* via IRC */
	{"Kodak:C633",   0x040a, 0x05ba, 0},
	/* https://bugs.launchpad.net/bugs/203402 */
	{"Kodak:ZD710",	 0x040a, 0x05c0, 0},
	/* https://bugs.launchpad.net/ubuntu/+source/libgphoto2/+bug/385432 */
	{"Kodak:M863",	 0x040a, 0x05c1, 0},
	/* Peter F Bradshaw <pfb@exadios.com> */
	{"Kodak:C813",	 0x040a, 0x05c3, 0},
	/* reported by Christian Le Corre <lecorrec@gmail.com> */
	{"Kodak:C913",   0x040a, 0x05c6, 0},
	/* IRC reporter */
	{"Kodak:Z950",   0x040a, 0x05cd, 0},
	/* reported by Jim Nelson <jim@yorba.org> */
	{"Kodak:M1063",  0x040a, 0x05ce, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=2889451&group_id=8874&atid=358874 */
	{"Kodak:Z915",   0x040a, 0x05cf, 0},
	/* l.w.winter@web.de */
	{"Kodak:M531",   0x040a, 0x0600, 0},
	/* rschweikert@novell.com */
	{"Kodak:C183",   0x040a, 0x060b, 0},
	/* Oleh Malyi <astroclubzp@gmail.com> */
	{"Kodak:Z990",   0x040a, 0x0613, 0},
	/* ra4veiV6@lavabit.com */
	{"Kodak:C1530",  0x040a, 0x0617, 0},
	/* via email to gphoto-devel */
	{"Kodak:M531 2nd id",	0x040a, 0x0665, 0},

	/* HP PTP cameras */
#if 0
	/* 0x4002 seems to be the mass storage ID, which various forums suggest. -Marcus */
	{"HP:PhotoSmart ... ", 		 0x03f0, 0x4002, 0},
#endif
	{"HP:PhotoSmart 812 (PTP mode)", 0x03f0, 0x4202, 0},
	{"HP:PhotoSmart 850 (PTP mode)", 0x03f0, 0x4302, 0},
	/* HP PhotoSmart 935: T. Kaproncai, 25 Jul 2003*/
	{"HP:PhotoSmart 935 (PTP mode)", 0x03f0, 0x4402, 0},
	/* HP:PhotoSmart 945: T. Jelbert, 2004/03/29	*/
	{"HP:PhotoSmart 945 (PTP mode)", 0x03f0, 0x4502, 0},
	{"HP:PhotoSmart C500 (PTP mode)", 0x03f0, 0x6002, 0},
	{"HP:PhotoSmart 318 (PTP mode)", 0x03f0, 0x6302, 0},
	{"HP:PhotoSmart 612 (PTP mode)", 0x03f0, 0x6302, 0},
	{"HP:PhotoSmart 715 (PTP mode)", 0x03f0, 0x6402, 0},
	{"HP:PhotoSmart 120 (PTP mode)", 0x03f0, 0x6502, 0},
	{"HP:PhotoSmart 320 (PTP mode)", 0x03f0, 0x6602, 0},
	{"HP:PhotoSmart 720 (PTP mode)", 0x03f0, 0x6702, 0},
	{"HP:PhotoSmart 620 (PTP mode)", 0x03f0, 0x6802, 0},
	{"HP:PhotoSmart 735 (PTP mode)", 0x03f0, 0x6a02, 0},
	{"HP:PhotoSmart 707 (PTP mode)", 0x03f0, 0x6b02, 0},
	{"HP:PhotoSmart 733 (PTP mode)", 0x03f0, 0x6c02, 0},
	{"HP:PhotoSmart 607 (PTP mode)", 0x03f0, 0x6d02, 0},
	{"HP:PhotoSmart 507 (PTP mode)", 0x03f0, 0x6e02, 0},
	{"HP:PhotoSmart 635 (PTP mode)", 0x03f0, 0x7102, 0},
	/* report from Federico Prat Villar <fprat@lsi.uji.es> */
	{"HP:PhotoSmart 43x (PTP mode)", 0x03f0, 0x7202, 0},
	{"HP:PhotoSmart M307 (PTP mode)", 0x03f0, 0x7302, 0},
	{"HP:PhotoSmart 407 (PTP mode)",  0x03f0, 0x7402, 0},
	{"HP:PhotoSmart M22 (PTP mode)",  0x03f0, 0x7502, 0},
	{"HP:PhotoSmart 717 (PTP mode)",  0x03f0, 0x7602, 0},
	{"HP:PhotoSmart 817 (PTP mode)",  0x03f0, 0x7702, 0},
	{"HP:PhotoSmart 417 (PTP mode)",  0x03f0, 0x7802, 0},
	{"HP:PhotoSmart 517 (PTP mode)",  0x03f0, 0x7902, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1365941&group_id=8874&atid=108874 */
	{"HP:PhotoSmart M415 (PTP mode)", 0x03f0, 0x7a02, 0},
	/* irc contact, YGingras */
	{"HP:PhotoSmart M23 (PTP mode)",  0x03f0, 0x7b02, 0},
	{"HP:PhotoSmart 217 (PTP mode)",  0x03f0, 0x7c02, 0},
	/* irc contact */
	{"HP:PhotoSmart 317 (PTP mode)",  0x03f0, 0x7d02, 0},
	{"HP:PhotoSmart 818 (PTP mode)",  0x03f0, 0x7e02, 0},
	/* Robin <diilbert.atlantis@gmail.com> */
	{"HP:PhotoSmart M425 (PTP mode)", 0x03f0, 0x8002, 0},
	{"HP:PhotoSmart M525 (PTP mode)", 0x03f0, 0x8102, 0},
	{"HP:PhotoSmart M527 (PTP mode)", 0x03f0, 0x8202, 0},
	{"HP:PhotoSmart M725 (PTP mode)", 0x03f0, 0x8402, 0},
	{"HP:PhotoSmart M727 (PTP mode)", 0x03f0, 0x8502, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1584447&group_id=8874&atid=358874 */
	{"HP:PhotoSmart R927 (PTP mode)", 0x03f0, 0x8702, 0},
	/* R967 - Far Jump <far.jmp@gmail.com> */
	{"HP:PhotoSmart R967 (PTP mode)", 0x03f0, 0x8802, 0},
	{"HP:PhotoSmart E327 (PTP mode)", 0x03f0, 0x8b02, 0},
	/* https://sourceforge.net/tracker/?func=detail&atid=358874&aid=1589879&group_id=8874  */
	{"HP:PhotoSmart E427 (PTP mode)", 0x03f0, 0x8c02, 0},
	/* Martin Laberge <mlsoft@videotron.ca> */
	{"HP:PhotoSmart M737 (PTP mode)", 0x03f0, 0x9602, 0},
	/* https://bugs.launchpad.net/bugs/178916 */
	{"HP:PhotoSmart R742 (PTP mode)", 0x03f0, 0x9702, 0},
	/* private email */
	{"HP:PhotoSmart E331 (PTP mode)", 0x03f0, 0x9a02, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1814147&group_id=8874&atid=358874 */
	{"HP:PhotoSmart M547 (PTP mode)", 0x03f0, 0x9b02, 0},

	/* Most Sony PTP cameras use the same product/vendor IDs. */
	{"Sony:PTP",                  0x054c, 0x004e, 0},
	{"Sony:DSC-H1 (PTP mode)",    0x054c, 0x004e, 0},
	{"Sony:DSC-H2 (PTP mode)",    0x054c, 0x004e, 0},
	{"Sony:DSC-H5 (PTP mode)",    0x054c, 0x004e, 0},
	{"Sony:DSC-N2 (PTP mode)",    0x054c, 0x004e, 0},
	{"Sony:DSC-P5 (PTP mode)",    0x054c, 0x004e, 0},
	{"Sony:DSC-P10 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-F707V (PTP mode)", 0x054c, 0x004e, 0},
	{"Sony:DSC-F717 (PTP mode)",  0x054c, 0x004e, 0},
	{"Sony:DSC-F828 (PTP mode)",  0x054c, 0x004e, 0},
	{"Sony:DSC-P30 (PTP mode)",   0x054c, 0x004e, 0},
	/* P32 reported on May 1st by Justin Alexander <justin (at) harshangel.com> */
	{"Sony:DSC-P31 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P32 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P41 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P43 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P50 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P51 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P52 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P71 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P72 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P73 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P92 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P93 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-P100 (PTP mode)",  0x054c, 0x004e, 0},
	{"Sony:DSC-P120 (PTP mode)",  0x054c, 0x004e, 0},
	{"Sony:DSC-P200 (PTP mode)",  0x054c, 0x004e, 0},
	{"Sony:DSC-R1 (PTP mode)",    0x054c, 0x004e, 0},
	{"Sony:DSC-S40 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-S60 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-S75 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-S85 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-T1 (PTP mode)",    0x054c, 0x004e, 0},
	{"Sony:DSC-T3 (PTP mode)",    0x054c, 0x004e, 0},
	{"Sony:DSC-T10 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-U20 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-V1 (PTP mode)",    0x054c, 0x004e, 0},
	{"Sony:DSC-W1 (PTP mode)",    0x054c, 0x004e, 0},
	{"Sony:DSC-W12 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-W35 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:DSC-W55 (PTP mode)",   0x054c, 0x004e, 0},
	{"Sony:MVC-CD300 (PTP mode)", 0x054c, 0x004e, 0},
	{"Sony:MVC-CD500 (PTP mode)", 0x054c, 0x004e, 0},
	{"Sony:DSC-U10 (PTP mode)",   0x054c, 0x004e, 0},
	/* "Riccardo (C10uD)" <c10ud.dev@gmail.com> */
	{"Sony:DSC-S730 (PTP mode)",  0x054c, 0x0296, 0},
	{"Sony:DSC-S780 (PTP mode)",  0x054c, 0x0296, 0},
	/* Fernando Santoro <fernando.lopezjr@gmail.com> */
	{"Sony:DSC-A100 (PTP mode)",  0x054c, 0x02c0, 0},
	/* Sam Tseng <samtz1223@gmail.com> */
	/* this seems not to have a separate control mode id, see https://github.com/gphoto/libgphoto2/issues/288 */
	{"Sony:DSC-A900 (PTP mode)",  0x054c, 0x02e7, PTP_CAP},
	/* new id?! Reported by Ruediger Oertel. */
	{"Sony:DSC-W200 (PTP mode)",  0x054c, 0x02f8, 0},
	/* Martin Vala <vala.martin@gmail.com> */
	{"Sony:SLT-A350 (PTP mode)",   0x054c, 0x0321, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1946931&group_id=8874&atid=308874 */
	{"Sony:DSC-W130 (PTP mode)",  0x054c, 0x0343, 0},
	/* https://sourceforge.net/p/gphoto/support-requests/115/ */
	{"Sony:DSC-HX5V (PTP mode)",  0x054c, 0x0491, 0},
	/* tux droid <gnutuxdroid@gmail.com> */
	{"Sony:SLT-A55 (PTP mode)",   0x054c, 0x04a3, 0},
	/* em33kay@gmail.com */
	{"Sony:NEX5 (PTP mode)",      0x054c, 0x04a5, 0},
	/* http://sourceforge.net/tracker/?func=detail&atid=358874&aid=3515558&group_id=8874 */
	{"Sony:SLT-A35 (PTP mode)",   0x054c, 0x04a7, 0},
	/* t.ludewig@gmail.com */
	{"Sony:DSC-RX100 (PTP mode)", 0x054c, 0x052a, 0},
	/* Stuart Nettleton <snettlet@gmail.com> */
	{"Sony:DSC-RX1 (PTP mode)",   0x054c, 0x052b, 0},
	/* Maptz <m13.maptz@gmail.com> */
	{"Sony:DSC-W510 (PTP mode)",  0x054c, 0x053c, 0},
	/* Rudi */
	{"Sony:DSC-HX100V (PTP mode)",0x054c, 0x0543, 0},
	/* t.ludewig@gmail.com */
	{"Sony:SLT-A65V (PTP mode)",  0x054c, 0x0574, 0},
	/* Irina Iakovleva <irina.bunger@gmail.com> */
	{"Sony:SLT-A77V (PTP mode)",  0x054c, 0x0577, 0},
	/* Josh Rovero <josh.rovero@gmail.com> */
	{"Sony:NEX-5N (PTP mode)",    0x054c, 0x0579, 0},
	/* Jose Velez <jvelez00@gmail.com> */
	{"Sony:NEX-7 (PTP mode)",     0x054c, 0x057d, 0},

	/* email */
	{"Sony:HDR-PJ710V (PTP mode)",0x054c, 0x05f7, 0},
	/* https://sourceforge.net/p/libmtp/bugs/1459/ */
	{"Sony:HDR-PJ260VE (PTP mode)",0x054c, 0x0603, 0},

	/* Jean-Christophe Clavier <jcclavier@free.fr> */
	{"Sony:DSC-HX20V (PTP mode)", 0x054c, 0x061c, 0},
	/* t.ludewig@gmail.com */
	{"Sony:DSC-HX200V (PTP mode)",0x054c, 0x061f, 0},

	/* Mark Watson <watsonmw@gmail.com> */
	{"Sony:SLT-A99V",             0x054c, 0x0641, 0},

	/* https://sourceforge.net/p/gphoto/feature-requests/424/ */
	{"Sony:SLT-A57", 	      0x054c, 0x0669, 0},

	/* Abhishek Anand <ajaxor1@gmail.com> */
	{"Sony:SLT-A37", 	      0x054c, 0x0669, 0},

	/* https://sourceforge.net/p/gphoto/feature-requests/480/ */
	{"Sony:NEX-5R", 	      0x054c, 0x066f, 0},

	/* Mike Breeuwer <info@mikebreeuwer.com> */
	{"Sony:SLT-A99v", 	      0x054c, 0x0675, 0},

	/* Ramon Carlos Garcia Bruna <ramongarciabruna@gmail.com> */
	{"Sony:NEX-6", 	      	      0x054c, 0x0678, 0},

	/* t.ludewig@gmail.com */
	{"Sony:DSC-HX300 (PTP mode)", 0x054c, 0x06ee, 0},

	/* t.ludewig@gmail.com */
	{"Sony:NEX-3N (PTP mode)",    0x054c, 0x072f, 0},

	/* Thorsten Ludewig <t.ludewig@gmail.com> */
	{"Sony:SLT-A58",	      0x054c, 0x0736, 0},
	/* Marcus Meissner */
	{"Sony:SLT-A58 (Control)",    0x054c, 0x0737, PTP_CAP},

	/* Thorsten Ludewig <t.ludewig@gmail.com> */
	{"Sony:DSC-RX100M2",	      0x054c, 0x074b, 0},
	/* Thorsten Ludewig <t.ludewig@gmail.com> */
	{"Sony:Alpha-A3000",	      0x054c, 0x074e, 0},

	/* bertrand.chambon@free.fr */
	{"Sony:Alpha-A68 (MTP)",      0x054c, 0x0779, 0},
	/* https://github.com/gphoto/libgphoto2/issues/70 */
	{"Sony:Alpha-A6300 (MTP)",    0x054c, 0x077a, 0},

	/* gphoto-devel  email report */
	{"Sony:DSC-HX80",	      0x054c, 0x0780, 0},

	/* https://github.com/gphoto/libgphoto2/issues/190 */
	{"Sony:Alpha-A6500",	      0x054c, 0x0784, 0},

	/* bertrand.chambon@free.fr */
	{"Sony:Alpha-A68 (Control)",  0x054c, 0x079b, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/70 */
	{"Sony:Alpha-A6300 (Control)",0x054c, 0x079c, PTP_CAP|PTP_CAP_PREVIEW},

	/* Anja Stock at SUSE */
	{"Sony:DSC-RX10M3 (Control)",  	0x054c, 0x079d, PTP_CAP|PTP_CAP_PREVIEW},

	/* Elijah Parker <mail@timelapseplus.com> */
	{"Sony:Alpha-A99 M2 (Control)", 0x054c, 0x079e, PTP_CAP|PTP_CAP_PREVIEW},

	/* Elijah Parker <mail@timelapseplus.com> */
	{"Sony:DSC-RX100V (Control)", 0x054c, 0x07a3, PTP_CAP},
	/* hanes442@icloud.com */
	{"Sony:DSC-RX100M5 (Control)",0x054c, 0x07a3, PTP_CAP},


	/* Elijah Parker <mail@timelapseplus.com> */
	/* https://github.com/gphoto/libgphoto2/issues/190 */
	{"Sony:Alpha-A6500 (Control)", 0x054c, 0x07a4, PTP_CAP|PTP_CAP_PREVIEW},

	/* Elijah Parker <mail@timelapseplus.com> */
	/* https://sourceforge.net/p/gphoto/support-requests/127/ */
	{"Sony:Alpha-A5000 (Control)", 0x054c, 0x07c6, PTP_CAP},

	/* jackden@gmail.com */
	{"Sony:DSC-RX100M6 (MTP)",  0x054c, 0x0830, 0},

	/* https://sourceforge.net/p/libmtp/support-requests/246/ */
	{"Sony:DSC-HX400V (MTP)",      0x054c, 0x08ac, 0},

	/* https://sourceforge.net/p/libmtp/bugs/1310/ */
	{"Sony:DSC-HX60V (MTP)",      0x054c, 0x08ad, 0},

	/* https://github.com/gphoto/libgphoto2/issues/355 */
	{"Sony:DSC-WX350 (MTP)",      0x054c, 0x08b0, 0},

	/* Sascha Peilicke at SUSE */
	{"Sony:Alpha-A6000 (MTP)",    0x054c, 0x08b7, 0},

	/* https://sourceforge.net/p/gphoto/feature-requests/456/ */
	{"Sony:Alpha-A7S (MTP)",      0x054c, 0x08e2, 0},

	/* David Farrier <farrier@iglou.com> */
	{"Sony:RX100M3 (MTP)",        0x054c, 0x08e3, 0},

	/* via email to gphoto-devel */
	{"Sony:DSC-WX220 (MTP)",      0x054c, 0x08d7, 0},

	/* Markus Oertel */
	{"Sony:Alpha-A5100 (MTP)",    0x054c, 0x08e7, 0},

	/* Andre Crone, andre@elysia.nl */
	{"Sony:Alpha-A7 (Control)",   0x054c, 0x094c, PTP_CAP},

	/* https://sourceforge.net/p/gphoto/feature-requests/442/ */
	/* no preview: https://github.com/gphoto/gphoto2/issues/106#issuecomment-381424159 */
	{"Sony:Alpha-A7r (Control)",  0x054c, 0x094d, PTP_CAP},

	/* preview was confirmed not to work. */
	{"Sony:Alpha-A6000 (Control)",  0x054c, 0x094e, PTP_CAP},

	/* Nick Clarke <nick.clarke@gmail.com> */
	{"Sony:Alpha-A77 M2 (Control)", 0x054c, 0x0953, PTP_CAP|PTP_CAP_PREVIEW},

	/* http://sourceforge.net/p/gphoto/feature-requests/456/ */
	{"Sony:Alpha-A7S (Control)",    0x054c, 0x0954, PTP_CAP|PTP_CAP_PREVIEW},

	/* Markus Oertel */
	/* Preview confirmed by Adrian Schroeter, preview might need the firmware getting updated */
	{"Sony:Alpha-A5100 (Control)",  0x054c, 0x0957, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/343  */
	{"Sony:Alpha-A7III (Control)",  0x054c, 0x096f, PTP_CAP|PTP_CAP_PREVIEW},

	/* Adrian Schroeter */
	{"Sony:ILCE-7R M2 (MTP)",		0x054c, 0x09e7, 0},

	/* https://sourceforge.net/p/gphoto/feature-requests/472/ */
	{"Sony:DSC-HX90V (MTP)",		0x054c, 0x09e8, 0},

	/* titan232@gmail.com */
	{"Sony:ILCE-7M2 (Control)",     	0x054c, 0x0a6a, PTP_CAP|PTP_CAP_PREVIEW},

	/* Andre Crone, andre@elysia.nl */
	{"Sony:Alpha-A7r II (Control)",		0x054c, 0x0a6b, PTP_CAP|PTP_CAP_PREVIEW},

	/* Andre Crone <andre@elysia.nl> */
	{"Sony:DSC-RX100M4",			0x054c, 0x0a6d, PTP_CAP|PTP_CAP_PREVIEW},

	/* via email to gphoto-devel */
	{"Sony:Alpha-RX1R II (Control)",	0x054c,0x0a70, PTP_CAP|PTP_CAP_PREVIEW},

	/* Andre Crone <andre@elysia.nl>, adjusted */
	{"Sony:Alpha-A7S II (Control)",		0x054c,0x0a71, PTP_CAP|PTP_CAP_PREVIEW},

	/* brandonlampert@gmail.com */
	{"Sony:DSC-QX30U",			0x054c,0x0a77, PTP_CAP_PREVIEW},

	/* Demo7up <demo7up@gmail.com> */
	{"Sony:UMC-R10C",			0x054c,0x0a79, 0},

	{"Sony:DSC-RX0 (MTP)", 			0x054c, 0x0bfd, 0},

	/* https://github.com/gphoto/libgphoto2/issues/230 */
	{"Sony:Alpha-A7R III (MTP mode)",	0x054c,0x0c00, 0},

	/* https://github.com/gphoto/libgphoto2/issues/343 */
	{"Sony:Alpha-A7 III (MTP mode)",	0x054c,0x0c03, 0},

	/* andreas@harth.org */
	{"Sony:ZV-1", 				0x054c,0x0c1b, 0},

	/* Elijah Parker, mail@timelapseplus.com */
	{"Sony:Alpha-A9 (Control)",     	0x054c, 0x0c2a, PTP_CAP|PTP_CAP_PREVIEW},

	/* Richard Brown at SUSE */
	{"Sony:Alpha-RX10M4 (Control)", 	0x054c,0x0c2f, PTP_CAP|PTP_CAP_PREVIEW},

	{"Sony:DSC-RX0 (PC Control)",		0x054c, 0x0c32, PTP_CAP|PTP_CAP_PREVIEW},

	/* Elijah Parker, mail@timelapseplus.com */
	/* https://github.com/gphoto/libgphoto2/issues/230 */
	{"Sony:Alpha-A7r III (PC Control)",	0x054c, 0x0c33, PTP_CAP|PTP_CAP_PREVIEW}, /* FIXME: crosscheck */
	{"Sony:Alpha-A7 III (PC Control)",	0x054c, 0x0c34, PTP_CAP|PTP_CAP_PREVIEW}, /* FIXME: crosscheck */

	/* jackden@gmail.com */
	{"Sony:DSC-RX100M6 (PC Control)",  	0x054c, 0x0c38, PTP_CAP|PTP_CAP_PREVIEW},

	/* andreas@harth.org */
	{"Sony:ZV-1 (PC Control)",		0x054c, 0x0c44, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/419 */
	{"Sony:DSC RX0 II (PC Control)",	0x054c, 0x0ca6, PTP_CAP|PTP_CAP_PREVIEW},
	/* orbital sailor <gamerdude1080@hotmail.com> */
	{"Sony:ILCE-6400 (PC Control)",		0x054c, 0x0caa, PTP_CAP|PTP_CAP_PREVIEW},
	/* Elias Asikainen <elias.asikainen@sulzerschmid.ch> */
	{"Sony:DSC-RX100M7 (PC Control)",	0x054c, 0x0cae, PTP_CAP|PTP_CAP_PREVIEW},
	/* Mikael Ståldal <mikael@staldal.nu> */
	{"Sony:DSC-RX100M5A (MTP)",		0x054c, 0x0cb1, 0},
	{"Sony:DSC-RX100M5A (PC Control)",	0x054c, 0x0cb2, PTP_CAP|PTP_CAP_PREVIEW},

	/* Elijah Parker, mail@timelapseplus.com */
	{"Sony:DSC-A7r IV (Control)",		0x054c, 0x0ccc, PTP_CAP|PTP_CAP_PREVIEW},

	/* Ingvar Stepanyan <rreverser@google.com> */
	{"Sony:Alpha-A6600 (MTP)",	0x054c, 0x0d0f, 0},
	{"Sony:Alpha-A6600 (PC Control)",	0x054c, 0x0d10, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/944 */
	{"Sony:Alpha-A6100 (MTP)",		0x054c, 0x0d13, 0},
	/* https://github.com/gphoto/libgphoto2/issues/943 */
	{"Sony:Alpha-A6100 (PC Control)",	0x054c, 0x0d14, PTP_CAP|PTP_CAP_PREVIEW},

	/* email report */
	{"Sony:DSC-A7S III (MTP)",		0x054c, 0x0d17, 0},
	/* Elijah Parker, mail@timelapseplus.com */
	{"Sony:DSC-A7S III (Control)",		0x054c, 0x0d18, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/892 */
	{"Sony:ILCE-1 (Control)",		0x054c, 0x0d1c, PTP_CAP|PTP_CAP_PREVIEW},

	/* via email */
	{"Sony:ILCE-7C (Control)",		0x054c, 0x0d2b, PTP_CAP|PTP_CAP_PREVIEW},

	/* via email */
	{"Sony:ZV-E10 (Control)",		0x054c, 0x0d97, PTP_CAP|PTP_CAP_PREVIEW},

	/* Thomas Schaad, napstertom@gmail.com */
	{"Sony:ILCE-7RM3A (PC Control)",	0x054c, 0x0d9b, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/749 */
	{"Sony:ILCE-7RM4A (PC Control)",	0x054c, 0x0d9f, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/896 */
	{"Sony:ILME-FX3 (PC Control)",		0x054c, 0x0da3, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/pull/782 */
	{"Sony:Alpha-A7 IV (MTP mode)",		0x054c, 0x0da6, 0},
	{"Sony:Alpha-A7 IV (PC Control)",	0x054c, 0x0da7, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/gphoto2/issues/596 */
	{"Sony:ZV-E10 (MTP mode)",		0x054c, 0x0de3, 0},

	/* The A7-RV */
	{"Sony:ILCE-7RM5 (PC Control)",		0x054c, 0x0e0c, PTP_CAP|PTP_CAP_PREVIEW},

	/* via email */
	{"Sony:A6700 (PC Control)",		0x054c, 0x0e78, PTP_CAP|PTP_CAP_PREVIEW},

	/* Mark Watson <watsonmw@gmail.com> */
	{"Sony:ILCE-9M3 (Control)",		0x054c, 0x0e80, PTP_CAP|PTP_CAP_PREVIEW},

	/* Mark Watson <watsonmw@gmail.com> */
	{"Sony:ILX-LR1 (PC Control)",		0x054c, 0x0e90, PTP_CAP|PTP_CAP_PREVIEW},

	{"Sony:ZV-E10M2 (MTP mode)",		0x054c, 0x0ee7, 0},

	/* Mark Watson <watsonmw@gmail.com> */
	{"Sony:ILCE-1M2 (PC Control)",		0x054c, 0x0eed, PTP_CAP|PTP_CAP_PREVIEW},

	/* Nikon Coolpix 2500: M. Meissner, 05 Oct 2003 */
	{"Nikon:Coolpix 2500 (PTP mode)", 0x04b0, 0x0109, 0},
	/* Nikon Coolpix 5700: A. Tanenbaum, 29 Oct 2002 */
	/* no capture complete: https://sourceforge.net/tracker/index.php?func=detail&aid=3018517&group_id=8874&atid=108874 */
	{"Nikon:Coolpix 5700 (PTP mode)", 0x04b0, 0x010d, PTP_CAP|PTP_NO_CAPTURE_COMPLETE},
	/* Nikon Coolpix 4500: T. Kaproncai, 22 Aug 2003 */
	{"Nikon:Coolpix 4500 (PTP mode)", 0x04b0, 0x010b, 0},
	/* Nikon Coolpix 4300: Marco Rodriguez, 10 dic 2002 */
	{"Nikon:Coolpix 4300 (PTP mode)", 0x04b0, 0x010f, 0},
	/* Nikon Coolpix 3500: M. Meissner, 07 May 2003 */
	{"Nikon:Coolpix 3500 (PTP mode)", 0x04b0, 0x0111, 0},
	/* Nikon Coolpix 885: S. Anderson, 19 nov 2002 */
	{"Nikon:Coolpix 885 (PTP mode)",  0x04b0, 0x0112, 0},
	/* Nikon Coolpix 5000, Firmware v1.7 or later */
	{"Nikon:Coolpix 5000 (PTP mode)", 0x04b0, 0x0113, PTP_CAP|PTP_NO_CAPTURE_COMPLETE},
	/* Nikon Coolpix 3100 */
	{"Nikon:Coolpix 3100 (PTP mode)", 0x04b0, 0x0115, 0},
	/* Nikon Coolpix 2100 */
	{"Nikon:Coolpix 2100 (PTP mode)", 0x04b0, 0x0117, 0},
	/* Nikon Coolpix 5400: T. Kaproncai, 25 Jul 2003 */
	{"Nikon:Coolpix 5400 (PTP mode)", 0x04b0, 0x0119, PTP_CAP|PTP_NO_CAPTURE_COMPLETE},
	/* Nikon Coolpix 3700: T. Ehlers, 18 Jan 2004 */
	{"Nikon:Coolpix 3700 (PTP mode)", 0x04b0, 0x011d, PTP_CAP|PTP_NO_CAPTURE_COMPLETE},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2110825&group_id=8874&atid=108874 */
	{"Nikon:Coolpix 8700 (PTP mode)", 0x04b0, 0x011f, 0},
	/* Nikon Coolpix 3200 */
	{"Nikon:Coolpix 3200 (PTP mode)", 0x04b0, 0x0121, 0},
	/* Nikon Coolpix 2200 */
	{"Nikon:Coolpix 2200 (PTP mode)", 0x04b0, 0x0122, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	/* Jonathan Marten <jonathanmarten@users.sf.net>
	 * https://sourceforge.net/p/gphoto/bugs/968/ */
	{"Nikon:Coolpix 2200v1.1 (PTP mode)", 0x04b0, 0x0123, PTP_CAP|PTP_NO_CAPTURE_COMPLETE},

	/* Harry Reisenleiter <harrylr@earthlink.net> */
	{"Nikon:Coolpix 8800 (PTP mode)", 0x04b0, 0x0127, PTP_CAP},
	/* Nikon Coolpix 4800 */
	{"Nikon:Coolpix 4800 (PTP mode)", 0x04b0, 0x0129, 0},
	/* Nikon Coolpix SQ: M. Holzbauer, 07 Jul 2003 */
	/* and https://github.com/gphoto/libgphoto2/issues/29 */
	{"Nikon:Coolpix 4100 (PTP mode)", 0x04b0, 0x012d, PTP_CAP|PTP_NO_CAPTURE_COMPLETE},
	/* Nikon Coolpix 5600: Andy Shevchenko, 11 Aug 2005 */
	{"Nikon:Coolpix 5600 (PTP mode)", 0x04b0, 0x012e, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* 4600: Martin Klaffenboeck <martin.klaffenboeck@gmx.at> */
	{"Nikon:Coolpix 4600 (PTP mode)", 0x04b0, 0x0130, 0},
	/* 4600: Roberto Costa <roberto.costa@ensta.org>, 22 Oct 2006 */
	{"Nikon:Coolpix 4600a (PTP mode)", 0x04b0, 0x0131,PTP_CAP|PTP_NO_CAPTURE_COMPLETE},
	{"Nikon:Coolpix 5900 (PTP mode)", 0x04b0, 0x0135, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1846012&group_id=8874&atid=358874 */
	{"Nikon:Coolpix 7900 (PTP mode)", 0x04b0, 0x0137, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* Egil Kvaleberg: USB says "NIKON DSC E7600-PTP" */
	{"Nikon:Coolpix 7600 (PTP mode)", 0x04b0, 0x0139, PTP_CAP},

	{"Nikon:Coolpix P1 (PTP mode)",   0x04b0, 0x0140, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* Marcus Meissner */
	{"Nikon:Coolpix P2 (PTP mode)",   0x04b0, 0x0142, PTP_CAP|PTP_NO_CAPTURE_COMPLETE},
	/* Richard SCHNEIDER <Richard.SCHNEIDER@tilak.at> */
	{"Nikon:Coolpix S4 (PTP mode)",   0x04b0, 0x0144, 0},
	/* Lowe, John Michael <jomlowe@iupui.edu> */
	{"Nikon:Coolpix S2 (PTP mode)",   0x04b0, 0x014e, 0},
	{"Nikon:Coolpix S6 (PTP mode)",   0x04b0, 0x014e, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=3114250&group_id=8874&atid=358874 */
	{"Nikon:Coolpix S7c (PTP mode)",  0x04b0, 0x0157, 0},
	/* Ole Aamot <ole@gnome.org> */
	{"Nikon:Coolpix P5000 (PTP mode)",0x04b0, 0x015b, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* Peter Pregler <Peter_Pregler@email.com> */
	{"Nikon:Coolpix S500 (PTP mode)", 0x04b0, 0x015d, 0},
	{"Nikon:Coolpix L12 (PTP mode)",  0x04b0, 0x015f, PTP_CAP},
	/* Marius Groeger <marius.groeger@web.de> */
	{"Nikon:Coolpix S200 (PTP mode)", 0x04b0, 0x0161, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* Submitted on IRC by kallepersson */
	{"Nikon:Coolpix P5100 (PTP mode)", 0x04b0, 0x0163, 0},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2589245&group_id=8874&atid=108874 */
	{"Nikon:Coolpix P50 (PTP mode)",  0x04b0, 0x0169, 0},
	/* Clodoaldo <clodoaldo.pinto.neto@gmail.com> via
	 * https://bugs.kde.org/show_bug.cgi?id=315268 */
	{"Nikon:Coolpix P80 (PTP mode)",  0x04b0, 0x016b, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	/* TJ <wxtofly@gmail.com> */
	{"Nikon:Coolpix P80 v1.1 (PTP mode)",  0x04b0, 0x016c, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	/* http://sourceforge.net/tracker/index.php?func=detail&aid=2951663&group_id=8874&atid=358874 */
	{"Nikon:Coolpix P6000 (PTP mode)",0x04b0, 0x016f, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/*   http://bugs.debian.org/520752 */
	{"Nikon:Coolpix S60 (PTP mode)",  0x04b0, 0x0171, 0},
	/* Mike Strickland <livinwell@georgianatives.net> */
	{"Nikon:Coolpix P90 (PTP mode)",  0x04b0, 0x0173, 0},
	/* https://github.com/gphoto/gphoto2/issues/214 */
	{"Nikon:Coolpix L100 (PTP mode)", 0x04b0, 0x0174, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* Christoph Muehlmann <c.muehlmann@nagnag.de> */
	{"Nikon:Coolpix S220 (PTP mode)", 0x04b0, 0x0177, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* */
	{"Nikon:Coolpix S225 (PTP mode)", 0x04b0, 0x0178, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	/* Ryan Nestor <ryan@monadnock.org> */
	{"Nikon:Coolpix P100 (PTP mode)", 0x04b0, 0x017d, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* Štěpán Němec <stepnem@gmail.com> */
	{"Nikon:Coolpix P7000 (PTP mode)",0x04b0, 0x017f, PTP_CAP|PTP_NO_CAPTURE_COMPLETE},

	/* http://sourceforge.net/tracker/index.php?func=detail&aid=3019787&group_id=8874&atid=358874 */
	/* probably no need for nikon_broken_Cap as it worked without this flag for the user */
	{"Nikon:Coolpix L110 (PTP mode)", 0x04b0, 0x017e, PTP_CAP},

	/* miguel@rozsas.eng.br */
	{"Nikon:Coolpix P500 (PTP mode)", 0x04b0, 0x0184, PTP_CAP},
	/* Graeme Wyatt <graeme.wyatt@nookawarra.com> */
	{"Nikon:Coolpix L120 (PTP mode)", 0x04b0, 0x0185, PTP_CAP},
	/* Kévin Ottens <ervin@ipsquad.net> */
	{"Nikon:Coolpix S9100 (PTP mode)",0x04b0, 0x0186, PTP_CAP},

	/* johnnolan@comcast.net */
	{"Nikon:Coolpix AW100 (PTP mode)",0x04b0, 0x0188, PTP_CAP},

	/* Dale Pontius <DEPontius@edgehp.net> */
	{"Nikon:Coolpix P7100 (PTP mode)",0x04b0, 0x018b, PTP_CAP},

	/* "Dr. Ing. Dieter Jurzitza" <dieter.jurzitza@t-online.de> */
	{"Nikon:Coolpix 9400  (PTP mode)",0x04b0, 0x0191, PTP_CAP},

	/* t.ludewig@gmail.com */
	{"Nikon:Coolpix L820  (PTP mode)",0x04b0, 0x0192, PTP_CAP},
	/* https://sourceforge.net/p/gphoto/feature-requests/429/ */
	{"Nikon:Coolpix S9500 (PTP mode)",0x04b0, 0x0193, PTP_CAP},

	/* LeChuck <ofernandez84@gmail.com> */
	{"Nikon:Coolpix AW110 (PTP mode)",0x04b0, 0x0194, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	/* https://github.com/gphoto/libgphoto2/issues/116 */
	{"Nikon:Coolpix AW130 (PTP mode)",0x04b0, 0x0198, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	/* https://github.com/gphoto/libgphoto2/issues/150 */
	{"Nikon:Coolpix P900 (PTP mode)", 0x04b0, 0x019c, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	/* https://github.com/gphoto/libgphoto2/issues/141 */
	{"Nikon:Coolpix A900 (PTP mode)", 0x04b0, 0x019e, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	/* https://github.com/gphoto/libgphoto2/issues/138 */
	{"Nikon:KeyMission 360 (PTP mode)",0x04b0, 0x019f, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	{"Nikon:Coolpix SQ (PTP mode)",   0x04b0, 0x0202, 0},
	/* lars marowski bree, 16.8.2004 */
	{"Nikon:Coolpix 4200 (PTP mode)", 0x04b0, 0x0204, 0},
	/* Nikon Coolpix 5200: Andy Shevchenko, 18 Jul 2005 */
	{"Nikon:Coolpix 5200 (PTP mode)", 0x04b0, 0x0206, 0},
	/* https://launchpad.net/bugs/63473 */
	{"Nikon:Coolpix L1 (PTP mode)",   0x04b0, 0x0208, 0},
	{"Nikon:Coolpix P4 (PTP mode)",   0x04b0, 0x020c, PTP_CAP},
	/* Bo Masser <bo@massers.se> */
	{"Nikon:Coolpix S620 (PTP mode)", 0x04b0, 0x021c, 0},
	{"Nikon:Coolpix S6000 (PTP mode)",0x04b0, 0x021e, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=3135935&group_id=8874&atid=358874 */
	{"Nikon:Coolpix S8000 (PTP mode)",0x04b0, 0x021f, 0},
	/* Aleksej Serdjukov <deletesoftware@yandex.ru> */
	{"Nikon:Coolpix S5100 (PTP mode)",0x04b0, 0x0220, 0},
	/* wlady.cs@gmail.com */
	{"Nikon:Coolpix P300 (PTP mode)", 0x04b0, 0x0221, 0},
	/* t.ludewig@gmail.com */
	{"Nikon:Coolpix S8200",           0x04b0, 0x0222, 0},
	{"Nikon:Coolpix P510 (PTP mode)", 0x04b0, 0x0223, 0},
	/* Bernhard Schiffner <bernhard@schiffner-limbach.de> */
	{"Nikon:Coolpix P7700 (PTP mode)",0x04b0, 0x0225, 0},

	/* t.ludewig@gmail.com */
	/* N CP A seems capture capable, but does not list vendor commands */
	/* Reports 0x400d aka CaptureComplete event ... but has no
	 * vendor commands? yeah right ... */
	/* It might be similar to the 1? lets try ... Marcus 20140706 */
	{"Nikon:Coolpix A (PTP mode)",	  0x04b0, 0x0226, PTP_CAP|PTP_NIKON_1}, /* PTP_CAP */

	/* Jonas Stein <news@jonasstein.de> */
	{"Nikon:Coolpix P330 (PTP mode)", 0x04b0, 0x0227, PTP_CAP},

	/* Malcolm Lee <mallee@mallee45.ukfsn.org> */
	{"Nikon:Coolpix P7800 (PTP mode)", 0x04b0, 0x0229, 0},

	/* t.ludewig@gmail.com */
	/* Also reports 0x400d aka CaptureComplete event ... but has no
	 * vendor commands? yeah right... */
	{"Nikon:Coolpix P520 (PTP mode)", 0x04b0, 0x0228, 0}, /* PTP_CAP */

	/* checamon <checamon@gmail.com> */
	{"Nikon:Coolpix B700 (PTP mode)", 0x04b0, 0x0231, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/477 */
	{"Nikon:Coolpix P1000 (PTP mode)",0x04b0, 0x0232, PTP_CAP/*|PTP_CAP_PREVIEW*/},

	/* https://github.com/gphoto/libgphoto2/issues/1201 */
	{"Nikon:Coolpix P1100 (PTP mode)",0x04b0, 0x0234, PTP_CAP/*|PTP_CAP_PREVIEW*/},

	/* Nikon Coolpix 2000 */
	{"Nikon:Coolpix 2000 (PTP mode)", 0x04b0, 0x0302, 0},
	/* From IRC reporter. */
	{"Nikon:Coolpix L4 (PTP mode)",   0x04b0, 0x0305, 0},
	/* from Magnus Larsson */
	{"Nikon:Coolpix L11 (PTP mode)",  0x04b0, 0x0309, 0},
	/* From IRC reporter. */
	{"Nikon:Coolpix L10 (PTP mode)",  0x04b0, 0x030b, 0},
	/* Philippe ENTZMANN <philippe@phec.net> */
	{"Nikon:Coolpix P60 (PTP mode)",  0x04b0, 0x0311, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* Stas Timokhin <st@ngs.ru> */
	{"Nikon:Coolpix L16 (PTP mode)",  0x04b0, 0x0315, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2977303&group_id=8874&atid=358874 */
	{"Nikon:Coolpix L20 (PTP mode)",  0x04b0, 0x0317, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2947644&group_id=8874&atid=108874 */
	{"Nikon:Coolpix L19 (PTP mode)",  0x04b0, 0x0318, PTP_CAP|PTP_NIKON_BROKEN_CAP},
	/* IRC reporter */
	{"Nikon:Coolpix S3000 (PTP mode)",0x04b0, 0x031b, PTP_CAP},
	/* christian.moll@tudor.lu */
	{"Nikon:Coolpix S3100 (PTP mode)",0x04b0, 0x0320, PTP_CAP},
	/* Teemu rytilahti of KDE */
	{"Nikon:Coolpix S2500 (PTP mode)",0x04b0, 0x0321, PTP_CAP},
	/* Fabio <ctrlaltca@gmail.com> */
	{"Nikon:Coolpix L23 (PTP mode)",  0x04b0, 0x0324, PTP_CAP},
	/* Novell bugzilla 852551 */
	{"Nikon:Coolpix S4300 (PTP mode)",0x04b0, 0x0329, PTP_CAP/*?*/},
	/* "M.-A. DARCHE" <ma.darche@cynode.org> . gets capturecomplete events nicely */
	{"Nikon:Coolpix S3300 (PTP mode)",0x04b0, 0x032a, PTP_CAP},
	/* Mdasoh Kyaeppd at IRC */
	{"Nikon:Coolpix S6300 (PTP mode)",0x04b0, 0x032c, PTP_CAP},
	/* sakax <sakamotox@gmail.com> */
	{"Nikon:Coolpix S2600 (PTP mode)",0x04b0, 0x032d, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	/* dougvj@gmail.com */
	{"Nikon:Coolpix L810  (PTP mode)",0x04b0, 0x032f, PTP_CAP|PTP_NIKON_BROKEN_CAP},

	/* Borja Latorre <borja.latorre@csic.es> */
	{"Nikon:Coolpix S3200",		  0x04b0, 0x0334, PTP_CAP},


	/* t.ludewig@gmail.com */
	{"Nikon:Coolpix S01",  		  0x04b0, 0x0337, PTP_CAP},

	/* via email */
	{"Nikon:Coolpix S3500",		  0x04b0, 0x033b, PTP_CAP},

	/* https://sourceforge.net/p/gphoto/bugs/971/ */
	{"Nikon:Coolpix S2700", 	  0x04b0, 0x033f, PTP_CAP},

	/* Jeremy Harkcom <jeremy@harkcom.co.uk> */
	{"Nikon:Coolpix L27",		  0x04b0, 0x0343, PTP_CAP},

	/* t.ludewig@gmail.com */
	{"Nikon:Coolpix S02",  		  0x04b0, 0x0346, PTP_CAP},

	/* t.ludewig@gmail.com */
	/* seems not to report events? but has full liveview caps_ */
	{"Nikon:Coolpix S9700", 	  0x04b0, 0x034b, PTP_CAP|PTP_CAP_PREVIEW|PTP_NIKON_BROKEN_CAP},

	/* David Shawcross <david@sitevisuals.com> */
	{"Nikon:Coolpix S6800", 	  0x04b0, 0x0350, PTP_CAP},

	/* Tomasz Lis <mefistotelis@gmail.com> */
	{"Nikon:Coolpix S3600", 	  0x04b0, 0x0353, PTP_CAP},

	/* Laurence Praties <laurence.praties@i-abra.com> */
	{"Nikon:Coolpix L840",		  0x04b0, 0x035a, PTP_CAP|PTP_NO_CAPTURE_COMPLETE},

	/* David Shawcross <david@sitevisuals.com> */
	{"Nikon:Coolpix S3700", 	  0x04b0, 0x035c, PTP_CAP},

	/* David Shawcross <david@sitevisuals.com> */
	{"Nikon:Coolpix S2900", 	  0x04b0, 0x035e, PTP_CAP},

	/* https://sourceforge.net/p/libmtp/bugs/1743/ */
	{"Nikon:Coolpix L340", 	  	  0x04b0, 0x0361, PTP_CAP},

	/* via email to gphoto-devel */
	{"Nikon:Coolpix B500", 	  	  0x04b0, 0x0362, PTP_CAP},

	/* Krystal Puga <krystalvp@gmail.com> */
	{"Nikon:KeyMission 170", 	  0x04b0, 0x0364, PTP_CAP},
	/* https://github.com/gphoto/libgphoto2/issues/780 */
	{"Nikon:P950", 	  		  0x04b0, 0x036d, PTP_CAP|PTP_CAP_PREVIEW|PTP_NIKON_BROKEN_CAP},

	/* Nikon D100 has a PTP mode: westin 2002.10.16 */
	{"Nikon:DSC D100 (PTP mode)",     0x04b0, 0x0402, 0},
	/* D2H SLR in PTP mode from Steve Drew <stevedrew@gmail.com> */
	{"Nikon:D2H SLR (PTP mode)",      0x04b0, 0x0404, 0},
	{"Nikon:DSC D70 (PTP mode)",      0x04b0, 0x0406, PTP_CAP},
	/* Justin Case <justin_case@gmx.net> */
	{"Nikon:D2X SLR (PTP mode)",      0x04b0, 0x0408, PTP_CAP},
	/* Niclas Gustafsson (nulleman @ sf) */
	{"Nikon:D50 (PTP mode)",          0x04b0, 0x040a, PTP_CAP}, /* no hidden props */
	/* Didier Gasser-Morlay <didiergm@gmail.com> */
	{"Nikon:D2Hs (PTP mode)",	  0x04b0, 0x040c, PTP_CAP},
	{"Nikon:DSC D70s (PTP mode)",     0x04b0, 0x040e, PTP_CAP},
	/* Jana Jaeger <jjaeger.suse.de> */
	{"Nikon:DSC D200 (PTP mode)",     0x04b0, 0x0410, PTP_CAP},
	/* Christian Deckelmann @ SUSE */
	{"Nikon:DSC D80 (PTP mode)",      0x04b0, 0x0412, PTP_CAP},
	/* Huy Hoang <hoang027@umn.edu> */
	{"Nikon:DSC D40 (PTP mode)",      0x04b0, 0x0414, PTP_CAP},
	/* Mark de Ruijter <mark@ridersoft.net> */
	{"Nikon:DSC D2Xs (PTP mode)",     0x04b0, 0x0416, PTP_CAP},
	/* Luca Gervasi <luca.gervasi@gmail.com> */
	{"Nikon:DSC D40x (PTP mode)",     0x04b0, 0x0418, PTP_CAP},
	/* Andreas Jaeger <aj@suse.de>.
	 * Marcus: MTP Proplist does not return objectsizes ... useless. */
	{"Nikon:DSC D300 (PTP mode)",	  0x04b0, 0x041a, PTP_CAP},
	/* Pat Shanahan, http://sourceforge.net/tracker/index.php?func=detail&aid=1924511&group_id=8874&atid=358874 */
	{"Nikon:D3 (PTP mode)",		  0x04b0, 0x041c, PTP_CAP},
	/* irc reporter Benjamin Schindler */
	{"Nikon:DSC D60 (PTP mode)",	  0x04b0, 0x041e, PTP_CAP},

	/* pbj304 pbj@ecs.soton.ac.uk */
	{"Nikon:DSC D3x (PTP mode)",	  0x04b0, 0x0420, PTP_CAP|PTP_CAP_PREVIEW},

	/* Will Stephenson at SUSE and wstephenson@flickr */
	{"Nikon:DSC D90 (PTP mode)",	  0x04b0, 0x0421, PTP_CAP|PTP_CAP_PREVIEW},
	/* Borrowed D700 by deckel / marcus at SUSE */
	{"Nikon:DSC D700 (PTP mode)",	  0x04b0, 0x0422, PTP_CAP|PTP_CAP_PREVIEW},
	/* Stephan Barth at SUSE */
	{"Nikon:DSC D5000 (PTP mode)",    0x04b0, 0x0423, PTP_CAP|PTP_CAP_PREVIEW},
	/* IRC reporter */
	{"Nikon:DSC D3000 (PTP mode)",    0x04b0, 0x0424, PTP_CAP},
	/* Andreas Dielacher <andreas.dielacher@gmail.com> */
	{"Nikon:DSC D300s (PTP mode)",    0x04b0, 0x0425, PTP_CAP|PTP_CAP_PREVIEW},
	/* Matthias Blaicher <blaicher@googlemail.com> */
	{"Nikon:DSC D3s (PTP mode)",      0x04b0, 0x0426, PTP_CAP|PTP_CAP_PREVIEW},
	/* SWPLinux IRC reporter... does not have liveview -lowend model. */
	{"Nikon:DSC D3100 (PTP mode)",	  0x04b0, 0x0427, PTP_CAP},
	/* http://sourceforge.net/tracker/?func=detail&atid=358874&aid=3140014&group_id=8874 */
	{"Nikon:DSC D7000 (PTP mode)",    0x04b0, 0x0428, PTP_CAP|PTP_CAP_PREVIEW},

	/* IRC Reporter popolon */
	{"Nikon:DSC D5100 (PTP mode)",    0x04b0, 0x0429, PTP_CAP|PTP_CAP_PREVIEW},

	/* "François G." <francois@webcampak.com> */
	{"Nikon:DSC D800",	          0x04b0, 0x042a, PTP_CAP|PTP_CAP_PREVIEW},

	/* Christian Deckelmann of Xerox */
	{"Nikon:DSC D4",	          0x04b0, 0x042b, PTP_CAP|PTP_CAP_PREVIEW},

	/* Lihuijun <lihuiplus@hotmail.com> */
	{"Nikon:DSC D3200",	          0x04b0, 0x042c, PTP_CAP|PTP_CAP_PREVIEW},

	/* t.ludewig@gmail.com */
	{"Nikon:DSC D600",	          0x04b0, 0x042d, PTP_CAP|PTP_CAP_PREVIEW},
	/* Roderick Stewart <roderick.stewart@gmail.com> */
	{"Nikon:DSC D800E",               0x04b0, 0x042e, PTP_CAP|PTP_CAP_PREVIEW},
	/* Simeon Pilgrim <simeon.pilgrim@gmail.com> */
	{"Nikon:DSC D5200",               0x04b0, 0x042f, PTP_CAP|PTP_CAP_PREVIEW},

	/* t.ludewig@gmail.com */
	{"Nikon:DSC D7100",               0x04b0, 0x0430, PTP_CAP|PTP_CAP_PREVIEW},

	/* Kirill Bogdanenk <kirill.bogdanenko@gmail.com> via kde bug 336523 */
	{"Nikon:DSC D5300",               0x04b0, 0x0431, PTP_CAP|PTP_CAP_PREVIEW},

	/* Andre Crone <andre@elysia.nl> */
	{"Nikon:DSC Df",                  0x04b0, 0x0432, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://sourceforge.net/p/gphoto/feature-requests/449/ */
	{"Nikon:DSC D3300",               0x04b0, 0x0433, PTP_CAP|PTP_CAP_PREVIEW},

	/* Andre Crone <andre@elysia.nl> */
	{"Nikon:DSC D610",                0x04b0, 0x0434, PTP_CAP|PTP_CAP_PREVIEW},

	/* Andre Crone <andre@elysia.nl> */
	{"Nikon:DSC D4s",		  0x04b0, 0x0435, PTP_CAP|PTP_CAP_PREVIEW},

	/* Jeremie FROLI <jfroli@webmail.alten.fr> */
	{"Nikon:DSC D810",                0x04b0, 0x0436, PTP_CAP|PTP_CAP_PREVIEW},

	/*Jürgen Blumenschein <blumenschein@huntington-info.eu> */
	{"Nikon:DSC D750",                0x04b0, 0x0437, PTP_CAP|PTP_CAP_PREVIEW},

	/* Jeffrey Wilson <colgs3b@gmail.com> */
	{"Nikon:DSC D5500",		  0x04b0, 0x0438, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/83 */
	{"Nikon:DSC D7200",		  0x04b0, 0x0439, PTP_CAP|PTP_CAP_PREVIEW},

	/* Laurent Zylberman <l.zylberman@graphix-images.com> */
	{"Nikon:DSC D5",		  0x04b0, 0x043a, PTP_CAP|PTP_CAP_PREVIEW},

	/* Andre Crone <andre@elysia.nl> */
	{"Nikon:DSC D810A",               0x04b0, 0x043b, PTP_CAP|PTP_CAP_PREVIEW},

	/* bob@360degreeviews.com */
	{"Nikon:DSC D500",                0x04b0, 0x043c, PTP_CAP|PTP_CAP_PREVIEW},

	/* Chris P <cpeace@gmail.com> */
	{"Nikon:DSC D3400",               0x04b0, 0x043d, PTP_CAP|PTP_CAP_PREVIEW},

	/* Phil Stephenson <filstephenson@gmail.com> */
	{"Nikon:DSC D5600",               0x04b0, 0x043f, PTP_CAP|PTP_CAP_PREVIEW},

	/* Satoshi Kubota */
	{"Nikon:DSC D7500",               0x04b0, 0x0440, PTP_CAP|PTP_CAP_PREVIEW},

	/* Andre Crone <visuals@elysia.nl> */
	{"Nikon:DSC D850",                0x04b0, 0x0441, PTP_CAP|PTP_CAP_PREVIEW},

	/* Horshack ?? <horshack@live.com> */
	{"Nikon:Z7",                	  0x04b0, 0x0442, PTP_CAP|PTP_CAP_PREVIEW},

	/* Marcus Meissner */
	{"Nikon:Z6",                	  0x04b0, 0x0443, PTP_CAP|PTP_CAP_PREVIEW},

	/* Daniel Baertschi <daniel@avisec.ch> */
	{"Nikon:Z50",                	  0x04b0, 0x0444, PTP_CAP|PTP_CAP_PREVIEW},

    /* ArvinSpace <yanhui-180@163.com> */
	{"Nikon:Z50_2",                	  0x04b0, 0x0455, PTP_CAP|PTP_CAP_PREVIEW},

	/* Schreiber, Steve via Gphoto-devel */
	{"Nikon:DSC D3500",		  0x04b0, 0x0445, PTP_CAP|PTP_CAP_PREVIEW},

	/* timelapse-VIEW */
	{"Nikon:DSC D780",		  0x04b0, 0x0446, PTP_CAP|PTP_CAP_PREVIEW},

	/* by email */
	{"Nikon:DSC D6",		  0x04b0, 0x0447, PTP_CAP|PTP_CAP_PREVIEW},

	/* Thomas Schaad */
	{"Nikon:Z5",                      0x04b0, 0x0448, PTP_CAP|PTP_CAP_PREVIEW},

	/* Fahrion <fahrion.2600@gmail.com> */
	{"Nikon:Z7_2",                	  0x04b0, 0x044b, PTP_CAP|PTP_CAP_PREVIEW},

	/* Thomas Schaad <tom@avisec.ch> */
	{"Nikon:Z6_2",                	  0x04b0, 0x044c, PTP_CAP|PTP_CAP_PREVIEW},
	{"Nikon:Zfc",                     0x04b0, 0x044f, PTP_CAP|PTP_CAP_PREVIEW},
	/* Stefan Weiberg at SUSE */
	{"Nikon:Z9",			  0x04b0, 0x0450, PTP_CAP|PTP_CAP_PREVIEW},

	/* Ben Govero */
	{"Nikon:Z8",			  0x04b0, 0x0451, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/pull/750#issuecomment-1189987634 */
	{"Nikon:Z30",			  0x04b0, 0x0452, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/gphoto2/issues/630 */
	{"Nikon:Zf",                      0x04b0, 0x0453, PTP_CAP|PTP_CAP_PREVIEW},

	/* via email, https://github.com/gphoto/libgphoto2/issues/1043 */
	{"Nikon:Z6 III",                  0x04b0, 0x0454, PTP_CAP|PTP_CAP_PREVIEW},

	/* http://sourceforge.net/tracker/?func=detail&aid=3536904&group_id=8874&atid=108874 */
	/* https://github.com/gphoto/libgphoto2/issues/569 */
	{"Nikon:V1",    		  0x04b0, 0x0601, PTP_CAP|PTP_NIKON_1},
	/* https://sourceforge.net/tracker/?func=detail&atid=358874&aid=3556403&group_id=8874 */
	{"Nikon:J1",    		  0x04b0, 0x0602, PTP_CAP|PTP_NIKON_1},
	/* https://bugzilla.novell.com/show_bug.cgi?id=814622 Martin Caj at SUSE */
	{"Nikon:J2",    		  0x04b0, 0x0603, PTP_CAP|PTP_NIKON_1},
	/* https://sourceforge.net/p/gphoto/feature-requests/432/ */
	{"Nikon:V2",    		  0x04b0, 0x0604, PTP_CAP|PTP_NIKON_1},
	/* Ralph Schindler <ralph@ralphschindler.com> */
	{"Nikon:J3",    		  0x04b0, 0x0605, PTP_CAP|PTP_NIKON_1},
	/* Markus Karlhuber <markus.karlhuber@gmail.com> */
	{"Nikon:S1",    		  0x04b0, 0x0606, PTP_CAP|PTP_NIKON_1},
	/* Tarjei Husøy <git@thusoy.com> */
	{"Nikon:S2",              0x04b0, 0x0608, PTP_CAP|PTP_NIKON_1},
	/* Raj Kumar <raj@archive.org> */
	{"Nikon:J4",    		  0x04b0, 0x0609, PTP_CAP|PTP_NIKON_1},
	/* Alexander Smith <a.smith@precisionhawk.com> */
	{"Nikon:V3",    		  0x04b0, 0x060a, PTP_CAP|PTP_NIKON_1},

	/* Wolfgang Goetz <Wolfgang.ztoeG@web.de> */
	{"Nikon:J5",    		  0x04b0, 0x060b, PTP_CAP|PTP_NIKON_1},

#if 0
	/* Thomas Luzat <thomas.luzat@gmx.net> */
	/* this was reported as not working, mass storage only:
	 * http://sourceforge.net/tracker/index.php?func=detail&aid=1847471&group_id=8874&atid=108874
	{"Panasonic:DMC-FZ20 (alternate id)", 0x04da, 0x2372, 0},
	*/
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1350226&group_id=8874&atid=208874 */
	{"Panasonic:DMC-LZ2",             0x04da, 0x2372, 0},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=1405541&group_id=8874&atid=358874 */
	{"Panasonic:DMC-LC1",             0x04da, 0x2372, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1275100&group_id=8874&atid=358874 */
	{"Panasonic:Lumix FZ5",           0x04da, 0x2372, 0},
#endif

	/* so the GX8 reports the same USB ids as others, but has capture support. See debuglog. */
	{"Panasonic:DMC-GX8",             0x04da, 0x2374, PTP_CAP|PTP_CAP_PREVIEW},
	{"Panasonic:DMC-FZ20",            0x04da, 0x2374, 0},
	{"Panasonic:DMC-FZ45",            0x04da, 0x2374, 0},
	{"Panasonic:DMC-FZ38",            0x04da, 0x2374, 0},
	{"Panasonic:DMC-FZ50",            0x04da, 0x2374, 0},
	{"Panasonic:DMC-LS2",             0x04da, 0x2374, 0},
	/* from Tomas Herrdin <tomas.herrdin@swipnet.se> */
	{"Panasonic:DMC-LS3",             0x04da, 0x2374, 0},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2070864&group_id=8874&atid=358874 */
	{"Panasonic:DMC-TZ15",		  0x04da, 0x2374, 0},
	/* https://sourceforge.net/tracker/?func=detail&atid=358874&aid=2950529&group_id=8874 */
	{"Panasonic:DMC-FS62",		  0x04da, 0x2374, 0},
	{"Panasonic:DMC-TZ18",		  0x04da, 0x2374, 0},
	/* Jean Ribière <jean.ribiere@orange.fr> */
	{"Panasonic:DMC-TZ8",		  0x04da, 0x2374, 0},
	{"Panasonic:DMC-LX7",		  0x04da, 0x2374, 0},
	/* Constantin B <klochto@gmail.com> */
	{"Panasonic:DMC-GF1",             0x04da, 0x2374, 0},
	/* Matthias <mattjowil@hotmail.com>: The Panasonic Lumix DC-G9 reports the same vendor and product ID (04da:2382) */
	{"Panasonic:DC-GH5",		  0x04da, 0x2382, PTP_CAP|PTP_CAP_PREVIEW},


	/* Søren Krarup Olesen <sko@acoustics.aau.dk> */
	{"Leica:D-LUX 2",		  0x04da, 0x2375, 0},
	/* Graham White <g.graham.white@gmail.com> */
	{"Leica:SL",			  0x04da, 0x2041, 0},

	/* http://callendor.zongo.be/wiki/OlympusMju500 */
	{"Olympus:mju 500",               0x07b4, 0x0113, 0},

	/* Olympus wrap test code */
	{"Olympus:E series (Control)",	  0x07b4, 0x0110, PTP_OLYMPUS_XML},

#if 0 /* talks PTP via SCSI vendor command backchannel, like above. */
	{"Olympus:E-410 (UMS 2 mode)",    0x07b4, 0x0118, 0}, /* not XML wrapped */
#endif

	/* From VICTOR <viaaurea@yahoo.es> */
	{"Olympus:C-350Z",                0x07b4, 0x0114, 0},
	{"Olympus:D-560Z",                0x07b4, 0x0114, 0},
	{"Olympus:X-250",                 0x07b4, 0x0114, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1349900&group_id=8874&atid=108874 */
	{"Olympus:C-310Z",                0x07b4, 0x0114, 0},
	{"Olympus:D-540Z",                0x07b4, 0x0114, 0},
	{"Olympus:X-100",                 0x07b4, 0x0114, 0},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=1442115&group_id=8874&atid=358874 */
	{"Olympus:C-55Z",                 0x07b4, 0x0114, 0},
	{"Olympus:C-5500Z",               0x07b4, 0x0114, 0},

	/* https://sourceforge.net/tracker/?func=detail&atid=358874&aid=1272944&group_id=8874 */
	{"Olympus:IR-300",                0x07b4, 0x0114, 0},

	/* Marcus */
	{"Olympus:FE4000",                0x07b4, 0x0116, 0},
	{"Olympus:X920",                  0x07b4, 0x0116, 0},
	{"Olympus:X925",                  0x07b4, 0x0116, 0},
	{"Olympus:VR360",                 0x07b4, 0x0116, 0},

	/* Jonas Rani Hatem <jr@hatem.be> */
	{"Olympus:TG-620",                0x07b4, 0x0125, 0},

	/* t.ludewig@gmail.com */
	{"Olympus:SP-720UZ",		  0x07b4, 0x012f, 0},
	{"Olympus:E-PL5",		  0x07b4, 0x012f, 0},
	/* Rafał Bryndza <abigor82@gmail.com> */
	{"Olympus:E-M5",		  0x07b4, 0x012f, 0},
	/* Richard Wonka <richard.wonka@gmail.com> */
	{"Olympus:E-M5 Mark II",	  0x07b4, 0x0130, PTP_CAP|PTP_CAP_PREVIEW},
	/* same id also on E-M1 */
	{"Olympus:E-M1 Mark II",	  0x07b4, 0x0130, PTP_CAP|PTP_CAP_PREVIEW},
	{"Olympus:E-M1",	  	  0x07b4, 0x0130, PTP_CAP|PTP_CAP_PREVIEW},

	/* from timelapse-VIEW */
	{"Olympus:E-M1 MII",  	  	  0x07b4, 0x0135, PTP_CAP|PTP_CAP_PREVIEW},
	/* email */
	{"Olympus:OM-1",  	  	  0x07b4, 0x0136, PTP_CAP|PTP_CAP_PREVIEW},
	/* Louie Lu <git@louie.lu> */
	{"Olympus:OM-1MarkII",        0x33a2, 0x0136, PTP_CAP|PTP_CAP_PREVIEW},

	/* IRC report */
	{"Casio:EX-Z120",                 0x07cf, 0x1042, 0},
	/* Andrej Semen (at suse) */
	{"Casio:EX-S770",                 0x07cf, 0x1049, 0},
	/* https://launchpad.net/bugs/64146 */
	{"Casio:EX-Z700",                 0x07cf, 0x104c, 0},
	/* IRC Reporter */
	{"Casio:EX-Z65",                  0x07cf, 0x104d, 0},

	/* Juan Carlos Bretal Fernandez <juanc.bretal@gmail.com> */
	{"Casio:EX-ZR700",                0x07cf, 0x117a, 0},

	/* (at least some) newer Canon cameras can be switched between
	 * PTP and "normal" (i.e. Canon) mode
	 * Canon PS G3: A. Marinichev, 20 nov 2002
	 */
	{"Canon:PowerShot S45 (PTP mode)",      0x04a9, 0x306d, PTPBUG_DELETE_SENDS_EVENT},
		/* 0x306c is S45 in normal (canon) mode */
	{"Canon:PowerShot G3 (PTP mode)",       0x04a9, 0x306f, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
		/* 0x306e is G3 in normal (canon) mode */
	{"Canon:PowerShot S230 (PTP mode)",     0x04a9, 0x3071, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
		/* 0x3070 is S230 in normal (canon) mode */
	{"Canon:Digital IXUS v3 (PTP mode)",    0x04a9, 0x3071, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
		/* it's the same as S230 */

	{"Canon:Digital IXUS II (PTP mode)",    0x04a9, 0x3072, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot SD100 (PTP mode)",    0x04a9, 0x3072, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot A70 (PTP)",           0x04a9, 0x3073, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot A60 (PTP)",           0x04a9, 0x3074, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
		/* IXUS 400 has the same PID in both modes, Till Kamppeter */
	{"Canon:Digital IXUS 400 (PTP mode)",   0x04a9, 0x3075, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot S400 (PTP mode)",	0x04a9, 0x3075, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot A300 (PTP mode)",     0x04a9, 0x3076, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot S50 (PTP mode)",      0x04a9, 0x3077, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot G5 (PTP mode)",       0x04a9, 0x3085, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:Elura 50 (PTP mode)",           0x04a9, 0x3087, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:MVX3i (PTP mode)",              0x04a9, 0x308d, PTPBUG_DELETE_SENDS_EVENT},
		/* 0x3084 is the EOS 300D/Digital Rebel in normal (canon) mode */
	{"Canon:EOS 300D (PTP mode)",           0x04a9, 0x3099, 0},
	{"Canon:EOS Digital Rebel (PTP mode)",  0x04a9, 0x3099, 0},
	{"Canon:EOS Kiss Digital (PTP mode)",   0x04a9, 0x3099, 0},
	{"Canon:PowerShot A80 (PTP)",           0x04a9, 0x309a, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:Digital IXUS i (PTP mode)",     0x04a9, 0x309b, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot S1 IS (PTP mode)",    0x04a9, 0x309c, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:MV750i (PTP mode)",    		0x04a9, 0x30a0, PTPBUG_DELETE_SENDS_EVENT},
	/* Canon Elura 65, provolone on #gphoto on 2006-12-17 */
	{"Canon:Elura 65 (PTP mode)",           0x04a9, 0x30a5, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:Powershot S70 (PTP mode)",      0x04a9, 0x30b1, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:Powershot S60 (PTP mode)",      0x04a9, 0x30b2, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:Powershot G6 (PTP mode)",       0x04a9, 0x30b3, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:Digital IXUS 500 (PTP mode)",   0x04a9, 0x30b4, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot S500 (PTP mode)",     0x04a9, 0x30b4, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot A75 (PTP mode)",      0x04a9, 0x30b5, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot SD110 (PTP mode)",    0x04a9, 0x30b6, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:Digital IXUS IIs (PTP mode)",   0x04a9, 0x30b6, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot A400 (PTP mode)",     0x04a9, 0x30b7, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot A310 (PTP mode)",     0x04a9, 0x30b8, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot A85 (PTP mode)",      0x04a9, 0x30b9, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:Digital IXUS 430 (PTP mode)",   0x04a9, 0x30ba, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot S410 (PTP mode)",     0x04a9, 0x30ba, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot A95 (PTP mode)",      0x04a9, 0x30bb, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:EOS 10D (PTP mode)",      	0x04a9, 0x30bc, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:Digital IXUS 40 (PTP mode)",    0x04a9, 0x30bf, PTPBUG_DELETE_SENDS_EVENT},
#if 0
	/* the 30c0 id cannot remote capture, use normal mode. */
	{"Canon:PowerShot SD200 (PTP mode)",    0x04a9, 0x30c0, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:Digital IXUS 30 (PTP mode)",    0x04a9, 0x30c0, PTPBUG_DELETE_SENDS_EVENT},
#endif
	{"Canon:PowerShot A520 (PTP mode)",     0x04a9, 0x30c1, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot A510 (PTP mode)",     0x04a9, 0x30c2, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:EOS 1D Mark II (PTP mode)",     0x04a9, 0x30ea, 0},
	{"Canon:EOS 20D (PTP mode)",            0x04a9, 0x30ec, 0},
	/* 30ef is the ID in explicit PTP mode.
	 * 30ee is the ID with the camera in Canon mode, but the camera reacts to
	 * PTP commands according to:
	 * https://sourceforge.net/tracker/?func=detail&atid=108874&aid=1394326&group_id=8874
	 * They need to have different names.
	 */
	{"Canon:EOS 350D (PTP mode)",           0x04a9, 0x30ee, 0},
	{"Canon:EOS 350D",                      0x04a9, 0x30ef, 0},
	{"Canon:PowerShot S2 IS (PTP mode)",    0x04a9, 0x30f0, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot SD430 (PTP mode)",    0x04a9, 0x30f1, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:Digital IXUS Wireless (PTP mode)",0x04a9, 0x30f1, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:Digital IXUS 700 (PTP mode)",   0x04a9, 0x30f2, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot SD500 (PTP mode)",    0x04a9, 0x30f2, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	/* reported by Gilles Dartiguelongue <dartigug@esiee.fr> */
	{"Canon:Digital IXUS iZ (PTP mode)",    0x04a9, 0x30f4, PTPBUG_DELETE_SENDS_EVENT},
	/* A340, Andreas Stempfhuber <andi@afulinux.de> */
	{"Canon:PowerShot A430 (PTP mode)",     0x04a9, 0x30f8, PTPBUG_DELETE_SENDS_EVENT},
	/* Conan Colx, A410, gphoto-Feature Requests-1342538 */
	{"Canon:PowerShot A410 (PTP mode)",     0x04a9, 0x30f9, PTPBUG_DELETE_SENDS_EVENT},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1411976&group_id=8874&atid=358874 */
	{"Canon:PowerShot S80 (PTP mode)",      0x04a9, 0x30fa, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	/* A620, Tom Roelz */
	{"Canon:PowerShot A620 (PTP mode)",     0x04a9, 0x30fc, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	/* A610, Andriy Kulchytskyy <whoops@ukrtop.com> */
	{"Canon:PowerShot A610 (PTP mode)",     0x04a9, 0x30fd, PTPBUG_DELETE_SENDS_EVENT},
	/* Irc Reporter */
	{"Canon:PowerShot SD630 (PTP mode)",	0x04a9, 0x30fe, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:Digital IXUS 65 (PTP mode)",	0x04a9, 0x30fe, PTPBUG_DELETE_SENDS_EVENT},
	/* Rob Lensen <rob@bsdfreaks.nl> */
	{"Canon:Digital IXUS 55 (PTP mode)",    0x04a9, 0x30ff, 0},
	{"Canon:PowerShot SD450 (PTP mode)",    0x04a9, 0x30ff, 0},
	{"Canon:Optura 600 (PTP mode)",         0x04a9, 0x3105, 0},
	/* Jeff Mock <jeff@mock.com> */
	{"Canon:EOS 5D (PTP mode)",             0x04a9, 0x3102, 0},
	/* Nick Richards <nick@nedrichards.com> */
	{"Canon:Digital IXUS 50 (PTP mode)",    0x04a9, 0x310e, PTPBUG_DELETE_SENDS_EVENT},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1640547&group_id=8874&atid=358874 */
	{"Canon:PowerShot A420 (PTP mode)",     0x04a9, 0x310f, PTPBUG_DELETE_SENDS_EVENT},
	/* Some Canon 400D do not have the infamous PTP bug, but some do.
	 * see http://bugs.kde.org/show_bug.cgi?id=141577 -Marcus */
	{"Canon:EOS 400D (PTP mode)",           0x04a9, 0x3110, PTP_CAP},
	{"Canon:EOS Digital Rebel XTi (PTP mode)", 0x04a9, 0x3110, PTP_CAP},
	{"Canon:EOS Kiss Digital X (PTP mode)", 0x04a9, 0x3110, PTP_CAP},
	/* https://sourceforge.net/tracker/?func=detail&atid=358874&aid=1456391&group_id=8874 */
	{"Canon:EOS 30D (PTP mode)",            0x04a9, 0x3113, PTP_CAP},
	{"Canon:Digital IXUS 900Ti (PTP mode)", 0x04a9, 0x3115, 0},
	{"Canon:PowerShot SD900 (PTP mode)",    0x04a9, 0x3115, 0},
	{"Canon:Digital IXUS 750 (PTP mode)",   0x04a9, 0x3116, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot A700 (PTP mode)",     0x04a9, 0x3117, PTPBUG_DELETE_SENDS_EVENT},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1498577&group_id=8874&atid=358874 */
	{"Canon:PowerShot SD700 (PTP mode)",    0x04a9, 0x3119, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:Digital IXUS 800 (PTP mode)",   0x04a9, 0x3119, PTPBUG_DELETE_SENDS_EVENT},
	/* Gert Vervoort <gert.vervoort@hccnet.nl> */
	{"Canon:PowerShot S3 IS (PTP mode)",    0x04a9, 0x311a, PTP_CAP|PTP_CAP_PREVIEW},
	/* David Goodenough <david.goodenough at linkchoose.co.uk> */
	{"Canon:PowerShot A540 (PTP mode)",     0x04a9, 0x311b, PTPBUG_DELETE_SENDS_EVENT},
	/* Irc reporter */
	{"Canon:Digital IXUS 60 (PTP mode)",    0x04a9, 0x311c, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot SD600 (PTP mode)",    0x04a9, 0x311c, PTPBUG_DELETE_SENDS_EVENT},
	/* Harald Dunkel <harald.dunkel@t-online.de> */
	{"Canon:PowerShot G7 (PTP mode)",	0x04a9, 0x3125, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	/* Ales Kozumplik <kozumplik@gmail.com> */
	{"Canon:PowerShot A530 (PTP mode)",     0x04a9, 0x3126, PTPBUG_DELETE_SENDS_EVENT},
	/* Jerome Vizcaino <vizcaino_jerome@yahoo.fr> */
	{"Canon:Digital IXUS 850 IS (PTP mode)",0x04a9, 0x3136, PTPBUG_DELETE_SENDS_EVENT},
	/* https://launchpad.net/bugs/64146 */
	{"Canon:PowerShot SD40 (PTP mode)",	0x04a9, 0x3137, PTPBUG_DELETE_SENDS_EVENT},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1565043&group_id=8874&atid=358874 */
	{"Canon:PowerShot A710 IS (PTP mode)",  0x04a9, 0x3138, PTPBUG_DELETE_SENDS_EVENT},
	/* Thomas Roelz at SUSE, MTP proplist does not work (hangs) */
	{"Canon:PowerShot A640 (PTP mode)",     0x04a9, 0x3139, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:PowerShot A630 (PTP mode)",     0x04a9, 0x313a, PTPBUG_DELETE_SENDS_EVENT},
	/* Deti Fliegl.
	 * Marcus: supports MTP proplists, but these are 2 times slower than regular
	 * data retrieval. */
	{"Canon:EOS 450D (PTP mode)",    	0x04a9, 0x3145, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:EOS Rebel XSi (PTP mode)",    	0x04a9, 0x3145, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:EOS Kiss X2 (PTP mode)",    	0x04a9, 0x3145, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},
	/* reported by Ferry Huberts */
	{"Canon:EOS 40D (PTP mode)",    	0x04a9, 0x3146, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},

	/* reported by: gphoto@lunkwill.org */
	{"Canon:EOS 1D Mark III (PTP mode)",	0x04a9, 0x3147, PTP_CAP},

	{"Canon:PowerShot S5 IS (PTP mode)",    0x04a9, 0x3148, PTP_CAP|PTP_CAP_PREVIEW},
	/* AlannY <alanny@starlink.ru> */
	{"Canon:PowerShot A460 (PTP mode)",	0x04a9, 0x3149, PTP_CAP|PTP_CAP_PREVIEW},
	/* Tobias Blaser <tblaser@gmx.ch> */
	{"Canon:Digital IXUS 950 IS (PTP mode)",0x04a9, 0x314b, PTPBUG_DELETE_SENDS_EVENT},
	/* https://bugs.launchpad.net/bugs/206627 */
	{"Canon:PowerShot SD850 (PTP mode)",	0x04a9, 0x314b, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot A570 IS (PTP mode)",  0x04a9, 0x314c, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot A560 (PTP mode)", 	0x04a9, 0x314d, PTPBUG_DELETE_SENDS_EVENT},
	/* mailreport from sec@dschroeder.info */
	{"Canon:Digital IXUS 75 (PTP mode)",    0x04a9, 0x314e, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot SD750 (PTP mode)",    0x04a9, 0x314e, PTPBUG_DELETE_SENDS_EVENT},
	/* Marcus: MTP Proplist does not work at all here, it just hangs */
	{"Canon:Digital IXUS 70 (PTP mode)",    0x04a9, 0x314f, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot SD1000 (PTP mode)",   0x04a9, 0x314f, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot A550 (PTP mode)",     0x04a9, 0x3150, PTPBUG_DELETE_SENDS_EVENT},
	/* https://launchpad.net/bugs/64146 */
	{"Canon:PowerShot A450 (PTP mode)",     0x04a9, 0x3155, PTPBUG_DELETE_SENDS_EVENT},
	/* Harald Dunkel <harald.dunkel@t-online.de> */
	{"Canon:PowerShot G9 (PTP mode)",       0x04a9, 0x315a, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	/* Barrie Stott <zen146410@zen.co.uk> */
	{"Canon:PowerShot A650IS (PTP mode)",   0x04a9, 0x315b, PTP_CAP|PTP_CAP_PREVIEW},
	/* Roger Lynn <roger@rilynn.demon.co.uk> */
	{"Canon:PowerShot A720 IS (PTP mode)",	0x04a9, 0x315d, PTPBUG_DELETE_SENDS_EVENT},
	/* Mats Petersson <mats.petersson@ltu.se> */
	{"Canon:Powershot SX100 IS (PTP mode)",	0x04a9, 0x315e, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	/* "[AvataR]" <public.avatar@gmail.com> */
	{"Canon:Digital IXUS 960 IS (PTP mode)",0x04a9, 0x315f, PTPBUG_DELETE_SENDS_EVENT},
	/* Ruben Vandamme <vandamme.ruben@belgacom.net> */
	{"Canon:Digital IXUS 860 IS",		0x04a9, 0x3160, PTPBUG_DELETE_SENDS_EVENT},

	/* Christian P. Schmidt" <schmidt@digadd.de> */
	{"Canon:Digital IXUS 970 IS",		0x04a9, 0x3173, PTPBUG_DELETE_SENDS_EVENT},

	/* Martin Lasarsch at SUSE. MTP_PROPLIST returns just 0 entries */
	{"Canon:Digital IXUS 90 IS",		0x04a9, 0x3174, PTPBUG_DELETE_SENDS_EVENT},
	/* Daniel Moyne <daniel.moyne@free.fr> */
	{"Canon:Powershot SD790 IS",		0x04a9, 0x3174, PTPBUG_DELETE_SENDS_EVENT},

	/* https://sourceforge.net/tracker/?func=detail&aid=2722422&group_id=8874&atid=358874 */
	{"Canon:Digital IXUS 85 IS",		0x04a9, 0x3174, PTPBUG_DELETE_SENDS_EVENT},

	/* Theodore Kilgore <kilgota@banach.math.auburn.edu> */
	{"Canon:PowerShot SD770 IS",		0x04a9, 0x3175, PTPBUG_DELETE_SENDS_EVENT},

	/* Olaf Hering at SUSE */
	{"Canon:PowerShot A590 IS",		0x04a9, 0x3176, PTPBUG_DELETE_SENDS_EVENT},

	/* Dmitriy Khanzhin <jinn@altlinux.org> */
	{"Canon:PowerShot A580",		0x04a9, 0x3177, PTPBUG_DELETE_SENDS_EVENT},

	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2602638&group_id=8874&atid=108874 */
	{"Canon:PowerShot A470",		0x04a9, 0x317a, PTPBUG_DELETE_SENDS_EVENT},
	/* Michael Plucik <michaelplucik@googlemail.com> */
	{"Canon:EOS 1000D",			0x04a9, 0x317b, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},

	/* https://sourceforge.net/tracker/?func=detail&atid=358874&aid=1910010&group_id=8874 */
	{"Canon:Digital IXUS 80 IS",		0x04a9, 0x3184, PTPBUG_DELETE_SENDS_EVENT},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2391422&group_id=8874&atid=358874 */
	{"Canon:Powershot SD1100 IS",		0x04a9, 0x3184, PTPBUG_DELETE_SENDS_EVENT},
	/* Hubert Mercier <hubert.mercier@unilim.fr> */
	{"Canon:PowerShot SX10 IS",		0x04a9, 0x318d, PTPBUG_DELETE_SENDS_EVENT},

	/* Novell Bugzilla 852551, Dean Martin <deano_ferrari@hotmail.com> */
	{"Canon:PowerShot A1000 IS",		0x04a9, 0x318e, PTPBUG_DELETE_SENDS_EVENT},

	/* Paul Tinsley */
	{"Canon:PowerShot G10",			0x04a9, 0x318f, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},

	/* Nikolay Rysev <nrysev@gmail.com> */
	{"Canon:PowerShot A2000 IS",		0x04a9, 0x3191, PTPBUG_DELETE_SENDS_EVENT},
	/* Chris Rodley <chris@takeabreak.co.nz> */
	{"Canon:PowerShot SX110 IS",		0x04a9, 0x3192, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},

	/* Kurt Garloff at SUSE */
	{"Canon:Digital IXUS 980 IS",		0x04a9, 0x3193, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot SD990",		0x04a9, 0x3193, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:IXY 3000 IS",			0x04a9, 0x3193, PTPBUG_DELETE_SENDS_EVENT},

	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2750875&group_id=8874&atid=358874 */
	{"Canon:PowerShot SD880 IS",		0x04a9, 0x3196, PTPBUG_DELETE_SENDS_EVENT},

	/* IRC Reporter */
	{"Canon:EOS 5D Mark II",		0x04a9, 0x3199, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},
	/* Thomas Tanner <thomas@tannerlab.com> */
	{"Canon:EOS 7D",			0x04a9, 0x319a, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},
	/* mitch <debianuser@mll.dissimulo.com> */
	{"Canon:EOS 50D",			0x04a9, 0x319b, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},

	/* https://bugs.launchpad.net/ubuntu/+source/libgphoto2/+bug/569419 */
	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:PowerShot D10",			0x04a9, 0x31bc, PTPBUG_DELETE_SENDS_EVENT},

	/* Carsten Grohmann <carstengrohmann@gmx.de> */
	{"Canon:Digital IXUS 110 IS",		0x04a9, 0x31bd, PTPBUG_DELETE_SENDS_EVENT},

	/* Willy Tarreau <w@1wt.eu> */
	{"Canon:PowerShot A2100 IS",		0x04a9, 0x31be, PTPBUG_DELETE_SENDS_EVENT},

	{"Canon:PowerShot A480",		0x04a9, 0x31bf, PTPBUG_DELETE_SENDS_EVENT},

	/* IRC Reporter */
	{"Canon:PowerShot SX200 IS",		0x04a9, 0x31c0, 0},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2789326&group_id=8874&atid=358874 */
	{"Canon:Digital IXUS 990 IS",		0x04a9, 0x31c1, PTPBUG_DELETE_SENDS_EVENT},
	/* Michael Ole Olsen <gnu@gmx.net> */
	{"Canon:PowerShot SD970 IS",		0x04a9, 0x31c1, PTPBUG_DELETE_SENDS_EVENT},
	/* https://sourceforge.net/tracker/?func=detail&aid=2769511&group_id=8874&atid=208874 */
	/* Do not confuse with PowerShot SX100IS */
	{"Canon:Digital IXUS 100 IS",           0x04a9, 0x31c2, PTPBUG_DELETE_SENDS_EVENT},
	/* https://sourceforge.net/tracker/?func=detail&aid=2769511&group_id=8874&atid=208874 */
	{"Canon:PowerShot SD780 IS",		0x04a9, 0x31c2, PTPBUG_DELETE_SENDS_EVENT},
	/* Matthew Vernon <matthew@sel.cam.ac.uk> */
	{"Canon:PowerShot A1100 IS",		0x04a9, 0x31c3, PTPBUG_DELETE_SENDS_EVENT},
	/* Joshua Hoke <jdh@people.homeip.net> */
	{"Canon:Powershot SD1200 IS",		0x04a9, 0x31c4, PTPBUG_DELETE_SENDS_EVENT},
	/* RalfGesellensetter <rgx@gmx.de> */
	{"Canon:Digital IXUS 95 IS",		0x04a9, 0x31c4, PTPBUG_DELETE_SENDS_EVENT},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2796275&group_id=8874&atid=358874 */
	{"Canon:EOS 500D",			0x04a9, 0x31cf, PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:EOS Rebel T1i",			0x04a9, 0x31cf, PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:EOS Kiss X3",			0x04a9, 0x31cf, PTP_CAP|PTP_CAP_PREVIEW},

	/* Peter Lawrence <peter@pjlcentral.com> */
	{"Canon:EOS 1D Mark IV",		0x04a9, 0x31d0, PTP_CAP|PTP_CAP_PREVIEW},

	/* From: Franck GIRARDIN - OPTOCONCEPT <fgirardin@optoconcept.com> */
	{"Canon:PowerShot G11",			0x04a9, 0x31df, 0},

	/* The Wanderer <wanderer@fastmail.fm> */
	{"Canon:PowerShot SX120 IS",		0x04a9, 0x31e0, PTPBUG_DELETE_SENDS_EVENT},
	/* via libmtp */
	{"Canon:PowerShot SX20 IS",		0x04a9, 0x31e4, PTPBUG_DELETE_SENDS_EVENT},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=2918540&group_id=8874&atid=358874 */
	{"Canon:IXY 220 IS",			0x04a9, 0x31e6, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:Digital IXUS 120 IS",		0x04a9, 0x31e6, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:PowerShot SD940 IS",		0x04a9, 0x31e6, PTPBUG_DELETE_SENDS_EVENT},
	/* IRC reporter */
	{"Canon:EOS 550D",			0x04a9, 0x31ea, PTP_CAP|PTP_CAP_PREVIEW},
	/* Mauricio Pasquier Juan <mauricio@pasquierjuan.com.ar> */
	{"Canon:Rebel T2i",			0x04a9, 0x31ea, PTP_CAP|PTP_CAP_PREVIEW},

	/* Andrés Farfán <nafraf@linuxmail.org> */
	{"Canon:Powershot A495",		0x04a9, 0x31ef, PTPBUG_DELETE_SENDS_EVENT},

	/* ErVito on IRC */
	{"Canon:PowerShot A3100 IS",		0x04a9, 0x31f1, PTPBUG_DELETE_SENDS_EVENT},

	{"Canon:PowerShot A3000 IS",		0x04a9, 0x31f2, PTPBUG_DELETE_SENDS_EVENT},
	{"Canon:Digital IXUS 130",		0x04a9, 0x31f3, PTPBUG_DELETE_SENDS_EVENT},
	/* Mark Voorhies <mvoorhie@yahoo.com> */
	{"Canon:PowerShot SD1300 IS",		0x04a9, 0x31f4, PTPBUG_DELETE_SENDS_EVENT},
	/* Juergen Weigert */
	{"Canon:PowerShot SX210 IS",		0x04a9, 0x31f6, PTPBUG_DELETE_SENDS_EVENT},
	/* name correct? https://bugs.launchpad.net/ubuntu/+source/gvfs/+bug/1296275?comments=all */
	{"Canon:Digital IXUS 300 HS",		0x04a9, 0x31f7, PTPBUG_DELETE_SENDS_EVENT},
	/* via email */
	{"Canon:PowerShot G12",			0x04a9, 0x320f, PTPBUG_DELETE_SENDS_EVENT},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=3153412&group_id=8874&atid=358874 */
	{"Canon:PowerShot SX130 IS",		0x04a9, 0x3211, PTPBUG_DELETE_SENDS_EVENT},
	/* novell bugzilla 871944 */
	{"Canon:PowerShot S95",			0x04a9, 0x3212, PTPBUG_DELETE_SENDS_EVENT},
	/* IRC Reporter */
	{"Canon:EOS 60D",			0x04a9, 0x3215, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://sourceforge.net/tracker/?func=detail&atid=358874&aid=3312353&group_id=8874 */
	{"Canon:EOS 1100D",			0x04a9, 0x3217, PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:Rebel T3",			0x04a9, 0x3217, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://sourceforge.net/tracker/?func=detail&atid=358874&aid=3310995&group_id=8874 */
	{"Canon:EOS 600D",			0x04a9, 0x3218, PTP_CAP|PTP_CAP_PREVIEW},
	/* us alias from Andre Crone <andre@elysia.nl> */
	{"Canon:Rebel T3i",			0x04a9, 0x3218, PTP_CAP|PTP_CAP_PREVIEW},

	/* Brian L Murphy <brian.l.murphy@gmail.com> */
	{"Canon:EOS 1D X",			0x04a9, 0x3219, PTP_CAP|PTP_CAP_PREVIEW},

	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:IXUS 310IS",			0x04a9, 0x3225, PTPBUG_DELETE_SENDS_EVENT},

	/* analemma88@gmail.com */
	{"Canon:PowerShot A800",		0x04a9, 0x3226, PTPBUG_DELETE_SENDS_EVENT},

	/* Juha Pesonen <juha.e.pesonen@gmail.com> */
	{"Canon:PowerShot SX230HS",		0x04a9, 0x3228, PTPBUG_DELETE_SENDS_EVENT},

	/* Andrés Farfán <nafraf@linuxmail.org> */
	{"Canon:PowerShot A2200",		0x04a9, 0x322a, PTPBUG_DELETE_SENDS_EVENT},

	/* http://sourceforge.net/tracker/?func=detail&atid=358874&aid=3572477&group_id=8874 */
	{"Canon:PowerShot SX220HS",		0x04a9, 0x322c, PTPBUG_DELETE_SENDS_EVENT},

	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:PowerShot G1 X",		0x04a9, 0x3233, PTPBUG_DELETE_SENDS_EVENT},
	/* Dean Martin <deano_ferrari@hotmail.com>, Novell Bugzilla 852551 */
	{"Canon:PowerShot SX150 IS",		0x04a9, 0x3234, PTPBUG_DELETE_SENDS_EVENT},

	/* IRC reporter */
	{"Canon:PowerShot S100",		0x04a9, 0x3236, PTPBUG_DELETE_SENDS_EVENT},
	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:PowerShot SX40HS",		0x04a9, 0x3238, PTPBUG_DELETE_SENDS_EVENT},
	/* Axel Waggershauser <awagger@web.de> */
	{"Canon:EOS 5D Mark III",		0x04a9, 0x323a, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},
	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:EOS 650D",			0x04a9, 0x323b, PTP_CAP|PTP_CAP_PREVIEW},
	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:Rebel T4i",			0x04a9, 0x323b, PTP_CAP|PTP_CAP_PREVIEW},

	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:EOS M",				0x04a9, 0x323d, 0/*PTP_CAP|PTP_CAP_PREVIEW ... might be unknown opcodes -Marcus */},
	/* via https://bugs.kde.org/show_bug.cgi?id=311393 */
	{"Canon:PowerShot A1300IS",		0x04a9, 0x323e, PTPBUG_DELETE_SENDS_EVENT},
	/* https://forums.opensuse.org/showthread.php/493692-canon-usb-camera-a810-not-detected */
	{"Canon:PowerShot A810",		0x04a9, 0x323f, PTPBUG_DELETE_SENDS_EVENT},

	/* Giulio Fidente <gfidente@gmail.com> */
	{"Canon:IXUS 125HS",			0x04a9, 0x3241, PTPBUG_DELETE_SENDS_EVENT},
	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:PowerShot A4000IS",		0x04a9, 0x3243, PTPBUG_DELETE_SENDS_EVENT},
	/* Peter Ivanyi <ipeter88@gmail.com> */
	{"Canon:PowerShot SX260HS",		0x04a9, 0x3244, PTPBUG_DELETE_SENDS_EVENT},
	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:PowerShot SX240HS",		0x04a9, 0x3245, PTPBUG_DELETE_SENDS_EVENT},
	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:PowerShot A2400IS",		0x04a9, 0x3249, PTPBUG_DELETE_SENDS_EVENT},
	/* Coro Fe <corofecoro@gmail.com> */
	{"Canon:PowerShot A2300IS",		0x04a9, 0x324a, PTPBUG_DELETE_SENDS_EVENT},

	/* "François G." <francois@webcampak.com> */
	{"Canon:EOS 6D",			0x04a9, 0x3250, PTP_CAP|PTP_CAP_PREVIEW},
	/* Andre Crone <andre@elysia.nl> */
	{"Canon:EOS 1D C",			0x04a9, 0x3252, PTP_CAP|PTP_CAP_PREVIEW},
	/* Thorsten Ludewig <t.ludewig@gmail.com> */
	{"Canon:EOS 70D",			0x04a9, 0x3253, PTP_CAP|PTP_CAP_PREVIEW},

	/* Thorsten Ludewig <t.ludewig@gmail.com> */
	{"Canon:PowerShot G15",			0x04a9, 0x3258, PTPBUG_DELETE_SENDS_EVENT},

	/* Andrés Farfán <nafraf@linuxmail.org> */
	{"Canon:PowerShot SX160IS",		0x04a9, 0x325a, PTPBUG_DELETE_SENDS_EVENT},

	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:PowerShot S110 (PTP Mode)",	0x04a9, 0x325b, PTPBUG_DELETE_SENDS_EVENT},
	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:PowerShot SX500IS",		0x04a9, 0x325c, PTPBUG_DELETE_SENDS_EVENT},

	/* Andrés Farfán <nafraf@linuxmail.org> */
	{"Canon:PowerShot SX280HS",		0x04a9, 0x325f, PTPBUG_DELETE_SENDS_EVENT},

	/* Marcus Meissner */
	{"Canon:PowerShot A3500IS",		0x04a9, 0x3261, PTPBUG_DELETE_SENDS_EVENT},

	/* Canon Powershot A2600 */
	{"Canon:PowerShot A2600",		0x04a9, 0x3262, PTPBUG_DELETE_SENDS_EVENT},

	/* Andrés Farfán <nafraf@linuxmail.org> */
	{"Canon:PowerShot A1400",		0x04a9, 0x3264, PTPBUG_DELETE_SENDS_EVENT},
	/* https://bugs.launchpad.net/ubuntu/+source/gvfs/+bug/1296275?comments=all  */
	{"Canon:Digital IXUS 255HS",		0x04a9, 0x3268, PTPBUG_DELETE_SENDS_EVENT},

	/* t.ludewig@gmail.com */
	{"Canon:EOS 7D MarkII",			0x04a9, 0x326f, PTP_CAP|PTP_CAP_PREVIEW},

	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:EOS 100D",			0x04a9, 0x3270, PTP_CAP|PTP_CAP_PREVIEW},

	/* Ronny Kalusniok <ladiko@gmail.com> */
	{"Canon:PowerShot A2500",		0x04a9, 0x3271, PTPBUG_DELETE_SENDS_EVENT},

	/* "T. Ludewig" <t.ludewig@gmail.com> */
	{"Canon:EOS 700D",			0x04a9, 0x3272, PTP_CAP|PTP_CAP_PREVIEW},

	/* Alexey Kryukov <amkryukov@gmail.com> */
	{"Canon:EOS M2",			0x04a9, 0x3273, PTP_CAP|PTP_CAP_PREVIEW},

	/* Harald Krause <haraldkrause@gmx.com> */
	{"Canon:PowerShot G16",			0x04a9, 0x3274, 0},

	/* From: Gerwin Voorsluijs <g.m.voorsluijs@online.nl> */
	{"Canon:PowerShot S120",		0x04a9, 0x3275, PTPBUG_DELETE_SENDS_EVENT},

	/* Andrés Farfán <nafraf@linuxmail.org> */
	{"Canon:PowerShot SX170 IS",		0x04a9, 0x3276, PTPBUG_DELETE_SENDS_EVENT},

	/* Andrés Farfán <nafraf@linuxmail.org> */
	{"Canon:PowerShot SX510 HS",		0x04a9, 0x3277, PTPBUG_DELETE_SENDS_EVENT},

	/* Wolfram Sang <wsa@kernel.org> */
	{"Canon:Digital IXUS 132",		0x04a9, 0x327d, PTPBUG_DELETE_SENDS_EVENT},

	/* thinkgareth <thinkgareth@users.sf.net> */
	{"Canon:EOS 1200D",			0x04a9, 0x327f, PTP_CAP|PTP_CAP_PREVIEW},

	/* Iain Paton <ipaton0@gmail.com> */
	{"Canon:EOS 760D",			0x04a9, 0x3280, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/92 */
	{"Canon:EOS 5D Mark IV",		0x04a9, 0x3281, PTP_CAP|PTP_CAP_PREVIEW|PTP_DONT_CLOSE_SESSION},

	/* Marcus parents  ... preview works a bit, capture on a full moon */
	{"Canon:PowerShot SX600 HS",		0x04a9, 0x3286, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},

	/* https://sourceforge.net/p/gphoto/feature-requests/445/ */
	{"Canon:PowerShot Elph135",		0x04a9, 0x3288, PTPBUG_DELETE_SENDS_EVENT},

	/* Reed Johnson <rmjohns1@gmail.com> */
	{"Canon:PowerShot Elph340HS",		0x04a9, 0x3289, PTPBUG_DELETE_SENDS_EVENT},

	/* Jesper Pedersen <jesper.pedersen@comcast.net */
	{"Canon:EOS 1D X MarkII",		0x04a9, 0x3292, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/60 */
	/* needs dont close session */
	{"Canon:EOS 80D",			0x04a9, 0x3294, PTP_CAP|PTP_CAP_PREVIEW|PTP_DONT_CLOSE_SESSION},
	/* Andre Crone <andre@elysia.nl */
	{"Canon:EOS 5DS",			0x04a9, 0x3295, PTP_CAP|PTP_CAP_PREVIEW|PTP_DONT_CLOSE_SESSION},
	/* Nykhedimus S <nykhedimus@gmail.com> */
	{"Canon:EOS M3",			0x04a9, 0x3299, PTPBUG_DELETE_SENDS_EVENT|PTP_CAP|PTP_CAP_PREVIEW},
	/* Shaul Badusa <shaulikoo@gmail.com> */
	{"Canon:PowerShot SX60HS",		0x04a9, 0x329a, PTPBUG_DELETE_SENDS_EVENT},
	/* pravsripad@gmail.com */
	{"Canon:PowerShot SX520 HS",		0x04a9, 0x329b, PTPBUG_DELETE_SENDS_EVENT},

	/* sparkycoladev@gmail.com */
	{"Canon:PowerShot G7 X",		0x04a9, 0x329d, PTP_CAP|PTP_CAP_PREVIEW|PTP_DONT_CLOSE_SESSION},

	/* Sascha Wolff <sascha.wolff1@gmail.com> */
	{"Canon:PowerShot SX530 HS",		0x04a9, 0x329f, PTP_CAP|PTP_CAP_PREVIEW|PTP_DONT_CLOSE_SESSION},

	/* Marcus Meissner <marcus@jet.franken.de> */
	{"Canon:EOS M10",			0x04a9, 0x32a0, PTP_CAP|PTP_CAP_PREVIEW},

	/* Johannes Goecke <jg-ml@web.de> */
	{"Canon:EOS 750D",			0x04a9, 0x32a1, PTP_CAP|PTP_CAP_PREVIEW},

	/* Tomas.Linden@helsinki.fi */
	{"Canon:PowerShot G3 X",		0x04a9, 0x32a8, PTP_CAP|PTP_CAP_PREVIEW},
	/* Kiss Tamas <kisst@bgk.bme.hu> */
	{"Canon:IXUS 165",			0x04a9, 0x32a9, PTPBUG_DELETE_SENDS_EVENT},

	/* Gong <elainegong2010@gmail.com> */
	{"Canon:IXUS 160",			0x04a9, 0x32aa, PTPBUG_DELETE_SENDS_EVENT},

	/* Gerald Leung <gerald@geraldleung.ca> */
	{"Canon:PowerShot ELPH 350 HS",		0x04a9, 0x32ab, PTPBUG_DELETE_SENDS_EVENT},

	/* Andre Crone <andre@elysia.nl */
	{"Canon:EOS 5DS R",			0x04a9, 0x32af, PTP_CAP|PTP_CAP_PREVIEW|PTP_DONT_CLOSE_SESSION},

	/* Erwin.Segerer@gmx.de */
	{"Canon:PowerShot G5X",			0x04a9, 0x32b3, PTP_CAP|PTP_CAP_PREVIEW},

	/* Barney Livingston <barney.livingston@lobsterpictures.tv> */
	{"Canon:EOS 1300D",			0x04a9, 0x32b4, PTP_CAP|PTP_CAP_PREVIEW},
	/* Rebel T6 is the same camera. Jasem Mutlaq <mutlaqja@ikarustech.com> */
	{"Canon:EOS Rebel T6",			0x04a9, 0x32b4, PTP_CAP|PTP_CAP_PREVIEW},

	/* Jim Howard <jh.xsnrg@gmail.com> */
	{"Canon:EOS M5",			0x04a9, 0x32bb, PTP_CAP|PTP_CAP_PREVIEW},

	/* Hubert F */
	{"Canon:PowerShot G7 X Mark II",        0x04a9, 0x32bc, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/325 */
	{"Canon:PowerShot SX540 HS",		0x04a9, 0x32be, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/84 */
	{"Canon:Digital IXUS 180",		0x04a9, 0x32c0, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/316 */
	{"Canon:SX 720HS",			0x04a9, 0x32c2, PTP_CAP|PTP_CAP_PREVIEW},

	/* Sagufta Kapadia <sagufta.kapadia@gmail.com> */
	{"Canon:SX 620HS",			0x04a9, 0x32c3, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/235 */
	{"Canon:EOS M6",			0x04a9, 0x32c5, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/379 */
	{"Canon:PowerShot G9 X Mark II",	0x04a9, 0x32c7, PTP_CAP|PTP_CAP_PREVIEW},

	/* Viktors Berstis <gpjm@berstis.com> */
	{"Canon:EOS Rebel T7i",			0x04a9, 0x32c9, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/338 */
	{"Canon:EOS 800D",			0x04a9, 0x32c9, PTP_CAP|PTP_CAP_PREVIEW},

	/* Thomas Schaaf <thomas.schaaf@komola.de> */
	{"Canon:EOS 6d Mark II",		0x04a9, 0x32ca, PTP_CAP|PTP_CAP_PREVIEW},

	/* Daniel Muller, jednatel SourcePaint s.r.o. <dan@sourcepaint.cz> */
	{"Canon:EOS 77D",			0x04a9, 0x32cb, PTP_CAP|PTP_CAP_PREVIEW},

	/* "Lacy Rhoades" <lacy@colordeaf.net> */
	{"Canon:EOS 200D",          		0x04a9, 0x32cc, PTP_CAP|PTP_CAP_PREVIEW},

	/* Geza Lore <gezalore@gmail.com> */
	{"Canon:EOS M100",          		0x04a9, 0x32d1, PTP_CAP|PTP_CAP_PREVIEW},

	/* https://github.com/gphoto/libgphoto2/issues/58 */
	{"Canon:EOS M50",          		0x04a9, 0x32d2, PTP_CAP|PTP_CAP_PREVIEW},

	/* Marcus Meissner */
	{"Canon:Digital IXUS 185",          	0x04a9, 0x32d4, 0},

	/* Slavko Kocjancic <eslavko@gmail.com> */
	{"Canon:Digital PowerShot SX730HS",	0x04a9, 0x32d6, PTP_CAP|PTP_CAP_PREVIEW},

	/* Jasem Mutlaq <mutlaqja@ikarustech.com> */
	{"Canon:EOS 4000D",			0x04a9, 0x32d9, PTP_CAP|PTP_CAP_PREVIEW|PTPBUG_DELETE_SENDS_EVENT},

	/* Elijah Parker <mail@timelapseplus.com> */
	{"Canon:EOS R",          		0x04a9, 0x32da, PTP_CAP|PTP_CAP_PREVIEW|PTP_DONT_CLOSE_SESSION},

	/* Christian Muehlhaeuser <muesli@gmail.com> */
	{"Canon:EOS 2000D",			0x04a9, 0x32e1, PTP_CAP|PTP_CAP_PREVIEW|PTP_DONT_CLOSE_SESSION|PTPBUG_DELETE_SENDS_EVENT},
	/* https://github.com/gphoto/gphoto2/issues/247, from logfile */
	{"Canon:EOS 1500D",          		0x04a9, 0x32e1, PTP_CAP|PTP_CAP_PREVIEW|PTP_DONT_CLOSE_SESSION|PTPBUG_DELETE_SENDS_EVENT},

	/* from Enno at SUSE */
	{"Canon:EOS RP",          		0x04a9, 0x32e2, PTP_CAP|PTP_CAP_PREVIEW|PTP_DONT_CLOSE_SESSION},

	/* https://github.com/gphoto/libgphoto2/issues/316 */
	{"Canon:PowerShot SX740 HS",		0x04a9, 0x32e4, PTP_CAP|PTP_CAP_PREVIEW},

	/*Marc Wetli <wetli@egoshooting.com> */
	{"Canon:EOS M6 Mark II",		0x04a9, 0x32e7, PTP_CAP|PTP_CAP_PREVIEW},

	/* id from timelapse-view */
	{"Canon:EOS 1D X MarkIII",		0x04a9, 0x32e8, PTP_CAP|PTP_CAP_PREVIEW},

	/* Roland Förg <roland.foerg@arcor.de> */
	{"Canon:EOS 250D",			0x04a9, 0x32e9, PTP_CAP|PTP_CAP_PREVIEW},

	/* Matthias <matthias@mail-s.eu> */
	{"Canon:EOS 90D",			0x04a9, 0x32ea, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/gphoto2/issues/347 */
	{"Canon:PowerShot SX70 HS",		0x04a9, 0x32ee, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/614 */
	{"Canon:EOS M200",			0x04a9, 0x32ef, PTP_CAP|PTP_CAP_PREVIEW},
	/* from Thorsten Ludewig via email */
	{"Canon:PowerShot G7 X Mark III",	0x04a9, 0x32f0, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/781 */
	{"Canon:EOS Rebel T8i",			0x04a9, 0x32f1, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/810 */
	{"Canon:EOS 850D",			0x04a9, 0x32f1, PTP_CAP|PTP_CAP_PREVIEW},
	/* from timelapse-view */
	{"Canon:EOS R5",			0x04a9, 0x32f4, PTP_CAP|PTP_CAP_PREVIEW},
	/* Steve Rencontre <steve@rsn-tech.co.uk> */
	{"Canon:EOS R6",			0x04a9, 0x32f5, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/832 */
	{"Canon:EOS R7",			0x04a9, 0x32f7, PTP_CAP|PTP_CAP_PREVIEW},
	/* Marc Wetli */
	{"Canon:EOS R10",			0x04a9, 0x32f8, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/642 */
	{"Canon:EOS M50m2",			0x04a9, 0x32f9, PTP_CAP|PTP_CAP_PREVIEW},
	/* Andreas Jäger */
	{"Canon:EOS R1",            0x04a9, 0x3313, PTP_CAP|PTP_CAP_PREVIEW},
    /* E-mail */
	{"Canon:EOS R3",			0x04a9, 0x32fc, PTP_CAP|PTP_CAP_PREVIEW},
	/* Ingmar Rieger via email */
	{"Canon:EOS R5 C",			0x04a9, 0x3303, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/881 */
	{"Canon:EOS R6m2",			0x04a9, 0x330b, PTP_CAP|PTP_CAP_PREVIEW},
	/* email */
	{"Canon:EOS R8",			0x04a9, 0x330c, PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon:EOS R50",			0x04a9, 0x330d, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/924 */
	{"Canon:EOS R100",			0x04a9, 0x3312, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/1028 */
	{"Canon:EOS 5Rm2",			0x04a9, 0x3314, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/1131 */
	{"Canon:EOS R50 V",			0x04a9, 0x3320, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/1200 */
	{"Canon:EOS R6 Mark III",		0x04a9, 0x3323, PTP_CAP|PTP_CAP_PREVIEW},

	/* Konica-Minolta PTP cameras */
	{"Konica-Minolta:DiMAGE A2 (PTP mode)",        0x132b, 0x0001, 0},
	{"Konica-Minolta:DiMAGE Z2 (PictBridge mode)", 0x132b, 0x0007, 0},
	{"Konica-Minolta:DiMAGE X21 (PictBridge mode)",0x132b, 0x0009, 0},
	{"Konica-Minolta:DiMAGE Z3 (PictBridge mode)", 0x132b, 0x0018, 0},
	{"Konica-Minolta:DiMAGE A200 (PictBridge mode)",0x132b, 0x0019, 0},
	{"Konica-Minolta:DiMAGE Z5 (PictBridge mode)", 0x132b, 0x0022, 0},
	{"Konica-Minolta:DiMAGE Z6 (PictBridge mode)", 0x132b, 0x0033, 0},

	/* Fuji PTP cameras */
	{"Fuji:FinePix S7000",			0x04cb, 0x0142, 0},
	{"Fuji:FinePix A330",			0x04cb, 0x014a, 0},
	/* Hans-Joachim Baader <hjb@pro-linux.de> */
	{"Fuji:FinePix S9500",			0x04cb, 0x018f, 0},
	{"Fuji:FinePix E900",			0x04cb, 0x0193, 0},
	{"Fuji:FinePix F30",			0x04cb, 0x019b, 0},
	/* https://sourceforge.net/tracker/?func=detail&atid=358874&aid=1620750&group_id=8874 */
	{"Fuji:FinePix S6500fd",		0x04cb, 0x01bf, 0},
	/* https://launchpad.net/bugs/89743 */
	{"Fuji:FinePix F20",			0x04cb, 0x01c0, 0},
	/* launchpad 67532 */
	{"Fuji:FinePix F31fd",			0x04cb, 0x01c1, 0},
	/* http://sourceforge.net/tracker/?func=detail&atid=358874&aid=2881948&group_id=8874 */
	{"Fuji:S5 Pro",			        0x04cb, 0x01c3, PTP_CAP},
	{"Fuji:FinePix S5700",			0x04cb, 0x01c4, 0},
	{"Fuji:FinePix F40fd",			0x04cb, 0x01c5, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=1800289&group_id=8874&atid=358874 */
	{"Fuji:FinePix A820",			0x04cb, 0x01c6, 0},
	/* Louis Byrne <louisbyrneca@hotmail.com> */
	{"Fuji:FinePix A610",			0x04cb, 0x01d0, 0},
	/* g4@catking.net */
	{"Fuji:FinePix A800",			0x04cb, 0x01d2, 0},
	/* Gerhard Schmidt <gerd@dg4fac.de> */
	{"Fuji:FinePix A920",			0x04cb, 0x01d3, 0},
	/* Teppo Jalava <tjjalava@gmail.com> */
	{"Fuji:FinePix F50fd",			0x04cb, 0x01d4, 0},
	/* IRC reporter */
	{"Fuji:FinePix S5800",			0x04cb, 0x01d7, 0},
	/* https://sourceforge.net/tracker/?func=detail&atid=108874&aid=1945259&group_id=8874 */
	{"Fuji:FinePix Z100fd",			0x04cb, 0x01d8, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=2017171&group_id=8874&atid=358874 */
	{"Fuji:FinePix S100fs",			0x04cb, 0x01db, 0},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2772199&group_id=8874&atid=358874 */
	{"Fuji:FinePix S1000fd",		0x04cb, 0x01dd, 0},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2203316&group_id=8874&atid=358874 */
	{"Fuji:FinePix F100fd",			0x04cb, 0x01e0, 0},
	/*https://sourceforge.net/tracker/index.php?func=detail&aid=2820380&group_id=8874&atid=358874 */
	{"Fuji:FinePix F200 EXR",		0x04cb, 0x01e4, 0},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=2993118&group_id=8874&atid=358874  */
	{"Fuji:FinePix F60fd",			0x04cb, 0x01e6, 0},
	/* Gerhard Schmidt <gerd@dg4fac.de> */
	{"Fuji:FinePix S2000HD",		0x04cb, 0x01e8, 0},
	{"Fuji:FinePix S1500",			0x04cb, 0x01ef, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=3018889&group_id=8874&atid=358874 */
	{"Fuji:FinePix F70 EXR",		0x04cb, 0x01fa, 0},
	/* http://sourceforge.net/tracker/index.php?func=detail&aid=3111790&group_id=8874&atid=358874 */
	{"Fuji:Fujifilm A220",			0x04cb, 0x01fe, 0},
	/* NoOp <glgxg@sbcglobal.net> */
	{"Fuji:FinePix S1800",			0x04cb, 0x0200, 0},
	/* Luke Symes <allsymes@gmail.com> */
	{"Fuji:FinePix Z35",			0x04cb, 0x0201, 0},
	/* "Steven A. McIntosh" <mcintosh@cotterochan.co.uk> */
	{"Fuji:FinePix S2500HD",		0x04cb, 0x0209, 0},
	/* Erik Hahn <erik_hahn@gmx.de> */
	{"Fuji:FinePix F80EXR",			0x04cb, 0x020e, 0},
	/* salsaman <salsaman@gmail.com> */
	{"Fuji:FinePix Z700EXR",		0x04cb, 0x020d, 0},
	/* https://bugs.launchpad.net/ubuntu/+source/gvfs/+bug/1311953 */
	{"Fuji:FinePix AV-150",			0x04cb, 0x021b, 0},
	/* Gregor Voss <gregor.voss@gmx.de> */
	{"Fuji:FinePix H20EXR",			0x04cb, 0x022d, 0},
	/* https://bugs.launchpad.net/ubuntu/+source/gvfs/+bug/1296275?comments=all  */
	{"Fuji:FinePix T200",			0x04cb, 0x0233, 0},
	/* https://sourceforge.net/tracker/index.php?func=detail&aid=3556692&group_id=8874&atid=108874 */
	{"Fuji:FinePix S2950",			0x04cb, 0x0240, 0},
	/* https://sourceforge.net/p/gphoto/bugs/974/ */
	{"Fuji:FinePix JX370",			0x04cb, 0x0250, 0},
	/* Luis Arias <kaaloo@gmail.com> */
	{"Fuji:FinePix X10",			0x04cb, 0x0263, 0},
	/* https://github.com/gphoto/libgphoto2/issues/1199 */
	{"Fuji:FinePix S4200",			0x04cb, 0x0264, 0},
	/* t.ludewig@gmail.com */
	{"Fuji:FinePix S4300",			0x04cb, 0x0265, 0},
	/* t.ludewig@gmail.com */
	{"Fuji:FinePix X-S1",			0x04cb, 0x026e, 0},
	/* t.ludewig@gmail.com */
	{"Fuji:FinePix HS30EXR",		0x04cb, 0x0271, 0},
	/* Marcel Bonnet <marcelbonnet@gmail.com> */
	{"Fuji:FinePix S2980",			0x04cb, 0x027d, 0},
	/* Michael Martin <mischel88@web.de> */
	{"Fuji:FinePix X-E1",			0x04cb, 0x0283, 0},
	/* t.ludewig@gmail.com */
	{"Fuji:FinePix XF1",			0x04cb, 0x0288, 0},
	/* Steve Dahl <dahl@goshawk.com> */
	{"Fuji:FinePix S4850",			0x04cb, 0x0298, 0},
	/* Larry D. DeMaris" <demarisld@gmail.com> */
	{"Fuji:FinePix SL1000",			0x04cb, 0x029c, 0},
	/* t.ludewig@gmail.com */
	{"Fuji:FinePix X20",			0x04cb, 0x02a6, 0},
	/* https://sourceforge.net/p/libmtp/bugs/1040/ */
	{"Fuji:Fujifilm X-E2",			0x04cb, 0x02b5, 0},
	/* https://github.com/gphoto/libgphoto2/issues/283 */
	{"Fuji:Fujifilm X-M1",			0x04cb, 0x02b6, 0},
	/* luigiwriter2@gmail.com */
	{"Fuji:FinePix S8600 ",			0x04cb, 0x02b9, 0},
	/* https://github.com/gphoto/libgphoto2/issues/281 */
	{"Fuji:Fujifilm X70",			0x04cb, 0x02ba, 0},
	/* Vladimir K <enewsletters@inbox.ru>, https://github.com/gphoto/libgphoto2/issues/283 */
	{"Fuji:Fujifilm X-T1",			0x04cb, 0x02bf, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/281 */
	{"Fuji:Fujifilm X30",			0x04cb, 0x02c1, 0},
	/* https://sourceforge.net/p/gphoto/feature-requests/464/ */
	{"Fuji:Fujifilm X-A2",			0x04cb, 0x02c6, 0},
	/* https://github.com/gphoto/libgphoto2/issues/32 */
	{"Fuji:Fujifilm X-T10",			0x04cb, 0x02c8, 0},
	/* with new updated firmware 4.0, https://github.com/gphoto/libgphoto2/issues/220 */
	{"Fuji:Fujifilm X-Pro2",		0x04cb, 0x02cb, PTP_CAP|PTP_CAP_PREVIEW},
	/* with new updated firmware 1.1 */
	{"Fuji:Fujifilm X-T2",			0x04cb, 0x02cd, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/283 */
	{"Fuji:Fujifilm X100F",			0x04cb, 0x02d1, 0},
	/* https://github.com/gphoto/libgphoto2/issues/133 */
	{"Fuji:GFX 50 S",			0x04cb, 0x02d3, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/170 */
	{"Fuji:Fujifilm X-T20",			0x04cb, 0x02d4, 0},
	/* Рустем Валиев <rustvt@gmail.com> */
	{"Fuji:Fujifilm X-A5",			0x04cb, 0x02d5, 0},
	/* Daniel Queen <dqueen510@gmail.com> */
	/* USB Raw Converter/Backup Restore mode, firmware version 1.20 or newer */
	{"Fuji:Fujifilm X-E3",			0x04cb, 0x02d6, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/283 */
	{"Fuji:Fujifilm X-H1",			0x04cb, 0x02d7, PTP_CAP|PTP_CAP_PREVIEW},
	/* Seth Cohen <forwardthinking.llc@gmail.com> */
	{"Fuji:GFX 50 R",			0x04cb, 0x02dc, PTP_CAP|PTP_CAP_PREVIEW},
	/* Stefan Weiberg at SUSE */
	{"Fuji:Fujifilm X-T3",			0x04cb, 0x02dd, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/gphoto2/issues/256 */
	{"Fuji:Fujifilm GFX100",		0x04cb, 0x02de, PTP_CAP|PTP_CAP_PREVIEW},
	/* Bruno Filho at SUSE (currently not working with capture, but shows variables) */
	/* so far looks like the low end X-T30 does not support tethering, https://www.dpreview.com/forums/thread/4451199 */
	{"Fuji:Fujifilm X-T30",			0x04cb, 0x02e3, PTP_CAP_PREVIEW},
	/* via email to gphoto-devel on Apr 2 2021 */
	{"Fuji:Fujifilm X-Pro3",		0x04cb, 0x02e4, PTP_CAP|PTP_CAP_PREVIEW},
	{"Fuji:Fujifilm X100V",			0x04cb, 0x02e5, PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/505 */
	{"Fuji:Fujifilm X-T4",			0x04cb, 0x02e6, PTP_CAP|PTP_CAP_PREVIEW},
	/* via email */
	{"Fuji:Fujifilm X-E4",			0x04cb, 0x02e8, 0},
	/* via https://sourceforge.net/p/gphoto/feature-requests/491/ */
	{"Fuji:Fujifilm GFX 100S (2nd)",	0x04cb, 0x02e9, PTP_CAP|PTP_CAP_PREVIEW},
	/* via timelapse-view */
	{"Fuji:Fujifilm GFX 100S",		0x04cb, 0x02ea, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/603 */
	{"Fuji:Fujifilm X-S10",			0x04cb, 0x02ea, PTP_CAP_PREVIEW},	/* only webcam mode apparently */
	/* email */
	{"Fuji:Fujifilm X-H2S",			0x04cb, 0x02f0, 0},
	{"Fuji:Fujifilm X-H2",			0x04cb, 0x02f2, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/888 */
	{"Fuji:Fujifilm X-T5",			0x04cb, 0x02fc, PTP_CAP|PTP_CAP_PREVIEW},
	/* via email */
	{"Fuji:Fujifilm GFX100 II",		0x04cb, 0x02fe, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/964 */
	{"Fuji:Fujifilm X100VI",		0x04cb, 0x0305, 0},
	/* Capture when camera set in Tether. */
	{"Fuji:Fujifilm X-M5",			0x04cb, 0x030c, PTP_CAP|PTP_CAP_PREVIEW},
	/* No capture support. */
	{"Fuji:Fujifilm X-E5",			0x04cb, 0x0313, 0},

	{"Ricoh:Caplio R5 (PTP mode)",          0x05ca, 0x0110, 0},
	{"Ricoh:Caplio GX (PTP mode)",          0x05ca, 0x0325, 0},
	{"Sea & Sea:5000G (PTP mode)",		0x05ca, 0x0327, 0},
	/* Michael Steinhauser <mistr@online.de> */
	{"Ricoh:Caplio R1v (PTP mode)",		0x05ca, 0x032b, 0},
	{"Ricoh:Caplio R3 (PTP mode)",          0x05ca, 0x032f, 0},
	/* Arthur Butler <arthurbutler@otters.ndo.co.uk> */
	{"Ricoh:Caplio RR750 (PTP mode)",	0x05ca, 0x033d, 0},
	/* Gerald Pfeifer at SUSE */
	{"Sea & Sea:2G (PTP mode)",		0x05ca, 0x0353, 0},

	/* Marcus Meissner */
	{"Ricoh:Theta m15 (PTP mode)",		0x05ca, 0x0365, 0},

	/* "Lacy Rhoades" <lacy@colordeaf.net> */
	{"Ricoh:Theta S (PTP mode)",		0x05ca, 0x0366, 0},
	{"Ricoh:Theta SC (PTP mode)",		0x05ca, 0x0367, 0},

	/* https://github.com/libmtp/libmtp/pull/68  */
	{"Ricoh:Theta V (PTP mode)",		0x05ca, 0x0368, 0},
	{"Ricoh:Theta Z1 (PTP mode)",		0x05ca, 0x036d, 0},

	/* Rollei dr5  */
	{"Rollei:dr5 (PTP mode)",               0x05ca, 0x220f, 0},

	/* Ricoh Caplio GX 8 */
	{"Ricoh:Caplio GX 8 (PTP mode)",        0x05ca, 0x032d, 0},

	/* Arda Kaan <ardakaan@gmail.com> */
	{"Ricoh:WG-M2 (PTP mode)",        	0x25fb, 0x210b, 0},
	/* https://github.com/gphoto/libgphoto2/issues/1099 */
	{"Ricoh:GR III (PTP mode)",        	0x25fb, 0x210f, 0},
	/* https://github.com/libmtp/libmtp/issues/148 */
	{"Ricoh:GR IIIx (PTP mode)",        	0x25fb, 0x2115, 0},

	/* Pentax cameras */
	{"Pentax:Optio 43WR",                   0x0a17, 0x000d, 0},
	/* Stephan Barth at SUSE */
	{"Pentax:Optio W90",                    0x0a17, 0x00f7, 0},

	/* gphoto:feature-requests 452. yes, weird vendor. */
	{"Pentax:K3 (PTP Mode)",		0x25fb, 0x0165, 0},
	/* https://github.com/gphoto/gphoto2/issues/469 */
	{"Pentax:K1 (PTP Mode)",		0x25fb, 0x0179, 0},
	/* https://github.com/gphoto/gphoto2/issues/459 */
	{"Pentax:K3 II (PTP Mode)",		0x25fb, 0x017b, 0},
	/* Keld Henningsen <drawsacircle@hotmail.com */
	{"Pentax:K70 (PTP Mode)",		0x25fb, 0x017d, 0},

	/* via email to gphoto-devel */
	{"Pentax:KP (PTP Mode)",		0x25fb, 0x017f, 0},
	/* Pentax K-3 Mark III Monochrome, USB setting: MTP */
	{"Pentax:K-3 Mark III Monochrome (PTP Mode)", 0x25fb, 0x018f, 0},
	/* Ian Morgan <github@morgan-multinational.co.uk> */
	{"Pentax:K-1 Mark II (PTP mode)",	0x25fb, 0x0183, 0},
	/* The K-1 II declares a PID *pair* in its own firmware image
	 * (fwdc240b.bin v2.51, offset 0x95f7c: "fb25 8201 310a 8301").  The
	 * first ID is the body's *mass storage* PID and the second is its PTP
	 * PID -- the same split as every other Pentax body in this table:
	 * K-1 0x0178/0x0179, KP 0x017e/0x017f, K-70 0x017c/0x017d,
	 * K-3 II 0x017a/0x017b, K-3 0x0164/0x0165, K-01 0x0130/0x0131.  In
	 * each pair the first ID is the one camlibs/pentax claims for MSC/SCSI
	 * access (see its "in MSC mode, which is used by usbscsi" note against
	 * 0x0182) and the second is the PTP ID listed here.
	 *
	 * A K-1 II presenting 0x0182 is therefore in MSC mode.  This row exists
	 * so such a body is *named* rather than reported as "no camera": before
	 * it, a 0x0182 attachment autodetected to nothing and the host fell back
	 * to hardcoded K-3 III abilities (o-v12n, 2026-09-24) -- the wrong model
	 * with no diagnostic.  Whether PTP init then succeeds depends on whether
	 * the body also exposes a PTP interface in that mode; it may well not,
	 * in which case the outcome is a PTP error against the *correct* model,
	 * which is still a strictly better diagnostic.  Full vendor control
	 * needs the camera in the USB mode that enumerates 0x0183.  See
	 * benro-polaris-firmware-patcher #179.
	 *
	 * The name differs from the row above only by the parenthesised USB-ID
	 * qualifier because tests/test-camera-list.c rejects duplicate model
	 * names; it keeps the "Pentax" and "K-1 Mark II" tokens intact for
	 * model matching. */
	{"Pentax:K-1 Mark II (MSC mode, USB id 0182)",	0x25fb, 0x0182, 0},
	{"Pentax:K-3 Mark III (MTP mode)",	0x25fb, 0x0189, 0},
	/* 645D PTP PID; also used by the legacy K-01 (SCSI camlib). */
	{"Pentax:645D (PTP Mode)",		0x25fb, 0x0130, 0},
	/* K-01 in its native PTP/MTP USB mode (hardware-confirmed 2026-08-22).
	 * Generic PTP only: IT2 never supported this body and the legacy SCSI
	 * path needs MSC mode (0x0130). */
	{"Pentax:K-01 (PTP Mode)",		0x25fb, 0x0131, 0},
	/* 645Z PIDs extracted from its own firmware image (fwdc224b.bin v1.30,
	 * header pattern "fb25 <pid1> <pid2>" — same layout as KP where the
	 * second PID is the confirmed PTP PID). Hardware confirmation pending. */
	{"Pentax:645Z (PTP Mode)",		0x25fb, 0x0167, 0},
	/* KF PIDs extracted from its own firmware image (fwdc245b.bin v1.33),
	 * same header pattern as KP/645Z. Hardware confirmation pending. */
	{"Pentax:KF (PTP Mode)",		0x25fb, 0x018e, 0},

	{"Sanyo:VPC-C5 (PTP mode)",             0x0474, 0x0230, 0},
	/* https://github.com/gphoto/libgphoto2/issues/497 */
	{"Sanyo:VPC-FH1 (PTP mode)",            0x0474, 0x02e5, 0},

	/* from Mike Meyer <mwm@mired.org>. Does not support MTP. */
	{"Apple:iPhone (PTP mode)",		0x05ac, 0x1290, 0},
	/* IRC reporter adjusted info */
	{"Apple:iPod Touch (PTP mode)",		0x05ac, 0x1291, 0},
	/* irc reporter. MTP based. */
	{"Apple:iPhone 3G (PTP mode)",		0x05ac, 0x1292, 0},
	/* Marco Michna at SUSE */
	{"Apple:iPod Touch 2G (PTP mode)",	0x05ac, 0x1293, 0},
	/* Mark Lehrer <mark@knm.org> */
	{"Apple:iPhone 3GS (PTP mode)",		0x05ac, 0x1294, 0},

	/* Rasmus P */
	{"Apple:iPhone 4 (PTP mode)",		0x05ac, 0x1297, 0},

	{"Apple:iPod Touch 3rd Gen (PTP mode)",	0x05ac, 0x1299, 0},
	{"Apple:iPad (PTP mode)",		0x05ac, 0x129a, 0},

	/* Don Cohen <don-sourceforge-xxzw@isis.cs3-inc.com> */
	{"Apple:iPhone 4S (PTP mode)",		0x05ac, 0x12a0, 0},

	/* grinchdee@gmail.com */
	{"Apple:iPhone 5 (PTP mode)",		0x05ac, 0x12a8, 0},

	/* chase.thunderstrike@gmail.com */
	{"Apple:iPad Air",			0x05ac, 0x12ab, 0},

	/* https://sourceforge.net/tracker/index.php?func=detail&aid=1869653&group_id=158745&atid=809061 */
	{"Pioneer:DVR-LX60D",			0x08e4, 0x0142, 0},

	/* https://sourceforge.net/tracker/index.php?func=detail&aid=1680029&group_id=8874&atid=108874 */
	{"Nokia:N73",				0x0421, 0x0488, 0},

	/* gbakos@astro.princeton.edu */
	{"Samsung:NX1",				0x04e8,	0x140c, 0},
	/* IRC reporter */
	{"Samsung:S5620",			0x04e8,	0x684a, 0},

	/* Israel Barrientos <jbarrien@gmail.com> */
	{"Samsung:NX1000",			0x04e8,	0x1384, 0},

	/* This is a camera ... reported by TAN JIAN QI <JQTAN1@e.ntu.edu.sg */
	{"Samsung:EK-GC100",			0x04e8,	0x6866, 0},

	
	/* https://sourceforge.net/p/libmtp/bugs/1950/ */
	{"TOPDON:TC004 Mini",			0x3474,	0x0020, 0},

	/* 522903503@qq.com */
	{"Sigma:fp",				0x1003,	0xc432, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/882 */
	{"Sigma:fp L",				0x1003,	0xc442, PTP_CAP|PTP_CAP_PREVIEW},

	/* Bernhard Wagner <me@bernhardwagner.net> */
	{"Leica:M9",				0x1a98,	0x0002, PTP_CAP},
	/* Christopher Kao <christopherkao@icloud.com> */
	{"Leica:SL (Typ 601)",			0x1a98,	0x2041, PTP_CAP|PTP_CAP_PREVIEW},
	/* https://github.com/gphoto/libgphoto2/issues/1098 */
	{"Leica:M11 Monochrom",			0x1a98,	0x2083, PTP_CAP},
	/* https://github.com/gphoto/gphoto2/issues/601 */
	{"Leica:Q3",				0x1a98,	0x2376, PTP_CAP|PTP_CAP_PREVIEW|PTP_NO_CAPTURE_COMPLETE},
	/* https://github.com/gphoto/libgphoto2/issues/1203 */
	{"Leica:SL3",				0x1a98,	0x2382, PTP_CAP|PTP_CAP_PREVIEW|PTP_NO_CAPTURE_COMPLETE},

	/* https://github.com/gphoto/libgphoto2/issues/105 */
	{"Parrot:Sequoia",			0x19cf,	0x5039, PTP_CAP},

	{"GoPro:HERO" ,				0x2672, 0x000c, 0},
	{"GoPro:HERO4 Silver" , 		0x2672, 0x000d, 0 },

	/* https://sourceforge.net/p/gphoto/support-requests/130/ */
	{"GoPro:HERO 4",			0x2672,	0x000e, 0},
	/* Tomas Zigo <tomas.zigo@slovanet.sk> */
	{"GoPro:HERO 3+",			0x2672,	0x0011, 0},
	/* https://sourceforge.net/u/drzap/libmtp/ci/39841e9a15ed250a0121ae4a139b2a950a07f08c/ */
	{"GoPro:HERO +",			0x2672,	0x0021, 0},
	/* from libmtp */
	{"GoPro:HERO5 Black",			0x2672, 0x0027, 0},
	{"GoPro:HERO5 Session",			0x2672, 0x0029, 0},

	/* https://sourceforge.net/p/libmtp/feature-requests/239/ */
	{"GoPro:HERO6 Black",			0x2672, 0x0037, 0},
	/* Rasmus Larsson <larsson.rasmus@gmail.com> */
	{"GoPro:HERO7 White",			0x2672, 0x0042, 0},
	/* Marcus Meissner */
	{"GoPro:HERO7 Silver",			0x2672, 0x0043, 0},
	/* https://sourceforge.net/p/libmtp/feature-requests/284/ */
	{"GoPro:HERO7 Black",			0x2672, 0x0047, 0},
	/* https://sourceforge.net/p/libmtp/bugs/1858/ */
	{"GoPro:HERO8 Black",			0x2672, 0x0049, 0},
	/* https://github.com/libmtp/libmtp/issues/225 */
	{"GoPro:Max",				0x2672, 0x004b, 0},
	{"GoPro:HERO9 Black",			0x2672, 0x004D, 0},
	/* https://github.com/libmtp/libmtp/issues/103 */
	{"GoPro:HERO10 Black",			0x2672, 0x0056, 0},
	/* https://github.com/libmtp/libmtp/issues/136 */
	{"GoPro:HERO11 Black",			0x2672, 0x0059, 0},
	/* https://github.com/libmtp/libmtp/issues/162 */
	{"GoPro:HERO11 Black mini",		0x2672, 0x005a, 0},
#endif
};

static struct {
	const char *model;
	unsigned long device_flags;
} ptpip_models[] = {
	{"PTP/IP Camera"	, PTP_CAP|PTP_CAP_PREVIEW},
	{"Ricoh Theta (WLAN)"	, PTP_CAP},
	{"Nikon DSLR (WLAN)"	, PTP_CAP|PTP_CAP_PREVIEW},
	{"Nikon 1 (WLAN)"	, PTP_CAP|PTP_CAP_PREVIEW},
	{"Canon EOS (WLAN)"	, PTP_CAP|PTP_CAP_PREVIEW},
	{"Fuji X (WLAN)"	, PTP_CAP|PTP_CAP_PREVIEW},
};

#include "device-flags.h"
static struct {
	const char *vendor;
	unsigned short usb_vendor;
	const char *model;
	unsigned short usb_product;
	unsigned long flags;
} mtp_models[] = {
#ifndef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
#include "music-players.h"
#endif
};

static struct {
	uint16_t	format_code;
	uint16_t	vendor_code;
	const char *txt;
} object_formats[] = {
	{PTP_OFC_Undefined,		0, "application/x-unknown"},
	{PTP_OFC_Association,		0, "application/x-association"},
	{PTP_OFC_Script,		0, "application/x-script"},
	{PTP_OFC_Executable,		0, "application/octet-stream"},
	{PTP_OFC_Text,			0, GP_MIME_TXT},
	{PTP_OFC_HTML,			0, "text/html"},
	{PTP_OFC_DPOF,			0, "text/plain"},
	{PTP_OFC_AIFF,			0, "audio/x-aiff"},
	{PTP_OFC_WAV,			0, GP_MIME_WAV},
	{PTP_OFC_MP3,			0, "audio/mpeg"},
	{PTP_OFC_AVI,			0, GP_MIME_AVI},
	{PTP_OFC_MPEG,			0, "video/mpeg"},
	{PTP_OFC_ASF,			0, "video/x-ms-asf"},
	{PTP_OFC_QT,			0, "video/quicktime"},
	{PTP_OFC_EXIF_JPEG,		0, GP_MIME_JPEG},
	{PTP_OFC_TIFF_EP,		0, "image/x-tiffep"},
	{PTP_OFC_FlashPix,		0, "image/x-flashpix"},
	{PTP_OFC_BMP,			0, GP_MIME_BMP},
	{PTP_OFC_CIFF,			0, "image/x-ciff"},
	{PTP_OFC_Undefined_0x3806,	0, "application/x-unknown"},
	{PTP_OFC_GIF,			0, "image/gif"},
	{PTP_OFC_JFIF,			0, GP_MIME_JPEG},
	{PTP_OFC_PCD,			0, "image/x-pcd"},
	{PTP_OFC_PICT,			0, "image/x-pict"},
	{PTP_OFC_PNG,			0, GP_MIME_PNG},
	{PTP_OFC_Undefined_0x380C,	0, "application/x-unknown"},
	{PTP_OFC_TIFF,			0, GP_MIME_TIFF},
	{PTP_OFC_TIFF_IT,		0, "image/x-tiffit"},
	{PTP_OFC_JP2,			0, "image/x-jpeg2000bff"},
	{PTP_OFC_JPX,			0, "image/x-jpeg2000eff"},
	{PTP_OFC_DNG,			0, "image/x-adobe-dng"},
	{PTP_OFC_MTP_MP4,		0, "video/mp4"},

	{PTP_OFC_MTP_OGG,		PTP_VENDOR_MICROSOFT, "application/ogg"},
	{PTP_OFC_MTP_FLAC,		PTP_VENDOR_MICROSOFT, "audio/x-flac"},
	{PTP_OFC_MTP_MP2,		PTP_VENDOR_MICROSOFT, "video/mpeg"},
	{PTP_OFC_MTP_M4A,		PTP_VENDOR_MICROSOFT, "audio/x-m4a"},
	{PTP_OFC_MTP_3GP,		PTP_VENDOR_MICROSOFT, "audio/3gpp"},
	{PTP_OFC_MTP_WMV,		PTP_VENDOR_MICROSOFT, "video/x-wmv"},
	{PTP_OFC_MTP_WMA,		PTP_VENDOR_MICROSOFT, "audio/x-wma"},
	{PTP_OFC_MTP_WMV,		PTP_VENDOR_MICROSOFT, "video/x-ms-wmv"},
	{PTP_OFC_MTP_WMA,		PTP_VENDOR_MICROSOFT, "audio/x-ms-wma"},
	{PTP_OFC_MTP_AAC,		PTP_VENDOR_MICROSOFT, "audio/MP4A-LATM"},
	{PTP_OFC_MTP_XMLDocument,	PTP_VENDOR_MICROSOFT, "text/xml"},
	{PTP_OFC_MTP_MSWordDocument,	PTP_VENDOR_MICROSOFT, "application/msword"},
	{PTP_OFC_MTP_MSExcelSpreadsheetXLS, PTP_VENDOR_MICROSOFT, "vnd.ms-excel"},
	{PTP_OFC_MTP_MSPowerpointPresentationPPT, PTP_VENDOR_MICROSOFT, "vnd.ms-powerpoint"},
	{PTP_OFC_MTP_vCard2,		PTP_VENDOR_MICROSOFT, "text/directory"},
	{PTP_OFC_MTP_vCard3,		PTP_VENDOR_MICROSOFT, "text/directory"},
	{PTP_OFC_MTP_vCalendar1,	PTP_VENDOR_MICROSOFT, "text/calendar"},
	{PTP_OFC_MTP_vCalendar2,	PTP_VENDOR_MICROSOFT, "text/calendar"},
	{PTP_OFC_CANON_CRW,		PTP_VENDOR_CANON, "image/x-canon-cr2"},
	{PTP_OFC_CANON_CRW3,		PTP_VENDOR_CANON, "image/x-canon-cr2"},
	{PTP_OFC_CANON_CR3,		PTP_VENDOR_CANON, "image/x-canon-cr3"},
	{PTP_OFC_CANON_MOV,		PTP_VENDOR_CANON, "video/quicktime"},
	{PTP_OFC_CANON_CHDK_CRW,	PTP_VENDOR_CANON, "image/x-canon-cr2"},
	{PTP_OFC_SONY_RAW,		PTP_VENDOR_SONY, GP_MIME_ARW},
	{PTP_OFC_SONY_MPO,		PTP_VENDOR_SONY, GP_MIME_MPO},
	{PTP_OFC_FUJI_RAF,		PTP_VENDOR_FUJI, GP_MIME_RAF},
	{0,				0, NULL}
};

static int
set_mimetype (CameraFile *file, uint16_t vendorcode, uint16_t ofc)
{
	int i;

	for (i = 0; object_formats[i].format_code; i++) {
		if (object_formats[i].vendor_code && /* 0 means generic */
		    (object_formats[i].vendor_code != vendorcode))
			continue;
		if (object_formats[i].format_code != ofc)
			continue;
		return gp_file_set_mime_type (file, object_formats[i].txt);
	}
	GP_LOG_D ("Failed to find mime type for %04x", ofc);
	return gp_file_set_mime_type (file, "application/x-unknown");
}

static void
strcpy_mime(char * dest, uint16_t vendor_code, uint16_t ofc) {
	int i;

	for (i = 0; object_formats[i].format_code; i++) {
		if (object_formats[i].vendor_code && /* 0 means generic */
		    (object_formats[i].vendor_code != vendor_code))
			continue;
		if (object_formats[i].format_code == ofc) {
			strcpy(dest, object_formats[i].txt);
			return;
		}
	}
	GP_LOG_D ("Failed to find mime type for %04x", ofc);
	strcpy(dest, "application/x-unknown");
}

static uint32_t
get_mimetype (Camera *camera, CameraFile *file, uint16_t vendor_code)
{
	int i;
	const char *mimetype;

	gp_file_get_mime_type (file, &mimetype);
	for (i = 0; object_formats[i].format_code; i++) {
		if (object_formats[i].vendor_code && /* 0 means generic */
		    (object_formats[i].vendor_code != vendor_code))
			continue;
		if (!strcmp(mimetype,object_formats[i].txt))
			return (object_formats[i].format_code);
	}
	GP_LOG_D ("Failed to find mime type for %s", mimetype);
	return (PTP_OFC_Undefined);
}

static void
#ifdef __GNUC__
__attribute__((__format__(printf,2,0)))
#endif
ptp_debug_func (void *data, const char *format, va_list args)
{
	gp_logv (GP_LOG_DEBUG, "ptp", format, args);
}

static void
#ifdef __GNUC__
__attribute__((__format__(printf,2,0)))
#endif
ptp_error_func (void *data, const char *format, va_list args)
{
	PTPData *ptp_data = data;
	char buf[2048];

	vsnprintf (buf, sizeof (buf), format, args);
	gp_context_error (ptp_context_get (ptp_data), "%s", buf);
}

static int
is_mtp_capable(Camera *camera) {
	PTPParams *params = &camera->pl->params;
	switch (params->deviceinfo.VendorExtensionID)
	{
	case PTP_VENDOR_CANON:
	case PTP_VENDOR_MICROSOFT:
		return 1;
	default: break;
	}

	/* these are also lowercase. */
	if (params->deviceinfo.Manufacturer && !strcmp(params->deviceinfo.Manufacturer,"motorola"))
		return 1;
	/*
	if (camera->pl->bugs & PTP_MTP)
		return 1;
	*/
	return 0;
}

static void
pentax_identify_supported_model (PTPParams *params, const CameraAbilities *abilities)
{
	memset (&params->pentax, 0, sizeof (params->pentax));
	if (!abilities)
		return;
	params->pentax.usb_product = abilities->usb_product;
	params->pentax.supported_model = pentax_lookup_model (
		abilities->usb_vendor, abilities->usb_product, params->deviceinfo.Model,
		&params->pentax.model_no, &params->pentax.vendor_ext_version);
}

static uint16_t
pentax_restore_live_view (PTPParams *params, int force_teardown)
{
	PTPPropValue value;
	uint16_t ret = PTP_RC_OK;

	if (params->inliveview) {
		if (!params->pentax.live_view_original_valid) {
			/* No pre-preview observation exists: read the camera's
			 * current d035 value now rather than writing an
			 * unobserved default (issue #24). */
			value.u8 = 0;
			ret = ptp_getdevicepropvalue (params,
				PTP_DPC_PENTAX_UsbLiveViewMode, &value, PTP_DTC_UINT8);
			if (ret == PTP_RC_OK) {
				params->pentax.live_view_original_value = value.u8;
				params->pentax.live_view_original_valid = 1;
			} else {
				GP_LOG_E ("could not read d035 for live view restore "
					"(0x%04x); leaving PC-LV untouched", ret);
				return ret;
			}
		}
		value.u8 = params->pentax.live_view_original_valid ?
			params->pentax.live_view_original_value : 0;
		/* Research harness: keep_live_view leaves PC-LV running across
		 * calls; the session owner is responsible for restoring.
		 * Session teardown (camera_exit) overrides that policy so the
		 * camera never stays in PC-LV after the controlling process
		 * disconnects (issue #29). */
		if ((value.u8 != 1 && !params->pentax.keep_live_view) ||
		    force_teardown) {
			ret = ptp_setdevicepropvalue (params,
				PTP_DPC_PENTAX_UsbLiveViewMode, &value, PTP_DTC_UINT8);
			if (ret == PTP_RC_OK) {
				params->inliveview = 0;
				params->pentax.live_view_original_value = 0;
				params->pentax.live_view_original_valid = 0;
			} else if (force_teardown) {
				GP_LOG_E ("teardown d035 restore failed with 0x%04x; "
					"retaining bookkeeping for reconnect recovery",
					ret);
			}
		}
		/* When keep_live_view skips the SET the camera is still live:
		 * retain inliveview and the original-value bookkeeping so a
		 * later restore (or camera_exit teardown) still has accurate
		 * state (issue #14). */
	}
	return ret;
}

/* pentax_pid_is_research_capable() now lives in pentax-utils.[ch] so the R0
 * containment rule is unit-tested without hardware (issue #43). */

int
camera_abilities (CameraAbilitiesList *list)
{
	unsigned int i;
	CameraAbilities a;

	for (i = 0; i < ARRAYSIZE(models); i++) {
		memset(&a, 0, sizeof(a));
		strcpy (a.model, models[i].model);
		a.status		= GP_DRIVER_STATUS_PRODUCTION;
		a.port			= GP_PORT_USB;
		a.speed[0]		= 0;
		a.usb_vendor		= models[i].usb_vendor;
		a.usb_product		= models[i].usb_product;
		a.device_type		= GP_DEVICE_STILL_CAMERA;
		a.operations		= GP_OPERATION_NONE;

		/* for now */
		if (models[i].device_flags & PTP_OLYMPUS_XML)
			a.status	= GP_DRIVER_STATUS_EXPERIMENTAL;

		if (models[i].device_flags & PTP_CAP) {
			a.operations |= GP_OPERATION_CAPTURE_IMAGE | GP_OPERATION_CONFIG;

			/* Only Nikon *D* and *Z* cameras for now -Marcus */
			if (	(models[i].usb_vendor == 0x4b0) &&
				(strchr(models[i].model,'D') || strchr(models[i].model,'Z'))
			)
				a.operations |= GP_OPERATION_TRIGGER_CAPTURE;
			/* Also enable trigger capture for EOS capture */
			if (	(models[i].usb_vendor == 0x4a9) &&
				(strstr(models[i].model,"EOS") || strstr(models[i].model,"Rebel"))
			)
				a.operations |= GP_OPERATION_TRIGGER_CAPTURE;

			/* Enable for Panasonic */
			if (models[i].usb_vendor == 0x04da)
				a.operations |= GP_OPERATION_TRIGGER_CAPTURE;

			/* Sony Alpha are also trigger capture capable */
			if (	models[i].usb_vendor == 0x54c)
				a.operations |= GP_OPERATION_TRIGGER_CAPTURE;

			/* Olympus test  trigger capture capable */
			if (	models[i].usb_vendor == 0x7b4)
				a.operations |= GP_OPERATION_TRIGGER_CAPTURE;
#if 0
			/* SX 100 IS ... works in sdram, not in card mode */
			if (	(models[i].usb_vendor == 0x4a9) &&
				(models[i].usb_product == 0x315e)
			)
				a.operations |= GP_OPERATION_TRIGGER_CAPTURE;
#endif
		}
		if (models[i].device_flags & PTP_CAP_PREVIEW)
			a.operations |= GP_OPERATION_CAPTURE_PREVIEW;
#ifdef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
		/* Research builds only: advertise capture for the vendor Pentax
		 * bodies with an exact IT2 model path (R0 containment keeps them
		 * suppressed in public builds). Hardware qualification is tracked
		 * separately; see DEVELOPMENT_PLAN.md R0.
		 */
		if ((models[i].usb_vendor == 0x25fb) &&
		    pentax_pid_is_research_capable (models[i].usb_product)) {
			a.operations |= GP_OPERATION_CAPTURE_IMAGE |
					GP_OPERATION_CAPTURE_PREVIEW |
					GP_OPERATION_CONFIG;
		}
#endif
		a.file_operations	= GP_FILE_OPERATION_PREVIEW |
					GP_FILE_OPERATION_DELETE;
		a.folder_operations	= GP_FOLDER_OPERATION_PUT_FILE |
					GP_FOLDER_OPERATION_MAKE_DIR |
					GP_FOLDER_OPERATION_REMOVE_DIR;
		if (models[i].usb_vendor == 0x4b0) {
			/* make it clear nikons cannot upload */
			a.folder_operations	&= ~GP_FOLDER_OPERATION_PUT_FILE;
		}
		CR (gp_abilities_list_append (list, a));
	}
	for (i = 0; i < ARRAYSIZE(mtp_models); i++) {
		memset(&a, 0, sizeof(a));
		sprintf (a.model, "%s:%s", mtp_models[i].vendor, mtp_models[i].model);
		a.status		= GP_DRIVER_STATUS_PRODUCTION;
		a.port			= GP_PORT_USB;
		a.speed[0]		= 0;
		a.usb_vendor		= mtp_models[i].usb_vendor;
		a.usb_product		= mtp_models[i].usb_product;
		a.operations		= GP_OPERATION_NONE;
		a.device_type		= GP_DEVICE_AUDIO_PLAYER;
		a.file_operations	= GP_FILE_OPERATION_DELETE;
		a.folder_operations	= GP_FOLDER_OPERATION_PUT_FILE |
					GP_FOLDER_OPERATION_MAKE_DIR |
					GP_FOLDER_OPERATION_REMOVE_DIR;
		CR (gp_abilities_list_append (list, a));
	}

	memset(&a, 0, sizeof(a));
	strcpy(a.model, "USB PTP Class Camera");
	a.status = GP_DRIVER_STATUS_TESTING;
	a.port   = GP_PORT_USB;
	a.speed[0] = 0;
	a.usb_class = 6;
	a.usb_subclass = 1;
	a.usb_protocol = 1;
	a.operations =	GP_OPERATION_CAPTURE_IMAGE | /*GP_OPERATION_TRIGGER_CAPTURE |*/
			GP_OPERATION_CAPTURE_PREVIEW |
			GP_OPERATION_CONFIG;
	a.file_operations   = GP_FILE_OPERATION_PREVIEW|
				GP_FILE_OPERATION_DELETE;
	a.folder_operations = GP_FOLDER_OPERATION_PUT_FILE
		| GP_FOLDER_OPERATION_MAKE_DIR |
		GP_FOLDER_OPERATION_REMOVE_DIR;
	a.device_type       = GP_DEVICE_STILL_CAMERA;
	CR (gp_abilities_list_append (list, a));
	memset(&a, 0, sizeof(a));
	strcpy(a.model, "MTP Device");
	a.status = GP_DRIVER_STATUS_TESTING;
	a.port   = GP_PORT_USB;
	a.speed[0] = 0;
	a.usb_class = 666;
	a.usb_subclass = -1;
	a.usb_protocol = -1;
	a.operations        = GP_OPERATION_NONE;
	a.file_operations   = GP_FILE_OPERATION_DELETE;
	a.folder_operations = GP_FOLDER_OPERATION_PUT_FILE
		| GP_FOLDER_OPERATION_MAKE_DIR |
		GP_FOLDER_OPERATION_REMOVE_DIR;
	a.device_type       = GP_DEVICE_AUDIO_PLAYER;
	CR (gp_abilities_list_append (list, a));

	for (i = 0; i < ARRAYSIZE(ptpip_models); i++) {
		memset(&a, 0, sizeof(a));
		strcpy(a.model, ptpip_models[i].model);
		a.status 		= GP_DRIVER_STATUS_TESTING;
		if (strstr(ptpip_models[i].model,"Fuji"))
			a.status 		= GP_DRIVER_STATUS_EXPERIMENTAL;
		a.port   		= GP_PORT_PTPIP;
		a.operations 		= GP_OPERATION_CONFIG;
		if (ptpip_models[i].device_flags & PTP_CAP)
			a.operations 	|= GP_OPERATION_CAPTURE_IMAGE;
		if (ptpip_models[i].device_flags & PTP_CAP_PREVIEW)
			a.operations 	|= GP_OPERATION_CAPTURE_PREVIEW;
		a.file_operations   =	GP_FILE_OPERATION_PREVIEW	|
					GP_FILE_OPERATION_DELETE;
		a.folder_operations =	GP_FOLDER_OPERATION_PUT_FILE	|
					GP_FOLDER_OPERATION_MAKE_DIR	|
					GP_FOLDER_OPERATION_REMOVE_DIR;
		a.device_type       = GP_DEVICE_STILL_CAMERA;
		CR (gp_abilities_list_append (list, a));
	}

	return (GP_OK);
}

int
camera_id (CameraText *id)
{
	strcpy (id->text, "PTP");

	return (GP_OK);
}

static int
camera_exit (Camera *camera, GPContext *context)
{
	int exit_result = PTP_RC_OK;
	int exit_gp_result = GP_OK;
	int pentax_exit = 0;
	if (camera->pl!=NULL) {
		PTPParams *params = &camera->pl->params;
		PTPContainer event;
		SET_CONTEXT_P(params, context);

		switch (params->pentax.vendor_mode_enabled ? PTP_VENDOR_PENTAX :
			params->deviceinfo.VendorExtensionID) {
		case PTP_VENDOR_PENTAX:
			pentax_exit = 1;
			if (params->pentax.vendor_mode_enabled ||
			    params->pentax.vendor_mode_unknown) {
				uint32_t function_flags = 0;

				if (params->inliveview) {
					/* Teardown must restore d035 even for a
					 * keep_live_view session: the owning
					 * process is going away (issue #29). */
					uint16_t ret = pentax_restore_live_view (params, 1);
					if (ret != PTP_RC_OK) {
						GP_LOG_E ("Pentax live view restore failed with 0x%04x", ret);
						exit_gp_result = translate_ptp_result (ret);
					}
				}
				exit_result = ptp_pentax_set_vendor_mode (params,
					params->pentax.model_no, 0,
					params->pentax.vendor_ext_version, &function_flags);
				/* Bounded retry on the transient busy class only
				 * (issue #141 item 6): teardown while the body is still
				 * task-changing answers 0x2019; a short bounded retry
				 * lets ordinary close succeed instead of leaving
				 * vendor_mode_unknown for the next session to reconcile.
				 * Every other code keeps the single-attempt behaviour. */
				{
					int attempt;
					for (attempt = 1; attempt <= 5 && exit_result == PTP_RC_DeviceBusy; attempt++) {
						if (gp_context_cancel (context) ==
						    GP_CONTEXT_FEEDBACK_CANCEL)
							break;
						GP_LOG_D ("Pentax vendor mode disable busy (0x2019) "
							"attempt %d; retrying", attempt);
						usleep (200000);
						exit_result = ptp_pentax_set_vendor_mode (params,
							params->pentax.model_no, 0,
							params->pentax.vendor_ext_version, &function_flags);
					}
				}
				if (exit_result != PTP_RC_OK) {
					GP_LOG_E ("Pentax vendor mode disable failed with 0x%04x; "
						"camera state unknown, next session must reconcile",
						exit_result);
					params->pentax.vendor_mode_unknown = 1;
				} else {
					GP_LOG_D ("Pentax vendor mode disabled");
					params->pentax.vendor_mode_enabled = 0;
					params->pentax.vendor_mode_unknown = 0;
					/* IT2 Disconnect disables vendor mode and closes
					 * the transport. CameraShutdown (0x9002) belongs
					 * to its separate explicit shutdown action, not
					 * ordinary cleanup or stale-session recovery. */
				}
			}
			break;
		case PTP_VENDOR_CANON:
			/* Disable EOS capture now, also end viewfinder mode. */
			if (params->eos_captureenabled) {
				if (camera->pl->checkevents) {
					if ((exit_result = ptp_check_eos_events (params)) != PTP_RC_OK)
						goto exitfailed;
					GP_LOG_D ("missed %d EOS events", params->eos_events.len);
					camera->pl->checkevents = 0;
				}
				if (params->inliveview && ptp_operation_issupported(params, PTP_OC_CANON_EOS_TerminateViewfinder))
					if ((exit_result = ptp_canon_eos_end_viewfinder (params)) != PTP_RC_OK)
						goto exitfailed;

				if ((exit_gp_result = camera_unprepare_capture (camera, context)) < GP_OK)	/* note: gets gphoto resultcodes, not ptp retcodes */
					goto exitfailed;
			}
			/* this switches the display back on ... */
			if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_SetRemoteMode)) {
				C_PTP (ptp_canon_eos_setremotemode(params, 1));
			}
			/* re-enable the mode dial (it may fail with PTP general error 0x2002 )*/
			if (ptp_operation_issupported(params, PTP_OC_CANON_SetModeDialDisable)) {
				ptp_canon_setmodedialdisable(params, 0);
			}
			break;
		case PTP_VENDOR_NIKON:
			if (ptp_operation_issupported(params, PTP_OC_NIKON_EndLiveView))
				if ((exit_result = ptp_nikon_end_liveview (params)) != PTP_RC_OK)
					goto exitfailed;
			params->inliveview = 0;

			/* get the Nikon out of control mode again */
			if (params->controlmode && ptp_operation_issupported(params,PTP_OC_NIKON_ChangeCameraMode)) {
				ptp_nikon_changecameramode (params, 0);
				params->controlmode = 0;
			}
			break;
		case PTP_VENDOR_SONY:
			/* Sony cameras expect to be issued this shutdown command after any
			 * operation in PTPIP mode. */
			if (camera->port->type == GP_PORT_PTPIP) {
				if (ptp_operation_issupported(params, 0x9280)
					&& ptp_operation_issupported(params, 0x9281)) {
					C_PTP (ptp_sony_9280(params, 0x4,0,5,0,0,0,0));
					C_PTP (ptp_sony_9281(params, 0x4));
				}
			}
			break;
		case PTP_VENDOR_FUJI:
			CR (camera_unprepare_capture (camera, context));
			break;
		case PTP_VENDOR_GP_OLYMPUS_OMD: {
			PTPPropValue propval;

			propval.u16 = 0;
			CR (ptp_setdevicepropvalue (params, 0xD052, &propval, PTP_DTC_UINT16));
			break;
		}
		case PTP_VENDOR_GP_LEICA:
			if (ptp_operation_issupported(params, PTP_OC_LEICA_LECloseSession)) {
				if ((exit_result = ptp_leica_leclosesession (params)) != PTP_RC_OK)
					goto exitfailed;
			}
			break;
		}

		if (camera->pl->checkevents)
			ptp_check_event (params);
		while (ptp_get_one_event (params, &event))
			GP_LOG_D ("missed ptp event 0x%x (param1=%x)", event.Code, event.Param1);

		/* 2016 EOS cameras do not like that and report 0x2005 on all following opcodes */
		if (!DONT_CLOSE_SESSION(params)) {
			/* close ptp session */
			uint16_t close_result = ptp_closesession (params);
			/* Preserve the first Pentax cleanup error, including a
			 * failed CloseSession after a successful vendor disable.
			 * Other vendors retain their existing return semantics. */
			if (pentax_exit && exit_result == PTP_RC_OK)
				exit_result = close_result;
		}
exitfailed:
		pentax_capture_publications_clear (params);
		ptp_free_params(params);

#if defined(HAVE_ICONV) && defined(HAVE_LANGINFO_H)
		/* close iconv converters */
		if (params->cd_ucs2_to_locale != (iconv_t)-1) iconv_close(params->cd_ucs2_to_locale);
		if (params->cd_locale_to_ucs2 != (iconv_t)-1) iconv_close(params->cd_locale_to_ucs2);
#endif

		if (camera->port->type == GP_PORT_PTPIP) {
			ptp_ptpip_disconnect (params);
		}

		ptp_context_set (params->data, NULL);
		free (params->data);
		free (camera->pl); /* also frees params */
		params = NULL;
		camera->pl = NULL;
	}
	/* This code hangs USB 3 devices after the first bulk image transmission.
	 * For some unknown reason. */
	if (0 && (camera->port!=NULL) && (camera->port->type == GP_PORT_USB)) {
		/* clear halt */
		gp_port_usb_clear_halt
				(camera->port, GP_PORT_USB_ENDPOINT_IN);
		gp_port_usb_clear_halt
				(camera->port, GP_PORT_USB_ENDPOINT_OUT);
		gp_port_usb_clear_halt
				(camera->port, GP_PORT_USB_ENDPOINT_INT);
	}
#if defined(HAVE_LIBWS232) && defined(WIN32)
	else if ((camera->port!=NULL) && (camera->port->type == GP_PORT_PTPIP)) {
		WSACleanup();
	}
#endif
	if (exit_gp_result != GP_OK)
		return exit_gp_result;
	return translate_ptp_result(exit_result);
}

static int
camera_about (Camera *camera, CameraText *text, GPContext *context)
{
	/* Note that we are not a so called 'Licensed Implementation' of MTP
	 * ... (for a LI you need express approval from Microsoft etc.)
	 */
	snprintf (text->text, sizeof(text->text),
	 _("PTP2 driver\n"
	   "(c) 2001-2005 by Mariusz Woloszyn <emsi@ipartners.pl>.\n"
	   "(c) 2003-%d by Marcus Meissner <marcus@jet.franken.de>.\n"
	   "This driver supports cameras that support PTP or PictBridge(tm), and\n"
	   "Media Players that support the Media Transfer Protocol (MTP).\n"
	   "\n"
	   "Enjoy!"), 2023);
	return (GP_OK);
}

static void log_objectinfo(PTPParams *params, PTPObjectInfo *oi);

static int
append_folder_from_handle (Camera *camera, uint32_t storage, uint32_t handle, char *folder)
{
	PTPObject	*ob;
	PTPParams 	*params = &camera->pl->params;

	GP_LOG_D ("(%x,%x,%s)", storage, handle, folder);
	/* MTP responders use 0xffffffff for an object's storage-root parent,
	 * while plain PTP commonly uses 0x00000000.  Both terminate the folder
	 * chain; attempting GetObjectInfo(0xffffffff) loses freshly captured
	 * objects even though the capture itself succeeded. */
	if (ptp_object_parent_is_root (handle))
		return GP_OK;

	C_PTP (ptp_object_want (params, handle, PTPOBJECT_PARENTOBJECT_LOADED|PTPOBJECT_OBJECTINFO_LOADED, &ob)); // refresh
	CR (append_folder_from_handle (camera, storage, ob->oi.ParentObject, folder));
	/* re-fetch invalidated ob cache pointer.  The result must be checked:
	 * ptp_find_object_in_cache assigns the bsearch result to *retob before
	 * testing it, so on a miss it leaves ob == NULL and returns an error, and
	 * the strcat below would dereference that NULL.
	 *
	 * This is a defensive consistency fix, not a reproduction of the #176
	 * crash.  In the K-3 III transcript (docs/pentax/evidence/2026-08-25/) the
	 * re-announced object fails one step earlier -- ptp_object_want returns
	 * PTP Invalid Object Handle (0x2009) and C_PTP propagates it -- so this
	 * line was never reached there and the event was dropped cleanly with -1.
	 * The sibling find_object_path() wraps the identical call in CR(); this one
	 * did not, which is the inconsistency being closed. */
	CR (ptp_find_object_in_cache(params, handle, &ob));
	if (!ob || !ob->oi.Filename)
		return GP_ERROR_BAD_PARAMETERS;
	strcat (folder, "/");
	strcat (folder, ob->oi.Filename);
	return GP_OK;
}

static int
find_object_path (Camera *camera, PTPObject **ob, CameraFilePath *path)
{
	GP_LOG_D ("(storage=0x%08x, handle=0x%08x)", (*ob)->oi.StorageID, (*ob)->oi.Handle);

	uint32_t handle = (*ob)->oi.Handle;
	strncpy  (path->name,  (*ob)->oi.Filename, sizeof(path->name));
	sprintf (path->folder,"/"STORAGE_FOLDER_PREFIX"%08lx",(unsigned long)(*ob)->oi.StorageID);
	CR (append_folder_from_handle (camera, (*ob)->oi.StorageID, (*ob)->oi.ParentObject, path->folder));
	/* re-fetch invalidated ob cache pointer */
	CR (ptp_find_object_in_cache (&camera->pl->params, handle, ob));
	return GP_OK;
}

/* Add new object to internal driver structures. issued when creating
 * folder, uploading objects, or captured images.
 */

static int
add_object_to_fs_and_path (Camera *camera, uint32_t handle, CameraFilePath *path, GPContext *context)
{
	PTPObject	*ob;
	PTPParams	*params = &camera->pl->params;

	C_PTP (ptp_object_want (params, handle, PTPOBJECT_OBJECTINFO_LOADED, &ob));

	/* extract what we need from ob as the cache pointer might get invalidated */
	/* we also get the fs info for free, so just set it */
	CameraFileInfo info = {0};
	info.file.fields = GP_FILE_INFO_TYPE |
			GP_FILE_INFO_WIDTH | GP_FILE_INFO_HEIGHT |
			GP_FILE_INFO_SIZE | GP_FILE_INFO_MTIME;
	strcpy_mime (info.file.type, params->deviceinfo.VendorExtensionID, ob->oi.ObjectFormat);
	info.file.width		= ob->oi.ImagePixWidth;
	info.file.height	= ob->oi.ImagePixHeight;
	info.file.size		= ob->oi.ObjectSize;
	info.file.mtime		= ob->oi.ModificationDate;

	info.preview.fields = GP_FILE_INFO_TYPE |
			GP_FILE_INFO_WIDTH | GP_FILE_INFO_HEIGHT |
			GP_FILE_INFO_SIZE;
	strcpy_mime (info.preview.type, params->deviceinfo.VendorExtensionID, ob->oi.ThumbFormat);
	info.preview.width	= ob->oi.ThumbPixWidth;
	info.preview.height	= ob->oi.ThumbPixHeight;
	info.preview.size	= ob->oi.ThumbSize;

	int is_folder = ob->oi.ObjectFormat == PTP_OFC_Association;

	CR (find_object_path (camera, &ob, path));

	if (is_folder)
		/* FIXME: gp_filesystem_reset */
		return GP_OK;
	/* The gp_filesystem_append function only appends files */
	CR ( gp_filesystem_append (camera->fs, path->folder, path->name, context));

	GP_LOG_D ("setting fileinfo in fs");
	return gp_filesystem_set_info_noop(camera->fs, path->folder, path->name, info, context);
}

/* find JPEGs in data blobs helper ... as most preview data is encapsulated */
static int
save_jpeg_in_data_to_preview(const unsigned char *data, unsigned long size, CameraFile *file)
{
	unsigned char *startptr = NULL;
	unsigned char *endptr = NULL;

	/* look for the JPEG SOI marker (0xFFD8) in data */
	startptr = (unsigned char*)memchr(data, 0xff, size);
	while(startptr && ((startptr+1) < (data + size))) {
		if(*(startptr + 1) == 0xd8) { /* SOI found */
			break;
		} else { /* go on looking (starting at next byte) */
			startptr++;
			startptr = (unsigned char*)memchr(startptr, 0xff, size - (startptr - data));
		}
	}
	if(!startptr)	/* no SOI -> no JPEG */
		return GP_ERROR;

	endptr = (unsigned char*)memchr(startptr+1, 0xff, size-(startptr-data)-1);
	while(endptr && ((endptr+1) < (data + size))) {
		if(*(endptr + 1) == 0xd9) { /* EOI found */
			endptr += 2;
			break;
		} else { /* go on looking (starting at next byte) */
			endptr++;
			endptr = (unsigned char*)memchr(endptr, 0xff, size - (endptr-data));
		}
	}
	if(!endptr) /* no SOI -> no JPEG */
		return GP_ERROR;

	gp_file_append (file, (char*)startptr, endptr - startptr);
	gp_file_set_mime_type (file, GP_MIME_JPEG);
	gp_file_set_name (file, "preview.jpg");
	gp_file_set_mtime (file, time(NULL));
	return GP_OK;
}


static int
camera_capture_stream_preview (Camera *camera, CameraFile *file, GPContext *context) {
	PTPParams	*params = &camera->pl->params;
	PTPPropValue	propval;
	PTPStreamInfo	sinfo;
	unsigned char	*data;
	unsigned int	size;

	C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_EnabledStreams, &propval, PTP_DTC_UINT32));
	if (!(propval.u32 & 1)) {	/* video enabled already ? */
		propval.u32 = 1;
		C_PTP (ptp_setdevicepropvalue (params, PTP_DPC_EnabledStreams, &propval, PTP_DTC_UINT32));
	}
	C_PTP (ptp_getstreaminfo (params, 1, &sinfo));

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_GP_LEICA) &&
		(ptp_operation_issupported(params, PTP_OC_LEICA_LEGetStreamData))
	) {
		/* ptp header + header before ff d8
		0000  58 1c 00 00 02 00 25 90-0b 00 00 00 02 01 00 00  X.....%.........
		0010  46 1c 00 00 00 00 3e 1c-00 00 00 00 b4 00 00 00  F.....>.........
		0020  01 00 00 00 04 00 00 00-d4 30 00 00 02 00 00 00  .........0......
		0030  04 00 00 00 d4 30 00 00-03 00 00 00 04 00 00 00  .....0..........
		0040  53 06 00 00 04 00 00 00-40 00 00 00 00 00 00 00  S.......@.......
		0050  00 00 00 00 00 00 00 00-00 00 00 00 70 17 00 00  ............p...
		0060  a0 0f 00 00 00 00 00 00-00 00 00 00 70 17 00 00  ............p...
		0070  a0 0f 00 00 00 00 00 00-00 00 00 00 70 17 00 00  ............p...
		0080  a0 0f 00 00 fe ff ff ff-fe ff ff ff 05 00 00 00  ................
		0090  04 00 00 00 00 00 00 00-06 00 00 00 10 00 00 00  ................
		00a0  00 00 00 00 00 00 00 00-00 00 00 00 00 00 00 00  ................
		00b0  07 00 00 00 04 00 00 00-00 00 00 00 00 00 00 00  ................
		00c0  ff d8
		*/

		C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_VideoFormat, &propval, PTP_DTC_UINT32));

		C_PTP (ptp_leica_getstreamdata (params, &data, &size));
		if (propval.u32 == 0x47504a4d) { /* MJPG */
			int		ret;

			ret = save_jpeg_in_data_to_preview (data, size, file);
			if(ret < GP_OK) { /* no SOI -> no JPEG */
				free (data);
				gp_context_error (context, _("Sorry, your Nikon camera does not seem to return a JPEG image in LiveView mode"));
				return GP_ERROR;
			}
		} else {
			gp_file_append (file, (char*)data, size);
		}
		gp_file_set_mtime (file, time(NULL));
		free (data);
		SET_CONTEXT_P(params, NULL);
		return GP_OK;
	}
	if (ptp_operation_issupported(params, PTP_OC_GetStream)) {
		C_PTP (ptp_getstream (params, &data, &size));
		gp_file_append (file, (char*)data, size);
		free (data);
		SET_CONTEXT_P(params, NULL);
		return GP_OK;
	}
	SET_CONTEXT_P(params, NULL);
	return GP_ERROR_NOT_SUPPORTED;
}

static int
camera_capture_preview (Camera *camera, CameraFile *file, GPContext *context)
{
	unsigned char	*data = NULL, *jpgStartPtr = NULL;
	uint32_t	size = 0;
	/* ret is assigned only inside the frame loop. If the context is cancelled
	 * before the first attempt the loop breaks without ever assigning it, so it
	 * must not be left indeterminate: the status line below reads it, and an
	 * uninitialised read there printed 0x0000 -- PTP_RC_OK -- for a fetch that
	 * never happened. That is what made a cancelled preview look like a
	 * successful frame with zero bytes in the field logs. */
	uint16_t	ret = 0;
	PTPParams *params = &camera->pl->params;

	camera->pl->checkevents = TRUE;
	switch (params->pentax.vendor_mode_enabled ? PTP_VENDOR_PENTAX :
		params->deviceinfo.VendorExtensionID) {
	case PTP_VENDOR_PENTAX: {
#ifndef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
		return GP_ERROR_NOT_SUPPORTED;
#else
		PTPPropValue value;
		struct timespec preview_start, preview_now;
		size_t jpeg_offset = 0, jpeg_length = 0;
		unsigned int attempts = 0, elapsed_ms = 0;
		int result = GP_ERROR_CORRUPTED_DATA, cancelled = 0;
		int retry, retried_invalid_jpeg = 0;

		if (!params->pentax.vendor_mode_enabled)
			return GP_ERROR_NOT_SUPPORTED;
		SET_CONTEXT_P (params, context);
		if (!params->inliveview) {
			if (pentax_model_uses_it2_direct_live_view_start (
					params->pentax.model_no)) {
				/* IMAGE Transmitter 2 does not GET d035 before starting PC-LV.
				 * The K-1 family can reject that preliminary read even though
				 * the source-defined SET d035=1 and 0x9006 frame operation work.
				 * In a fresh session, IT2's stop path restores d035 explicitly to
				 * zero. */
				value.u8 = 0;
			} else {
				ret = ptp_getdevicepropvalue (params,
					PTP_DPC_PENTAX_UsbLiveViewMode, &value, PTP_DTC_UINT8);
				if (ret != PTP_RC_OK) {
					gp_context_status (context,
						_("Pentax preview stage read-PC-LV returned 0x%04x."), ret);
					SET_CONTEXT_P (params, NULL);
					return translate_ptp_result (ret);
				}
			}
			params->pentax.live_view_original_value = value.u8;
			params->pentax.live_view_original_valid = 1;
			if (value.u8 != 1) {
				value.u8 = 1;
				ret = ptp_setdevicepropvalue (params,
					PTP_DPC_PENTAX_UsbLiveViewMode, &value, PTP_DTC_UINT8);
				gp_context_status (context,
					_("Pentax preview stage start-PC-LV returned 0x%04x."), ret);
				if (ret != PTP_RC_OK) {
					params->pentax.live_view_original_valid = 0;
					SET_CONTEXT_P (params, NULL);
					return translate_ptp_result (ret);
				}
			}
			params->inliveview = 1;
		}
		clock_gettime (CLOCK_MONOTONIC, &preview_start);
		do {
			free (data);
			data = NULL;
			size = 0;
			if (gp_context_cancel (context) == GP_CONTEXT_FEEDBACK_CANCEL) {
				cancelled = 1;
				break;
			}
			ret = ptp_pentax_get_live_view_frame (params, &data, &size);
			attempts++;
			clock_gettime (CLOCK_MONOTONIC, &preview_now);
			elapsed_ms = (unsigned int)((preview_now.tv_sec - preview_start.tv_sec) * 1000 +
				(preview_now.tv_nsec - preview_start.tv_nsec) / 1000000);
			retry = pentax_live_view_frame_should_retry (ret, attempts, elapsed_ms, size);
			if (ret == PTP_RC_OK) {
				result = pentax_jpeg_bounds (data, size, &jpeg_offset, &jpeg_length);
				retry = pentax_preview_retry_invalid_jpeg (params->pentax.model_no,
					result, retried_invalid_jpeg, attempts, elapsed_ms);
				if (retry) {
					retried_invalid_jpeg = 1;
					GP_LOG_D ("Discarding invalid K-1 II preview (%u bytes); requesting one replacement", size);
				}
			}
			if (retry)
				usleep (33000);
		} while (retry);
		/* Say plainly when nothing was ever attempted. "get-frame returned
		 * 0x0000 (0 bytes, 0 attempts)" reads as a frame fetch that succeeded
		 * and came back empty, which is not what happened and sent diagnosis
		 * down exactly that path. */
		if (cancelled && !attempts)
			gp_context_status (context,
				_("Pentax preview stage cancelled before the first frame attempt."));
		else
			gp_context_status (context,
				_("Pentax preview stage get-frame returned 0x%04x (%u bytes, %u attempts, %u ms)."),
				ret, size, attempts, elapsed_ms);
		if (cancelled || (ret != PTP_RC_OK)) {
			uint16_t restore_ret = pentax_restore_live_view (params, 0);
			free (data);
			gp_context_status (context,
				_("Pentax preview stage restore-after-frame returned 0x%04x."),
				restore_ret);
			if (restore_ret != PTP_RC_OK)
				GP_LOG_E ("Pentax live view restore after frame error failed with 0x%04x",
					restore_ret);
			SET_CONTEXT_P (params, NULL);
			if (cancelled)
				return GP_ERROR_CANCEL;
			if (ret == 0xa008)
				return GP_ERROR_TIMEOUT;
			return translate_ptp_result (ret);
		}
		if (result == GP_OK)
			result = gp_file_append (file, (char *)data + jpeg_offset, jpeg_length);
		if (result == GP_OK)
			result = gp_file_set_mime_type (file, GP_MIME_JPEG);
		if (result == GP_OK)
			result = gp_file_set_name (file, "preview.jpg");
		if (result == GP_OK)
			result = gp_file_set_mtime (file, time (NULL));
		free (data);
		if (result < GP_OK) {
			ret = pentax_restore_live_view (params, 0);
			if (ret != PTP_RC_OK)
				GP_LOG_E ("Pentax live view restore after invalid frame failed with 0x%04x",
					ret);
			gp_context_error (context,
				_("Pentax live view returned no complete JPEG frame"));
		} else if (!params->pentax.keep_live_view) {
			/* A successful one-shot preview must not leave the camera
			 * in PC live view; restore the pre-preview d035 value
			 * (issue #13). The restore result is reported via
			 * gp_context_status but does not overwrite `result`:
			 * the preview data itself is valid, and mixing a
			 * uint16_t PTP code into the int GP return would be
			 * wrong. */
			uint16_t restore_ret = pentax_restore_live_view (params, 0);
			if (restore_ret != PTP_RC_OK) {
				GP_LOG_E ("Pentax live view restore after success failed with 0x%04x",
					restore_ret);
				gp_context_status (context,
					_("Preview captured, but restoring PC live view failed with 0x%04x."),
					restore_ret);
			}
		}
		SET_CONTEXT_P (params, NULL);
		return result;
#endif
	}
	case PTP_VENDOR_CANON:
		/* Canon PowerShot / IXUS preview mode */
		if (ptp_operation_issupported(params, PTP_OC_CANON_ViewfinderOn)) {
			SET_CONTEXT_P(params, context);
			/* check if we need to prepare capture */
			if (!params->canon_event_mode)
				CR (camera_prepare_capture (camera, context));
			if (!params->canon_viewfinder_on) { /* enable on demand, but just once */
				C_PTP_REP_MSG (ptp_canon_viewfinderon (params),
					       _("Canon enable viewfinder failed"));
				params->canon_viewfinder_on = 1;
			}
			C_PTP_REP_MSG (ptp_canon_getviewfinderimage (params, &data, &size),
				       _("Canon get viewfinder image failed"));
			gp_file_append ( file, (char*)data, size );
			free (data);
			gp_file_set_mime_type (file, GP_MIME_JPEG);     /* always */
			/* Add an arbitrary file name so caller won't crash */
			gp_file_set_name (file, "canon_preview.jpg");
			gp_file_set_mtime (file, time(NULL));
			SET_CONTEXT_P(params, NULL);
			return GP_OK;
		}
		/* Canon EOS DSLR preview mode */
		if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_GetViewFinderData)) {
			PTPPropValue	val;
			/* FIXME: this might cause a focusing pass and take seconds. 20 was not
			 * enough (would be 0.2 seconds, too short for the mirror up operation.). */
			/* The EOS 100D takes 1.2 seconds */
			PTPDevicePropDesc       dpd;
			int			try = 0;
			struct timeval		event_start;

			SET_CONTEXT_P(params, context);

			if (!params->eos_captureenabled)
				camera_prepare_capture (camera, context);
			memset (&dpd,0,sizeof(dpd));

			/* do not set it everytime, it will cause delays */
			ret = ptp_canon_eos_getdevicepropdesc (params, PTP_DPC_CANON_EOS_EVFMode, &dpd);
			if ((ret == PTP_RC_OK) && (dpd.CurrentValue.u16 != 1)) {
				/* 0 means off, 1 means on */
				val.u16 = 1;
				ret = ptp_canon_eos_setdevicepropvalue (params, PTP_DPC_CANON_EOS_EVFMode, &val, PTP_DTC_UINT16);
				/* in movie mode we get busy, but can proceed */
				if ((ret != PTP_RC_OK) && (ret != PTP_RC_DeviceBusy))
					C_PTP_MSG (ret, "setval of evf enable to 1 failed (curval is %d)!", dpd.CurrentValue.u16);
			}
			ptp_free_devicepropdesc (&dpd);
			/* do not set it everytime, it will cause delays */
			ret = ptp_canon_eos_getdevicepropdesc (params, PTP_DPC_CANON_EOS_EVFOutputDevice, &dpd);
			/* see config.c what kind of values we have ... it seems to be a mask. bit 0 is TFT, bit 1 PC, bit 2 MOBILE, bit 3 MOBILE2? */
			/* so lets see it only if it does not have any bit set (discounted bit 0) */
			if ((ret == PTP_RC_OK) && ((dpd.CurrentValue.u32 & ~1) == 0)) {
				/* 2 means PC, 1 means TFT */
				val.u32 = 2;
				C_PTP_MSG (ptp_canon_eos_setdevicepropvalue (params, PTP_DPC_CANON_EOS_EVFOutputDevice, &val, PTP_DTC_UINT32),
					   "setval of evf outputmode to 2 failed (curval is %d)!", dpd.CurrentValue.u32);
			}
			ptp_free_devicepropdesc (&dpd);

			/* Otherwise the camera will auto-shutdown */
			CR (camera_keep_device_on (camera));

			params->inliveview = 1;
			event_start = time_now();
			do {
				unsigned char	*xdata;
				/* Poll for camera events, but just call
				 * it once and do not drain the queue now */
				C_PTP (ptp_check_eos_events (params));

				ret = ptp_canon_eos_get_viewfinder_image (params , &data, &size);
				if ((ret == 0xa102) || (ret == PTP_RC_DeviceBusy)) { /* means "not there yet" ... so wait */
					/* wait 3 seconds at most ... use a bit of backoff logic for cameras where we should not drain compute. */
					usleep((++try)*5*1000);
					if (time_since (event_start) < 3*1000)
						continue;
/*
					if (waiting_for_timeout (&back_off_wait, event_start, 3*1000))
						continue;
*/
				}
				C_PTP_MSG (ret, "get_viewfinder_image failed");

				/* returns multiple blobs, they are usually structured as
				 * uint32 len
				 * uint32 type
				 * ... data ...
				 *
				 * 1: JPEG preview
				 */

				xdata = data;
				GP_LOG_D ("total size: len=%d", size);
				while ((xdata-data) < size) {
					uint32_t	len  = dtoh32a(xdata);
					uint32_t	type = dtoh32a(xdata+4);

					/* 4 byte len of jpeg data, 4 byte type */
					/* JPEG blob */
					/* stuff */
					GP_LOG_D ("get_viewfinder_image header: len=%d type=%d", len, type);
					switch (type) {
					default:
						if (len > (size-(xdata-data))) {
							len = size;
							GP_LOG_E ("len=%d larger than rest size %ld", len, (size-(xdata-data)));
						}
						GP_LOG_DATA ((char*)xdata, len, "get_viewfinder_image header:");
						xdata = xdata+len;
						continue;
					case 9:
					case 1:
					case 11:
						if (len > (size-(xdata-data))) {
							len = size;
							GP_LOG_E ("len=%d larger than rest size %ld", len, (size-(xdata-data)));
							break;
						}
						gp_file_append ( file, (char*)xdata+8, len-8 );
						/* type 1 is JPEG (regular), type 9 is in movie mode */

						gp_file_set_mime_type (file, ((type == 1) || (type == 11)) ? GP_MIME_JPEG : GP_MIME_RAW);

						/* Add an arbitrary file name so caller won't crash */
						gp_file_set_name (file, "preview.jpg");

						/* dump the rest of the blobs */
						xdata = xdata+len;
						while ((xdata-data) < size) {
							len  = dtoh32a(xdata);
							type = dtoh32a(xdata+4);

							if (len > (size-(xdata-data))) {
								len = size;
								GP_LOG_E ("len=%d larger than rest size %ld", len, (size-(xdata-data)));
								break;
							}
							GP_LOG_D ("get_viewfinder_image header: len=%d type=%d", len, type);
							GP_LOG_DATA ((char*)xdata, len, "get_viewfinder_image header:");
							xdata = xdata+len;
						}
						free (data);
						SET_CONTEXT_P(params, NULL);
						return GP_OK;
					}
				}
				return GP_ERROR;
			} while (1);
			GP_LOG_E ("get_viewfinder_image failed after all tries with ret: 0x%x\n", ret);
			SET_CONTEXT_P(params, NULL);
			return translate_ptp_result (ret);
		}
		gp_context_error (context, _("Sorry, your Canon camera does not support Canon Viewfinder mode"));
		return GP_ERROR_NOT_SUPPORTED;
	case PTP_VENDOR_NIKON: {
		PTPPropValue	value;
		int 		tries, firstimage = 0;

		if (!ptp_operation_issupported(params, PTP_OC_NIKON_StartLiveView)) {
			gp_context_error (context, _("Sorry, your Nikon camera does not support LiveView mode"));
			return GP_ERROR_NOT_SUPPORTED;
		}
		SET_CONTEXT_P(params, context);

		/* Nilon V and J seem to like that */
		if (!params->controlmode && ptp_operation_issupported(params,PTP_OC_NIKON_ChangeCameraMode)) {
			ret = ptp_nikon_changecameramode (params, 1);
			/* FIXME: PTP_RC_NIKON_ChangeCameraModeFailed does not seem to be problematic */
			if (ret != PTP_RC_NIKON_ChangeCameraModeFailed)
				C_PTP_REP (ret);
			params->controlmode = 1;
		}

		ret = ptp_getdevicepropvalue (params, PTP_DPC_NIKON_LiveViewStatus, &value, PTP_DTC_UINT8);
		if (ret != PTP_RC_OK)
			value.u8 = 0;

enable_liveview:
		if (!value.u8) {
			value.u8 = 1;
			if (have_prop(camera, params->deviceinfo.VendorExtensionID, PTP_DPC_NIKON_RecordingMedia))
				LOG_ON_PTP_E (ptp_setdevicepropvalue (params, PTP_DPC_NIKON_RecordingMedia, &value, PTP_DTC_UINT8));

			if (have_prop(camera, params->deviceinfo.VendorExtensionID, PTP_DPC_NIKON_LiveViewProhibitCondition)) {
				PTPPropValue	cond;

				C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_NIKON_LiveViewProhibitCondition, &cond, PTP_DTC_UINT32));

				if (cond.u32) {
					/* we could have multiple reasons, but just report the first one. by decreasing order of possibility */
					if (cond.u32 & (1<<8)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Battery exhausted")); return GP_ERROR; }
					if (cond.u32 & (1<<17)){ gp_context_error (context, _("Liveview cannot start: %s"),_("Temperature too high")); return GP_ERROR; }
					if (cond.u32 & (1<<9)) { gp_context_error (context, _("Liveview cannot start: %s"),_("TTL error")); return GP_ERROR; }
					if (cond.u32 & (1<<22)){ gp_context_error (context, _("Liveview cannot start: %s"),_("In Mirror-up operation")); return GP_ERROR; }
					if (cond.u32 & (1<<5)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Minimum aperture warning")); return GP_ERROR; }
					if (cond.u32 & (1<<15)){ gp_context_error (context, _("Liveview cannot start: %s"),_("Processing of shooting operation")); return GP_ERROR; }
					if (cond.u32 & (1<<2)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Sequence error")); return GP_ERROR; }
					if (cond.u32 & (1<<31)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Exposure Program Mode is not P/A/S/M")); return GP_ERROR; }
					if (cond.u32 & (1<<21)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Bulb warning")); return GP_ERROR; }
					if (cond.u32 & (1<<20)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Card unformatted")); return GP_ERROR; }
					if (cond.u32 & (1<<19)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Card error")); return GP_ERROR; }
					if (cond.u32 & (1<<18)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Card protected")); return GP_ERROR; }
					if (cond.u32 & (1<<14)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Recording destination card, but no card or card protected")); return GP_ERROR; }
					if (cond.u32 & (1<<12)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Pending unretrieved SDRAM image")); return GP_ERROR; }
					if (cond.u32 & (1<<12)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Pending unretrieved SDRAM image")); return GP_ERROR; }
					if (cond.u32 & (1<<4)) { gp_context_error (context, _("Liveview cannot start: %s"),_("Fully pressed button")); return GP_ERROR; }

					if (cond.u32 & (1<<24)){ gp_context_error (context, _("Liveview cannot start: %s"),_("Lens is retracting")); goto ignoreerror; }
					gp_context_error (context, _("Liveview cannot start: code 0x%08x"), cond.u32);
					return GP_ERROR;
				}
			}

ignoreerror:
			ret = ptp_nikon_start_liveview (params);
			if ((ret != PTP_RC_OK) && (ret != PTP_RC_DeviceBusy))
				C_PTP_REP_MSG (ret, _("Nikon enable liveview failed"));

			/* wait up to 1 second */
			C_PTP_REP_MSG (nikon_wait_busy(params,20,2000), _("Nikon enable liveview failed"));
			params->inliveview = 1;
			firstimage = 1;
		}
		/* nikon 1 special */
		if (value.u8 && !params->inliveview) {
			ret = ptp_nikon_start_liveview (params);
			if ((ret != PTP_RC_OK) && (ret != PTP_RC_DeviceBusy))
				C_PTP_REP_MSG (ret, _("Nikon enable liveview failed"));

			C_PTP_REP_MSG (nikon_wait_busy(params,20,2000), _("Nikon enable liveview failed"));
			params->inliveview = 1;
		}
		tries = 20;
		while (tries--) {
			ret = ptp_nikon_get_liveview_image (params , &data, &size);
			if (ret == PTP_RC_NIKON_NotLiveView) {
				/* this happens on the D7000 after 14000 frames... reenable liveview */
				params->inliveview = 0;
				value.u8 = 0;
				goto enable_liveview;
			}
			if (ret == PTP_RC_OK) {
				int res;

				if (firstimage) {
					/* the first image on the S9700 is corrupted. so just skip the first image */
					firstimage = 0;
					free (data);
					continue;
				}
				/* look for the JPEG SOI marker (0xFFD8) in data */
				res = save_jpeg_in_data_to_preview (data, size, file);
				free (data); /* FIXME: perhaps handle the 128 byte header data too. */
				if(res < GP_OK) { /* no SOI -> no JPEG */
					gp_context_error (context, _("Sorry, your Nikon camera does not seem to return a JPEG image in LiveView mode"));
					return GP_ERROR;
				}
				break;
			}
			if (ret == PTP_RC_DeviceBusy) {
				GP_LOG_D ("busy, retrying after a bit of wait, try %d", tries);
				usleep(10*1000);
				continue;
			}
			SET_CONTEXT_P(params, NULL);
			return translate_ptp_result (ret);
		}
#if 0
		C_PTP_REP_MSG (ptp_nikon_end_liveview (params),
			       _("Nikon disable liveview failed"));
#endif
		SET_CONTEXT_P(params, NULL);
		return GP_OK;
	}
	case PTP_VENDOR_SONY: {
		/* same for Alpha series and QX */
		uint32_t	preview_object = 0xffffc002; /* this is where the liveview image is accessed */
		unsigned char	*ximage = NULL;
		int		tries = 50;
		int		res, oldtimeout;

#if 0
		/* this times out, with 0.3 seconds wait ... bad */
		ptp_check_event (params); 	/* will stall for some reason */
#endif
		CR (gp_port_get_timeout (camera->port, &oldtimeout));
		CR (gp_port_set_timeout (camera->port, 1*1000));
		do {
			PTPObjectInfo oi;

			/* This state can persist for up to 1 second on the ZV-1 */
			ret = ptp_getobjectinfo(params, preview_object, &oi);
			if (ret == PTP_RC_InvalidObjectHandle) {
				usleep(50*1000);
				continue;
			}
			if (ret == PTP_RC_OK)
				ptp_free_objectinfo(&oi);

			ret = ptp_getobject_with_size(params, preview_object, &ximage, &size);
			if (ret == PTP_RC_OK)
				break;
			if (ret != PTP_RC_AccessDenied) /* we get those when we are too fast */
				C_PTP (ret);
			usleep(20*1000);
		} while (tries--);
		CR (gp_port_set_timeout (camera->port, oldtimeout));

		jpgStartPtr = ximage;
		/* There is an initial blob, and we had a case where 0xff 0xd8 was in the initial blob
		 * https://github.com/gphoto/gphoto2/issues/389
		 * as the data starts with an apparent offset into the data to the JPEG, try to use that
		 */
		if (size > 4) {
			unsigned int offset = ximage[0] | (ximage[1] << 8) | (ximage[2] << 16) | (ximage[3] << 24);
			if ((offset+1 < size) && (ximage[offset] == 0xff) && (ximage[offset+1] == 0xd8))
				jpgStartPtr = ximage + offset;
		}

		res = save_jpeg_in_data_to_preview(jpgStartPtr, size - (jpgStartPtr-ximage), file);
		free (ximage); /* FIXME: perhaps handle the 128 byte header data too. */

		if(res < GP_OK) { /* no SOI -> no JPEG */
			gp_context_error (context, _("Sorry, your Sony camera does not seem to return a JPEG image in LiveView mode"));
			return GP_ERROR;
		}
		SET_CONTEXT_P(params, NULL);
		return GP_OK;
	}
	case PTP_VENDOR_FUJI: {
		PTPObjectInfo	oi;
		uint32_t	preview_object = 0x80000001; /* this is where the liveview image is accessed */
		unsigned char	*ximage = NULL;
		int		tries = 10;

		if (params->jpgfd) {
			int res;

			C_PTP (ptp_fujiptpip_jpeg (params, &ximage, &size));

			/* there is a bit of header in front ... skip it */
			res = save_jpeg_in_data_to_preview(ximage, size, file);
			free (ximage);

			SET_CONTEXT_P(params, NULL);
			return res;
		}

		if(!params->inliveview) {
			tries = 5;
			ret = PTP_RC_OK;
			while (tries--) {
				ret = ptp_initiateopencapture(params, 0x00000000, 0x00000000);
				if (ret == PTP_RC_OK) {
					params->opencapture_transid = params->transaction_id-1;
					params->inliveview = 1;
					break;
				}
			}
			C_PTP_REP (ret);
		}

		tries = 5;
		while (tries--) {
			ret = ptp_getobjectinfo (params, preview_object, &oi);
			if (ret == PTP_RC_OK) {
				ptp_free_objectinfo(&oi);
				break;
			}
			if (ret == PTP_RC_InvalidObjectHandle) {
				/* 1000 x 10 tries was not enough for the S10 ... make the wait a bit longer
				 * see https://github.com/gphoto/libgphoto2/issues/603 */
				usleep(5*1000);
				continue;
			}
			C_PTP_REP (ret);
		}
		tries = 5;
		do {
			ret = ptp_getobject_with_size(params, preview_object, &ximage, &size);
			if (ret == PTP_RC_OK)
				break;
			if(ret == PTP_RC_DeviceBusy) {
				usleep(1000);
				continue;
			}

			if (ret != PTP_RC_AccessDenied) /* we get those when we are too fast */ /* priobably pasted from nikon, check? */
				C_PTP (ret);
		} while (tries--);
		C_PTP_REP (ptp_deleteobject(params, preview_object, 0));

		/* Fuji Liveview returns FF D8 ... FF D9 ... so no meta data wrapped around the jpeg data */
		gp_file_append (file, (char*)ximage, size);
		free (ximage);

		gp_file_set_mime_type (file, GP_MIME_JPEG);
		gp_file_set_name (file, "preview.jpg");
		gp_file_set_mtime (file, time(NULL));

		SET_CONTEXT_P(params, NULL);
		return GP_OK;
	}
	case PTP_VENDOR_PANASONIC: {
		unsigned char	*ximage = NULL;
		int		tries = 25;
		int		res;

		if(!params->inliveview) {
			C_PTP_REP(ptp_panasonic_liveview(params, 1));
			params->inliveview = 1;
			usleep(100000);
		}

		for (;;) {
			tries--;
			if(tries <= 0)
				return translate_ptp_result (ret);
			ret = ptp_panasonic_liveview_image (params, &ximage, &size);
			if(ret == PTP_RC_DeviceBusy) {
				usleep(40000);
				continue;
			} else {
				break;
			}
		}
		/* look for the JPEG SOI marker (0xFFD8) in data */
		res = save_jpeg_in_data_to_preview (ximage, size, file);
		free (ximage); /* FIXME: perhaps handle the 128 byte header data too. */
		if(res < GP_OK) { /* no SOI -> no JPEG */
			gp_context_error (context, _("Sorry, your Panasonic camera does not seem to return a JPEG image in LiveView mode"));
			return GP_ERROR;
		}
		SET_CONTEXT_P(params, NULL);
		return GP_OK;
	}
	case PTP_VENDOR_GP_OLYMPUS_OMD: {
		unsigned char	*ximage = NULL;
		PTPPropValue	value;
		int		tries = 25;

		ret = ptp_getdevicepropvalue (params, PTP_DPC_OLYMPUS_LiveViewModeOM, &value, PTP_DTC_UINT32);
		if (ret != PTP_RC_OK)
			value.u32 = 0;

		if (value.u32 != 67109632) {	/* 0x04000300 */
			value.u32 = 67109632;
			LOG_ON_PTP_E (ptp_setdevicepropvalue (params, PTP_DPC_OLYMPUS_LiveViewModeOM, &value, PTP_DTC_UINT32));

			params->inliveview = 1;
		}

		for(;;) {
			tries--;
			if(tries <= 0) {
				return ret;
			}
			ret = ptp_olympus_liveview_image (params, &ximage, &size);
			if(ret == PTP_RC_DeviceBusy || size < 1024) {
				usleep(40000);
				continue;
			} else {
				break;
			}
		}

		gp_file_append (file, (char*)ximage, size);
		free (ximage);

		gp_file_set_mime_type (file, GP_MIME_JPEG);
		gp_file_set_name (file, "preview.jpg");
		gp_file_set_mtime (file, time(NULL));

		SET_CONTEXT_P(params, NULL);
		return GP_OK;
	}

	case PTP_VENDOR_GP_SIGMAFP: {
		unsigned char	*ximage = NULL;
		int		res;

		size = 0;

		C_PTP (ptp_sigma_fp_liveview_image (params, &ximage, &size));
		if (size < 4) return GP_ERROR;

		/* look for the JPEG SOI marker (0xFFD8) in data */
		res = save_jpeg_in_data_to_preview (ximage, size, file);
		free (ximage);
		if(res < GP_OK) { /* no SOI -> no JPEG */
			gp_context_error (context, _("Sorry, your Panasonic camera does not seem to return a JPEG image in LiveView mode"));
			return GP_ERROR;
		}
		SET_CONTEXT_P(params, NULL);
		return GP_OK;
	}
	default:
		break;
	}
	/* Check if we can do PTP 1.1 stream method */
	if (	ptp_operation_issupported(params,PTP_OC_GetStreamInfo) &&
		ptp_property_issupported(params, PTP_DPC_SupportedStreams)
	)  {
		PTPPropValue propval;

		C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_SupportedStreams, &propval, PTP_DTC_UINT32));
		if (propval.u32 & 1) /* camera does Video streams */
			return camera_capture_stream_preview (camera, file, context);
		/* fallthrough */
	}
	return GP_ERROR_NOT_SUPPORTED;
}

static int
add_objectid_and_upload (Camera *camera, CameraFilePath *path, GPContext *context,
	uint32_t newobject, PTPObjectInfo *oi) {
	int			ret;
	PTPParams		*params = &camera->pl->params;
	CameraFile		*file = NULL;
	unsigned char		*ximage = NULL;
	CameraFileInfo		info;

	ret = gp_file_new(&file);
	if (ret!=GP_OK) return ret;
	gp_file_set_mtime (file, time(NULL));
	set_mimetype (file, params->deviceinfo.VendorExtensionID, oi->ObjectFormat);
	C_PTP_REP (ptp_getobject(params, newobject, &ximage));

	GP_LOG_D ("setting size");
	ret = gp_file_set_data_and_size(file, (char*)ximage, oi->ObjectSize);
	if (ret != GP_OK) {
		gp_file_free (file);
		return ret;
	}
	GP_LOG_D ("append to fs");
	ret = gp_filesystem_append(camera->fs, path->folder, path->name, context);
	if (ret != GP_OK) {
		gp_file_free (file);
		return ret;
	}
	GP_LOG_D ("adding filedata to fs");
	ret = gp_filesystem_set_file_noop(camera->fs, path->folder, path->name, GP_FILE_TYPE_NORMAL, file, context);
	if (ret != GP_OK) {
		gp_file_free (file);
		return ret;
	}

	/* We have now handed over the file, disclaim responsibility by unref. */
	gp_file_unref (file);

	memset (&info, 0, sizeof (info));
	/* we also get the fs info for free, so just set it */
	info.file.fields = GP_FILE_INFO_TYPE |
			GP_FILE_INFO_WIDTH | GP_FILE_INFO_HEIGHT |
			GP_FILE_INFO_SIZE | GP_FILE_INFO_MTIME;
	strcpy_mime (info.file.type, params->deviceinfo.VendorExtensionID, oi->ObjectFormat);
	info.file.width		= oi->ImagePixWidth;
	info.file.height	= oi->ImagePixHeight;
	info.file.size		= oi->ObjectSize;
	info.file.mtime		= time(NULL);

	info.preview.fields = GP_FILE_INFO_TYPE |
			GP_FILE_INFO_WIDTH | GP_FILE_INFO_HEIGHT |
			GP_FILE_INFO_SIZE;
	strcpy_mime (info.preview.type, params->deviceinfo.VendorExtensionID, oi->ThumbFormat);
	info.preview.width	= oi->ThumbPixWidth;
	info.preview.height	= oi->ThumbPixHeight;
	info.preview.size	= oi->ThumbSize;
	GP_LOG_D ("setting fileinfo in fs");
	ret = gp_filesystem_set_info_noop(camera->fs, path->folder, path->name, info, context);
	if (ret == GP_OK) {
		/* Mark announced (#142): the capture path has handed this object
		 * to the consumer. The ObjectAdded event poll will re-announce
		 * the same handle; the handler suppresses the duplicate instead
		 * of crashing consumers that cannot tolerate a second
		 * FILE_ADDED for one capture. */
		PTPObject *ob = NULL;
		if (ptp_find_object_in_cache (params, newobject, &ob) == PTP_RC_OK && ob)
			ob->flags |= PTPOBJECT_ANNOUNCED;
	}
	return ret;
}

/**
 * camera_nikon_capture:
 * params:      Camera*			- camera object
 *              CameraCaptureType type	- type of object to capture
 *              CameraFilePath *path    - filled out with filename and folder on return
 *              uint32_t af             - use autofocus or not.
 *              uint32_t sdram          - capture to sdram or not
 *              GPContext* context      - gphoto context for this operation
 *
 * This function captures an image using special Nikon capture to SDRAM.
 * The object(s) do(es) not appear in the "objecthandles" array returned by GetObjectHandles,
 * so we need to download them here immediately.
 *
 * Return values: A gphoto return code.
 * Upon success CameraFilePath *path contains the folder and filename of the captured
 * image.
 */
static int
camera_nikon_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path,
		uint32_t af, int sdram, GPContext *context)
{
	PTPObjectInfo		oi;
	PTPParams		*params = &camera->pl->params;
	PTPDevicePropDesc	propdesc;
	PTPPropValue		propval;
	int			i, ret, burstnumber = 1, done, tries;
	uint32_t		newobject;
	int			back_off_wait = 0;
	struct timeval		capture_start;
	int			loops;
	PTPEvents		stored_events = {0};
	PTPContainer		event;


	if (type != GP_CAPTURE_IMAGE)
		return GP_ERROR_NOT_SUPPORTED;

	if (params->deviceinfo.VendorExtensionID!=PTP_VENDOR_NIKON)
		return GP_ERROR_NOT_SUPPORTED;

	/* Nilon V and J seem to like that */
	if (!params->controlmode && ptp_operation_issupported(params,PTP_OC_NIKON_ChangeCameraMode)) {
		ret = ptp_nikon_changecameramode (params, 1);
		/* FIXME: PTP_RC_NIKON_ChangeCameraModeFailed does not seem to be problematic */
		if (ret != PTP_RC_NIKON_ChangeCameraModeFailed)
			C_PTP_REP (ret);
		params->controlmode = 1;
	}

	if (	!ptp_operation_issupported(params,PTP_OC_NIKON_InitiateCaptureRecInSdram) &&
		!ptp_operation_issupported(params,PTP_OC_NIKON_AfCaptureSDRAM) &&
		!ptp_operation_issupported(params,PTP_OC_NIKON_InitiateCaptureRecInMedia)
	) {
		gp_context_error(context, _("Sorry, your camera does not support Nikon capture"));
		return GP_ERROR_NOT_SUPPORTED;
	}

	if (	ptp_property_issupported(params, PTP_DPC_StillCaptureMode)	&&
		(PTP_RC_OK == ptp_getdevicepropdesc (params, PTP_DPC_StillCaptureMode, &propdesc))) {
		PTPDevicePropDesc       burstdesc;

		if ((propdesc.DataType == PTP_DTC_UINT16)			&&
		    (propdesc.CurrentValue.u16 == 2) /* Burst Mode */		&&
		    ptp_property_issupported(params, PTP_DPC_BurstNumber)	&&
		    (PTP_RC_OK == ptp_getdevicepropdesc (params, PTP_DPC_BurstNumber, &burstdesc))) {
			if (burstdesc.DataType == PTP_DTC_UINT16) {
				burstnumber = burstdesc.CurrentValue.u16;
				GP_LOG_D ("burstnumber %d", burstnumber);
			}
			ptp_free_devicepropdesc (&burstdesc);
		}
		ptp_free_devicepropdesc (&propdesc);
	}

	/* if in liveview mode, we have to run non-af capture */
	params->inliveview = 0;
	if (ptp_property_issupported (params, PTP_DPC_NIKON_LiveViewStatus) && ptp_operation_issupported(params,PTP_OC_NIKON_StartLiveView)) {
		ret = ptp_getdevicepropvalue (params, PTP_DPC_NIKON_LiveViewStatus, &propval, PTP_DTC_UINT8);
		if (ret == PTP_RC_OK)
			params->inliveview = propval.u8;
		if (params->inliveview) af = 0;
	}

	if (NIKON_1(params) && ptp_operation_issupported(params,PTP_OC_NIKON_StartLiveView)) { /* V1 does not have startliveview */
		ret = ptp_nikon_start_liveview (params);
		if ((ret != PTP_RC_OK) && (ret != PTP_RC_DeviceBusy))
			C_PTP_REP_MSG(ret, _("Failed to enable liveview on a Nikon 1, but it is required for capture"));
		/* OK or busy, try to proceed ... */
		C_PTP_REP_MSG (nikon_wait_busy(params,20,2000), _("Nikon enable liveview failed"));
	}

	/* before we start real capture, move the current hw event queue to our local queue */
	GP_LOG_D ("saving event queue before capture: %d events", params->events.len);
	move(stored_events, params->events);

	if (ptp_operation_issupported(params, PTP_OC_NIKON_InitiateCaptureRecInMedia)) {
		/* we assume for modern cameras this event method works to avoid longer waits */
		params->event90c7works = 1;

		loops = 100;
		do {
			if (!params->cmd9207_1arg) {
				ret = ptp_nikon_capture2 (params, af, sdram);
				if (ret == PTP_RC_ParameterNotSupported) {	/* Nikon D3x */
					params->cmd9207_1arg = 1;
					ret = ptp_nikon_capture2_1 (params);
				}
			} else {
				ret = ptp_nikon_capture2_1 (params);
			}
			/* Nikon 1 ... if af is 0, it reports PTP_RC_NIKON_InvalidStatus */
			if (!af && ((ret == PTP_RC_NIKON_InvalidStatus))) {
				if (params->cmd9207_1arg)
					ret = ptp_nikon_capture2_1 (params);
				else
					ret = ptp_nikon_capture2 (params, 1, sdram);
				if (ret == PTP_RC_OK)
					break;
			}

			if (	(ret == PTP_RC_DeviceBusy) ||
				/* this is seen on Nikon V3 */
				(ret == PTP_RC_NIKON_InvalidStatus) ||
				(ret == 0xa207)	/* on Nikon D850 */
			)  usleep(2000);
		} while (((ret == PTP_RC_DeviceBusy) || (ret ==  PTP_RC_NIKON_InvalidStatus)) && loops--);
		goto capturetriggered;
	}

	if (!params->inliveview && af && ptp_operation_issupported(params,PTP_OC_NIKON_AfCaptureSDRAM)) {
		loops = 100;
		do {
			ret = ptp_nikon_capture_sdram(params);
		} while ((ret == PTP_RC_DeviceBusy) && (loops--));
	} else {
		loops = 100;
		do {
			ret = ptp_nikon_capture(params, 0xffffffff);
		} while ((ret == PTP_RC_DeviceBusy) && (loops--));
	}

capturetriggered:
	if (ret != PTP_RC_OK) {
		/* store back all the queued events back to the hw event queue before returning. */
		/* we do not do this in all error edge cases currently, only the ones that can trigger often */
		array_append (&params->events, &stored_events);
		C_PTP_REP (ret);
	}

	CR (gp_port_set_timeout (camera->port, capture_timeout));

	C_PTP_REP (nikon_wait_busy (params, 100, 1000*1000)); /* lets wait 1000 seconds (D780 can do 900seconds exposures) */

	newobject = 0xffff0001;
	done = 0; tries = 100;
	capture_start = time_now();
	do {
		/* Just busy loop until the camera is ready again. */
		/* and wait for the 0xc101 event */
		C_PTP_REP (ptp_check_event (params));
		while (ptp_get_one_event(params, &event)) {
			GP_LOG_D ("event.Code is %x / param %lx", event.Code, (unsigned long)event.Param1);
			switch (event.Code) {
			case PTP_EC_Nikon_ObjectAddedInSDRAM:
				done |= 3;
				newobject = event.Param1;
				if (!newobject) newobject = 0xffff0001;
				break;
			case PTP_EC_ObjectRemoved:
				ptp_remove_object_from_cache(params, event.Param1);
				gp_filesystem_reset (camera->fs);
				break;
			case PTP_EC_ObjectAdded: {
				PTPObject	*ob;

				/* if we got one object already, put it into the queue */
				/* e.g. for NEF+RAW capture */
				if (newobject != 0xffff0001) {
					array_push_back(&stored_events, event);
					done = 3;
					break;
				}
				/* we register the object in the internal storage, and we also need to
				 * to find out if it is just a new directory (/DCIM/NEWENTRY/) created
				 * during capture or the actual image. */
				ret = ptp_object_want (params, event.Param1, PTPOBJECT_OBJECTINFO_LOADED, &ob);
				if (ret != PTP_RC_OK)
					break;
				/* if a new directory was added, not a file ... just continue.
				 * happens when the camera starts with an empty card. */
				if (ob->oi.ObjectFormat == PTP_OFC_Association) {
					/* libgphoto2 vfs does not notice otherwise */
					gp_filesystem_reset (camera->fs);
					break;
				}
				newobject = event.Param1;
				done |= 2;
				break;
			}
			case PTP_EC_Nikon_CaptureCompleteRecInSdram:
			case PTP_EC_CaptureComplete:
				if (params->inliveview) {
					GP_LOG_D ("Capture complete ... restarting liveview");
					ret = ptp_nikon_start_liveview (params);
				}
				done |= 1;
				break;
			default:
				GP_LOG_D ("UNHANDLED event.Code is %x / param %lx, DEFER", event.Code, (unsigned long)event.Param1);
				array_push_back (&stored_events, event);
				break;
			}
		}
		/* we got both capturecomplete and objectadded ... leave */
		if (done == 3)
			break;
		/* just got capturecomplete ... wait a bit for a objectadded (Nikon 1) */
		if (done == 1) {
			if (!tries--)
				break;
		}
		gp_context_idle (context);
		/* do not drain all of the DSLRs compute time */
	} while ((done != 3) && waiting_for_timeout (&back_off_wait, capture_start, 70*1000)); /* 70 seconds */

	/* add all the queued events back to the event queue */
	array_append (&params->events, &stored_events);

	/* Maximum image time is 30 seconds, but NR processing might take 25 seconds ... so wait longer.
	 * see https://github.com/gphoto/libgphoto2/issues/94 */

	if (!newobject) newobject = 0xffff0001;

	CR (gp_port_set_timeout (camera->port, normal_timeout));

	/* This loop handles single and burst capture.
	 * It also handles SDRAM and also CARD capture.
	 * In Burst/SDRAM we need to download everything at once
	 * In all SDRAM modes we download and store it in the virtual fs.
	 * in Burst/CARD we add just the 1st as object, but do not download it yet.
	 */
	for (i=0;i<burstnumber;i++) {
		/* In Burst mode, the image is always 0xffff0001.
		 * The firmware just gives us one after the other for the same ID
		 * Not so for the D700 :/
		 */
		C_PTP (ptp_getobjectinfo (params, newobject, &oi));

		log_objectinfo(params, &oi);

		if (oi.ParentObject == 0) { /* Capture to SDRAM */
			GP_LOG_E ("Parentobject of newobject 0x%x is 0x%x now?", (unsigned int)newobject, (unsigned int)oi.ParentObject);
			/* Happens on Nikon D70, we get Storage ID 0. So fake one. */
			if (oi.StorageID == 0) {
				strcpy (path->folder, "/");
			} else {
				sprintf (path->folder,"/"STORAGE_FOLDER_PREFIX"%08lx",(unsigned long)oi.StorageID);
			}
			if (oi.ObjectFormat != PTP_OFC_EXIF_JPEG) {
				/* the Nikon Coolpix P2 says "TIFF" and gives us "JPG". weird. */
				if (oi.Filename && strstr(oi.Filename,".JPG")) {
					GP_LOG_D ("rewriting %04x to JPEG %04x for %s", oi.ObjectFormat,PTP_OFC_EXIF_JPEG,oi.Filename);
					oi.ObjectFormat = PTP_OFC_EXIF_JPEG;
				}
			}

			if (oi.ObjectFormat != PTP_OFC_EXIF_JPEG) {
				GP_LOG_D ("raw? ofc is 0x%04x, name is %s", oi.ObjectFormat,oi.Filename);
				sprintf (path->name, "capt%04d.nef", params->capcnt++);
			} else {
				sprintf (path->name, "capt%04d.jpg", params->capcnt++);
			}
			ret = add_objectid_and_upload (camera, path, context, newobject, &oi);
			ptp_free_objectinfo(&oi);
			if (ret != GP_OK) {
				GP_LOG_E ("failed to add object\n");
				return ret;
			}
	/* this does result in 0x2009 (invalid object handle) with the D90 ... curiuos
			ret = ptp_nikon_delete_sdram_image (params, newobject);
	 */
			if (!params->deletesdramfails) {
				ret = ptp_deleteobject (params, newobject, 0);
				if (ret != PTP_RC_OK) {
					GP_LOG_E ("deleteobject(%x) failed: %x", newobject, ret);
					if ((ret == PTP_RC_InvalidObjectHandle)  || (ret == PTP_RC_StoreNotAvailable))
						params->deletesdramfails = 1;
					else
						ret = ptp_nikon_delete_sdram_image (params, newobject);
					if (ret != PTP_RC_OK)
						GP_LOG_E ("deleteobjectinsdram(%x) failed too: %x", newobject, ret);
					if (ret == PTP_RC_InvalidObjectHandle)
						params->deletesdramfails = 1;
				}
			}
		} else { /* capture to card branch */
			ret = add_object_to_fs_and_path (camera, newobject, path, context);
			/* this has handled adding an association earlier */
			ptp_free_objectinfo(&oi);
			return ret;
		}
	}
	ptp_check_event (params);
	return GP_OK;
}

/* 90 seconds timeout in ms ... (for long cycles)
 * while the max shutterspeed is 30seconds, there is also postprocessing of 30seconds happening
 * in e.g. https://github.com/gphoto/libgphoto2/issues/503
 */
#define EOS_CAPTURE_TIMEOUT (90*1000)

/* This is currently the capture method used by the EOS 400D
 * ... in development.
 */
static int camera_trigger_canon_eos_capture (Camera *camera, GPContext *context);
static int
camera_canon_eos_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path,
		GPContext *context)
{
	int			ret;
	PTPParams		*params = &camera->pl->params;
	PTPCanonEOSEvent	event;
	CameraFile		*file = NULL;
	CameraFileInfo		info;
	PTPObjectInfo		oi;
	int			back_off_wait = 0;
	struct timeval		capture_start;
	char			*mime;

	if (!	(ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteRelease) ||
		 ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn))
	) {
		gp_context_error (context, _("Sorry, your Canon camera does not support Canon EOS Capture"));
		return GP_ERROR_NOT_SUPPORTED;
	}

	capture_start = time_now();

	CR (camera_trigger_canon_eos_capture (camera, context));

	memset (&oi, 0, sizeof(oi));
	do {
		C_PTP_REP_MSG (ptp_check_eos_events (params),
			       _("Canon EOS Get Changes failed"));
		while (ptp_get_one_eos_event (params, &event)) {
			/* if we got at least one event from the last event polling, we reset our back_off_wait counter */
			back_off_wait = 0;
			GP_LOG_D ("processing event '%s'", ptp_get_eos_event_name(params, event.type));
			switch (event.type) {
			case PTP_EOSEvent_Unknown:
				GP_LOG_D ("event unknown: %s", event.u.info);
				continue; /* in loop ... do not poll while draining the queue */
			case PTP_EOSEvent_ObjectTransfer: {
				char buf[20];
				GP_LOG_D ("object transfer requested: handle 0x%x, name %s, size %lu",
							event.u.object.Handle, event.u.object.Filename, event.u.object.ObjectSize);
				if (!event.u.object.Filename)  {
					sprintf (buf, "capt%04d.", params->capcnt++);
					event.u.object.Filename = strdup(buf);
				}
				move(oi, event.u.object);
				break;
			}
			case PTP_EOSEvent_ObjectRemoved:
				GP_LOG_D ("object removed: handle 0x%x", event.u.object.Handle);
				ptp_remove_object_from_cache(params, event.u.object.Handle);
				gp_filesystem_reset (camera->fs);
				break;
			case PTP_EOSEvent_ObjectAdded: {
				GP_LOG_D ("object added: handle 0x%x, name %s", event.u.object.Handle, event.u.object.Filename);
				/* just add it to the filesystem, and return in CameraPath */

				/* We have some form of objectinfo in event.u.object already, but we let the
				 * code refetch it via regular GetObjectInfo */
				if (GP_OK != add_object_to_fs_and_path (camera, event.u.object.Handle, path, context))
					break;

				if (event.u.object.ObjectFormat == PTP_OFC_Association)
					continue;
				gp_filesystem_append (camera->fs, path->folder, path->name, context);
				move(oi, event.u.object);
				break;
			}
			default:
				GP_LOG_D ("unhandled eos event '%s'", ptp_get_eos_event_name(params, event.type));
				break;
			}
			ptp_free_eos_event(&event);
			/* for RAW+JPG mode capture, we just return the first image for now, and let wait_for_event get the rest. */
			if (oi.Handle)
				break;
		}
		if (oi.Handle)
			break;

		/* not really proven to help keep it on */
		CR (camera_keep_device_on (camera));
		gp_context_idle (context);
	} while (waiting_for_timeout (&back_off_wait, capture_start, EOS_CAPTURE_TIMEOUT));

	if (oi.Handle == 0)
		return GP_ERROR;
	GP_LOG_D ("object has OFC 0x%x", oi.ObjectFormat);

	if (oi.StorageID)
		return GP_OK;
	/* Code below covers the SDRAM capture */
	strcpy  (path->folder,"/");
	sprintf (path->name, "capt%04d.", params->capcnt++);
	CR (gp_file_new(&file));
	if (oi.ObjectFormat == PTP_OFC_CANON_CRW || oi.ObjectFormat == PTP_OFC_CANON_CRW3) {
		mime = GP_MIME_CRW;
		strcat(path->name, "cr2");
		gp_file_set_mime_type (file, GP_MIME_CRW);
	} else if (oi.ObjectFormat == PTP_OFC_CANON_CR3) {
		mime = GP_MIME_CR3;
		strcat(path->name, "cr3");
		gp_file_set_mime_type (file, GP_MIME_CR3);
	} else {
		mime = GP_MIME_JPEG;
		strcat(path->name, "jpg");
		gp_file_set_mime_type (file, GP_MIME_JPEG);
	}
	gp_file_set_mtime (file, time(NULL));

	GP_LOG_D ("trying to get object size=0x%lx", (unsigned long)oi.ObjectSize);

#define BLOBSIZE 1*1024*1024
	/* the EOS R does not like 5MB, but likes 1MB */
	/* Trying to read this in 1 block might be the cause of crashes of newer EOS */
	{
		uint32_t	offset = 0;

		while (offset < oi.ObjectSize) {
			uint32_t	xsize = oi.ObjectSize - offset;
			unsigned char	*ximage = NULL;

			if (xsize > BLOBSIZE)
				xsize = BLOBSIZE;
			C_PTP_REP (ptp_getpartialobject (params, oi.Handle, offset, xsize, &ximage, &xsize));
			gp_file_append (file, (char*)ximage, xsize);
			free (ximage);
			offset += xsize;
		}
	}
	/*old C_PTP_REP (ptp_canon_eos_getpartialobject (params, oi.Handle, 0, oi.ObjectSize, &ximage));*/
#undef BLOBSIZE


	C_PTP_REP (ptp_canon_eos_transfercomplete (params, oi.Handle));
/*
	old:
	ret = gp_file_set_data_and_size(file, (char*)ximage, oi.ObjectSize);
	if (ret != GP_OK) {
		gp_file_free (file);
		return ret;
	}
*/
	ret = gp_filesystem_append(camera->fs, path->folder, path->name, context);
	if (ret != GP_OK) {
		gp_file_free (file);
		return ret;
	}
	ret = gp_filesystem_set_file_noop(camera->fs, path->folder, path->name, GP_FILE_TYPE_NORMAL, file, context);
	if (ret != GP_OK) {
		gp_file_free (file);
		return ret;
	}
	memset(&info, 0, sizeof(info));
	/* We also get the fs info for free, so just set it */
	info.file.fields = GP_FILE_INFO_TYPE | GP_FILE_INFO_SIZE | GP_FILE_INFO_MTIME;
	strcpy (info.file.type, mime);
	info.file.size		= oi.ObjectSize;
	info.file.mtime		= time(NULL);

	gp_filesystem_set_info_noop(camera->fs, path->folder, path->name, info, context);
	/* We have now handed over the file, disclaim responsibility by unref. */
	gp_file_unref (file);
	return GP_OK;
}

static int
camera_olympus_xml_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path,
		GPContext *context)
{
	uint16_t	ret;
	int		res;
	PTPParams	*params = &camera->pl->params;

	GP_LOG_D ("olympus capture");

	/* C_PTP (ptp_olympus_capture (params, 3)); */
	C_PTP (ptp_generic_no_data (params, PTP_OC_OLYMPUS_Capture, 1, 3));

	while (1) {
		PTPContainer event;

		ret = ptp_check_event(params);
		if (ret != PTP_RC_OK)
			break;

		event.Code = 0;
		while (ptp_get_one_event (params, &event)) {
			GP_LOG_D ("capture 1: got event 0x%x (param1=%x)", event.Code, event.Param1);
			if (event.Code == PTP_EC_Olympus_CaptureComplete) break;
		}
		if (event.Code == PTP_EC_Olympus_CaptureComplete)
			break;
	}
	/* C_PTP (ptp_olympus_capture (params, 0)); */
	C_PTP (ptp_generic_no_data (params, PTP_OC_OLYMPUS_Capture, 1, 0));

	/* 0x1a000002 object handle */
	while (1) {
		PTPContainer event;
		uint32_t	assochandle = 0;

		ret = ptp_check_event(params);
		if (ret != PTP_RC_OK)
			break;

		event.Code = 0;
		while (ptp_get_one_event (params, &event)) {
			GP_LOG_D ("capture 2: got event 0x%x (param1=%x)", event.Code, event.Param1);
			if (event.Code == PTP_EC_RequestObjectTransfer) {
				PTPObjectInfo oi;

				C_PTP_MSG (ptp_getobjectinfo (params, event.Param1, &oi),
					   "capture 2: no objectinfo for 0x%x", event.Param1);
				log_objectinfo(params, &oi);
				/* We get usually
				 * 0x1a000001 - folder
				 * 0x1a000002 - image within that folder
				 */

				/* remember for later deletion */
				if (oi.ObjectFormat == PTP_OFC_Association) {
					assochandle = event.Param1;
					ptp_free_objectinfo(&oi);
					continue;
				}

				if (oi.ObjectFormat == PTP_OFC_EXIF_JPEG) {
					sprintf (path->folder,"/");
					sprintf (path->name, "capt%04d.jpg", params->capcnt++);
					res = add_objectid_and_upload (camera, path, context, event.Param1, &oi);

					ret = ptp_deleteobject (params, event.Param1, PTP_OFC_EXIF_JPEG);
					if (ret != PTP_RC_OK)
						GP_LOG_E ("capture 2: delete image %08x, ret 0x%04x", event.Param1, ret);
					ret = ptp_deleteobject (params, assochandle, PTP_OFC_Association);
					if (ret != PTP_RC_OK)
						GP_LOG_E ("capture 2: delete folder %08x, ret 0x%04x", assochandle, ret);
					ptp_free_objectinfo(&oi);
					return res;
				}
				ptp_free_objectinfo(&oi);
				GP_LOG_E ("capture 2: unknown OFC 0x%04x for 0x%x", oi.ObjectFormat, event.Param1);
			}
		}
	}
	return GP_ERROR;
}

/* To use:
 *	gphoto2 --set-config capture=on --config --capture-image
 *	gphoto2  -f /store_80000001 -p 1
 *		will download a file called "VirtualObject"
 */
static int
camera_canon_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path,
		GPContext *context)
{
	PTPObjectInfo	oi;
	int		found, ret, timeout, sawcapturecomplete = 0, viewfinderwason = 0;
	PTPParams	*params = &camera->pl->params;
	uint32_t	newobject = 0x0;
	PTPPropValue	propval;
	PTPContainer	event;
	char 		buf[1024];
	int		xmode = CANON_TRANSFER_CARD;
	struct timeval	event_start;

	if (!ptp_operation_issupported(params, PTP_OC_CANON_InitiateCaptureInMemory)) {
		gp_context_error (context, _("Sorry, your Canon camera does not support Canon Capture initiation"));
		return GP_ERROR_NOT_SUPPORTED;
	}

	/* did not call --set-config capture=on, do it for user */
	CR (camera_prepare_capture (camera, context));

	if (!params->canon_event_mode) {
		propval.u16 = 0;
		ret = ptp_getdevicepropvalue(params, PTP_DPC_CANON_EventEmulateMode, &propval, PTP_DTC_UINT16);
		if (ret == PTP_RC_OK) params->canon_event_mode = propval.u16;
	}

	if (ptp_property_issupported(params, PTP_DPC_CANON_CaptureTransferMode)) {
		if ((GP_OK == gp_setting_get("ptp2","capturetarget",buf)) && !strcmp(buf,"sdram"))
			propval.u16 = xmode = CANON_TRANSFER_MEMORY;
		else
			propval.u16 = xmode = CANON_TRANSFER_CARD;

		if ((xmode == CANON_TRANSFER_CARD) &&
			(params->storageids.len == 0 || (params->storageids.len == 1 && params->storageids.val[0] == 0x80000001))
		) {
			GP_LOG_D ("Assuming no CF card present - switching to MEMORY Transfer.");
			propval.u16 = xmode = CANON_TRANSFER_MEMORY;
		}
		LOG_ON_PTP_E (ptp_setdevicepropvalue(params, PTP_DPC_CANON_CaptureTransferMode, &propval, PTP_DTC_UINT16));
	}

	if (params->canon_viewfinder_on) { /* disable during capture ... reenable later on. */
		C_PTP_REP_MSG (ptp_canon_viewfinderoff (params),
			       _("Canon disable viewfinder failed"));
		viewfinderwason = 1;
		params->canon_viewfinder_on = 0;
	}
	C_PTP_REP_MSG (ptp_check_event (params),
		       _("Canon Capture failed"));

#if 0
	/* FIXME: For now, to avoid flash during debug */
	propval.u8 = 0;
	ret = ptp_setdevicepropvalue(params, PTP_DPC_CANON_FlashMode, &propval, PTP_DTC_UINT8);
#endif
	C_PTP_REP_MSG (ptp_canon_initiatecaptureinmemory (params),
		       _("Canon Capture failed"));
	sawcapturecomplete = 0;
	/* Checking events in stack. */
	event_start = time_now();
	found = FALSE;

	gp_port_get_timeout (camera->port, &timeout);
	CR (gp_port_set_timeout (camera->port, capture_timeout));
	while (time_since (event_start) < capture_timeout) {
		gp_context_idle (context);
		/* Make sure we do not poll USB interrupts after the capture complete event.
		 * MacOS libusb 1 has non-timing out interrupts so we must avoid event reads that will not
		 * result in anything.
		 */
		ret = ptp_check_event (params);
		if (ret != PTP_RC_OK)
			break;

		if (!ptp_get_one_event (params, &event)) {
			/* FIXME: wait a bit? */
			usleep(20*1000);
			continue;
		}
		GP_LOG_D ("Event: nparams=0x%X, code=0x%X, trans_id=0x%X, p1=0x%X, p2=0x%X, p3=0x%X", event.Nparam,event.Code,event.Transaction_ID, event.Param1, event.Param2, event.Param3);
		switch (event.Code) {
		case PTP_EC_ObjectRemoved:
			ptp_remove_object_from_cache(params, event.Param1);
			gp_filesystem_reset (camera->fs);
			break;
		case PTP_EC_ObjectAdded: {
			/* add newly created object to internal structures. this hopefully just is a new folder */
			PTPObject	*ob;

			GP_LOG_D ("Event ObjectAdded, object handle=0x%X.", newobject);

			ret = ptp_object_want (params, event.Param1, PTPOBJECT_OBJECTINFO_LOADED, &ob);
			if (ret != PTP_RC_OK)
				break;
			/* this might be just the folder add, ignore that. */
			if (ob->oi.ObjectFormat == PTP_OFC_Association) {
				/* new directory ... mark fs as to be refreshed */
				gp_filesystem_reset (camera->fs); /* FIXME: implement more lightweight folder add */
				break;
			} else {
				/* new file */
				newobject = event.Param1;
				/* FALLTHROUGH */
			}
		}
			/* FALLTHROUGH */
		case PTP_EC_CANON_RequestObjectTransfer: {
			int j;

			newobject = event.Param1;
			GP_LOG_D ("Event PTP_EC_CANON_RequestObjectTransfer, object handle=0x%X.", newobject);
			/* drain the event queue further */
			for (j=0;j<2;j++) {
				ret = ptp_check_event (params);
				while (ptp_get_one_event (params, &event) && !sawcapturecomplete) {
					GP_LOG_D ("evdata: L=0x%X, C=0x%X, trans_id=0x%X, p1=0x%X, p2=0x%X, p3=0x%X", event.Nparam,event.Code,event.Transaction_ID, event.Param1, event.Param2, event.Param3);
					if (event.Code == PTP_EC_CaptureComplete)
						sawcapturecomplete = 1;
				}
				if (sawcapturecomplete)
					break;
				usleep(20*1000);
			}
			/* Marcus: Not sure if we really needs this. This refocuses the camera.
			   ret = ptp_canon_reset_aeafawb(params,7);
			 */
			found = TRUE;
			break;
		}
		case PTP_EC_CaptureComplete:
			GP_LOG_D ("Event: Capture complete.");
			sawcapturecomplete = 1;
			break;
		default:
			GP_LOG_D ("Event unhandled: nparams=0x%X, code=0x%X, trans_id=0x%X, p1=0x%X, p2=0x%X, p3=0x%X",
				event.Nparam, event.Code, event.Transaction_ID, event.Param1, event.Param2, event.Param3
			);
			break;
		}
		if (found == TRUE)
			break;
	}
	CR (gp_port_set_timeout (camera->port, timeout));
	/* Catch event, attempt 2 */
	while (!sawcapturecomplete) {
		ret = ptp_check_event (params);
		if (ret != PTP_RC_OK)
			break;
		while (ptp_get_one_event (params, &event)) {
			if (event.Code==PTP_EC_CaptureComplete) {
				GP_LOG_D ("Event: capture complete(2).");
				sawcapturecomplete = 1;
				break;
			}
		}
		/* FIXME: wait backoff */
		GP_LOG_D ("Event: 0x%X (2)", event.Code);
	}
	if (!found) {
		GP_LOG_D ("ERROR: Capture timed out!");
		return GP_ERROR_TIMEOUT;
	}
	if (viewfinderwason) { /* disable during capture ... reenable later on. */
		viewfinderwason = 0;
		C_PTP_REP_MSG (ptp_canon_viewfinderon (params),
			       _("Canon enable viewfinder failed"));
		params->canon_viewfinder_on = 1;
	}

	/* FIXME: handle multiple images (as in BurstMode) */
	C_PTP (ptp_getobjectinfo (params, newobject, &oi));

	if (oi.ParentObject != 0) {
		if (xmode != CANON_TRANSFER_CARD) {
			fprintf (stderr,"parentobject is 0x%x, but not in card mode?\n", oi.ParentObject);
		}
		ret = add_object_to_fs_and_path (camera, newobject, path, context);
		/* FIXME: consistent handling of association add ... perhaps try another event loop turnaroundloop turnaround  */
		if (oi.ObjectFormat == PTP_OFC_Association)
			gp_filesystem_reset (camera->fs);
		ptp_free_objectinfo(&oi);
		return ret;
	} else {
		if (xmode == CANON_TRANSFER_CARD) {
			fprintf (stderr,"parentobject is 0, but not in memory mode?\n");
		}
		sprintf (path->folder,"/"STORAGE_FOLDER_PREFIX"%08lx",(unsigned long)oi.StorageID);
		sprintf (path->name, "capt%04d.jpg", params->capcnt++);
		ret = add_objectid_and_upload (camera, path, context, newobject, &oi);
		ptp_free_objectinfo(&oi);
		return ret;
	}
}

static int
camera_sony_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path, GPContext *context)
{
	PTPParams	*params = &camera->pl->params;
	PTPPropValue	propval;
	PTPContainer	event;
	PTPObjectInfo	oi;
	uint32_t	newobject = 0;
	PTPDevicePropDesc	dpd;
	struct timeval	event_start;
	int		ret;

	memset(&oi,0,sizeof(oi));
	if (params->deviceinfo.Model && (
		!strcmp(params->deviceinfo.Model, "ZV-E10")		||
		!strcmp(params->deviceinfo.Model, "ZV-1")		||
		!strcmp(params->deviceinfo.Model, "DSC-RX100M7")	||
		!strcmp(params->deviceinfo.Model, "ILCE-7RM4")		||
		!strcmp(params->deviceinfo.Model, "ILCE-7RM4A")		||
		!strcmp(params->deviceinfo.Model, "DSC-RX0M2")		||
		!strcmp(params->deviceinfo.Model, "ILCE-7M3")		||
		!strcmp(params->deviceinfo.Model, "ILCE-7SM3")		||
		!strcmp(params->deviceinfo.Model, "ILCE-7M4")		||
		!strcmp(params->deviceinfo.Model, "ILCE-9M2")		||
		!strcmp(params->deviceinfo.Model, "ILCE-1")		||
		!strcmp(params->deviceinfo.Model, "ILCE-7C")
	)) {
		/* For some as yet unknown reason the ZV-1, the RX100M7 and the A7 R4 need around 3 seconds startup time
		 * to be able to capture. I looked for various trigger events or property changes on the ZV-1
		 * but nothing worked except waiting.
		 * This might not be required when having manual focusing according to https://github.com/gphoto/gphoto2/issues/349
		 * 2.5 seconds were reported not enough, 3.0 seconds worked to some degree for ILCE-7RM4.
		 */

		while (time_since (params->starttime) < 3000) {
			/* drain the queue first */
			if (ptp_get_one_event(params, &event)) {
				GP_LOG_D ("sony startup wait poll event.code=%04x Param1=%08x", event.Code, event.Param1);
				continue;
			}
			/* wait for events and poll property data */
			C_PTP (ptp_check_event (params));

			C_PTP (ptp_sony_getalldevicepropdesc (params)); /* avoid caching */
		}
	}

	/* regular code */

	if (params->sony_mode_ver==2) {
		// Compression setting is only available in mode2
		C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_CompressionSetting, &dpd));

		GP_LOG_D ("PTP_DPC_CompressionSetting dpd.CurrentValue.u8 = %x", dpd.CurrentValue.u8);
		GP_LOG_D ("PTP_DPC_CompressionSetting dpd.DefaultValue.u8 = %x", dpd.DefaultValue.u8);

		if (dpd.CurrentValue.u8 == 0)
			dpd.CurrentValue.u8 = dpd.DefaultValue.u8;
		if (dpd.CurrentValue.u8 == 0x13) {
			GP_LOG_D ("expecting raw+jpeg capture");
		}
	}

	/* Clean RAM memory. Image may remain in memory when something went wrong during previous capture.camera,
	e.g. when uploading/deleting image . In this case the image is immidiately available as object in RAM 0x8001 so
	function will start download during exposition and we get another image than supposed. It may even accumulate so
	we will get images from history. Camera on-off does not delete RAM. Just USB reconnection helps.
	*/
	do {
		C_PTP (ptp_sony_getalldevicepropdesc (params)); /* avoid caching */
		C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_SONY_ObjectInMemory, &dpd));
		GP_LOG_D ("DEBUG== 0xd215 before capture = %d", dpd.CurrentValue.u16);

		if (dpd.CurrentValue.u16 >= 0x8000) {

			uint32_t objecthandle = 0xffffc001;
			if (dpd.CurrentValue.u16 == 0x8001) {
				GP_LOG_D ("SONY ObjectInMemory 0x%x seen, cleaning RAM", dpd.CurrentValue.u16);
				C_PTP (ptp_getobjectinfo (params, objecthandle, &oi));
				log_objectinfo(params, &oi);
				ptp_free_objectinfo(&oi);
				/* PTP_OC_DeleteObject is not supported */
				unsigned char *ximage = NULL;
				C_PTP (ptp_getobject(params, objecthandle, &ximage));
				free (ximage);
			} else {
				GP_LOG_D ("SONY ObjectInMemory 0x%x seen, unknown type to clean it", dpd.CurrentValue.u16);
				/* TODO: might be there also other object (preview, ...) object reported this way ? */
				break;
			}
		} else {
			break;
		}
	} while (TRUE);

	/* half-press */
	propval.u16 = 2;
	C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterHalfRelease, &propval, PTP_DTC_UINT16));

	/* full-press */
	propval.u16 = 2;
	C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterRelease, &propval, PTP_DTC_UINT16));

	/* Check if we are in manual focus to skip the wait for focus */
	C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_FocusMode, &dpd));
	if (dpd.CurrentValue.u16 != 1) { /* 1 is Manual .. no need to wait there for focusing */

		/* Now hold down the shutter button for a bit. We probably need to hold it as long as it takes to
		* get focus, indicated by the 0xD213 property. But hold it for at most 1 second.
		*/

		GP_LOG_D ("holding down shutterbutton");
		event_start = time_now();
		do {
			/* needed on older cameras like the a58, check for events ... */
			C_PTP (ptp_check_event (params));
			if (ptp_get_one_event(params, &event)) {
				GP_LOG_D ("during shutterbutton press event.code=%04x Param1=%08x", event.Code, event.Param1);
				if (	(event.Code == PTP_EC_Sony_DevicePropChanged) &&
					(event.Param1 == PTP_DPC_SONY_FocusFound)
				) {
					GP_LOG_D ("SONY FocusFound change received, 0xd213... ending press");
					break;
				}
				if (event.Code == PTP_EC_Sony_ObjectAdded) {
					newobject = event.Param1;
					GP_LOG_D ("SONY ObjectAdded received, ending wait");
					break;
				}
			}

			/* Alternative code in case we miss the event */

			C_PTP (ptp_sony_getalldevicepropdesc (params)); /* avoid caching */
			C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_SONY_FocusFound, &dpd));
			GP_LOG_D ("DEBUG== 0xd213 after shutter press = %d", dpd.CurrentValue.u8);
			/* if prop 0xd213 = 2 or 3 (for rx0), the focus seems to be achieved */
			if (dpd.CurrentValue.u8 == 2 || dpd.CurrentValue.u8 == 3) {
				GP_LOG_D ("SONY Property change seen, 0xd213... ending press");
				break;
			}

		} while (time_since (event_start) < 1000);
	}
	GP_LOG_D ("releasing shutterbutton");

	/* release full-press */
	propval.u16 = 1;
	C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterRelease, &propval, PTP_DTC_UINT16));

	/* release half-press */
	propval.u16 = 1;
	C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterHalfRelease, &propval, PTP_DTC_UINT16));

	GP_LOG_D ("waiting for image availability");
	event_start = time_now();
	do {
		/* break if we got it from above focus wait already for some reason, seen on A6000 */
		if (newobject) break;
#if 1
		/* needed on older cameras like the a58, check for events ... */
		/* This would be unsafe if we get an out-of-order event with no objects present, but
		 * we drained all events above */
		C_PTP (ptp_check_event_queue (params));
		if (ptp_get_one_event(params, &event)) {
			GP_LOG_D ("during wait for image event.code=%04x Param1=%08x", event.Code, event.Param1);
			if (event.Code == PTP_EC_Sony_ObjectAdded) {
				newobject = event.Param1;
				GP_LOG_D ("SONY ObjectAdded received, ending wait");
				break;
			}
		}
#endif

		C_PTP (ptp_sony_getalldevicepropdesc (params)); /* avoid caching */
		C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_SONY_ObjectInMemory, &dpd));
		GP_LOG_D ("DEBUG== 0xd215 after capture = %d", dpd.CurrentValue.u16);

		/* if prop 0xd215 > 0x8000, the object in RAM is available at location 0xffffc001 */
		/* This variable also turns to 1 , but downloading then will crash the firmware
		 * we seem to need to wait for 0x8000 */
		if (dpd.CurrentValue.u16 >= 0x8000) {
			GP_LOG_D ("SONY ObjectInMemory count change to 0x%x seen, ending wait", dpd.CurrentValue.u16);
			newobject = 0xffffc001;
			if (dpd.CurrentValue.u16 == 0x8001) {
				/* Also synthesize a capture complete event, if its just 1 image. */
				event.Code = PTP_EC_CaptureComplete;
				event.Nparam = 0;
				ptp_add_event (params, &event);
			}
			break;
		}

	/* 30 seconds are maximum capture time currently, so use 30 seconds + 5 seconds image saving at most. */
	} while (time_since (event_start) < 35000);
	GP_LOG_D ("ending image availability");

	/* If the camera does not report object presence, it will crash if we access 0xffffc001 ... */
	if (!newobject) {
		GP_LOG_E("no object found during event polling. perhaps no focus...");
		return GP_ERROR;
	}
	/* FIXME: handle multiple images (as in BurstMode) */
	C_PTP (ptp_getobjectinfo (params, newobject, &oi));

	log_objectinfo(params, &oi);
	sprintf (path->folder,"/");
	if (oi.Filename && strlen(oi.Filename) > 4) {
		snprintf (path->name, sizeof(path->name), "capt_%s", oi.Filename);  // capt prefix is mandatory when deleting file
	} else {
		if (oi.ObjectFormat == PTP_OFC_SONY_RAW)
			sprintf (path->name, "capt%04d.arw", params->capcnt++);
		else
			sprintf (path->name, "capt%04d.jpg", params->capcnt++);
	}
	ret = add_objectid_and_upload (camera, path, context, newobject, &oi);
	ptp_free_objectinfo (&oi);
	return ret;
}

static int
camera_sony_qx_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path, GPContext *context)
{
	PTPParams	*params = &camera->pl->params;
	PTPPropValue	propval;
	PTPObjectInfo	oi;
	uint32_t	newobject = 0;
	struct timeval	event_start;
	PTPDevicePropDesc	dpd;
	int		res;

	C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_SONY_QX_OperatingMode, &dpd));

	memset(&oi,0,sizeof(oi));
	while (dpd.CurrentValue.u8 != 2) {
		propval.u8 = 2; /* 2 is Still Capture */
		C_PTP (ptp_sony_qx_setdevicecontrolvaluea (params, PTP_DPC_SONY_QX_OperatingMode, &propval, PTP_DTC_UINT8));
		/* lets try to get the props ... */
		C_PTP (ptp_sony_qx_getalldevicepropdesc (params)); /* avoid caching */
		C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_SONY_QX_OperatingMode, &dpd));
	}

#if 0

	C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_CompressionSetting, &dpd));

	GP_LOG_D ("dpd.CurrentValue.u8 = %x", dpd.CurrentValue.u8);
	GP_LOG_D ("dpd.DefaultValue.u8 = %x", dpd.DefaultValue.u8);

	if (dpd.CurrentValue.u8 == 0)
		dpd.CurrentValue.u8 = dpd.DefaultValue.u8;
	if (dpd.CurrentValue.u8 == 0x13) {
		GP_LOG_D ("expecting raw+jpeg capture");
	}
#endif
	/* half-press (S1 press?) */
	propval.u16 = 2;
	C_PTP (ptp_sony_qx_setdevicecontrolvalueb (params, PTP_DPC_SONY_QX_AutoFocus, &propval, PTP_DTC_UINT16));

	event_start = time_now();
	do {
		unsigned char	*object = NULL;
		uint16_t	ret;

		ret = ptp_getobject (params, 0xffffc002, &object);
		if (ret == PTP_RC_AccessDenied)
			break;	/* indicator that image is there */
		free (object);
	} while (time_since (event_start) < 500);

	/* full-press (S2 press?) */
	propval.u16 = 2;
	C_PTP (ptp_sony_qx_setdevicecontrolvalueb (params, PTP_DPC_SONY_QX_Capture, &propval, PTP_DTC_UINT16));


	/* C Sharp code now does 300ms wait */

#if 0
	/* Check if we are in manual focus to skip the wait for focus */
	C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_FocusMode, &dpd));
	if (dpd.CurrentValue.u16 != 1) { /* 1 is Manual .. no need to wait there for focusing */

		/* Now hold down the shutter button for a bit. We probably need to hold it as long as it takes to
		* get focus, indicated by the 0xD213 property. But hold it for at most 1 second.
		*/
#endif
		GP_LOG_D ("holding down shutterbutton for 1 second... ");
		event_start = time_now();
		do {
			unsigned char *object = NULL;
			uint16_t	ret;

			C_PTP (ptp_generic_getdevicepropdesc (params, 0xd6e0, &dpd));

			if (dpd.CurrentValue.u8 != 0)
				break;

			ret = ptp_getobject (params, 0xffffc002, &object);
			if (ret == PTP_RC_AccessDenied)
				break;	/* indicator that image is there */
			free (object);

			/* Alternative code in case we miss the event */

			C_PTP (ptp_sony_qx_getalldevicepropdesc (params)); /* avoid caching */
		} while (time_since (event_start) < 500);
#if 0
	}
#endif
	GP_LOG_D ("releasing shutterbutton");

	/* release full-press */
	propval.u16 = 1;
	C_PTP (ptp_sony_qx_setdevicecontrolvalueb (params, PTP_DPC_SONY_QX_Capture, &propval, PTP_DTC_UINT16));

	event_start = time_now();
	do {
		unsigned char	*object = NULL;
		uint16_t	ret;

		ret = ptp_getobject (params, 0xffffc002, &object);
		if (ret == PTP_RC_AccessDenied)
			break;	/* indicator that image is there */
		free (object);
	} while (time_since (event_start) < 500);


	/* release half-press */
	propval.u16 = 1;
	C_PTP (ptp_sony_qx_setdevicecontrolvalueb (params, PTP_DPC_SONY_QX_AutoFocus, &propval, PTP_DTC_UINT16));


	/* csharp now waits for 1 second */

	GP_LOG_D ("waiting for image availability");
	event_start = time_now();
	do {
		/* break if we got it from above focus wait already for some reason, seen on A6000 */

		oi.ObjectFormat = 0;
		C_PTP (ptp_getobjectinfo (params, 0xffffc001, &oi));
		if (oi.ObjectFormat) {
			newobject = 0xffffc001;
			break;
		}
		ptp_free_objectinfo (&oi);

		C_PTP (ptp_sony_qx_getalldevicepropdesc (params)); /* avoid caching */
		/* 30 seconds are maximum capture time currently, so use 30 seconds + 5 seconds image saving at most. */
	} while (time_since (event_start) < 35000);
	GP_LOG_D ("ending image availability");

	/* If the camera does not report object presence, it will crash if we access 0xffffc001 ... */
	if (!newobject) {
		GP_LOG_E("no object found during event polling. try anyway 0xffffc001...");
		newobject = 0xffffc001;
		/*return GP_ERROR;*/
	}
	/* FIXME: handle multiple images (as in BurstMode) */

	GP_LOG_D ("waiting for ffffc001 objectinfo availability");
	/* QX software also seems to do it, queries objectinfo and needs several tries */
	event_start = time_now();
	do {
		oi.ObjectFormat = 0;
		C_PTP (ptp_getobjectinfo (params, newobject, &oi));
		if (oi.ObjectFormat)
			break;

		C_PTP (ptp_sony_qx_getalldevicepropdesc (params)); /* avoid caching */
	} while (!oi.ObjectFormat && (time_since (event_start) < 5000));

	sprintf (path->folder,"/");
	if (oi.ObjectFormat == PTP_OFC_SONY_RAW)
		sprintf (path->name, "capt%04d.arw", params->capcnt++);
	else
		sprintf (path->name, "capt%04d.jpg", params->capcnt++);
	res = add_objectid_and_upload (camera, path, context, newobject, &oi);
	ptp_free_objectinfo (&oi);
	return res;
}

static int
camera_fuji_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path, GPContext *context)
{
	PTPParams		*params = &camera->pl->params;
	PTPPropValue		propval;
	PTPObjectHandles	handles = {0}, beforehandles = {0};
	int			gotone;
	uint32_t		newobject = 0, newobject2 = 0;
	PTPContainer		event, newevent;
	struct timeval		event_start;
	int			back_off_wait = 0;
	unsigned int		waittime = 35*1000;

	GP_LOG_D ("camera_fuji_capture");

	if (params->inliveview) {
		GP_LOG_D ("terminating running liveview");
		params->inliveview = 0;
		C_PTP (ptp_terminateopencapture (params,params->opencapture_transid));
	}

	if (have_prop(camera, params->deviceinfo.VendorExtensionID, PTP_DPC_FUJI_PriorityMode)) {
		propval.u16 = 0x0002;
		LOG_ON_PTP_E (ptp_setdevicepropvalue (params, PTP_DPC_FUJI_PriorityMode, &propval, PTP_DTC_UINT16));
	}

	C_PTP (ptp_getobjecthandles (params, PTP_HANDLER_SPECIAL, 0x000000, 0x000000, &beforehandles));

	C_PTP_REP (ptp_getdevicepropvalue (params, PTP_DPC_ExposureTime, &propval, PTP_DTC_UINT32));
	if (propval.u32 >= 10079368) {/* if longer than 10 seconds, switch to 2 hours wait max. (we could also add a translation table here if needed) */
		switch (propval.u32) {
		/* 2 times to allow for black picture, + safety time */
		case 64000180: waittime = 2*60*60*1000 + 1*60*1000;break;
		case 64000150: waittime = 2*30*60*1000 + 1*60*1000;break;
		case 64000120: waittime = 2*15*60*1000 + 1*60*1000;break;
		case 64000090: waittime = 2*8*60*1000 + 1*30*1000;break;
		case 64000060: waittime = 2*4*60*1000 + 1*30*1000;break;
		case 64000030: waittime = 2*2*60*1000 + 1*30*1000;break;
		case 64000000: waittime = 2*1*60*1000 + 1*15*1000;break;
		case 50796833: waittime = 2*1*50*1000 + 1*15*1000;break; /* 50s */
		case 40317473: waittime = 2*1*40*1000 + 1*15*1000;break; /* 40s */
		case 32000000: waittime = 2*1*30*1000 + 1*15*1000;break; /* 30s */
		case 25398416: waittime = 2*1*25*1000 + 1*15*1000;break; /* 25s */
		case 20158736: waittime = 2*1*20*1000 + 1*15*1000;break; /* 20s */
		case 16000000: waittime = 2*1*16*1000 + 1*10*1000;break; /* 15s */
		case 12699208: waittime = 2*1*16*1000 + 1*10*1000;break; /* 15s */
		case 10079368: waittime = 2*1*16*1000 + 1*10*1000;break; /* 15s */
		default:
			GP_LOG_D("unknown exposure time %d, waiting 2 hours", propval.u32);
			waittime = 2*61*60*1000;
			break;
		}
	}

	/* focus */
	propval.u16 = 0x0200;
	C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &propval, PTP_DTC_UINT16));

	C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));

	/* poll camera until it is ready */
	propval.u16 = 0x0001;
	while (propval.u16 == 0x0001) {
		C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_FUJI_AFStatus, &propval, PTP_DTC_UINT16));
		GP_LOG_D ("XXX Ready to shoot? %X", propval.u16);
	}

	/* 2 - means OK apparently, 3 - means failed and initiatecapture will get busy. */
	if (propval.u16 == 3) { /* reported on out of focus */
		gp_context_error (context, _("Fuji Capture failed: Perhaps no auto-focus?"));

		propval.u16 = 0x0004;
		C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &propval, PTP_DTC_UINT16));
		C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));

		if (have_prop(camera, params->deviceinfo.VendorExtensionID, PTP_DPC_FUJI_PriorityMode)) {
			propval.u16 = 0x0001;
			LOG_ON_PTP_E (ptp_setdevicepropvalue (params, PTP_DPC_FUJI_PriorityMode, &propval, PTP_DTC_UINT16));
		}

		return GP_ERROR;
	}

	/* shoot */
	propval.u16 = 0x0304;
	C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &propval, PTP_DTC_UINT16));
	C_PTP_REP(ptp_initiatecapture(params, 0x00000000, 0x00000000));

	event_start = time_now();
	do {
		uint16_t ret, count = 0;
		uint16_t *events = NULL;

		C_PTP (ptp_fuji_getevents (params, &events, &count));
		/* FIXME: should do something with those if needed */
		free (events);

		/* FIXME: Marcus ... I need to review this when I get hands on a camera ... the objecthandles loop needs to go */
		/* Reporter in https://github.com/gphoto/libgphoto2/issues/133 says only 1 event ever is sent, so this does not work */
		/* there is a ObjectAdded event being sent */

		/* Marcus: X-Pro2 in current setup also sends just 1 event for the first capture, then none.
		C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &propval, PTP_DTC_UINT16));
		 * We might be missing something after capture.
		 * But we need to drain the event queue, otherwise wait_event will see this ObjectAdded event again. */

		C_PTP_REP (ptp_check_event (params));

		gotone = 0;
		while (ptp_get_one_event(params, &event)) {
			PTPObject	*ob;

			switch (event.Code) {
				case PTP_EC_ObjectAdded:
				case PTP_EC_FUJI_ObjectAdded:
					GP_LOG_D ("Event Code %04x, Param 1 %08x", event.Code, event.Param1);
					ret = ptp_object_want (params, event.Param1, PTPOBJECT_OBJECTINFO_LOADED, &ob);
					if (ret != PTP_RC_OK) {
						GP_LOG_E ("object added, but not found?");
						continue;
					}
					/* A directory was added, like initial DCIM/100NIKON or so. */
					if (ob->oi.ObjectFormat == PTP_OFC_Association) {
						GP_LOG_D ("new object 0x%08x is a directory, continuing", event.Param1);
						break;
					}
					if (newobject) {
						/* we already got one image ... means a secondary image in RAW+JPG. Push this to the event queue. */
						newevent.Code = PTP_EC_ObjectAdded;
						newevent.Param1 = newobject;
						ptp_add_event (params, &newevent);
					}
					newobject = event.Param1;
					GP_LOG_D ("newobject 0x%08x", newobject);
					/* we found a new file */
					CR (find_object_path (camera, &ob, path));
					add_objectid_and_upload (camera, path, context, newobject, &ob->oi);
					/* we need to proceed to download all images, in cases of RAW+JPG capture */
					gotone = 1;
					break;
				default:
					GP_LOG_D ("unexpected unhandled event Code %04x, Param 1 %08x", event.Code, event.Param1);
					break;
			}
		}
		if (gotone)  {
			free_array (&beforehandles);
			return GP_OK;
		}

		/* If we got no event seconds duplicate the nikon broken capture, as we do not know how to get events yet */

		GP_LOG_D ("XXXX missing fuji objectadded events workaround");

		/* clear path, so we get defined results even without object info */
		path->name[0]   = '\0';
		path->folder[0] = '\0';

		C_PTP (ptp_getobjecthandles (params, PTP_HANDLER_SPECIAL, 0x000000, 0x000000, &handles));

		/* if (handles.n == params->handles.n)
		 *	continue;
		 * While this is a potential optimization, lets skip it for now.
		 */
		newobject = 0;
		for_each (uint32_t*, phandle, handles) {
			unsigned int 	j;
			PTPObject	*ob;

			/* look if we saw the objecthandle before capture */
			for (j=0;j<beforehandles.len;j++)
				if (beforehandles.val[j] == *phandle)
					break;
			if (j != beforehandles.len)
				continue;
			GP_LOG_D ("new object 0x%08x found", *phandle);
			gotone = 1;

			ret = ptp_object_want (params, *phandle, PTPOBJECT_OBJECTINFO_LOADED, &ob);
			if (ret != PTP_RC_OK) {
				GP_LOG_E ("object added, but not found?");
				continue;
			}
			/* A directory was added, like initial DCIM/100NIKON or so. */
			if (ob->oi.ObjectFormat == PTP_OFC_Association) {
				GP_LOG_D ("new object 0x%08x is a directory, continuing", *phandle);
				continue;
			}
			if (newobject) {
				/* we already got one image ... means a secondary image in RAW+JPG. Push this to the event queue. */
				event.Code = PTP_EC_ObjectAdded;
				event.Param1 = newobject;
				ptp_add_event (params, &event);
			}
			newobject = *phandle;
			GP_LOG_D ("newobject 0x%08x, newobject2 0x%08x", newobject, newobject2);
			/* we found a new file */
			CR (find_object_path (camera, &ob, path));
			add_objectid_and_upload (camera, path, context, newobject, &ob->oi);
			/* we need to proceed to download all images, in cases of RAW+JPG capture */
		}
		free_array (&handles);

		if (gotone)  {
			free_array (&beforehandles);
			return GP_OK;
		}
	}  while (waiting_for_timeout (&back_off_wait, event_start, waittime));
	free_array (&beforehandles);
	return GP_ERROR;
}

static int
camera_panasonic_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path, GPContext *context)
{
	PTPParams	*params = &camera->pl->params;
	PTPContainer	event;
	uint32_t	newobject = 0;
	struct timeval	event_start;
	int		back_off_wait = 0;
	PTPObject	*ob = NULL;

	//C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_CompressionSetting, &dpd));

	//GP_LOG_D ("dpd.CurrentValue.u8 = %x", dpd.CurrentValue.u8);
	//GP_LOG_D ("dpd.DefaultValue.u8 = %x", dpd.DefaultValue.u8);

	//if (dpd.CurrentValue.u8 == 0)
	//	dpd.CurrentValue.u8 = dpd.DefaultValue.u8;
	//if (dpd.CurrentValue.u8 == 0x13) {
	//	GP_LOG_D ("expecting raw+jpeg capture");
	//}

	uint32_t currentVal;
	uint16_t valuesize;
	uint32_t waitMS = 1000;

	ptp_panasonic_getdeviceproperty(params, PTP_DPC_PANASONIC_ShutterSpeed, &valuesize, &currentVal);

	float f;
	if(currentVal == 0xFFFFFFFF) {
		waitMS = 1000;
	} else if(currentVal & 0x80000000) {
		currentVal &= ~0x80000000;
		f = (float) currentVal;
		waitMS = (uint32_t)f + 1000;
	} else {
		waitMS = 1000;
	}


	// clear out old events
	GP_LOG_D ("**** GH5: checking old events...");
	C_PTP_REP (ptp_check_event (params));
	GP_LOG_D ("**** GH5: draining old events...");
	while (ptp_get_one_event(params, &event));

	GP_LOG_D ("**** GH5: trigger capture...");
	C_PTP_REP (ptp_panasonic_capture(params));

	usleep(waitMS * 1000);

	event_start = time_now();

	do {
		GP_LOG_D ("**** GH5: checking for new object...");
		C_PTP_REP (ptp_check_event (params));

		while (ptp_get_one_event(params, &event)) {
			switch (event.Code) {
			case 0xC101:
				ptp_panasonic_9401(params, event.Param1); // not sure if this is needed or what this does (following LUMIXTether)
			case 0xC107:
				//event_start = time_now(); // still working...
				break;
			case PTP_EC_PANASONIC_ObjectAdded:
			case PTP_EC_PANASONIC_ObjectAddedSDRAM: /* marcus: check if this works */
				newobject = event.Param1;
				C_PTP_REP (ptp_object_want (params, newobject, PTPOBJECT_OBJECTINFO_LOADED, &ob));

				if (ob->oi.ObjectFormat != PTP_OFC_Association)
					goto downloadfile;
				newobject = 0;
				/* new folder ... wait a bit longer */
				break;
			default:
				GP_LOG_D ("unexpected unhandled event Code %04x, Param 1 %08x", event.Code, event.Param1);
				break;
			}
		}
	}  while (waiting_for_timeout (&back_off_wait, event_start, 65000)); /* wait for 66 seconds after busy is no longer signaled */

downloadfile:

	usleep(50000); // it seems there can be an error if the object is accessed too soon

	path->name[0]='\0';
	path->folder[0]='\0';

	/* Synthesize a capture complete event to avoid waits. */
	event.Code = PTP_EC_CaptureComplete;
	event.Nparam = 0;
	ptp_add_event (params, &event);

	if (newobject != 0) /* NOTE: association add handled */
		return add_object_to_fs_and_path (camera, newobject, path, context);
	return GP_ERROR;
}

static int
camera_olympus_omd_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path, GPContext *context)
{
	PTPParams	*params = &camera->pl->params;
	PTPContainer	event;
	uint32_t	newobject = 0;
	struct timeval	event_start;
	int		back_off_wait = 0;
	PTPPropValue	propval;

	// clear out old events
	//C_PTP_REP (ptp_check_event (params));
	//while (ptp_get_one_event(params, &event));

	C_PTP_REP (ptp_getdevicepropvalue (params, PTP_DPC_OLYMPUS_CaptureTarget, &propval, PTP_DTC_UINT16));
	C_PTP_REP (ptp_olympus_omd_capture(params));

	usleep(100);

	event_start = time_now();
	do {
		C_PTP_REP (ptp_check_event (params));

		while (ptp_get_one_event(params, &event)) {
			switch (event.Code) {
			case PTP_EC_Olympus_ObjectAdded:
			case PTP_EC_Olympus_ObjectAdded_New:	/* seen in newer traces, https://github.com/gphoto/gphoto2/issues/310 */
			case PTP_EC_Olympus_CaptureComplete:
			case PTP_EC_ObjectAdded:
				newobject = event.Param1;
				goto downloadfile;
			default:
				GP_LOG_D ("unexpected unhandled event Code %04x, Param 1 %08x", event.Code, event.Param1);
				break;
			}
		}
	}  while (waiting_for_timeout (&back_off_wait, event_start, 65000)); /* wait for 0.5 seconds after busy is no longer signaled */

downloadfile:

	path->name[0]='\0';
	path->folder[0]='\0';

	if (newobject != 0) /* FIXME: does not handle association adds I think */
		return add_object_to_fs_and_path (camera, newobject, path, context);
	return GP_ERROR;
}

static int
camera_sigma_fp_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path, GPContext *context)
{
	PTPParams		*params = &camera->pl->params;
	unsigned char		*data = NULL;
	unsigned int		size = 0;
	CameraFile		*file;
	int			ret, tries;
	SIGMAFP_PictFileInfo2Ex	pictfileinfoex2;
	SIGMAFP_CaptureStatus	captstatus;

	C_PTP_REP (ptp_sigma_fp_getcapturestatus(params, 0, &captstatus));
	GP_LOG_D("status before snap 0x%04x", captstatus.status);

	C_PTP_REP (ptp_sigma_fp_snap(params, 1, 1));

	tries = 50;
	while (tries--) {
		C_PTP_REP (ptp_sigma_fp_getcapturestatus(params, 0, &captstatus));
		GP_LOG_D("trying ... status 0x%04x", captstatus.status);
		if ((captstatus.status & 0xf000) == 0x6000) {	/* failure */
			if (captstatus.status == 0x6001) {
				gp_context_error (context, _("Capture failed: No focus."));
				return GP_ERROR;
			}
			return GP_ERROR;
		}
#if 0
		/* the 0x80 flag seems to happen only if the camera starts doing stuff */
		if ((captstatus.status & 0xf000) == 0x8000) {	/* success */
			break;
		}
#endif
		if (captstatus.status == 0x0002) break;	/* success ? */
		/* 4 means processing */
		if (captstatus.status == 0x0005) break;	/* 5 means complete image created */

		usleep(200*1000);

	}
	C_PTP_REP (ptp_sigma_fp_getpictfileinfo2(params, &pictfileinfoex2));

	C_PTP_REP (ptp_sigma_fp_getbigpartialpictfile(params, pictfileinfoex2.fileaddress, 0, pictfileinfoex2.filesize, &data, &size));

	C_PTP_REP (ptp_sigma_fp_clearimagedbsingle(params, captstatus.imageid));

	if (snprintf (path->name, sizeof(path->name), "%s%s", pictfileinfoex2.name, pictfileinfoex2.fileext) >= (int)sizeof(path->name))
		GP_LOG_E("pictfileinfoex2.name and .fileext did not fit into path->name");
	strcpy (path->folder,"/");

	ret = gp_file_new (&file);
	if (ret != GP_OK) {
		free (data);
		return ret;
	}

	ret = gp_file_append (file, (char*)data+4, size-4);
	free (data);
	if (ret != GP_OK) {
		gp_file_free (file);
		return ret;
	}

	ret = gp_filesystem_append(camera->fs, path->folder, path->name, context);
	if (ret != GP_OK) {
		gp_file_free (file);
		return ret;
	}
	ret = gp_filesystem_set_file_noop(camera->fs, path->folder, path->name, GP_FILE_TYPE_NORMAL, file, context);
	if (ret != GP_OK) {
		gp_file_free (file);
		return ret;
	}
	return GP_OK;

#if 0
	CameraFileInfo info;
	info.file.fields = GP_FILE_INFO_TYPE |
			GP_FILE_INFO_WIDTH | GP_FILE_INFO_HEIGHT |
			GP_FILE_INFO_SIZE | GP_FILE_INFO_MTIME;
	strcpy_mime (info.file.type, params->deviceinfo.VendorExtensionID, ob->oi.ObjectFormat);
	info.file.width		= ob->oi.ImagePixWidth;
	info.file.height	= ob->oi.ImagePixHeight;
	info.file.size		= size;
	info.file.mtime		= time(NULL);

	info.preview.fields = GP_FILE_INFO_TYPE |
			GP_FILE_INFO_WIDTH | GP_FILE_INFO_HEIGHT |
			GP_FILE_INFO_SIZE;
	strcpy_mime (info.preview.type, params->deviceinfo.VendorExtensionID, ob->oi.ThumbFormat);
	info.preview.width	= ob->oi.ThumbPixWidth;
	info.preview.height	= ob->oi.ThumbPixHeight;
	info.preview.size	= ob->oi.ThumbSize;
	GP_LOG_D ("setting fileinfo in fs");
	return gp_filesystem_set_info_noop(camera->fs, path->folder, path->name, info, context);
#endif
}

/* Capture-wait budget and transfer-timeout constants, plus the
 * pentax_capture_timeout_ms() helper, now live in pentax-utils.[ch] so they
 * are unit-tested without hardware (issue #43). */
#define PENTAX_TRANSFER_BLOCK_SIZE (8U * 1024U * 1024U)

typedef struct {
	PTPParams *params;
	GPContext *context;
	struct timeval started;
	struct timeval last_progress;
	uint64_t bytes_transferred;
} PentaxCameraTransferContext;

static int
pentax_camera_get_transfer_command (void *user_data, uint8_t *operation,
		int32_t *operation_info)
{
	PentaxCameraTransferContext *transfer = user_data;
	unsigned char *data = NULL;
	unsigned int size = 0;
	uint16_t ptpres;
	int ret = GP_OK;

	ptpres = ptp_pentax_get_file_operation (transfer->params, &data, &size);
	if (ptpres != PTP_RC_OK)
		ret = translate_ptp_result (ptpres);
	else if (size < 5)
		ret = GP_ERROR_CORRUPTED_DATA;
	else {
		*operation = data[0];
		*operation_info = (int32_t)pentax_get_u32le (data + 1);
	}
	free (data);
	return ret;
}

static int
pentax_camera_get_transfer_block (void *user_data, uint32_t requested,
		unsigned char **data, uint32_t *transferred)
{
	PentaxCameraTransferContext *transfer = user_data;
	unsigned int received = 0;
	uint16_t ptpres;

	ptpres = ptp_pentax_get_transfer_block (transfer->params, requested,
		data, &received, transferred);
	if (ptpres != PTP_RC_OK) {
		free (*data);
		*data = NULL;
		*transferred = 0;
		return translate_ptp_result (ptpres);
	}
	transfer->bytes_transferred += *transferred;
	transfer->last_progress = time_now ();
	return GP_OK;
}

static int
pentax_camera_transfer_cancelled (void *user_data)
{
	PentaxCameraTransferContext *transfer = user_data;

	return gp_context_cancel (transfer->context) == GP_CONTEXT_FEEDBACK_CANCEL;
}

static int
pentax_camera_transfer_timed_out (void *user_data)
{
	PentaxCameraTransferContext *transfer = user_data;
	unsigned long long total = time_since (transfer->started);
	unsigned long long idle = time_since (transfer->last_progress);

	/* A stalled camera (no bytes for a while) is a different failure
	 * from one legitimately streaming a huge image for a long time;
	 * only the former should trip the short bound (issue #38). */
	switch (pentax_transfer_timeout_reason (total, idle)) {
	case PENTAX_TRANSFER_TIMEOUT_STALLED:
		GP_LOG_E ("transfer stalled: %llu bytes so far, no progress "
			"for %llu ms", transfer->bytes_transferred, idle);
		return 1;
	case PENTAX_TRANSFER_TIMEOUT_CEILING:
		GP_LOG_E ("transfer exceeded absolute ceiling of %d ms after "
			"%llu bytes", PENTAX_TRANSFER_TIMEOUT_MS,
			transfer->bytes_transferred);
		return 1;
	default:
		break;
	}
	return 0;
}

/* Dual-format exposure reconciliation (issue #73): after the primary
 * candidate has been transferred and finalized, any additional candidates
 * belonging to the same exposure are consumed through the bounded
 * pentax_reconcile_extra_candidates() loop.  Each extra is transferred,
 * published into the camera filesystem under a collision-free name and
 * recorded in params->pentax.extra_capture_files so the caller can
 * retrieve it via gp_camera_get_extra_capture_files().  The RAW/DNG member
 * also remains on the camera SD when card writing is enabled (issue #53);
 * publishing here only makes the tether copy available. */
typedef struct {
	PTPParams *params;
	GPContext *context;
	Camera *camera;
	/* The primary candidate name is the only stable correlation exposed by
	 * this Pentax transfer queue.  A companion must retain this basename and
	 * use a different known image extension. */
	char primary_name[128];
	unsigned int expected_extra_candidates;
	/* Issue #176 follow-up: when set, a claimed orphan is also written to
	 * this directory before the camera object is deleted. Empty for the
	 * dual-format path, which has a live caller to hand the bytes to.
	 * last_recovered_path is an output field for the audit log.
	 *
	 * Issue #176 review: orphan_claim marks a recovery where no other owner
	 * exists, so the camera object may only be deleted once durable_owner
	 * says a durable copy positively exists. */
	char recovery_dir[256];
	unsigned long long recovery_capture_id;
	char last_recovered_path[512];
	int orphan_claim;
	int durable_owner;
} PentaxReconcileContext;

static int
pentax_reconcile_get_conditions (void *user_data, unsigned char **data,
	size_t *size)
{
	PentaxReconcileContext *rc = user_data;
	unsigned int usize = 0;
	uint16_t ptpres;

	ptpres = ptp_pentax_get_all_conditions (rc->params, data, &usize);
	*size = usize;
	return ptpres == PTP_RC_OK ? GP_OK : translate_ptp_result (ptpres);
}

static int
pentax_reconcile_get_candidate_info (void *user_data, unsigned char **data,
	size_t *size)
{
	PentaxReconcileContext *rc = user_data;
	unsigned int usize = 0;
	uint16_t ptpres;

	ptpres = ptp_pentax_get_transfer_candidate_info (rc->params,
		PTP_PENTAX_TRANSFER_FILE_CAPTURE, data,
		&usize);
	*size = usize;
	return ptpres == PTP_RC_OK ? GP_OK : translate_ptp_result (ptpres);
}

static int
pentax_reconcile_delete_candidate (void *user_data)
{
	PentaxReconcileContext *rc = user_data;
	uint16_t ptpres;

	/* Issue #176 review: deleting an orphan is only safe once a durable
	 * owner positively exists. A disabled, unusable or failed durable
	 * destination must leave the camera object intact, otherwise
	 * configuration alone re-enables the data loss this recovery exists to
	 * prevent. */
	if (!pentax_orphan_delete_permitted (rc->orphan_claim,
		rc->durable_owner)) {
		GP_LOG_E ("orphan recovery: no durable owner was established; "
			"keeping the camera candidate and leaving the shutter "
			"blocked");
		return GP_ERROR_CORRUPTED_DATA;
	}
	ptpres = ptp_pentax_delete_transfer_candidate (rc->params);

	return ptpres == PTP_RC_OK ? GP_OK : translate_ptp_result (ptpres);
}

static int
pentax_reconcile_cancelled (void *user_data)
{
	PentaxReconcileContext *rc = user_data;

	return gp_context_cancel (rc->context) == GP_CONTEXT_FEEDBACK_CANCEL;
}

/* Candidate ownership is deliberately narrower than candidate order or the
 * expected output count.  Pentax candidate metadata has no request ID, but a
 * RAW+JPEG exposure does expose the same camera-assigned basename for both
 * formats.  Accept only that known companion relation; preserve everything
 * else as stale/ambiguous output. */
static int
pentax_reconcile_candidate_is_owned (void *user_data, uint32_t handle,
	const unsigned char *info, size_t info_size, const char *name)
{
	PentaxReconcileContext *rc = user_data;

	(void)handle;
	(void)info;
	(void)info_size;
	return rc && pentax_candidate_is_same_exposure_companion (
		rc->primary_name, name);
}

/* Transfer the pending extra candidate and publish it into the camera
 * filesystem.  The candidate still exists at this point (the delete runs
 * afterwards), so its filename can be read for the publication name. */
static int
pentax_reconcile_transfer_candidate (void *user_data, PentaxCaptureBuffer *buffer)
{
	PentaxReconcileContext *rc = user_data;
	PTPParams *params = rc->params;
	PentaxCameraTransferContext transfer = {params, rc->context, {0, 0}};
	PentaxTransferOps transfer_operations = {
		&transfer,
		PENTAX_TRANSFER_BLOCK_SIZE,
		pentax_camera_get_transfer_command,
		pentax_camera_get_transfer_block,
		pentax_camera_transfer_cancelled,
		pentax_camera_transfer_timed_out
	};
	unsigned char *cinfo = NULL;
	unsigned int cisize = 0;
	char name[128] = {0};
	CameraFile *file = NULL;
	size_t published_size = 0;
	int ret;

	transfer.started = time_now ();
	transfer.last_progress = transfer.started;
	/* Per candidate: a previous object reaching disk says nothing about this
	 * one, so the durable-owner evidence the delete relies on starts clear. */
	rc->durable_owner = 0;
	ret = pentax_transfer_run (buffer, &transfer_operations);
	if (ret < GP_OK)
		return ret;

	/* Read the candidate filename while it still exists. */
	if (PTP_RC_OK == ptp_pentax_get_transfer_candidate_info (params,
			PTP_PENTAX_TRANSFER_FILE_CAPTURE,
		    &cinfo, &cisize)) {
		if (pentax_candidate_filename (cinfo, cisize, name, sizeof (name)) != GP_OK)
			name[0] = '\0';
	}
	free (cinfo);
	if (!rc->camera || !name[0]) {
		GP_LOG_E ("candidate transfer succeeded but its output name is unknown; "
			"preserving the camera candidate rather than deleting an unpublished file");
		return GP_ERROR_CORRUPTED_DATA;
	}

	/* Publish into the camera filesystem so the extra member is
	 * retrievable without re-downloading from the SD card. */
	{
		CameraFilePath extra;
		int slot = params->pentax.extra_capture_count;
		GPContext *probe_context = gp_context_new ();
		int existing;
		int probe_ret;
		int written;

		memset (&extra, 0, sizeof (extra));
		strcpy (extra.folder, "/");
		strcpy (extra.name, name);
		if (!probe_context) {
			GP_LOG_E ("could not allocate collision-probe context; preserving "
				"candidate %s", name);
			return GP_ERROR_NO_MEMORY;
		}
		existing = gp_filesystem_number (rc->camera->fs, extra.folder,
			extra.name, probe_context);
		gp_context_unref (probe_context);
		if (existing < GP_OK && existing != GP_ERROR_FILE_NOT_FOUND &&
			existing != GP_ERROR_BAD_PARAMETERS) {
			GP_LOG_E ("collision probe of companion %s failed (%d); preserving "
				"candidate", extra.name, existing);
			return existing;
		}
		if (existing >= GP_OK) {
			char stem[sizeof (extra.name)];
			char extension[sizeof (extra.name)];
			const char *dot = strrchr (extra.name, '.');
			int suffix = 1;

			extension[0] = '\0';
			if (dot)
				written = snprintf (stem, sizeof (stem), "%.*s",
					(int)(dot - extra.name), extra.name);
			else
				written = snprintf (stem, sizeof (stem), "%s", extra.name);
			if (written < 0 || (size_t)written >= sizeof (stem))
				return GP_ERROR_BAD_PARAMETERS;
			if (dot) {
				written = snprintf (extension, sizeof (extension), "%s", dot);
				if (written < 0 || (size_t)written >= sizeof (extension))
					return GP_ERROR_BAD_PARAMETERS;
			}
			do {
				if (dot)
					written = snprintf (extra.name, sizeof (extra.name),
						"%s_%d%s", stem, suffix, extension);
				else
					written = snprintf (extra.name, sizeof (extra.name),
						"%s_%d", stem, suffix);
				if (written < 0 || (size_t)written >= sizeof (extra.name))
					return GP_ERROR_BAD_PARAMETERS;
				suffix++;
				existing = gp_filesystem_number (rc->camera->fs,
					extra.folder, extra.name, rc->context);
				if (existing < GP_OK && existing != GP_ERROR_FILE_NOT_FOUND &&
					existing != GP_ERROR_BAD_PARAMETERS)
					return existing;
			} while (existing >= GP_OK && suffix < 1000);
			if (existing >= GP_OK)
				return GP_ERROR_FILE_EXISTS;
		}

		ret = gp_file_new (&file);
		if (ret == GP_OK) {
			published_size = buffer->size;
			ret = gp_file_set_data_and_size (file, (char *)buffer->data,
				buffer->size);
			ret = pentax_capture_buffer_disown_on_success (buffer, ret);
		}
		if (ret == GP_OK) {
			gp_file_set_mtime (file, time (NULL));
			ret = gp_filesystem_append (rc->camera->fs, extra.folder,
				extra.name, rc->context);
		}
		if (ret == GP_OK)
			ret = gp_filesystem_set_file_noop (rc->camera->fs, extra.folder,
				extra.name, GP_FILE_TYPE_NORMAL, file, rc->context);
		if (ret == GP_OK)
			ret = pentax_capture_publication_add (params, &extra, file);
		if (ret == GP_OK && rc->recovery_dir[0]) {
			/* Issue #176 follow-up: the publication above only keeps the
			 * bytes alive until the publication list is cleared, which the
			 * orphan path does before it returns. Device evidence: the claim
			 * at 21:22:59 logged outcome=cleared recovered=1 names=IMGP3794.DNG
			 * and no such file exists anywhere on the card, so the frame was
			 * deleted from the camera after a verified download into RAM and
			 * then dropped. Writing it here is what makes the log line's
			 * "preserve-then-delete-only-after-verified-download" true. A
			 * failed write is fatal to the claim, so the object is kept. */
			int attempt = 0;
			char dest[512];

			for (;;) {
				if (!pentax_orphan_recovery_path_unique (
					    rc->recovery_dir, extra.name,
					    rc->recovery_capture_id, attempt, dest,
					    sizeof (dest))) {
					GP_LOG_E ("orphan recovery: could not build a destination path "
						"for %s in %s; preserving the camera candidate",
						extra.name, rc->recovery_dir);
					ret = GP_ERROR_BAD_PARAMETERS;
					break;
				}
				/* A destination that already holds a recovered frame must
				 * not be overwritten (issue #176 review): take the next
				 * unique name instead of racing the save. */
				if (access (dest, F_OK) == 0) {
					GP_LOG_D ("orphan recovery: %s already exists, "
						"trying the next unique name", dest);
					if (++attempt > 9) {
						GP_LOG_E ("orphan recovery: no free destination "
							"for %s in %s; preserving the camera "
							"candidate", extra.name,
							rc->recovery_dir);
						ret = GP_ERROR_FILE_EXISTS;
						break;
					}
					continue;
				}
				ret = gp_file_save (file, dest);
				if (ret == GP_OK) {
					GP_LOG_D ("orphan recovery: wrote %u bytes to %s",
						(unsigned)published_size, dest);
					snprintf (rc->last_recovered_path,
						sizeof (rc->last_recovered_path), "%s", dest);
					/* The invariant the delete depends on: a durable
					 * owner now positively exists. */
					rc->durable_owner = 1;
					break;
				}
				unlink (dest);
				GP_LOG_E ("orphan recovery: could not write %s (%d); "
					"preserving the camera candidate", dest, ret);
				break;
			}
		}
		if (ret < GP_OK) {
			GP_LOG_E ("failed to publish extra capture file %s/%s (%d)",
				extra.folder, extra.name, ret);
			if (file)
				gp_file_unref (file);
			return ret;
		} else if (slot < (int)(sizeof (params->pentax.extra_capture_files)
			/ sizeof (params->pentax.extra_capture_files[0]))) {
			params->pentax.extra_capture_files[slot] = extra;
			params->pentax.extra_capture_count = slot + 1;
			GP_LOG_D ("published extra capture file %s/%s (%u bytes)",
				extra.folder, extra.name, (unsigned)published_size);
		}
	}

	if (file)
		gp_file_unref (file);
	return pentax_candidate_output_published (ret == GP_OK,
		name[0] != '\0', ret == GP_OK) ?
		GP_OK : GP_ERROR_CORRUPTED_DATA;
}

/* Dual-format exposure support (issue #73): report the extra files
 * published by the last capture.  The list is reset at the start of every
 * capture, so it always describes the most recent exposure. */
/* Issue #175: an orphan candidate is a pending output that this process did
 * not initiate and is not currently serving. Admission already refuses the
 * shutter in that state and prescribes "recover-output-with-ownership", but
 * until now nothing implemented it, so one lost frame latched the gate for the
 * rest of the session (device evidence: SP_0225 accepted at 18:50, never
 * written, and every capture through SP_0228 refused with -110).
 *
 * Ownership here is proven by elimination rather than by a request id, which
 * this Pentax transfer queue does not expose: pentax_orphan_candidate_claimable
 * has already established that no capture of ours is in flight, so the object
 * cannot belong to a live request. That is the same standard the pre-shutter
 * comment demands, just actually enforced -- the object is transferred and
 * published before it is deleted, and a failed claim leaves it intact.
 *
 * The bounded loop, the transfer, the collision-free publication and the
 * delete are the ones already used for dual-format reconciliation (#73); only
 * the ownership predicate differs. */
static int
pentax_orphan_candidate_is_owned (void *user_data, uint32_t handle,
	const unsigned char *info, size_t info_size, const char *name)
{
	(void)user_data;
	(void)info;
	(void)info_size;
	(void)name;
	/* The claimability decision is made once, before the loop, from the
	 * admission state. Every candidate the loop reaches while no capture of
	 * ours is in flight is therefore an orphan by that same definition. */
	return handle != 0;
}

/* Issue #176 follow-up: where a claimed orphan is written to disk. The
 * appliance's capture output directory is the only writable, user-visible place
 * the app already reads, so a recovered frame lands where the operator can find
 * it. Override with OPENPOLARIS_PENTAX_ORPHAN_DIR; set it empty to disable. */
static const char *
pentax_orphan_recovery_dir (void)
{
	static const char *cached;
	const char *v;

	if (cached)
		return cached[0] ? cached : NULL;
	v = getenv ("OPENPOLARIS_PENTAX_ORPHAN_DIR");
	if (v && !v[0])
		cached = "";
	else if (v && v[0] == '/')
		cached = v;
	else
		cached = "/app/sd/normal";
	return cached[0] ? cached : NULL;
}

static int
pentax_recover_orphan_candidates (Camera *camera, GPContext *context,
	unsigned long long capture_id)
{
	PTPParams *params = &camera->pl->params;
	const char *recovery_dir = pentax_orphan_recovery_dir ();
	PentaxReconcileContext orphan_context = {
		params, context, camera, {0}, 0, "", 0, {0}, 0, 0
	};
	PentaxReconcileOps orphan_ops = {
		&orphan_context,
		pentax_reconcile_get_conditions,
		pentax_reconcile_get_candidate_info,
		pentax_orphan_candidate_is_owned,
		pentax_reconcile_transfer_candidate,
		pentax_reconcile_delete_candidate,
		pentax_reconcile_cancelled
	};
	char names[4][128];
	int recovered = 0;
	int rret;

	/* Issue #176 review: this is an orphan claim, so the delete is gated on a
	 * durable owner. Without a usable destination the claim fails and the
	 * object stays on the camera with the shutter still blocked, rather than
	 * being deleted into memory that is about to be cleared. */
	orphan_context.orphan_claim = 1;
	if (!recovery_dir) {
		/* Only reached when a candidate was actually observed, so there is
		 * something here that would otherwise be downloaded and then thrown
		 * away. Refuse before spending the transfer. */
		fprintf (stderr, "[pentax-recovery] capture=%llu path=orphan-recovery "
			"outcome=destination-unavailable recovered=0 accepted=0 "
			"action=keep-camera-object; keep-shutter-blocked; "
			"configure-a-durable-destination\n", capture_id);
		fflush (stderr);
		GP_LOG_E ("orphan recovery: no usable durable destination is configured; "
			"keeping the camera candidate and leaving the shutter blocked");
		return GP_ERROR_CORRUPTED_DATA;
	}
	if (snprintf (orphan_context.recovery_dir,
		sizeof (orphan_context.recovery_dir), "%s", recovery_dir) >=
		(int)sizeof (orphan_context.recovery_dir))
		orphan_context.recovery_dir[0] = '\0';
	orphan_context.recovery_capture_id = capture_id;

	/* min_count 0 lets the loop finish as soon as the queue is empty; the
	 * count and wall-clock bounds are what stop a wedged camera from
	 * hanging the caller. */
	rret = pentax_reconcile_extra_candidates (&orphan_ops, 4, 30 * 1000, 0,
		names, &recovered);
	fprintf (stderr, "[pentax-recovery] capture=%llu path=orphan-recovery "
		"outcome=%s recovered=%d%s%s%s accepted=%d "
		"action=preserve-then-delete-only-after-verified-download%s%s\n",
		capture_id,
		rret == GP_OK ? (recovered ? "cleared" : "nothing-pending")
		              : "failed",
		recovered,
		recovered ? " names=" : "",
		recovered ? names[0] : "",
		(recovered > 1) ? " (and further members)" : "",
		rret == GP_OK ? 1 : 0,
		orphan_context.last_recovered_path[0] ? " wrote=" : "",
		orphan_context.last_recovered_path[0] ?
			orphan_context.last_recovered_path : "");
	fflush (stderr);
	if (rret < GP_OK) {
		GP_LOG_E ("orphan candidate recovery failed (%d); %d object(s) "
			"recovered before that; keeping the shutter blocked",
			rret, recovered);
		return rret;
	}
	/* The published files belong to an earlier request, so they must not be
	 * reported as this capture's outputs by the next get_extra_capture_files. */
	pentax_capture_publications_clear (params);
	params->pentax.extra_capture_count = 0;
	GP_LOG_D ("orphan candidate recovery complete: %d object(s) claimed",
		recovered);
	return GP_OK;
}

static int
camera_get_extra_capture_files (Camera *camera, CameraFilePath *paths,
	int max_count, int *count)
{
	PTPParams *params = &camera->pl->params;
	int n, i;

	if (!params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	n = params->pentax.extra_capture_count;
	if (paths && max_count > 0) {
		if (max_count < n)
			n = max_count;
		for (i = 0; i < n; i++)
			paths[i] = params->pentax.extra_capture_files[i];
	}
	if (count)
		*count = params->pentax.extra_capture_count;
	return GP_OK;
}

/* Issue #122: conditions reader for the fail-closed post-capture readiness wait.
 * Returns 0 (PTP_RC_OK) on a successful read so pentax_wait_for_idle() can
 * classify the frame; any other value is treated as UNKNOWN, never IDLE. */
static int
pentax_capture_read_conditions (void *user_data, unsigned char **data,
                                unsigned int *size)
{
        PTPParams *params = user_data;

        return ptp_pentax_get_all_conditions (params, data, size);
}

/* Issue #122 (TA follow-up): cancellation probe for the post-capture readiness
 * wait.  The pre-refactor inline loop checked gp_context_cancel() on every
 * iteration so a user/app cancel could not be swallowed by the full 15 s / 60 s
 * bound; this helper restores that across the refactor to pentax_wait_idle().
 * Returns non-zero when the operation has been cancelled, which makes the wait
 * exit promptly (returning -1) so the caller propagates GP_ERROR_CANCEL. */
static int
pentax_capture_cancel (void *user_data)
{
        GPContext *context = user_data;

        return gp_context_cancel (context) == GP_CONTEXT_FEEDBACK_CANCEL;
}

typedef enum {
	/* This is the ordinary camera-timed path used by both Manual and the
	 * configured-duration Bulb flow.  It must remain release mode 0. */
	PENTAX_CAPTURE_TIMED = 0,
	PENTAX_CAPTURE_BULB_START,
	PENTAX_CAPTURE_BULB_FINALIZE
} PentaxCaptureMode;

/* Monotonic milliseconds, used to measure how long pgphoto holds a Bulb start open.
 * pgphoto drives the requested exposure length by sleeping between its start and stop
 * edges rather than passing a duration, so on the camera-timed path the only place the
 * length becomes observable is the stop edge (Polaris issue #239). */
static uint64_t
pentax_monotonic_ms (void)
{
	struct timespec ts;

	if (clock_gettime (CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t) ts.tv_sec * 1000 + (uint64_t) ts.tv_nsec / 1000000;
}

static uint16_t
pentax_initiate_camera_timed_capture (PTPParams *params, uint32_t focus_mode)
{
	/* K-3 III Manual and camera-timed Bulb share the proven still-capture
	 * operation.  The camera owns the configured exposure duration; the host
	 * must not convert this into the experimental held-shutter release mode. */
	return ptp_pentax_initiate_capture (params, 0U, focus_mode, 0, 0, 0);
}

static uint16_t
pentax_initiate_experimental_held_capture (PTPParams *params,
	uint32_t focus_mode)
{
	/* Research-only action. The caller gates the model and live exposure mode. */
	return ptp_pentax_initiate_capture (params, 2U, focus_mode, 0, 0, 0);
}

/* One place decides what a latched capture_output_pending means, because three
 * admission paths used to derive it independently and each had to be fixed
 * separately. The flag is our own bookkeeping about a shutter whose publication
 * we never saw; only the camera can say whether it still owes the output. When
 * it positively reports an idle body with no active exposure and no candidate,
 * the obligation belongs to an abandoned request and is released, so one
 * timed-out capture cannot lock every later shutter for the life of the
 * process (Clog_000250 on o-v15r: captures 5 and 6 refused with field32=0
 * field36=0 after capture 4 timed out at 66 s). Anything ambiguous keeps the
 * fail-closed OUTPUT_UNRESOLVED block. */
static PentaxAdmissionBlockReason
pentax_admission_apply_output_obligation (PTPParams *params,
	unsigned long long capture_id, const char *path,
	PentaxAdmissionBlockReason camera_reason,
	uint32_t camera_capture, uint32_t camera_candidate)
{
	if (camera_reason != PENTAX_ADMISSION_BLOCK_NONE ||
	    !params->pentax.capture_output_pending)
		return camera_reason;

	if (pentax_output_obligation_releasable (
		    camera_reason,
		    params->pentax.transfer_state != PTP_PENTAX_TRANSFER_IDLE ||
		    params->pentax.bulb_action_active,
		    camera_capture, camera_candidate)) {
		params->pentax.capture_output_pending = 0;
		fprintf (stderr, "[pentax-recovery] capture=%llu "
			"path=obligation-release reason=camera-reports-no-output "
			"gate=%s field32=0x%08x field36=0x%08x released=1 "
			"action=forget-abandoned-obligation; continue-admission\n",
			capture_id, path, camera_capture, camera_candidate);
		return PENTAX_ADMISSION_BLOCK_NONE;
	}
	return PENTAX_ADMISSION_BLOCK_OUTPUT_UNRESOLVED;
}

/* IT2 starts its clock after successful release mode 2. A regular
 * capture with a host preset owns both edges. The explicit wheel already
 * owns its own clock in pgphoto and must never sleep here as well. */
static uint16_t
pentax_run_software_bulb (PTPParams *params, GPContext *context,
		uint32_t focus_mode, unsigned int seconds, int *stopped)
{
	uint64_t start, now, duration = seconds * 1000U;
	uint16_t response;
	*stopped = 0;
	if (!seconds || seconds > 600)
		return PTP_RC_InvalidParameter;
	response = pentax_initiate_experimental_held_capture (params, focus_mode);
	if (response != PTP_RC_OK)
		return response;
	start = pentax_monotonic_ms ();
	fprintf (stderr, "[pentax] software-bulb accepted mode=2 seconds=%u start_ms=%llu\n",
		seconds, (unsigned long long)start);
	/* Always send the stop, even if the clock fails or the client
	 * cancels. Never replay an ambiguous stop. */
	while (start && (now = pentax_monotonic_ms ()) >= start &&
	       now - start < duration) {
		uint64_t left = duration - (now - start);
		if (context && gp_context_cancel (context) == GP_CONTEXT_FEEDBACK_CANCEL)
			break;
		usleep ((left < 25 ? left : 25) * 1000);
	}
	*stopped = 1;
	return ptp_pentax_terminate_capture (params, 2U);
}

static int
camera_pentax_capture_internal (Camera *camera, CameraFilePath *path,
	GPContext *context, PentaxCaptureMode mode)
{
	static unsigned long long next_capture_id;
	unsigned long long capture_id = __sync_add_and_fetch (&next_capture_id, 1);
	PTPParams *params = &camera->pl->params;
	unsigned int software_seconds = 0;
	int software_stopped = 0;
	int bulb_action_start = mode == PENTAX_CAPTURE_BULB_START;
	int bulb_action_finalize = mode == PENTAX_CAPTURE_BULB_FINALIZE;
	PentaxCaptureBuffer capture = {0};
	struct timeval started;
	unsigned char *data = NULL;
	uint32_t size = 0, candidate_handle = 0;
	uint16_t ptpres;
	char setting[32];
	uint32_t focus_mode = 2;
	int back_off_wait = 0, ret = GP_ERROR;
	int initiated = 0, have_candidate = 0;
	int reconciled_output_complete = 1;
	int reconciliation_result = GP_OK;
	int port_timeout_raised = 0;
	PentaxConditions pre_capture_conditions = {0};
	int pre_capture_conditions_known = 0;
	unsigned int expected_extra_candidates = 0;
	unsigned int capture_timeout_ms = PENTAX_CAPTURE_TIMEOUT_MS_BASE;
	unsigned int exposure_phase_ms = PENTAX_CAPTURE_TIMEOUT_MS_BASE;
	uint32_t last_activity_flags = 0;
	int conditions_known = 0;
	int needs_idle_wait = 0;
	char primary_candidate_name[128] = {0};
	CameraFile *file = NULL;
	PentaxCameraTransferContext transfer = {params, context, {0, 0}};
	PentaxTransferOps transfer_operations = {
		&transfer,
		PENTAX_TRANSFER_BLOCK_SIZE,
		pentax_camera_get_transfer_command,
		pentax_camera_get_transfer_block,
		pentax_camera_transfer_cancelled,
		pentax_camera_transfer_timed_out
	};

	params->pentax.green_pre_enable_unknown = 0;
	if (!params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	fprintf (stderr, "[pentax] capture=%llu boundary=camlib-enter transfer=%d recovery=%d output_pending=%d\n",
		capture_id, params->pentax.transfer_state,
		params->pentax.recovery_required,
		params->pentax.capture_output_pending);
	fflush (stderr);
	GP_LOG_D ("pentax-capture[%llu]: enter", capture_id);
	if (bulb_action_finalize) {
		if (!params->pentax.bulb_action_active ||
		    !params->pentax.bulb_action_stop_requested ||
		    params->pentax.transfer_state != PTP_PENTAX_TRANSFER_TRIGGERED ||
		    !params->pentax.capture_output_pending) {
			gp_context_error (context,
				_("Pentax Bulb stop has no matching active start; refusing to send another shutter command."));
			return GP_ERROR_CAMERA_BUSY;
		}
	} else if (params->pentax.recovery_required) {
		/* The flag is set once reconciliation sees the camera busy
		 * or conditions unreadable. Rather than locking captures out
		 * until process restart, re-probe: a camera that has gone
		 * idle with readable conditions is safe to use again. */
		unsigned char *rdata = NULL;
		unsigned int rsize = 0;
		uint32_t recovery_capture = 0, recovery_candidate = 0;
		uint32_t recovery_activity = 0;
		uint16_t recovery_ptpres;
		int recovered = 0;
		PentaxAdmissionBlockReason strict_reason, output_safe_reason;

		recovery_ptpres = ptp_pentax_get_all_conditions (params, &rdata, &rsize);
		if (rdata && (rsize >= PENTAX_CONDITIONS_MIN_SIZE)) {
			recovery_capture = pentax_get_u32le (rdata + 32);
			recovery_candidate = pentax_get_u32le (rdata + 36);
			recovery_activity = pentax_get_u32le (rdata + 104);
		}
		GP_LOG_E ("recovery-probe: ptp=0x%04x size=%u field32=0x%08x "
			"field36=0x%08x field104=0x%08x unsafe-mask=0x%08x",
			recovery_ptpres, rsize, recovery_capture, recovery_candidate,
			recovery_activity, PENTAX_CONDITION_ACTIVITY_UNSAFE);
		strict_reason = (PTP_RC_OK == recovery_ptpres) ?
			pentax_admission_block_reason (rdata, rsize,
				PENTAX_ADMISSION_STRICT) :
			PENTAX_ADMISSION_BLOCK_UNREADABLE;
		output_safe_reason = (PTP_RC_OK == recovery_ptpres) ?
			pentax_admission_block_reason (rdata, rsize,
				PENTAX_ADMISSION_OUTPUT_SAFE) :
			PENTAX_ADMISSION_BLOCK_UNREADABLE;
		GP_LOG_E ("admission-eval: capture=%llu policy=strict strict=%d "
			"output-safe=%d field32=0x%08x field36=0x%08x field104=0x%08x",
			capture_id,
			strict_reason == PENTAX_ADMISSION_BLOCK_NONE,
			output_safe_reason == PENTAX_ADMISSION_BLOCK_NONE,
			recovery_capture, recovery_candidate,
			recovery_activity);
		/* Output-safe is diagnostic comparison data only. Until direct
		 * hardware evidence establishes that an active +104 state permits a
		 * subsequent InitiateCapture, it must never clear recovery_required. */
		strict_reason = pentax_admission_apply_output_obligation (
			params, capture_id, "recovery-probe", strict_reason,
			recovery_capture, recovery_candidate);
		if (pentax_recovery_probe_can_clear (strict_reason,
			params->pentax.capture_output_pending)) {
			recovered = 1;
			params->pentax.recovery_required = 0;
			GP_LOG_D ("recovery-required cleared: conditions readable "
				"and camera idle, with no unresolved output obligation");
		}
		free (rdata);
		rdata = NULL;
		/* Issue #175: the block is about an output this process does not
		 * own. Claim it (transfer, publish, then delete) and re-probe once
		 * instead of refusing the shutter forever. */
		if (!recovered &&
		    pentax_orphan_candidate_claimable (strict_reason,
			    params->pentax.capture_output_pending,
			    recovery_candidate)) {
			unsigned char *after_data = NULL;
			unsigned int after_size = 0;
			uint16_t after_ptpres;

			GP_LOG_D ("orphan candidate %u present with no capture of "
				"ours in flight; attempting recovery before the "
				"shutter is refused", recovery_candidate);
			if (pentax_recover_orphan_candidates (camera, context,
				capture_id) == GP_OK) {
				after_ptpres = ptp_pentax_get_all_conditions (
					params, &after_data, &after_size);
				strict_reason = (PTP_RC_OK == after_ptpres) ?
					pentax_admission_block_reason (after_data,
						after_size,
						PENTAX_ADMISSION_STRICT) :
					PENTAX_ADMISSION_BLOCK_UNREADABLE;
				free (after_data);
				if (strict_reason == PENTAX_ADMISSION_BLOCK_NONE) {
					recovered = 1;
					params->pentax.recovery_required = 0;
				}
			}
		}
		if (!recovered) {
			fprintf (stderr, "[pentax-recovery] capture=%llu path=recovery-probe "
				"reason=%s "
				"ptp=0x%04x size=%u "
				"field32=0x%08x field36=0x%08x field104=0x%08x "
				"unsafe-mask=0x%08x output-safe-reason=%s accepted=0 action=%s%s\n",
				capture_id,
				pentax_admission_block_reason_name (strict_reason),
				recovery_ptpres,
				rsize, recovery_capture, recovery_candidate,
				recovery_activity, PENTAX_CONDITION_ACTIVITY_UNSAFE,
				pentax_admission_block_reason_name (output_safe_reason),
				pentax_admission_recovery_action (strict_reason),
				recovery_candidate ?
					";preserve-candidate; recover-output-with-ownership; never-delete-or-shoot-over-it" :
					"");
			GP_LOG_E ("capture refused: session reconciliation flagged "
				"recovery-required and camera is still busy or "
				"conditions unreadable");
			gp_context_error (context,
				_("Camera recovery probe refused capture (PTP 0x%04x, size %u, fields +32=0x%08x +36=0x%08x +104=0x%08x, unsafe-mask=0x%08x)."),
				recovery_ptpres, rsize, recovery_capture,
				recovery_candidate, recovery_activity,
				PENTAX_CONDITION_ACTIVITY_UNSAFE);
			return GP_ERROR_CAMERA_BUSY;
		}
	}
	if (!bulb_action_finalize &&
	    (params->pentax.transfer_state != PTP_PENTAX_TRANSFER_IDLE ||
	     (bulb_action_start && params->pentax.bulb_action_active))) {
		fprintf (stderr, "[pentax-recovery] capture=%llu path=transfer-state "
			"reason=operation-in-progress transfer=%d accepted=0 "
			"action=wait-for-owner-to-complete; if-owner-is-lost-preserve-output-before-rebind\n",
			capture_id, params->pentax.transfer_state);
		gp_context_error (context,
			_("Pentax operation %d is still active; wait for it to complete and do not retry the shutter."),
			params->pentax.transfer_state);
		return GP_ERROR_CAMERA_BUSY;
	}
	if ((GP_OK == gp_setting_get ("ptp2", "autofocus", setting)) &&
	    strcmp (setting, "off"))
		focus_mode = 3;
	SET_CONTEXT_P (params, context);

	if (!bulb_action_finalize) {
		/* Refuse to fire when a candidate from a previous request is still
		 * pending: without a generation ID the first observed handle after
		 * InitiateCapture could be that stale image, mislabelling exposure
		 * N-1 as N (issue #34).  This must run BEFORE InitiateCapture so
		 * the shutter is never triggered on a busy camera.
		 *
		 * A pre-existing candidate has no generation identifier, so it cannot be
		 * proved to belong to this request.  Never consume or delete it here: doing
		 * so can silently discard a file from an earlier application/session. */
		{
		unsigned char *bdata = NULL;
		unsigned int bsize = 0;
		uint32_t baseline_candidate = 0, baseline_capture = 0;
		uint32_t baseline_activity = 0;
		uint16_t baseline_ptpres;
		PentaxAdmissionBlockReason baseline_reason;
		int was_recovery_required = params->pentax.recovery_required;

		fprintf (stderr, "[pentax] capture=%llu boundary=preconditions-enter\n",
			capture_id);
		fflush (stderr);
		baseline_ptpres = ptp_pentax_get_all_conditions (params, &bdata, &bsize);
		fprintf (stderr, "[pentax] capture=%llu boundary=preconditions-return ptp=0x%04x size=%u\n",
			capture_id, baseline_ptpres, bsize);
		fflush (stderr);
		if (baseline_ptpres != PTP_RC_OK || bsize < PENTAX_CONDITIONS_MIN_SIZE) {
			params->pentax.recovery_required = 1;
			fprintf (stderr, "[pentax-recovery] capture=%llu path=preconditions "
				"reason=conditions-unreadable ptp=0x%04x size=%u accepted=0 "
				"action=hold-shutter; restore-readable-PTP-conditions; re-probe-before-retry\n",
				capture_id, baseline_ptpres, bsize);
			GP_LOG_E ("capture refused: pre-capture conditions unreadable "
				"(PTP 0x%04x, %u bytes)", baseline_ptpres, bsize);
			free (bdata);
			gp_context_error (context,
				_("Camera readiness is unknown (PTP 0x%04x, %u condition bytes); refusing to initiate an exposure."),
				baseline_ptpres, bsize);
			return GP_ERROR_CAMERA_BUSY;
		}
		baseline_capture = pentax_get_u32le (bdata + 32);
		baseline_candidate = pentax_get_u32le (bdata + 36);
		baseline_activity = pentax_get_u32le (bdata + 104);
		baseline_reason = pentax_admission_block_reason (bdata, bsize,
			PENTAX_ADMISSION_STRICT);
		baseline_reason = pentax_admission_apply_output_obligation (
			params, capture_id, "preconditions", baseline_reason,
			baseline_capture, baseline_candidate);
		/* Issue #175: "never consume or delete it here" was written to
		 * protect a file from an earlier session, but with nothing ever
		 * claiming the object it also made the refusal permanent. Claim it
		 * only when no capture of ours is in flight, and only by
		 * transferring and publishing it first; then re-probe and let the
		 * ordinary admission check below decide. A failed claim leaves the
		 * object and the fail-closed refusal exactly as they were. */
		if (baseline_reason != PENTAX_ADMISSION_BLOCK_NONE &&
		    pentax_orphan_candidate_claimable (baseline_reason,
			    params->pentax.capture_output_pending,
			    baseline_candidate)) {
			GP_LOG_D ("orphan candidate %u present with no capture of "
				"ours in flight; attempting recovery before the "
				"shutter is refused", baseline_candidate);
			free (bdata);
			bdata = NULL;
			bsize = 0;
			if (pentax_recover_orphan_candidates (camera, context,
				capture_id) == GP_OK) {
				/* Recompute the whole admission decision from one fresh
				 * frame so the output contract and the wait budget below
				 * cannot mix a pre-recovery sample with a post-recovery
				 * verdict. An unreadable frame after a successful claim is
				 * still a hold, never a guess. */
				baseline_ptpres = ptp_pentax_get_all_conditions (params,
					&bdata, &bsize);
				if (baseline_ptpres == PTP_RC_OK &&
				    bsize >= PENTAX_CONDITIONS_MIN_SIZE) {
					baseline_capture =
						pentax_get_u32le (bdata + 32);
					baseline_candidate =
						pentax_get_u32le (bdata + 36);
					baseline_activity =
						pentax_get_u32le (bdata + 104);
					baseline_reason = pentax_admission_block_reason (
						bdata, bsize, PENTAX_ADMISSION_STRICT);
					baseline_reason =
						pentax_admission_apply_output_obligation (
							params, capture_id,
							"preconditions-post-claim",
							baseline_reason, baseline_capture,
							baseline_candidate);
				} else {
					free (bdata);
					bdata = NULL;
					bsize = 0;
					baseline_reason =
						PENTAX_ADMISSION_BLOCK_UNREADABLE;
				}
			}
			if (!bdata) {
				/* Every path after this point reads the readiness frame;
				 * without one the output contract cannot be evaluated. */
				baseline_ptpres = ptp_pentax_get_all_conditions (params,
					&bdata, &bsize);
				if (baseline_ptpres != PTP_RC_OK ||
				    bsize < PENTAX_CONDITIONS_MIN_SIZE) {
					free (bdata);
					bdata = NULL;
					params->pentax.recovery_required = 1;
					gp_context_error (context,
						_("Camera readiness is unknown after orphan recovery; refusing to initiate an exposure."));
					return GP_ERROR_CAMERA_BUSY;
				}
			}
		}
		if (baseline_reason != PENTAX_ADMISSION_BLOCK_NONE) {
			params->pentax.recovery_required = 1;
			fprintf (stderr, "[pentax-recovery] capture=%llu path=pre-shutter "
				"reason=%s ptp=0x%04x size=%u field32=0x%08x "
				"field36=0x%08x field104=0x%08x accepted=0 action=%s%s\n",
				capture_id,
				pentax_admission_block_reason_name (baseline_reason),
				baseline_ptpres, bsize, baseline_capture, baseline_candidate,
				baseline_activity,
				pentax_admission_recovery_action (baseline_reason),
				baseline_candidate ?
					";preserve-candidate; recover-output-with-ownership; never-delete-or-shoot-over-it" :
					"");
			gp_context_error (context,
				_("Pentax pre-shutter admission blocked (%s; PTP 0x%04x, size %u, +32=0x%08x, +36=0x%08x, +104=0x%08x). %s%s."),
				pentax_admission_block_reason_name (baseline_reason),
				baseline_ptpres, bsize, baseline_capture, baseline_candidate,
				baseline_activity,
				pentax_admission_recovery_action (baseline_reason),
				baseline_candidate ?
					_(" Preserve the candidate; recover it only with proven ownership; never delete or shoot over it.") :
					"");
			free (bdata);
			return GP_ERROR_CAMERA_BUSY;
		}
		if (was_recovery_required) {
			params->pentax.recovery_required = 0;
			fprintf (stderr, "[pentax-recovery] capture=%llu path=pre-shutter "
				"reason=strict-probe-cleared field32=0x%08x field36=0x%08x "
				"field104=0x%08x accepted=continue\n",
				capture_id, baseline_capture, baseline_candidate,
				baseline_activity);
		}
		/* +524 is diagnostic context only. It may lag the body setting and must
		 * not decide whether this exposure owes a second file. The capture-cycle
		 * reconciliation below probes actual candidates and lifecycle state. */
		expected_extra_candidates = pentax_capture_output_contract_known (bdata,
			bsize) ? pentax_expected_extra_candidates (bdata, bsize) : 0;
		GP_LOG_D ("pentax capture output contract capture=%llu +524=%u "
			"format-advisory-extra=%u conditions-size=%u",
			capture_id, pentax_get_u32le (bdata + 524),
			expected_extra_candidates, bsize);
		/* Preserve the same complete readiness frame for the exposure wait.
		 * Once InitiateCapture is accepted, the camera may answer condition
		 * reads as busy or omit the Bulb timer.  Throwing this frame away
		 * forced the post-initiate path back to the short default budget, which
		 * is exactly how a 70 s exposure could time out around 60 s. */
		if (pentax_parse_conditions (bdata, bsize,
			&pre_capture_conditions) == GP_OK) {
			pre_capture_conditions_known = 1;
			GP_LOG_D ("pre-capture wait conditions: bulb=%u astro-limit=%u "
				"activity=0x%08x",
				pre_capture_conditions.bulb_timer_seconds,
				pre_capture_conditions.astro_limit_seconds,
				pre_capture_conditions.activity_flags);
		} else {
			GP_LOG_E ("pre-capture conditions could not be parsed for "
				"capture wait budgeting (%u bytes)", bsize);
		}
		if (bulb_action_start &&
		    (!pre_capture_conditions_known ||
		     !pentax_bulb_action_mode_supported (
			pre_capture_conditions.exposure_mode))) {
			GP_LOG_E ("pentax-bulb: refusing start outside a known B/B-lens/"
				"Astro exposure mode");
			params->pentax.recovery_required = pre_capture_conditions_known ?
				params->pentax.recovery_required : 1;
			free (bdata);
			gp_context_error (context,
				_("Pentax Bulb action requires a readable B, lens-B or Astro exposure mode."));
			return pre_capture_conditions_known ? GP_ERROR_NOT_SUPPORTED :
				GP_ERROR_CAMERA_BUSY;
		}
		if (mode == PENTAX_CAPTURE_TIMED && pre_capture_conditions_known &&
		    pentax_software_bulb (params->pentax.model_no, params->pentax.usb_product,
			&pre_capture_conditions)) {
			software_seconds = params->pentax.software_bulb_seconds;
			if (!software_seconds)
				software_seconds = 1;
			if (context && gp_context_cancel (context) == GP_CONTEXT_FEEDBACK_CANCEL) {
				free (bdata);
				return GP_ERROR_CANCEL;
			}
		}
		if (bulb_action_start &&
		    (pre_capture_conditions.capability_flags &
		     PENTAX_CONDITION_BULB_TIMER)) {
			/* A wheel request is a start/stop pair. With the K-1 II
			 * timer on, waiting until stop to fire doubles the delay.
			 * Ordinary body-timed captures remain release mode 0. */
			if (params->pentax.model_no == PENTAX_MODEL_K1_MARK_II &&
			    params->pentax.usb_product == 0x0183 &&
			    (pre_capture_conditions.exposure_mode == PENTAX_EXP_MODE_BULB ||
			     pre_capture_conditions.exposure_mode == PENTAX_EXP_MODE_BULB_LENS)) {
				free (bdata);
				gp_context_error (context,
					_("Disable the K-1 II Bulb timer to use software timing."));
				return GP_ERROR_NOT_SUPPORTED;
			}
			/* The camera-timed path is intentionally not converted into a held-shutter
			 * action: the body runs its own countdown and rejects a held start.  Refusing
			 * outright used to return GP_ERROR_NOT_SUPPORTED, which pgphoto surfaces as
			 * state:-6 and the app reports as a failed shot -- even though the ordinary
			 * timed capture being asked for is exactly what this camera can do here
			 * (Polaris issue #239).
			 *
		 * The requested length is NOT available at this edge.  This conditions frame comes
		 * from the pre-shutter admission probe: it is read before any shutter command has
		 * been sent, so bulb_timer_seconds still holds whatever the body was already set to
		 * -- the previous shot's timer.  Using it as the duration made a newly selected
		 * second-count capture at the PREVIOUS duration (Polaris issue #243), which is worse
		 * than the overshoot it was written to correct.  Record it for diagnostics only; the
		 * stop edge derives the duration from the measured hold, as it did before. */
		params->pentax.bulb_action_timed_fallback = 1;
		params->pentax.bulb_action_start_ms = pentax_monotonic_ms ();
		params->pentax.bulb_action_body_reported_seconds =
			pre_capture_conditions.bulb_timer_seconds;
		GP_LOG_D ("pentax-bulb: camera-timed Bulb is active (body reports %u s at the "
			"pre-shutter probe, NOT used as the duration); deferring the capture to the "
			"stop edge instead of refusing with -6",
			pre_capture_conditions.bulb_timer_seconds);
			free (bdata);
			return GP_OK;
		}
		free (bdata);
		GP_LOG_D ("pre-capture output contract: %u companion candidate(s) expected",
			expected_extra_candidates);

		}
	}

	/* Admission has succeeded. Start a new output generation only now: a
	 * refused shutter must not destroy the preceding completed result. */
	if (!bulb_action_finalize) {
		pentax_capture_publications_clear (params);
		params->pentax.capture_publication_generation++;
		params->pentax.extra_capture_count = 0;
	} else {
		expected_extra_candidates =
			params->pentax.bulb_action_expected_extra_candidates;
		/* A held Bulb has no bounded exposure timer at its start.  Begin
		 * the post-stop lifecycle with the conservative fallback budget and
		 * require a fresh conditions read before accepting a candidate. */
		capture_timeout_ms = params->pentax.bulb_action_capture_timeout_ms;
		exposure_phase_ms = params->pentax.bulb_action_exposure_phase_ms;
		needs_idle_wait = params->pentax.bulb_action_needs_idle_wait;
	}

	fprintf (stderr, "[pentax] capture=%llu boundary=initiate-enter focus=%u companions=%u\n",
		capture_id, focus_mode, expected_extra_candidates);
	fflush (stderr);
	/* Record the obligation before sending the command: a transport timeout
	 * can mean the camera accepted the shutter but its response was lost. */
	if (!bulb_action_finalize)
		params->pentax.capture_output_pending = 1;
	if (bulb_action_finalize)
		ptpres = PTP_RC_OK;
	else if (software_seconds) {
		ptpres = pentax_run_software_bulb (params, context, focus_mode,
			software_seconds, &software_stopped);
		if (software_stopped) {
			fprintf (stderr, "[pentax] capture=%llu software-bulb=%us stop=0x%04x\n",
				capture_id, software_seconds, ptpres);
			if (ptpres != PTP_RC_OK && ptpres != PTP_RC_CaptureAlreadyTerminated &&
			    !pentax_capture_initiate_response_ambiguous (ptpres)) {
				params->pentax.recovery_required = 1;
				ret = translate_ptp_result (ptpres);
				goto out;
			}
			/* Same post-stop candidate reconciliation as a wheel stop.
			 * Do not issue a second termination in error cleanup. */
			bulb_action_finalize = 1;
			pre_capture_conditions_known = 0;
			ptpres = PTP_RC_OK;
		}
	}
	else if (bulb_action_start)
		ptpres = pentax_initiate_experimental_held_capture (params,
			focus_mode);
	else
		ptpres = pentax_initiate_camera_timed_capture (params, focus_mode);
	if (!software_stopped) {
		fprintf (stderr, "[pentax] capture=%llu boundary=initiate-return ptp=0x%04x\n",
			capture_id, ptpres);
		fflush (stderr);
		GP_LOG_D ("pentax-capture[%llu]: InitiateCapture returned 0x%04x",
			capture_id, ptpres);
	}
	if (!bulb_action_finalize && ptpres != PTP_RC_OK) {
		ret = translate_ptp_result (ptpres);
		/* Same reasoning as the AF path: a StoreFull rejection means the body's card
		 * cannot take the file, and that is only visible if we ask. Logged before the
		 * recovery message so the two lines stay adjacent in Clog. (#405) */
		if (ptpres == PTP_RC_StoreFull)
			pentax_report_storage_info (params, "capture-storefull");
		/* A parsed PTP response is an explicit camera rejection. Internal
		 * transport results (0x02f9..0x02ff) are ambiguous: the shutter may
		 * have been accepted before the response was lost. Keep its obligation
		 * latched in that case; never replay an ambiguous command. */
		if (!pentax_capture_initiate_response_ambiguous (ptpres))
			params->pentax.capture_output_pending = 0;
		params->pentax.recovery_required = 1;
		fprintf (stderr, "[pentax-recovery] capture=%llu path=initiate "
			"reason=initiate-not-confirmed ptp=0x%04x gp=%d output_pending=%d "
			"action=do-not-replay-initiate; resolve-ambiguous-output-before-next-request\n",
			capture_id, ptpres, ret, params->pentax.capture_output_pending);
		gp_context_error (context,
			_("Pentax InitiateCapture was not confirmed (PTP 0x%04x, GP %d); do not replay it. A fresh strict readiness probe and any ambiguous output recovery are required before a later request."),
			ptpres, ret);
		goto out;
	}
	if (bulb_action_start) {
		/* The first edge only arms the camera.  The matching action=0 edge
		 * will call TerminateCapture and re-enter this same lifecycle at the
		 * candidate wait, so no output is reported before it is owned. */
		params->pentax.bulb_action_active = 1;
		params->pentax.bulb_action_stop_requested = 0;
		params->pentax.bulb_action_expected_extra_candidates =
			expected_extra_candidates;
		params->pentax.bulb_action_capture_timeout_ms =
			PENTAX_CAPTURE_TIMEOUT_MS_FALLBACK;
		params->pentax.bulb_action_exposure_phase_ms =
			PENTAX_CAPTURE_TIMEOUT_MS_BASE;
		params->pentax.bulb_action_needs_idle_wait = 1;
		params->pentax.bulb_action_release_mode = 2;
		params->pentax.transfer_state = PTP_PENTAX_TRANSFER_TRIGGERED;
		SET_CONTEXT_P (params, NULL);
		GP_LOG_D ("pentax-bulb: start accepted; awaiting explicit stop");
		return GP_OK;
	}
	/* An accepted shutter creates an output obligation distinct from camera
	 * readiness. Do not discharge it from +32/+36/+104 alone; only successful
	 * transfer, finalization and publication of all mode-required outputs can. */
	/* The candidate is finalized.  A later error must not issue a second
	 * DeleteTransferCandidate against the same completed exposure. */
	have_candidate = 0;
	initiated = 1;
	params->pentax.transfer_state = PTP_PENTAX_TRANSFER_TRIGGERED;

	started = time_now ();
	/* Read conditions once to size the wait budget for this capture
	 * (bulb timer, astrotracer pixel shift processing). The probe is
	 * retried with a bounded policy: once the exposure has been
	 * initiated we must never silently fall back to the short base
	 * timeout and abort a valid long exposure (issue #32). */
	if (!bulb_action_finalize) {
		capture_timeout_ms = pre_capture_conditions_known ?
			pentax_capture_timeout_ms (&pre_capture_conditions) :
			PENTAX_CAPTURE_TIMEOUT_MS_BASE;
		exposure_phase_ms = pre_capture_conditions_known ?
			pentax_exposure_phase_ms (&pre_capture_conditions) :
			PENTAX_CAPTURE_TIMEOUT_MS_BASE;
		conditions_known = pre_capture_conditions_known;
		needs_idle_wait = pre_capture_conditions_known ?
			pentax_capture_needs_idle_wait (&pre_capture_conditions) : 0;
	} else {
		/* The stop edge is the beginning of the output lifecycle.  Force
		 * the bounded post-stop probe even if the start snapshot was idle. */
		capture_timeout_ms = PENTAX_CAPTURE_TIMEOUT_MS_FALLBACK;
		exposure_phase_ms = PENTAX_CAPTURE_TIMEOUT_MS_BASE;
		conditions_known = 0;
		needs_idle_wait = 1;
	}
	{
		PentaxConditions conditions;
		int attempt;

		memset (&conditions, 0, sizeof (conditions));
		/* A valid pre-capture frame already gives us a safe budget.  Do not
		 * spend three default-timeout reads trying to refresh it before the
		 * long-read timeout is raised: an exposing Pentax can legitimately
		 * answer those reads only after the exposure completes. */
		for (attempt = 0; attempt < 3 && !pre_capture_conditions_known;
			attempt++) {
			if (gp_context_cancel (context) == GP_CONTEXT_FEEDBACK_CANCEL) {
				ret = GP_ERROR_CANCEL;
				goto out;
			}
			free (data);
			data = NULL;
			size = 0;
			if (PTP_RC_OK != ptp_pentax_get_all_conditions (params, &data, &size)) {
				GP_LOG_E ("conditions probe attempt %d failed after "
					"InitiateCapture", attempt + 1);
				usleep (100 * 1000);
				continue;
			}
			if (size < PENTAX_CONDITIONS_MIN_SIZE ||
			    pentax_parse_conditions (data, size, &conditions) != 0) {
				GP_LOG_E ("conditions probe attempt %d returned "
					"short/unparseable data (%u bytes)",
					attempt + 1, (unsigned)size);
				usleep (100 * 1000);
				continue;
			}
			{
				unsigned int post_timeout =
					pentax_capture_timeout_ms (&conditions);
				unsigned int post_exposure =
					pentax_exposure_phase_ms (&conditions);
				if (post_timeout > capture_timeout_ms)
					capture_timeout_ms = post_timeout;
				if (post_exposure > exposure_phase_ms)
					exposure_phase_ms = post_exposure;
			}
			/* The exposure phase must not exceed the total budget. */
			if (exposure_phase_ms > capture_timeout_ms)
				exposure_phase_ms = capture_timeout_ms;
			conditions_known = 1;
		if (pentax_capture_needs_idle_wait (&conditions))
			needs_idle_wait = 1;
		}
		free (data);
		data = NULL;
		size = 0;
		if (!conditions_known) {
			capture_timeout_ms = PENTAX_CAPTURE_TIMEOUT_MS_FALLBACK;
			exposure_phase_ms = PENTAX_CAPTURE_TIMEOUT_MS_BASE;
			/* Fail closed on the idle wait too: with conditions unreadable we
			 * cannot prove the capture is a plain single-shot, so assume it may
			 * still be processing (multi-shot / astro / bulb) and keep the
			 * post-capture readiness wait.  Skipping it here was the fail-open
			 * path that let Benro fire the next shutter into a busy camera
			 * (issue #122). */
			needs_idle_wait = 1;
			GP_LOG_E ("conditions unreadable after %d attempts; using "
				"bounded wait budget of %u ms instead of the "
				"%d ms base so a wedged camera cannot hang the "
				"caller for the 24h ceiling",
				3, capture_timeout_ms, PENTAX_CAPTURE_TIMEOUT_MS_BASE);
			gp_context_status (context,
				_("Camera conditions unreadable; using a bounded capture wait budget of %u ms."),
				capture_timeout_ms);
		}
		GP_LOG_D ("capture wait budget %u ms (exposure phase %u ms)%s",
			capture_timeout_ms, exposure_phase_ms,
			conditions_known ? "" : " (fallback)");
	}
	params->pentax.transfer_state = PTP_PENTAX_TRANSFER_WAITING;
	/* Raise the USB port timeout to match the capture wait budget so that
	 * individual PTP condition reads do not time out at the default 20 s
	 * during a long Bulb exposure (e.g. 2 min + margin = ~150 s).  Without
	 * this, each poll times out after 20 s and five consecutive failures
	 * abort the capture even though the camera is still exposing.  The
	 * Canon/Nikon paths do the same thing with their own capture_timeout.
	 * A failure to raise the timeout must not abort a live exposure: the
	 * wait budget below still bounds the total wait, so log and continue. */
	if (gp_port_set_timeout (camera->port, (int)capture_timeout_ms) == GP_OK)
		port_timeout_raised = 1;
	else
		GP_LOG_E ("failed to raise port timeout to %u ms for the capture "
			"wait; continuing with the previous timeout",
			capture_timeout_ms);
	{
		int conditions_failures = 0;
	do {
		if (gp_context_cancel (context) == GP_CONTEXT_FEEDBACK_CANCEL) {
			ret = GP_ERROR_CANCEL;
			goto out;
		}
		free (data);
		data = NULL;
		size = 0;
		ptpres = ptp_pentax_get_all_conditions (params, &data, &size);
		if (ptpres != PTP_RC_OK || size < PENTAX_CONDITIONS_MIN_SIZE) {
			/* A Pentax can return DeviceBusy, or a short frame, throughout
			 * the exposure.  A fixed five-read limit made the effective Bulb
			 * limit depend on transport timing instead of the requested
			 * duration.  Keep retrying until the already-computed total budget
			 * expires; that remains fail-closed and bounded. */
			conditions_failures++;
			if (conditions_failures <= 5 || !(conditions_failures % 10)) {
				if (ptpres != PTP_RC_OK)
					GP_LOG_D ("conditions read failed in-flight "
						"(ptp 0x%04x); retry %d within %u ms budget",
						ptpres, conditions_failures, capture_timeout_ms);
				else
					GP_LOG_D ("conditions read returned short data "
						"(%u bytes) in-flight; retry %d within %u ms budget",
						(unsigned)size, conditions_failures,
						capture_timeout_ms);
			}
			/* Back off between retries so a wedged camera is not busy-spun;
			 * waiting_for_timeout still bounds the total wait. */
			waiting_for_timeout (&back_off_wait, started,
				capture_timeout_ms);
			continue;
		}
		last_activity_flags = pentax_get_u32le (data + 104);
		if (pentax_get_u32le (data + 32) == 1) {
			candidate_handle = pentax_get_u32le (data + 36);
			if (candidate_handle)
				break;
		}
	} while (waiting_for_timeout (&back_off_wait, started, capture_timeout_ms));
	/* Candidate discovery has completed, so later metadata/transfer operations
	 * must use the normal per-I/O timeout.  Keep the common-exit fallback below
	 * for every abnormal exit from the polling loop. */
	if (port_timeout_raised) {
		gp_port_set_timeout (camera->port, normal_timeout);
		port_timeout_raised = 0;
	}
	}
	if (!candidate_handle) {
		PentaxCaptureTimeoutState timeout_state =
			pentax_capture_timeout_state (last_activity_flags);
		const char *timeout_phase = "unknown";
		if (timeout_state == PENTAX_CAPTURE_TIMEOUT_STATE_PROCESSING)
			timeout_phase = "processing";
		else if (timeout_state == PENTAX_CAPTURE_TIMEOUT_STATE_EXPOSING)
			timeout_phase = "exposing";
		fprintf (stderr, "[pentax] capture=%llu boundary=wait-timeout phase=%s "
			"total_budget_ms=%u exposure_budget_ms=%u activity=0x%08x\n",
			capture_id, timeout_phase, capture_timeout_ms, exposure_phase_ms,
			last_activity_flags);
		fflush (stderr);
		ret = GP_ERROR_TIMEOUT;
		goto out;
	}
	GP_LOG_D ("pentax-capture[%llu]: candidate %u observed", capture_id,
		candidate_handle);
	params->pentax.candidate_handle = candidate_handle;
	params->pentax.transfer_state = PTP_PENTAX_TRANSFER_CANDIDATE;
	have_candidate = 1;

	free (data);
	data = NULL;
	ptpres = ptp_pentax_get_transfer_candidate_info (params,
		PTP_PENTAX_TRANSFER_FILE_CAPTURE, &data, &size);
	if (ptpres != PTP_RC_OK) {
		ret = translate_ptp_result (ptpres);
		goto out;
	}
	strcpy (path->folder, "/");
	ret = pentax_candidate_filename (data, size, path->name, sizeof (path->name));
	if (ret < GP_OK)
		goto out;
	/* Keep the camera's original name for companion correlation.  The public
	 * path may be suffixed below to avoid a host-filesystem collision; that
	 * local publication name is not camera ownership evidence. */
	snprintf (primary_candidate_name, sizeof (primary_candidate_name),
		"%s", path->name);
	free (data);
	data = NULL;

	/* Preflight the publication name before the camera-side candidate is
	 * deleted: once finalized there is no way to re-fetch the image, so a
	 * filename collision must be resolved while the candidate still
	 * exists (issue #37). */
	{
		/* A missing name is expected here.  Use a callback-free context so
		 * the filesystem probe cannot surface that expected miss as a CLI
		 * error before a successful capture. */
		GPContext *probe_context = gp_context_new ();
		int existing;

		if (!probe_context) {
			ret = GP_ERROR_NO_MEMORY;
			goto out;
		}
		existing = gp_filesystem_number (camera->fs, path->folder,
			path->name, probe_context);
		gp_context_unref (probe_context);
		if (existing >= GP_OK) {
			char stem[sizeof (path->name)];
			const char *dot;
			int suffix = 1;

			dot = strrchr (path->name, '.');
			if (dot)
				snprintf (stem, sizeof (stem), "%.*s",
					(int)(dot - path->name), path->name);
			else
				snprintf (stem, sizeof (stem), "%s", path->name);
			do {
				if (dot)
					snprintf (path->name, sizeof (path->name),
						"%s_%d%s", stem, suffix, dot);
				else
					snprintf (path->name, sizeof (path->name),
						"%s_%d", stem, suffix);
				suffix++;
				existing = gp_filesystem_number (camera->fs,
					path->folder, path->name, context);
				if (existing < GP_OK &&
				    existing != GP_ERROR_FILE_NOT_FOUND &&
				    existing != GP_ERROR_BAD_PARAMETERS) {
					/* A filesystem error is not proof
					 * the name is free; publishing
					 * under it could shadow a real
					 * file (review #7). */
					GP_LOG_E ("collision probe of %s/%s "
						"failed (%d)", path->folder,
						path->name, existing);
					ret = existing;
					goto out;
				}
			} while (existing >= GP_OK && suffix < 1000);
			if (existing >= GP_OK) {
				GP_LOG_E ("could not find collision-free name for capture in %s",
					path->folder);
				ret = GP_ERROR_FILE_EXISTS;
				goto out;
			}
			GP_LOG_D ("capture name collided; publishing as %s/%s instead",
				path->folder, path->name);
		}
	}

	transfer.started = time_now ();
	transfer.last_progress = transfer.started;
	transfer.bytes_transferred = 0;
	params->pentax.transfer_state = PTP_PENTAX_TRANSFER_TRANSFERRING;
	ret = pentax_transfer_run (&capture, &transfer_operations);
	GP_LOG_D ("pentax-capture[%llu]: transfer returned %d (%zu bytes)",
		capture_id, ret, capture.size);
	if (ret < GP_OK)
		goto out;
	params->pentax.transfer_state = PTP_PENTAX_TRANSFER_CACHING;
	ret = gp_file_new (&file);
	if (ret < GP_OK)
		goto out;
	ret = gp_file_set_data_and_size (file, (char *)capture.data, capture.size);
	if (ret < GP_OK) {
		/* Ownership of capture.data is undefined after a failed
		 * set_data_and_size; free it here and clear so the out:
		 * path does not double-free (review #6). */
		free (capture.data);
		capture.data = NULL;
		capture.size = 0;
		goto out;
	}
	capture.data = NULL;
	/* The virtual root file has no camera ObjectInfo lookup path.  Give the
	 * cache a capture timestamp so set_file_noop does not try to obtain one
	 * through the physical /store_xxxxxxxxx/ resolver. */
	gp_file_set_mtime (file, time (NULL));
	/* Finalize the camera-side candidate before publishing the file so the
	 * host filesystem never advertises an image the camera has already
	 * discarded (issue #12). */
	params->pentax.transfer_state = PTP_PENTAX_TRANSFER_FINALIZING;
	ptpres = ptp_pentax_delete_transfer_candidate (params);
	GP_LOG_D ("pentax-capture[%llu]: DeleteTransferCandidate returned 0x%04x",
		capture_id, ptpres);
	if (ptpres != PTP_RC_OK) {
		ret = translate_ptp_result (ptpres);
		goto out;
	}
	/* Dual-format exposure reconciliation (#73): after finalizing the
	 * selected member, consume any additional candidates belonging to the
	 * same already-initiated exposure so the camera is left ready for the
	 * next shutter.  The loop is bounded in both candidate count and wall
	 * clock; a leftover candidate (bound exhausted) still trips the
	 * pre-capture stale-candidate barrier on the NEXT capture, which is
	 * the intended fail-safe.  Each extra is published into the camera
	 * filesystem and recorded in params->pentax.extra_capture_files.
	 * A reconciliation failure preserves the primary file but remains an
	 * error: the accepted exposure still has an unresolved output obligation,
	 * so the caller must not be told that capture completed. */
	{
		PentaxReconcileContext reconcile_context = {
			params, context, camera, {0}, expected_extra_candidates,
			"", 0, {0}, 0, 0
		};
		PentaxReconcileOps reconcile_ops = {
			&reconcile_context,
			pentax_reconcile_get_conditions,
			pentax_reconcile_get_candidate_info,
			pentax_reconcile_candidate_is_owned,
			pentax_reconcile_transfer_candidate,
			pentax_reconcile_delete_candidate,
			pentax_reconcile_cancelled
		};
		char extra_names[8][128];
		int reconciled = 0;
		snprintf (reconcile_context.primary_name,
			sizeof (reconcile_context.primary_name), "%s",
			primary_candidate_name);
		/* Do not turn the pre-capture +524 hint into a hard obligation. The
		 * post-primary loop probes the actual capture cycle and consumes only a
		 * positively correlated candidate that the camera exposes. */
		int rret = pentax_reconcile_extra_candidates (&reconcile_ops,
			8, 120 * 1000, 0,
			extra_names, &reconciled);

		if (rret < GP_OK)
			GP_LOG_E ("dual-format reconciliation stopped early (%d); "
				"%d extra candidate(s) consumed; the next-capture "
				"stale-candidate barrier covers any remainder", rret,
				reconciled);
		else if (reconciled)
			GP_LOG_D ("dual-format reconciliation: %d extra candidate(s) "
				"consumed and published", reconciled);
		reconciliation_result = rret;
		reconciled_output_complete = rret == GP_OK;
	}

	/* o-v12e hardware evidence proved that this conditions predicate can remain
	 * BUSY/UNKNOWN for 63 seconds while the K-3 III successfully accepts normal
	 * identity/config traffic.  It is therefore not an API-completion predicate.
	 * The file and camera-side candidate are already complete here.  Publish the
	 * result now, and reuse the fail-closed recovery probe at the start of the
	 * next capture so no later shutter is initiated without a fresh positive
	 * idle observation. */
	params->pentax.recovery_required = 1;
	GP_LOG_D ("pentax-capture[%llu]: transfer/finalization complete; next shutter "
		"requires a positive idle recovery probe", capture_id);

	ret = gp_filesystem_append (camera->fs, path->folder, path->name, context);
	if (ret < GP_OK)
		goto out;
	ret = gp_filesystem_set_file_noop (camera->fs, path->folder, path->name,
		GP_FILE_TYPE_NORMAL, file, context);
	if (ret < GP_OK) {
		/* Rollback of the fs entry must not fight a user cancel
		 * (issue #28): when the operation was cancelled, skip the
		 * delete and leave the entry for a later rescan; otherwise
		 * perform it and log failures. */
		if (gp_context_cancel (context) == GP_CONTEXT_FEEDBACK_CANCEL) {
			GP_LOG_D ("capture cancelled; skipping fs rollback of %s/%s",
				path->folder, path->name);
		} else {
			int rb = gp_filesystem_delete_file_noop (camera->fs,
				path->folder, path->name, context);
			if (rb < GP_OK)
				GP_LOG_E ("fs rollback delete of %s/%s failed (%d)",
					path->folder, path->name, rb);
		}
		goto out;
	}
	ret = pentax_capture_publication_add (params, path, file);
	if (ret < GP_OK)
		goto out;
	if (!reconciled_output_complete) {
		/* The primary file is published, but the accepted exposure still has
		 * an unresolved output obligation.  Do not report success or permit
		 * another shutter merely because one file arrived. */
		params->pentax.capture_output_pending = 1;
		params->pentax.recovery_required = 1;
		ret = reconciliation_result < GP_OK ? reconciliation_result :
			GP_ERROR_CAMERA_BUSY;
		fprintf (stderr, "[pentax-recovery] capture=%llu path=publication "
				"reason=output-reconciliation-failed format-advisory-extra=%u "
			"accepted=1 action=preserve-published-files; keep-next-shutter-blocked; "
			"recover-remaining-output-with-original-owner\n",
			capture_id, expected_extra_candidates);
		gp_context_error (context,
			_("Pentax capture produced a file, but capture-cycle output reconciliation "
			"failed; preserving the result and blocking the next shutter."));
		goto out;
	}
	params->pentax.transfer_state = PTP_PENTAX_TRANSFER_COMPLETE;
	ret = GP_OK;
	GP_LOG_D ("pentax-capture[%llu]: filesystem publication complete", capture_id);
	if (pentax_capture_output_obligation_resolved (initiated, 1,
		reconciled_output_complete)) {
		params->pentax.capture_output_pending = 0;
		GP_LOG_D ("pentax-capture[%llu]: all output obligations published",
			capture_id);
	}

out:
	/* The capture wait temporarily raises the shared port timeout.  Every
	 * abnormal path after that point (cancel, unreadable conditions, transport
	 * error, timeout) jumps here, so restoring only after the polling loop can
	 * leave all later PTP operations using a minutes- or hours-long timeout.
	 * Restore it exactly once on the common cleanup path (historical PR #78). */
	if (port_timeout_raised)
		gp_port_set_timeout (camera->port, normal_timeout);
	free (data);
	free (capture.data);
	/* The filesystem cache (set_file_noop above) holds its own
	 * reference when the file was published; use unref so the
	 * cached copy stays valid for later downloads. Calling
	 * gp_file_free here would free the data out from under the
	 * LRU cache and produce 0-byte downloads (issue #31). */
	if (file)
		gp_file_unref (file);
	/* On an abnormal exit, preserve a discovered candidate because it may be
	 * the only copy of the exposure. If no candidate exists, abort the
	 * in-flight camera operation and verify recovery state below. */
	if (ret != GP_OK &&
	    pentax_capture_cleanup_decision (have_candidate) !=
		PENTAX_CAPTURE_CLEANUP_ABORT) {
		/* A live candidate may be the only remaining copy of the exposure.
		 * Do not destroy it on an error path: keep the shutter admission
		 * barrier armed so the caller can recover/rebind rather than silently
		 * losing the output. */
		params->pentax.recovery_required = 1;
		fprintf (stderr, "[pentax-recovery] capture=%llu path=cleanup "
			"reason=candidate-preserved handle=%u gp=%d accepted=0 "
			"action=preserve-output; recover-with-ownership-before-next-shutter\n",
			capture_id, candidate_handle, ret);
		GP_LOG_E ("preserving orphaned transfer candidate %u after capture error %d; "
			"session recovery required", candidate_handle, ret);
	} else if (ret != GP_OK && initiated && !bulb_action_finalize) {
		/* TerminateCapture 0x9012 with release mode 0 matches
		 * the documented still-capture path (issue #21);
		 * InterruptFunction 0x9013 is characterized only as
		 * "Green button" and its cancellation semantics are
		 * unverified. */
		uint16_t tres = ptp_pentax_terminate_capture (params, 0);

		/* 0x2018 CaptureAlreadyTerminated means the capture
		 * had already stopped on its own; that is success for
		 * an abort path. */
		if (tres == PTP_RC_OK ||
		    tres == PTP_RC_CaptureAlreadyTerminated)
			GP_LOG_D ("aborted capture after pre-candidate failure");
		else
			GP_LOG_E ("failed to abort capture after pre-candidate failure (ptp 0x%04x)",
				tres);
	}
	if (ret != GP_OK && initiated && !have_candidate) {
		/* Verify post-abort quiescence via conditions activity flags
		 * (offset 104); best-effort diagnostics only (issue #21). */
		unsigned char *qdata = NULL;
		unsigned int qsize = 0;
		if (PTP_RC_OK == ptp_pentax_get_all_conditions (params, &qdata, &qsize) &&
		    qsize >= PENTAX_CONDITIONS_MIN_SIZE) {
			uint32_t activity = pentax_get_u32le (qdata + 104);

			if (activity & PENTAX_CONDITION_ACTIVITY_UNSAFE) {
				GP_LOG_E ("camera still busy after abort "
					"(activity flags 0x%08x); flagging "
					"recovery-required", activity);
				params->pentax.recovery_required = 1;
			} else
				GP_LOG_D ("post-abort conditions show camera idle");
		} else {
			GP_LOG_E ("could not verify post-abort quiescence");
			params->pentax.recovery_required = 1;
		}
		free (qdata);
	}
	params->pentax.candidate_handle = 0;
	params->pentax.transfer_state = PTP_PENTAX_TRANSFER_IDLE;
	if (bulb_action_finalize) {
		/* TerminateCapture has already been accepted (or was reported as
		 * already terminated), so the camera shutter is no longer owned by
		 * this action.  Any unresolved output remains protected by the normal
		 * recovery/output-pending barriers, but a later action=0 must not send
		 * a second stop command. */
		params->pentax.bulb_action_active = 0;
		params->pentax.bulb_action_stop_requested = 0;
		params->pentax.bulb_action_expected_extra_candidates = 0;
		params->pentax.bulb_action_capture_timeout_ms = 0;
		params->pentax.bulb_action_exposure_phase_ms = 0;
		params->pentax.bulb_action_needs_idle_wait = 0;
		params->pentax.bulb_action_release_mode = 0;
		params->pentax.bulb_action_timed_fallback = 0;
		params->pentax.bulb_action_start_ms = 0;
		params->pentax.bulb_action_body_reported_seconds = 0;
	}
	SET_CONTEXT_P (params, NULL);
	GP_LOG_D ("pentax-capture[%llu]: return %d initiated=%d candidate_live=%d",
		capture_id, ret, initiated, have_candidate);
	return ret;
}

static int
camera_pentax_capture (Camera *camera, CameraFilePath *path,
	GPContext *context)
{
	return camera_pentax_capture_internal (camera, path, context,
		PENTAX_CAPTURE_TIMED);
}

int
ptp2_pentax_bulb_action (Camera *camera, int enabled, GPContext *context)
{
#ifndef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
	(void) camera;
	(void) enabled;
	(void) context;
	return GP_ERROR_NOT_SUPPORTED;
#else
	PTPParams *params = &camera->pl->params;
	CameraAbilities abilities;
	CameraFilePath path;
	uint16_t ptpres;
	int ret;

	if (!params->pentax.vendor_mode_enabled || !params->pentax.supported_model ||
	    gp_camera_get_abilities (camera, &abilities) < GP_OK)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_bulb_action_model_supported (params->pentax.model_no,
		abilities.usb_product)) {
		if (abilities.usb_product == 0x018f)
			GP_LOG_E ("pentax-bulb: K-3 III Monochrome held-Bulb action remains unqualified");
		return GP_ERROR_NOT_SUPPORTED;
	}

	if (enabled) {
		/* A start edge that was deferred to the camera-timed fallback and never got a
		 * matching stop leaves the record behind. Discard it rather than letting a later
		 * stop act on an unrelated timestamp. */
		if (params->pentax.bulb_action_timed_fallback) {
			GP_LOG_E ("pentax-bulb: discarding an unclaimed camera-timed fallback "
				"left by a previous start edge");
			params->pentax.bulb_action_timed_fallback = 0;
			params->pentax.bulb_action_start_ms = 0;
		}
		/* Let the shared capture path run its strict recovery probe. A reused
		 * session can set recovery_required even when conditions are already
		 * idle; rejecting here would bypass that safe recovery path forever. */
		if (params->pentax.bulb_action_active ||
		    params->pentax.transfer_state != PTP_PENTAX_TRANSFER_IDLE)
			return GP_ERROR_CAMERA_BUSY;
		return camera_pentax_capture_internal (camera, NULL, context,
			PENTAX_CAPTURE_BULB_START);
	}

	/* Camera-timed Bulb fallback (Polaris issue #239).  The start edge recorded a
	 * timestamp instead of arming a held shutter, so there is no 0x9012 to send and
	 * no held action to reconcile.  Turn the measured hold into the shutter speed the
	 * caller meant, then run one ordinary camera-timed capture and let its normal
	 * candidate/output lifecycle own the result. */
	if (params->pentax.bulb_action_timed_fallback) {
		/* The measured hold is the authoritative duration: pgphoto drives a timed Bulb by
		 * sleeping between the start and stop edges, so that interval is what the caller
		 * asked for.  The body's pre-shutter report is logged alongside it only to compare
		 * the two (Polaris issue #243) and must never drive the duration -- at the start
		 * edge it still reflects the PREVIOUS shot, because this path reads conditions from
		 * the pre-shutter admission probe, before any shutter command has been sent. */
		uint32_t body_reported = params->pentax.bulb_action_body_reported_seconds;
		uint32_t seconds = pentax_bulb_hold_to_seconds (
				params->pentax.bulb_action_start_ms, pentax_monotonic_ms ());
		PTPPropValue propval;
		uint16_t setres;
		if (context &&
		    gp_context_cancel (context) == GP_CONTEXT_FEEDBACK_CANCEL) {
			GP_LOG_D ("pentax-bulb: cancelling deferred camera-timed fallback "
				"before initiating exposure");
			params->pentax.bulb_action_timed_fallback = 0;
			params->pentax.bulb_action_start_ms = 0;
			params->pentax.bulb_action_body_reported_seconds = 0;
			return GP_ERROR_CANCEL;
		}
		params->pentax.bulb_action_timed_fallback = 0;
		params->pentax.bulb_action_start_ms = 0;
		params->pentax.bulb_action_body_reported_seconds = 0;
		GP_LOG_D ("pentax-bulb: camera-timed fallback applying %u s shutter speed "
			"(body reported %u s at the start edge, unused)", seconds, body_reported);
		/* Whole-second timer layout, matching _put_Ricoh_ShutterSpeed. */
		propval.u64 = pentax_whole_second_shutter_value (seconds);
		setres = ptp_setdevicepropvalue (params, PTP_DPC_PENTAX_ShutterSpeed,
			&propval, PTP_DTC_UINT64);
		if (setres != PTP_RC_OK) {
			/* Do not fail the shot: the camera still has a usable shutter setting.
			 * Say so loudly, because the exposure will not be the requested length. */
			GP_LOG_E ("pentax-bulb: camera-timed fallback shutter write failed "
				"(ptp 0x%04x); capturing at the camera's current setting", setres);
			gp_context_error (context,
				_("Pentax could not apply the %u s Bulb duration (PTP 0x%04x); "
				  "capturing at the current shutter speed instead."),
				seconds, setres);
		}
		memset (&path, 0, sizeof (path));
		return camera_pentax_capture_internal (camera, &path, context,
			PENTAX_CAPTURE_TIMED);
	}

	if (!params->pentax.bulb_action_active ||
	    params->pentax.bulb_action_stop_requested ||
	    params->pentax.transfer_state != PTP_PENTAX_TRANSFER_TRIGGERED) {
		gp_context_error (context,
			_("Pentax Bulb stop has no matching active start; refusing to send another shutter command."));
		return GP_ERROR_CAMERA_BUSY;
	}

	/* The stop edge is the only place that sends TerminateCapture.  An
	 * explicit 0x2018 means the camera closed the exposure naturally; a
	 * transport result in the ambiguous range is treated the same way so
	 * the output lifecycle can reconcile without blindly replaying 0x9012. */
	ptpres = ptp_pentax_terminate_capture (params,
		params->pentax.bulb_action_release_mode);
	if (ptpres != PTP_RC_OK &&
	    ptpres != PTP_RC_CaptureAlreadyTerminated &&
	    !pentax_capture_initiate_response_ambiguous (ptpres)) {
		params->pentax.bulb_action_stop_requested = 1;
		params->pentax.recovery_required = 1;
		GP_LOG_E ("pentax-bulb: TerminateCapture rejected (0x%04x); "
			"stop will not be replayed", ptpres);
		gp_context_error (context,
			_("Pentax Bulb stop was not accepted (PTP 0x%04x); refusing to retry it automatically."),
			ptpres);
		return translate_ptp_result (ptpres);
	}
	params->pentax.bulb_action_stop_requested = 1;
	if (ptpres == PTP_RC_CaptureAlreadyTerminated)
		GP_LOG_D ("pentax-bulb: camera already terminated; continuing output reconciliation");
	else if (pentax_capture_initiate_response_ambiguous (ptpres))
		GP_LOG_E ("pentax-bulb: TerminateCapture response ambiguous (0x%04x); "
			"continuing without a retry", ptpres);

	memset (&path, 0, sizeof (path));
	ret = camera_pentax_capture_internal (camera, &path, context,
		PENTAX_CAPTURE_BULB_FINALIZE);
	return ret;
#endif
}


static int
camera_capture (Camera *camera, CameraCaptureType type, CameraFilePath *path,
		GPContext *context)
{
	PTPContainer		event;
	PTPParams		*params = &camera->pl->params;
	uint32_t		newobject = 0x0;
	int			done,tries;
	PTPObjectHandles	beforehandles = {0};
	uint16_t		ptpres;

	/* adjust if we ever do sound or movie capture */
	if (type != GP_CAPTURE_IMAGE)
		return GP_ERROR_NOT_SUPPORTED;

	SET_CONTEXT_P(params, context);
	camera->pl->checkevents = TRUE;
	if (params->pentax.vendor_mode_enabled) {
#ifndef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
		SET_CONTEXT_P (params, NULL);
		return GP_ERROR_NOT_SUPPORTED;
#else
		return camera_pentax_capture (camera, path, context);
#endif
	}

	/* first, draining existing events if the caller did not do it. */
	while (ptp_get_one_event(params, &event)) {
		GP_LOG_D ("draining unhandled event Code %04x, Param 1 %08x", event.Code, event.Param1);
	}

	/* Do not use the enhanced capture methods for now. */
	if ((params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) && NIKON_BROKEN_CAP(params))
		goto fallback;

	/* 3rd gen style nikon capture, can do both sdram and card */
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) &&
		 ptp_operation_issupported(params, PTP_OC_NIKON_InitiateCaptureRecInMedia)
	) {
		char buf[1024];
		int sdram = 0;
		int af = 1;

		if ((GP_OK != gp_setting_get("ptp2","capturetarget",buf)) || !strcmp(buf,"sdram"))
			sdram = 1;
		if ((GP_OK != gp_setting_get("ptp2","autofocus",buf)) || !strcmp(buf,"off"))
			af = 0;

		return camera_nikon_capture (camera, type, path, af, sdram, context);
	}

	/* 1st gen, 2nd gen nikon capture only go to SDRAM */
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) &&
		(ptp_operation_issupported(params, PTP_OC_NIKON_InitiateCaptureRecInSdram) ||
		 ptp_operation_issupported(params, PTP_OC_NIKON_AfCaptureSDRAM)
	)) {
		int ret = GP_ERROR_NOT_SUPPORTED;
		char buf[1024];
		int af = 1;

		if ((GP_OK != gp_setting_get("ptp2","autofocus",buf)) || !strcmp(buf,"off"))
			af = 0;
		if ((GP_OK != gp_setting_get("ptp2","capturetarget",buf)) || !strcmp(buf,"sdram"))
			ret = camera_nikon_capture (camera, type, path, af, 1, context);
		if (ret != GP_ERROR_NOT_SUPPORTED)
			 return ret;
		/* for CARD capture and unsupported combinations, fall through */
	}

	if (params->deviceinfo.VendorExtensionID == PTP_VENDOR_GP_OLYMPUS_OMD)
		return camera_olympus_omd_capture (camera, type, path, context);

	if (params->device_flags & DEVICE_FLAG_OLYMPUS_XML_WRAPPED)
		return camera_olympus_xml_capture (camera, type, path, context);

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
		ptp_operation_issupported(params, PTP_OC_CANON_InitiateCaptureInMemory)
	) {
		return camera_canon_capture (camera, type, path, context);
	}

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
		(	ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteRelease) ||
			ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn)
		)
	) {
		return camera_canon_eos_capture (camera, type, path, context);
	}

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_SONY) &&
		ptp_operation_issupported(params, PTP_OC_SONY_SDIO_ControlDevice)
	) {
		return camera_sony_capture (camera, type, path, context);
	}

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_SONY) &&
		ptp_operation_issupported(params, PTP_OC_SONY_QX_SetControlDeviceB)
	) {
		return camera_sony_qx_capture (camera, type, path, context);
	}

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_FUJI) &&
		ptp_operation_issupported(params, PTP_OC_InitiateCapture)
	) {
		return camera_fuji_capture (camera, type, path, context);
	}

	if (    (params->deviceinfo.VendorExtensionID == PTP_VENDOR_PANASONIC) &&
		ptp_operation_issupported(params, PTP_OC_PANASONIC_InitiateCapture)
	) {
		return camera_panasonic_capture (camera, type, path, context);
	}

	if (    (params->deviceinfo.VendorExtensionID == PTP_VENDOR_GP_SIGMAFP) &&
		ptp_operation_issupported(params, PTP_OC_SIGMA_FP_Snap)
	) {
		return camera_sigma_fp_capture (camera, type, path, context);
	}

	if (!ptp_operation_issupported(params,PTP_OC_InitiateCapture)) {
		gp_context_error(context, _("Sorry, your camera does not support generic capture"));
		return GP_ERROR_NOT_SUPPORTED;
	}

fallback:
	/* broken capture ... we detect what was captured using added objects
	 * via the getobjecthandles array. here get the before state */
	if ((params->deviceinfo.VendorExtensionID==PTP_VENDOR_NIKON) && NIKON_BROKEN_CAP(params))
		C_PTP (ptp_getobjecthandles (params, PTP_HANDLER_SPECIAL, 0x000000, 0x000000, &beforehandles));

	/* A capture may take longer than the standard 8 seconds.
	 * The G5 for instance does, or in dark rooms ...
	 * Even 16 seconds might not be enough. (Marcus)
	 */
	/* ptp_initiatecapture() returns immediately, only the event
	 * indicating that the capure has been completed may occur after
	 * few seconds. moving down the code. (kil3r)
	 */
	CR (gp_port_set_timeout (camera->port, capture_timeout));
	ptpres = LOG_ON_PTP_E (ptp_initiatecapture(params, 0x00000000, 0x00000000));
	/* the V1 reports general error to us, but has actually captured ... so just ignore GeneralError. */
	if ((ptpres != PTP_RC_OK) && (ptpres != PTP_RC_GeneralError)) {
		CR (gp_port_set_timeout (camera->port, normal_timeout));
		C_PTP (ptpres);
	}
	/* A word of comments is worth here.
	 * After InitiateCapture camera should report with ObjectAdded event
	 * all newly created objects. However there might be more than one
	 * newly created object. There a two scenarios here, which may occur
	 * both at the time.
	 * 1) InitiateCapture triggers capture of more than one object if the
	 * camera is in burst mode for example.
	 * 2) InitiateCapture creates a number of objects, but not all
	 * objects represents images. This happens when the camera creates a
	 * folder for newly captured image(s). This may happen with the
	 * fresh, formatted flashcard or in burs mode if the camera is
	 * configured to create a dedicated folder for a burst of pictures.
	 * The newly created folder (an association object) is reported
	 * before the images that are stored after its creation.
	 * Thus we set CameraFilePath to the path to last object reported by
	 * the camera.
	 */

	/* The Nikon way: Does not send AddObject event ... so try to detect it by checking what objects
	 * were added. */
	if ((params->deviceinfo.VendorExtensionID==PTP_VENDOR_NIKON) && NIKON_BROKEN_CAP(params)) {
		PTPObjectHandles	handles = {0};

		tries = 5;
		GP_LOG_D ("PTPBUG_NIKON_BROKEN_CAPTURE bug workaround");
		while (tries--) {
			uint16_t ret = ptp_getobjecthandles (params, PTP_HANDLER_SPECIAL, 0x000000, 0x000000, &handles);
			if (ret != PTP_RC_OK)
				break;

			/* if (handles.len == params->handles.len)
			 *	continue;
			 * While this is a potential optimization, lets skip it for now.
			 */
			newobject = 0;
			for_each (uint32_t*, phandle, handles) {
				unsigned int 	j;
				PTPObject	*ob;

				/* look if we saw the objecthandle before capture */
				for (j=0;j<beforehandles.len;j++)
					if (beforehandles.val[j] == *phandle)
						break;
				if (j != beforehandles.len)
					continue;

				ret = ptp_object_want (params, *phandle, PTPOBJECT_OBJECTINFO_LOADED, &ob);
				if (ret != PTP_RC_OK) {
					GP_LOG_E ("object added, but not found?");
					continue;
				}
				/* A directory was added, like initial DCIM/100NIKON or so. */
				if (ob->oi.ObjectFormat == PTP_OFC_Association)
					continue;
				newobject = *phandle;
				/* we found a new file */
				break;
			}
			free_array (&handles);
			if (newobject)
				break;
			C_PTP_REP (ptp_check_event (params));
			sleep(1);
		}
		free_array (&beforehandles);
		if (!newobject)
			GP_LOG_D ("PTPBUG_NIKON_BROKEN_CAPTURE no new file found after 5 seconds?!?");
		goto out;
	}

	CR (gp_port_set_timeout (camera->port, normal_timeout));

	/* The standard defined way ... wait for some capture related events. */
	/* The Nikon 1 series emits ObjectAdded occasionally after
	 * the CaptureComplete event, while others do it the other way
	 * round. Handle that case with some bitmask. */
	done = 0; tries = 20;
	while (done != 3) {
		uint16_t ret;

		C_PTP_REP (ptp_wait_event (params));

		if (!ptp_get_one_event(params, &event)) {
			usleep(1000);
			if (done & 1) /* only wait 20 rounds for objectadded */
				if (!tries--)
					break;
			continue;
		}
		GP_LOG_D ("event.Code is %04x / param %08x", event.Code, event.Param1);

		switch (event.Code) {
		case PTP_EC_ObjectRemoved:
			ptp_remove_object_from_cache(params, event.Param1);
			gp_filesystem_reset (camera->fs);
			break;
		case PTP_EC_ObjectAdded: {
			PTPObject	*ob;

			/* add newly created object to internal structures */
			ret = ptp_object_want (params, event.Param1, PTPOBJECT_OBJECTINFO_LOADED, &ob);
			if (ret != PTP_RC_OK)
				break;

			/* this might be just the folder add, ignore that. */
			if (ob->oi.ObjectFormat == PTP_OFC_Association) {
				/* new directory ... mark fs as to be refreshed */
				gp_filesystem_reset (camera->fs);
			} else {
				newobject = event.Param1;
				done |= 2;
				if (NO_CAPTURE_COMPLETE(params))
					done|=1;
			}
			break;
		}
		case PTP_EC_StoreFull:
			gp_context_error (context, _("Camera memorycard ran full during capture."));
			return GP_ERROR_NO_MEMORY;
		case PTP_EC_CaptureComplete:
			done |= 1;
			break;
		default:
			GP_LOG_D ("Received event 0x%04x, ignoring (please report).",event.Code);
			/* done = 1; */
			break;
		}
	}
out:
	/* clear path, so we get defined results even without object info */
	path->name[0]='\0';
	path->folder[0]='\0';

	if (newobject != 0) /* FIXME: check association handling */
		return add_object_to_fs_and_path (camera, newobject, path, context);
	return GP_ERROR;
}

static int
camera_trigger_canon_eos_capture (Camera *camera, GPContext *context)
{
	PTPParams		*params = &camera->pl->params;
	int			ret;
	PTPCanonEOSEvent	event;
	int			back_off_wait = 0;
	uint32_t		result;
	PTPDevicePropDesc	dpd;

	GP_LOG_D ("camera_trigger_canon_eos_capture");

	if (!params->eos_captureenabled)
		camera_prepare_capture (camera, context);
	else
		CR( camera_canon_eos_update_capture_target(camera, context, -1));

	/* Get all pending event data from the camera, otherwise capture might return busy. */
	ptp_check_eos_events (params);

	/* Discard all collected events before starting the next capture. */
	GP_LOG_D("discarding %d EOS events", params->eos_events.len);
	free_array_recusive (&params->eos_events, ptp_free_eos_event);

	if (params->eos_camerastatus == 1)
		return GP_ERROR_CAMERA_BUSY;

	if (have_eos_prop(params, PTP_VENDOR_CANON, PTP_DPC_CANON_EOS_CaptureDestination)) {
		C_PTP (ptp_canon_eos_getdevicepropdesc (params, PTP_DPC_CANON_EOS_CaptureDestination, &dpd));
		if (dpd.CurrentValue.u32 == PTP_CANON_EOS_CAPTUREDEST_HD) {
			C_PTP (ptp_canon_eos_getdevicepropdesc (params, PTP_DPC_CANON_EOS_AvailableShots, &dpd));
			if (dpd.CurrentValue.u32 < 100) {
				/* Tell the camera we have enough free space on the PC */
#if 0
				if (!params->eos_uilocked)
					ptp_canon_eos_setuilock(params);
#endif
				LOG_ON_PTP_E (ptp_canon_eos_pchddcapacity(params, 0x0fffffff, 0x00001000, 0x00000001));
#if 0
				if (!params->eos_uilocked)
					ptp_canon_eos_resetuilock(params);
#endif
			}
		}
	}

	if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn)) {
		if (!is_canon_eos_m (params)) {
			/* Regular EOS */
			uint16_t	res;
			int 		manual_focus = 0, in_focus = 0;

			/* are we in manual focus mode ... value would be 3 */
			if (PTP_RC_OK == ptp_canon_eos_getdevicepropdesc (params, PTP_DPC_CANON_EOS_FocusMode, &dpd)) {
				if ((dpd.DataType == PTP_DTC_UINT32) && (dpd.CurrentValue.u32 == 3)) {
					manual_focus = 1;
					/* will do 1 pass through the focusing loop for good measure */
					GP_LOG_D("detected manual focus. skipping focus detection logic");
				}
			}
			ret = GP_OK;
			/* half press now - initiate focusing (second param = 1 -> disabled AF) and wait for result */
			C_PTP_REP_MSG (ptp_canon_eos_remotereleaseon (params, 1, 0), _("Canon EOS Half-Press failed"));

			/* at this point, the focusing is complete and either succeded or failed. This has been verified with
			 * a 5Dm2, 5Ds and R8. The RemoteReleaseOn call may take e.g. up to 8s on a 5Dm2 with a slow lens. */
			struct timeval get_events_start = time_now();
			do {
				int received_events = 0;

				C_PTP_REP_MSG (ptp_check_eos_events (params), _("Canon EOS Get Changes failed"));
				while (ptp_get_one_eos_event (params, &event)) {
					GP_LOG_D ("while focussing, processing event '%s'", ptp_get_eos_event_name(params, event.type));
					received_events = 1;
					if (event.type == PTP_EOSEvent_FocusInfo) {
						GP_LOG_D("FocusInfo content: %s", event.u.info);
						if (strstr(event.u.info, "000000000101")) /* see OLCInfoChanged unpacking */
							in_focus = 1;
						else if (strstr(event.u.info, "000000000200") || strstr(event.u.info, "000000000000")) {
							gp_context_error (context, _("Canon EOS Auto-Focus failed, could not capture."));
							ret = GP_ERROR;
						}
					} else if ((event.type == PTP_EOSEvent_PropertyChanged) &&
					           (event.u.propid == PTP_DPC_CANON_EOS_FocusInfoEx)
					) {
						if (PTP_RC_OK == ptp_canon_eos_getdevicepropdesc (params, PTP_DPC_CANON_EOS_FocusInfoEx, &dpd)) {
							GP_LOG_D("EOS_FocusInfoEx prop content: %s", dpd.CurrentValue.str);
							if (strcmp(dpd.CurrentValue.str, "{}")) /* "{}" means "no focus points found" */
								in_focus = 1;
							ptp_free_devicepropdesc (&dpd);
						}
					}
					ptp_free_eos_event(&event);
				}
				/* We found focus information, so half way pressing has finished! */
				if (in_focus)
					break;
				/* for manual focus, wait until we received an event or 0.1s passed */
				if (manual_focus && (received_events || time_since (get_events_start) >= 100))
					break;
			} while (waiting_for_timeout (&back_off_wait, get_events_start, 500)); /* wait up to 500ms for focus events */

			if (!in_focus && !manual_focus) {
				GP_LOG_E("Auto-Focus failed\n");
			}
			if (ret != GP_OK) {
				C_PTP_REP_MSG (ptp_canon_eos_remotereleaseoff (params, 1), _("Canon EOS Half-Release failed"));
				return ret;
			}

			/* full press now */
			res = LOG_ON_PTP_E (ptp_canon_eos_remotereleaseon (params, 2, 0));
			if (res != PTP_RC_OK) {
				/* if the Full Press failed, try to roll back the release and do not exit Half-Pressed. */
				ptp_check_eos_events (params);
				C_PTP_REP_MSG (ptp_canon_eos_remotereleaseoff (params, 1), _("Canon EOS Half-Release failed"));
				ptp_check_eos_events (params);
				C_PTP_REP_MSG (res, _("Canon EOS Full-Press failed"));
				/* safety, should not arrive here */
				return GP_ERROR;
			}
			/* no event check between */
			/* full release now */
			C_PTP_REP_MSG (ptp_canon_eos_remotereleaseoff (params, 2), _("Canon EOS Full-Release failed"));
			ptp_check_eos_events (params);

			/* half release now */
			C_PTP_REP_MSG (ptp_canon_eos_remotereleaseoff (params, 1), _("Canon EOS Half-Release failed"));
		} else {
			/* Canon EOS M series */
			int button = 0, eos_m_focus_done = 0;

			C_PTP_REP_MSG (ptp_canon_eos_remotereleaseon (params, 3, 0), _("Canon EOS M Full-Press failed"));

			struct timeval focus_start = time_now(); /* This might be a misnomer, see EOS case above. */
			/* check if the capture was successful (the result is reported as a set of OLCInfoChanged events) */
			do {
				ptp_check_eos_events (params);
				while (ptp_get_one_eos_event (params, &event)) {
					GP_LOG_D ("processing event '%s'", ptp_get_eos_event_name(params, event.type));
					if (event.type == PTP_EOSEvent_Unknown && sscanf (event.u.info, "Button %d", &button) == 1) {
						GP_LOG_D ("Button %d", button);
						switch (button) {
							/* Indicates a successful Half-Press(?) on M2, where it
							 * would precede any other value (unless in MF mode).
							 * So skip it and look for another button reported */
							case 2:
							/* Reported in the self-timer mode during the delay
							 * period. May be followed by 1, 3 or 4 */
							case 7:
								continue;
							/* Full-Press successful */
							case 4:
								eos_m_focus_done = 1;
								break;
							/* 3 indicates a Full-Press fail on M2 */
							/* 1 is a "normal" state, reported after a release.
							   On M10 also indicates a Full-Press fail */
							default:
								eos_m_focus_done = 1;
								gp_context_error (context, _("Canon EOS M Capture failed: Perhaps no focus?"));
						}
						break;
					}
					ptp_free_eos_event(&event);
				}
			} while (!eos_m_focus_done && waiting_for_timeout (&back_off_wait, focus_start, 2*1000)); /* wait 2 seconds for focus */
			/* full release now (even if the press has failed) */
			C_PTP_REP_MSG (ptp_canon_eos_remotereleaseoff (params, 3), _("Canon EOS M Full-Release failed"));
			ptp_check_eos_events (params);
			/* NB: no error is returned in case of button == 7, which means
			 * the timer is still working, but no AF fail has been reported */
			if (button < 4)
				return GP_ERROR;
		}
	} else {
		C_PTP_REP_MSG (ptp_canon_eos_capture (params, &result),
			       _("Canon EOS Capture failed"));

		if ((result & 0x7000) == 0x2000) { /* also happened */
			gp_context_error (context, _("Canon EOS Capture failed: %x"), result);
			return translate_ptp_result (result);
		}
		GP_LOG_D ("result is %d", result);
		switch (result) {
		case 0: /* OK */
			break;
		case 1: gp_context_error (context, _("Canon EOS Capture failed to release: Perhaps no focus?"));
			return GP_ERROR;
		case 3: gp_context_error (context, _("Canon EOS Capture failed to release: Perhaps mirror up?"));
			return GP_ERROR;
		case 7: gp_context_error (context, _("Canon EOS Capture failed to release: Perhaps no more memory on card?"));
			return GP_ERROR_NO_MEMORY;
		case 8: gp_context_error (context, _("Canon EOS Capture failed to release: Card read-only?"));
			return GP_ERROR_NO_MEMORY;
		default:gp_context_error (context, _("Canon EOS Capture failed to release: Unknown error %d, please report."), result);
			return GP_ERROR;
		}
	}
	return GP_OK;
}

static int
camera_trigger_capture (Camera *camera, GPContext *context)
{
	PTPParams	*params = &camera->pl->params;
	uint16_t	ret;
	char		buf[1024];
	int		sdram = 0;
	int		af = 1;

	GP_LOG_D ("camera_trigger_capture");

	SET_CONTEXT_P(params, context);

	/* Pentax vendor capture owns a synchronous lifecycle: pre-capture
	 * reconciliation, InitiateCapture, candidate discovery/transfer/finalize,
	 * and positive ready proof before control returns. The generic asynchronous
	 * trigger API has no CameraFilePath/result channel and cannot uphold that
	 * contract. Fail closed so every supported Pentax still enters through
	 * camera_pentax_capture() via gp_camera_capture(GP_CAPTURE_IMAGE). */
	if (params->pentax.vendor_mode_enabled) {
		gp_context_error (context,
			_("Pentax asynchronous trigger capture is unavailable; use synchronous image capture so the complete camera lifecycle is preserved."));
		return GP_ERROR_NOT_SUPPORTED;
	}

	/* If there is no capturetarget set yet, the default is "sdram" */
	if (GP_OK != gp_setting_get("ptp2","capturetarget",buf))
		strcpy (buf, "sdram");

	if (!strcmp(buf,"sdram"))
		sdram = 1;

	if ((GP_OK != gp_setting_get("ptp2","autofocus",buf)) || !strcmp(buf,"off"))
		af = 0;

	GP_LOG_D ("Triggering capture to %s, autofocus=%d", buf, af);

	/* Nilon V and J seem to like that */
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) &&
		!params->controlmode &&
		ptp_operation_issupported(params,PTP_OC_NIKON_ChangeCameraMode)
	) {
		ret = ptp_nikon_changecameramode (params, 1);
		/* FIXME: PTP_RC_NIKON_ChangeCameraModeFailed does not seem to be problematic */
		if (ret != PTP_RC_NIKON_ChangeCameraModeFailed)
			C_PTP_REP (ret);
		params->controlmode = 1;
	}

	/* On Nikon 1 series, the liveview must be enabled before capture works ... not on V1 which does not have it. */
	if (NIKON_1(params) && ptp_operation_issupported(params,PTP_OC_NIKON_StartLiveView)) {
		ret = ptp_nikon_start_liveview (params);
		if ((ret != PTP_RC_OK) && (ret != PTP_RC_DeviceBusy))
			C_PTP_REP_MSG(ret, _("Failed to enable liveview on a Nikon 1, but it is required for capture"));
		/* OK or busy, try to proceed ... */
	}

	/* Nikon 2 */
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) &&
		ptp_operation_issupported(params, PTP_OC_NIKON_InitiateCaptureRecInMedia)
	) {
		/* If in liveview mode, we have to run non-af capture */
		int inliveview = 0;
		int tries;
		PTPPropValue propval;

		C_PTP_REP (ptp_check_event (params));
		C_PTP_REP (nikon_wait_busy (params, 100, 2000)); /* lets wait 2 seconds */
		C_PTP_REP (ptp_check_event (params));

		if (ptp_property_issupported (params, PTP_DPC_NIKON_LiveViewStatus)) {
			ret = ptp_getdevicepropvalue (params, PTP_DPC_NIKON_LiveViewStatus, &propval, PTP_DTC_UINT8);
			if (ret == PTP_RC_OK)
				inliveview = propval.u8;

			if (inliveview) af = 0;
		}

		tries = 200;
		do {
			if (params->cmd9207_1arg) {
				ret = ptp_nikon_capture2_1 (params);
			} else {
				ret = ptp_nikon_capture2 (params, af, sdram);
				if (ret == PTP_RC_OK)
					break;
				if (ret == PTP_RC_ParameterNotSupported) {	/* Nikon D3x */
					ret = ptp_nikon_capture2_1 (params);
					params->cmd9207_1arg = 1;
				}
			}

			/* Nikon 1 ... if af is 0, it reports PTP_RC_NIKON_InvalidStatus */
			if (!af && ((ret == PTP_RC_NIKON_InvalidStatus))) {
				if (params->cmd9207_1arg)
					ret = ptp_nikon_capture2 (params, 1, sdram);
				else
					ret = ptp_nikon_capture2_1 (params);
				if (ret == PTP_RC_OK)
					break;
			}

			/* busy means wait and the invalid status might go away */
			if ((ret != PTP_RC_DeviceBusy) && (ret != PTP_RC_NIKON_InvalidStatus) && (ret != 0xa207)) /* a207 on Nikon D850 */
				return translate_ptp_result (ret);

			usleep(2000);
			/* sleep a bit perhaps ? or check events? */
		} while (tries--);

		/* busyness will be reported during the whole of the exposure time. */
		C_PTP_REP (nikon_wait_busy (params, 100, 1000*1000)); /* lets wait 1000 seconds (D780 can do 900 second exposures) */
		return GP_OK;
	}

	/* Nikon */
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) &&
		(ptp_operation_issupported(params, PTP_OC_NIKON_InitiateCaptureRecInSdram) ||
		 ptp_operation_issupported(params, PTP_OC_NIKON_AfCaptureSDRAM)
		)
		&& sdram
	) {
		/* If in liveview mode, we have to run non-af capture */
		int inliveview = 0;
		PTPPropValue propval;

		C_PTP_REP (ptp_check_event (params));
		C_PTP_REP (nikon_wait_busy (params, 20, 2000));
		C_PTP_REP (ptp_check_event (params));

		if (ptp_property_issupported (params, PTP_DPC_NIKON_LiveViewStatus)) {
			ret = ptp_getdevicepropvalue (params, PTP_DPC_NIKON_LiveViewStatus, &propval, PTP_DTC_UINT8);
			if (ret == PTP_RC_OK)
				inliveview = propval.u8;
		}

		do {
			if (!inliveview && af && ptp_operation_issupported (params,PTP_OC_NIKON_AfCaptureSDRAM))
				ret = ptp_nikon_capture_sdram (params);
			else
				ret = ptp_nikon_capture (params, 0xffffffff);
			if ((ret != PTP_RC_OK) && (ret != PTP_RC_DeviceBusy))
				return translate_ptp_result (ret);
		} while (ret == PTP_RC_DeviceBusy);

		C_PTP_REP (nikon_wait_busy (params, 100, 1000*1000)); /* lets wait 1000 seconds (D780 can do 900 second exposures) */
		return GP_OK;
	}

	/* Canon EOS */
	if ((params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
	     (	ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteRelease) ||
	     	ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn))
	)
		return camera_trigger_canon_eos_capture (camera, context);

	/* Canon Powershot */
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
		ptp_operation_issupported(params, PTP_OC_CANON_InitiateCaptureInMemory)
	) {
		uint16_t xmode;
		/*int viewfinderwason = 0;*/
		PTPPropValue propval;

		if (!ptp_property_issupported(params, PTP_DPC_CANON_FlashMode)) {
			/* did not call --set-config capture=on, do it for user */
			CR (camera_prepare_capture (camera, context));
			if (!ptp_property_issupported(params, PTP_DPC_CANON_FlashMode)) {
				gp_context_error (context, _("Sorry, initializing your camera did not work. Please report this."));
				return GP_ERROR_NOT_SUPPORTED;
			}
		}

		if (ptp_property_issupported(params, PTP_DPC_CANON_CaptureTransferMode)) {
			if (sdram)
				propval.u16 = xmode = CANON_TRANSFER_MEMORY;
			else
				propval.u16 = xmode = CANON_TRANSFER_CARD;

			if ((xmode == CANON_TRANSFER_CARD) &&
				(params->storageids.len == 0 || (params->storageids.len == 1 && params->storageids.val[0] == 0x80000001))
			) {
				GP_LOG_D ("Assuming no CF card present - switching to MEMORY Transfer.");
				propval.u16 = xmode = CANON_TRANSFER_MEMORY;
			}
			LOG_ON_PTP_E (ptp_setdevicepropvalue(params, PTP_DPC_CANON_CaptureTransferMode, &propval, PTP_DTC_UINT16));
		}

		if (params->canon_viewfinder_on) { /* disable during capture ... reenable later on. */
			C_PTP_REP_MSG (ptp_canon_viewfinderoff (params),
				       _("Canon disable viewfinder failed"));
			/*viewfinderwason = 1;*/
			params->canon_viewfinder_on = 0;
		}

	#if 0
		/* FIXME: For now, to avoid flash during debug */
		propval.u8 = 0;
		ret = ptp_setdevicepropvalue(params, PTP_DPC_CANON_FlashMode, &propval, PTP_DTC_UINT8);
	#endif
		while (1) {
			ret = ptp_canon_initiatecaptureinmemory (params);
			if (ret == PTP_RC_OK)
				break;
			if (ret == PTP_RC_DeviceBusy) {
				GP_LOG_D ("Canon Powershot busy ... retrying...");
				gp_context_idle (context);
				ptp_check_event (params);
				usleep(10000); /* 10 ms  ... fixme: perhaps experimental backoff? */
				continue;
			}
			C_PTP_REP_MSG (ret, _("Canon Capture failed"));
		}
		GP_LOG_D ("Canon Powershot capture triggered...");
		return GP_OK;
	}

	/* Sony Alpha */
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_SONY) &&
		ptp_operation_issupported(params, PTP_OC_SONY_SDIO_ControlDevice)
	) {
		PTPPropValue		propval;
		struct timeval		event_start;
		PTPContainer		event;
		PTPDevicePropDesc	dpd;

		/* half-press */
		propval.u16 = 2;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterHalfRelease, &propval, PTP_DTC_UINT16));

		/* full-press */
		propval.u16 = 2;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterRelease, &propval, PTP_DTC_UINT16));

		/* Wait for focus only in automatic focus mode */
		C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_FocusMode, &dpd));
		if (dpd.CurrentValue.u16 != 1) { /* 1 is Manual .. no need to wait there for focusing */
			/* Now hold down the shutter button for a bit. We probably need to hold it as long as it takes to
			* get focus, indicated by the 0xD213 property. But hold it for at most 1 second.
			*/

			GP_LOG_D ("holding down shutterbutton");
			event_start = time_now();
			do {
				/* needed on older cameras like the a58, check for events ... */
				C_PTP (ptp_check_event (params));
				if (ptp_get_one_event(params, &event)) {
					GP_LOG_D ("during event.code=%04x Param1=%08x", event.Code, event.Param1);
					if (	(event.Code == PTP_EC_Sony_DevicePropChanged) &&
						(event.Param1 == PTP_DPC_SONY_FocusFound)
					) {
						GP_LOG_D ("SONY FocusFound change received, 0xd213... ending press");
						break;
					}
				}

				/* Alternative code in case we miss the event */

				C_PTP (ptp_sony_getalldevicepropdesc (params)); /* avoid caching */
				C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_SONY_FocusFound, &dpd));
				GP_LOG_D ("DEBUG== 0xd213 after shutter press = %d", dpd.CurrentValue.u8);
				/* if prop 0xd213 = 2 or 3 (for rx0), the focus seems to be achieved */
				if (dpd.CurrentValue.u8 == 2 || dpd.CurrentValue.u8 == 3) {
					GP_LOG_D ("SONY Property change seen, 0xd213... ending press");
					break;
				}
			} while (time_since (event_start) < 1000);
		}
		ptp_free_devicepropdesc(&dpd);
		GP_LOG_D ("releasing shutterbutton");

		/* release full-press */
		propval.u16 = 1;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterRelease, &propval, PTP_DTC_UINT16));

		/* release half-press */
		propval.u16 = 1;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterHalfRelease, &propval, PTP_DTC_UINT16));

		return GP_OK;
	}

	/* Sony QX */
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_SONY) &&
		ptp_operation_issupported(params, PTP_OC_SONY_QX_SetControlDeviceB)
	) {
		PTPPropValue		propval;
		struct timeval		event_start;
		PTPContainer		event;
		PTPDevicePropDesc	dpd;

		/* half-press */
		propval.u16 = 2;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_QX_AutoFocus, &propval, PTP_DTC_UINT16));

		/* full-press */
		propval.u16 = 2;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_QX_Capture, &propval, PTP_DTC_UINT16));

			GP_LOG_D ("holding down shutterbutton for 2 seconds");
			event_start = time_now();
			do {
				/* needed on older cameras like the a58, check for events ... */
				C_PTP (ptp_check_event (params));
				if (ptp_get_one_event(params, &event)) {
					GP_LOG_D ("during event.code=%04x Param1=%08x", event.Code, event.Param1);
				}

				/* Alternative code in case we miss the event */

				C_PTP (ptp_sony_qx_getalldevicepropdesc (params)); /* avoid caching */
				C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_SONY_FocusFound, &dpd));
			} while (time_since (event_start) < 2000);

		GP_LOG_D ("releasing shutterbutton");

		/* release full-press */
		propval.u16 = 1;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_QX_Capture, &propval, PTP_DTC_UINT16));

		/* release half-press */
		propval.u16 = 1;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_QX_AutoFocus, &propval, PTP_DTC_UINT16));

		return GP_OK;
	}

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_FUJI) &&
		ptp_operation_issupported(params, PTP_OC_InitiateCapture)
	) {
		PTPPropValue propval;

		/* focus */
		propval.u16 = 0x0200;
		C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &propval, PTP_DTC_UINT16));
		C_PTP_REP(ptp_initiatecapture(params, 0x00000000, 0x00000000));

		/* poll camera until it is ready */
		propval.u16 = 0x0001;
		while (propval.u16 == 0x0001) {
			C_PTP_REP (ptp_getdevicepropvalue (params, PTP_DPC_FUJI_AFStatus, &propval, PTP_DTC_UINT16));
		}
		/* 2 - means OK apparently, 3 - means failed and initiatecapture will get busy. */
		if (propval.u16 == 3) { /* reported on out of focus */
			gp_context_error (context, _("Fuji Capture failed: Perhaps no auto-focus?"));

			propval.u16 = 0x0004;
			C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &propval, PTP_DTC_UINT16));
			C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));

			if (have_prop(camera, params->deviceinfo.VendorExtensionID, PTP_DPC_FUJI_PriorityMode)) {
				propval.u16 = 0x0001;
				LOG_ON_PTP_E (ptp_setdevicepropvalue (params, PTP_DPC_FUJI_PriorityMode, &propval, PTP_DTC_UINT16));
			}

			return GP_ERROR;
		}

		/* shoot */
		propval.u16 = 0x0304;
		C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &propval, PTP_DTC_UINT16));
		C_PTP_REP(ptp_initiatecapture(params, 0x00000000, 0x00000000));

		/* poll camera until it is ready */
		propval.u16 = 0x0000;
		while (propval.u16 == 0x0000) {
			usleep(1000);
			C_PTP_REP (ptp_getdevicepropvalue (params, PTP_DPC_FUJI_CurrentState, &propval, PTP_DTC_UINT16));
		}
		return GP_OK;
	}

#if 0
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
		ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteRelease)
	) {
		return camera_canon_eos_capture (camera, type, path, context);
	}
#endif

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_PANASONIC) &&
		ptp_operation_issupported(params, PTP_OC_PANASONIC_InitiateCapture)
	) {
		PTPContainer	event;

		// Fetch and discard any pending events.
		C_PTP_REP (ptp_check_event (params));
		while (ptp_get_one_event(params, &event))
			; // Do nothing with the events

		// Trigger the actual capture.
		return translate_ptp_result(ptp_panasonic_capture(params));
	}

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_GP_OLYMPUS_OMD) &&
		ptp_operation_issupported(params, PTP_OC_OLYMPUS_OMD_Capture)
	) {
		C_PTP_REP(ptp_generic_no_data(params, PTP_OC_OLYMPUS_OMD_Capture, 1, 0x3));
		C_PTP_REP(ptp_generic_no_data(params, PTP_OC_OLYMPUS_OMD_Capture, 1, 0x6));
		return GP_OK;
	}

	if ((params->deviceinfo.VendorExtensionID == PTP_VENDOR_PENTAX) &&
	    ptp_operation_issupported (params, PTP_OC_PENTAX_InterruptFunction)) {
		/* 0x9013 is the separately named Green-button operation.  An
		 * acknowledgement does not establish that it is equivalent to
		 * libgphoto2 trigger_capture, so leave it out of the generic trigger
		 * path until its capture semantics are independently characterized. */
		GP_LOG_D ("Pentax Green button interrupt is not generic trigger capture");
	}

	if (!ptp_operation_issupported(params,PTP_OC_InitiateCapture)) {
		gp_context_error(context, _("Sorry, your camera does not support generic capture"));
		return GP_ERROR_NOT_SUPPORTED;
	}
	C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));
	return GP_OK;
}

static int
camera_wait_for_event (Camera *camera, int timeout,
		       CameraEventType *eventtype, void **eventdata,
		       GPContext *context) {
	PTPContainer	event;
	PTPParams	*params = &camera->pl->params;
	CameraFilePath	*path;
	uint16_t	ret;
	struct timeval	event_start;
	CameraFile	*file;
	CameraFileInfo	info;
	char		*ximage, *mime;
	int		back_off_wait = 0;
	int		oldtimeout;

	SET_CONTEXT(camera, context);
	GP_LOG_D ("waiting for events timeout %d ms", timeout);
	memset (&event, 0, sizeof(event));
	*eventtype = GP_EVENT_TIMEOUT;
	*eventdata = NULL;

	if (params->device_flags & DEVICE_FLAG_OLYMPUS_XML_WRAPPED) {
		GP_LOG_D ("olympus setcameracontrolmode 2\n");
		C_PTP_REP (ptp_olympus_setcameracontrolmode (params, 2));
	}

	event_start = time_now();
	if ((params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
	    (ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteRelease) ||
	     ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn))
	) {

		if (!params->eos_captureenabled)
			camera_prepare_capture (camera, context);
		do {
			PTPCanonEOSEvent eos_event;

			CR (camera_keep_device_on (camera));

			if (params->eos_events.len == 0)
				C_PTP_REP_MSG (ptp_check_eos_events (params), _("Canon EOS Get Changes failed"));

			while (ptp_get_one_eos_event (params, &eos_event)) {
				GP_LOG_D ("processing event '%s'", ptp_get_eos_event_name(params, eos_event.type));
				back_off_wait = 0;
				switch (eos_event.type) {
				case PTP_EOSEvent_ObjectTransfer: {
					GP_LOG_D ("object transfer requested: handle 0x%x, name %s, size %lu",
					          eos_event.u.object.Handle, eos_event.u.object.Filename, eos_event.u.object.ObjectSize);
					ptp_free_eos_event(&eos_event);

					C_MEM (path = calloc(1, sizeof(CameraFilePath)));
					strcpy (path->folder,"/");
					ret = gp_file_new(&file);
					if (ret!=GP_OK) return ret;
					sprintf (path->name, "capt%04d.", params->capcnt++);
					if ((eos_event.u.object.ObjectFormat == PTP_OFC_CANON_CRW) || (eos_event.u.object.ObjectFormat == PTP_OFC_CANON_CRW3)) {
						strcat(path->name, "cr2");
						gp_file_set_mime_type (file, GP_MIME_CRW);
						mime = GP_MIME_CRW;
					} else if (eos_event.u.object.ObjectFormat == PTP_OFC_CANON_CR3) {
						strcat(path->name, "cr3");
						gp_file_set_mime_type (file, GP_MIME_CR3);
						mime = GP_MIME_CR3;
					} else {
						strcat(path->name, "jpg");
						gp_file_set_mime_type (file, GP_MIME_JPEG);
						mime = GP_MIME_JPEG;
					}
					gp_file_set_mtime (file, time(NULL));

					GP_LOG_D ("trying to get object size=0x%lx", (unsigned long)eos_event.u.object.ObjectSize);

#define BLOBSIZE 1*1024*1024
					/* Trying to read this in 1 block might be the cause of crashes of newer EOS */
					{
						uint32_t	offset = 0;

						while (offset < eos_event.u.object.ObjectSize) {
							uint32_t	xsize = eos_event.u.object.ObjectSize - offset;
							unsigned char	*yimage = NULL;

							if (xsize > BLOBSIZE)
								xsize = BLOBSIZE;
							C_PTP_REP (ptp_getpartialobject (params, eos_event.u.object.Handle, offset, xsize, &yimage, &xsize));
							gp_file_append (file, (char*)yimage, xsize);
							free (yimage);
							offset += xsize;
						}
					}
					/*old C_PTP_REP (ptp_canon_eos_getpartialobject (params, newobject, 0, oi.ObjectSize, &ximage));*/
					/* C_PTP_REP (ptp_canon_eos_getpartialobject (params, newobject, 0, eos_event.u.object.ObjectSize, (unsigned char**)&ximage));*/
#undef BLOBSIZE
					C_PTP_REP (ptp_canon_eos_transfercomplete (params, eos_event.u.object.Handle));

/*
					ret = gp_file_set_data_and_size(file, (char*)ximage, eos_event.u.object.ObjectSize);
					if (ret != GP_OK) {
						gp_file_free (file);
						return ret;
					}
*/

					ret = gp_filesystem_append(camera->fs, path->folder, path->name, context);
					if (ret != GP_OK) {
						gp_file_free (file);
						return ret;
					}
					ret = gp_filesystem_set_file_noop(camera->fs, path->folder, path->name, GP_FILE_TYPE_NORMAL, file, context);
					if (ret != GP_OK) {
						gp_file_free (file);
						return ret;
					}
					memset(&info, 0, sizeof(info));
					/* We also get the fs info for free, so just set it */
					info.file.fields = GP_FILE_INFO_TYPE | GP_FILE_INFO_SIZE | GP_FILE_INFO_MTIME;
					strcpy (info.file.type, mime);
					info.file.size		= eos_event.u.object.ObjectSize;
					info.file.mtime		= time(NULL);

					gp_filesystem_set_info_noop(camera->fs, path->folder, path->name, info, context);
					*eventtype = GP_EVENT_FILE_ADDED;
					*eventdata = path;
					/* We have now handed over the file, disclaim responsibility by unref. */
					gp_file_unref (file);
					return GP_OK;
				}
				case PTP_EOSEvent_ObjectInfoChanged:
				case PTP_EOSEvent_ObjectContentChanged: {
					GP_LOG_D ("object content changed: handle 0x%x", eos_event.u.object.Handle);
					ptp_free_eos_event(&eos_event);
					/* It might have gone away in the meantime */
					PTPObject *ob;
					if (PTP_RC_OK != ptp_object_want(params, eos_event.u.object.Handle, PTPOBJECT_OBJECTINFO_LOADED, &ob))
						break;
					log_objectinfo(params, &ob->oi);

					C_MEM (path = calloc(1, sizeof(CameraFilePath)));
					CR (find_object_path(camera, &ob, path));

					if (eos_event.type == PTP_EOSEvent_ObjectInfoChanged)
						gp_filesystem_set_info_dirty (camera->fs, path->folder, path->name, context);

					*eventtype = GP_EVENT_FILE_CHANGED;
					*eventdata = path;
					return GP_OK;
				}
				case PTP_EOSEvent_ObjectAdded: {
					GP_LOG_D ("object added: handle 0x%x, name %s", eos_event.u.object.Handle, eos_event.u.object.Filename);
					ptp_free_eos_event(&eos_event);
					PTPObject	*ob;
					if (	(eos_event.type == PTP_EOSEvent_ObjectInfoChanged) &&
						(PTP_RC_OK != ptp_find_object_in_cache (params, eos_event.u.object.Handle, &ob))
					) {
						GP_LOG_D ("not found in cache, assuming deleted already.");
						break;
					}
					/* just add it to the filesystem, and return in CameraPath */
					C_MEM (path = calloc(1, sizeof(CameraFilePath)));
					ret = add_object_to_fs_and_path (camera, eos_event.u.object.Handle, path, context);
					if (ret != GP_OK) {
						free (path);
						return ret;
					}
					if (eos_event.u.object.ObjectFormat == PTP_OFC_Association) {	/* not sure if we would get folder changed */
						*eventtype = GP_EVENT_FOLDER_ADDED;
						gp_filesystem_reset (camera->fs);
					} else {
						*eventtype = GP_EVENT_FILE_ADDED;
					}
					*eventdata = path;
					return GP_OK;
				}
				case PTP_EOSEvent_PropertyChanged: {
					char			*name, *content;
					PTPDevicePropDesc	dpd;

					*eventtype = GP_EVENT_UNKNOWN;
					if (eos_event.u.propid == PTP_DPC_CANON_EOS_FocusInfoEx) {
						if (PTP_RC_OK == ptp_canon_eos_getdevicepropdesc (params, PTP_DPC_CANON_EOS_FocusInfoEx, &dpd)) {
							*eventdata = aprintf("Focus Points %s", dpd.CurrentValue.str);
							ptp_free_devicepropdesc (&dpd);
							return GP_OK;
						}
					}
					/* cached devprop should have been flushed I think... */
					C_PTP_REP (ptp_canon_eos_getdevicepropdesc (params, eos_event.u.propid, &dpd));

					dpd.DevicePropCode = eos_event.u.propid;
					ret = camera_lookup_by_property(camera, &dpd, &name, &content, context);
					if (ret == GP_OK) {
						*eventdata = aprintf("PTP Property %04x changed, \"%s\" to \"%s\"", eos_event.u.propid, name, content?content:"");
						free (name);
						free (content);
					} else {
						*eventdata = aprintf("PTP Property %04x changed", eos_event.u.propid);
					}
					ptp_free_devicepropdesc (&dpd);
					return GP_OK;
				}
				case PTP_EOSEvent_CameraStatus:
					/* if we do capture stuff, camerastatus will turn to 0 when done */
					if (eos_event.u.status == 0) {
						*eventtype = GP_EVENT_CAPTURE_COMPLETE;
						*eventdata = NULL;
					} else {
						*eventtype = GP_EVENT_UNKNOWN;
						*eventdata = aprintf("Camera Status %d", eos_event.u.status);
					}
					return GP_OK;
				case PTP_EOSEvent_FocusInfo:
					*eventtype = GP_EVENT_UNKNOWN;
					*eventdata = aprintf("Focus Info %s", eos_event.u.info);
					return GP_OK;
				case PTP_EOSEvent_FocusMask:
					*eventtype = GP_EVENT_UNKNOWN;
					*eventdata = aprintf("Focus Mask %s", eos_event.u.info);
					return GP_OK;
				case PTP_EOSEvent_Unknown:
					/* only return if interesting stuff happened */
					if (eos_event.u.info[0] != 0) {
						*eventtype = GP_EVENT_UNKNOWN;
						C_MEM(*eventdata = strdup(eos_event.u.info));
						return GP_OK;
					}
					/* continue otherwise */
					break;
				case PTP_EOSEvent_ObjectRemoved:
					GP_LOG_D ("object removed: handle 0x%x", eos_event.u.object.Handle);
					ptp_remove_object_from_cache(params, eos_event.u.object.Handle);
					gp_filesystem_reset (camera->fs);
					ptp_free_eos_event(&eos_event);
					*eventtype = GP_EVENT_UNKNOWN;
					*eventdata = aprintf("ObjectRemoved");
					return GP_OK;
				default:
					GP_LOG_D ("Unhandled EOS event 0x%04x", eos_event.type);
					ptp_free_eos_event(&eos_event);
					break;
				}
			}
			gp_context_idle (context);
		} while (waiting_for_timeout (&back_off_wait, event_start, timeout));

		*eventtype = GP_EVENT_TIMEOUT;
		return GP_OK;
	}

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
		ptp_operation_issupported(params, PTP_OC_CANON_CheckEvent)
	) {
		while (1) {
			C_PTP_REP (ptp_check_event (params));
			if (ptp_get_one_event(params, &event)) {
				GP_LOG_D ("canon event: nparam=0x%X, C=0x%X, trans_id=0x%X, p1=0x%X, p2=0x%X, p3=0x%X", event.Nparam,event.Code,event.Transaction_ID, event.Param1, event.Param2, event.Param3);
				switch (event.Code) {
				case PTP_EC_CANON_RequestObjectTransfer: {
					PTPObjectInfo	oi;

					uint32_t newobject = event.Param1;
					GP_LOG_D ("PTP_EC_CANON_RequestObjectTransfer, object handle=0x%X.",newobject);
					/* FIXME: handle multiple images (as in BurstMode) */
					C_PTP (ptp_getobjectinfo (params, newobject, &oi));

					C_MEM (path = malloc (sizeof(CameraFilePath)));
					if (oi.ParentObject != 0) {
						ret = add_object_to_fs_and_path (camera, newobject, path, context);
						if (ret != GP_OK) {
							ptp_free_objectinfo (&oi);
							free (path);
							return ret;
						}
					} else {
						sprintf (path->folder,"/"STORAGE_FOLDER_PREFIX"%08lx",(unsigned long)oi.StorageID);
						sprintf (path->name, "capt%04d.jpg", params->capcnt++);
						add_objectid_and_upload (camera, path, context, newobject, &oi);
					}
					ptp_free_objectinfo (&oi);
					*eventdata = path;
					*eventtype = GP_EVENT_FILE_ADDED;
					return GP_OK;
				}
				case PTP_EC_CANON_ShutterButtonPressed0:
				/*case PTP_EC_CANON_ShutterButtonPressed1: This seems to be sent without a press on S3 IS, likely some other event reason */
				{
					C_MEM (path = calloc(1, sizeof(CameraFilePath)));
					ret = camera_canon_capture (camera, GP_CAPTURE_IMAGE, path, context);
					if (ret != GP_OK) {
						free (path);
						break;
					}
					*eventdata = path;
					*eventtype = GP_EVENT_FILE_ADDED;
					return GP_OK;
				}
				default:
					break;
				}
				goto handleregular;
			}
			if (time_since (event_start) >= timeout)
				break;
			gp_context_idle (context);
		}
		*eventtype = GP_EVENT_TIMEOUT;
		return GP_OK;
	}

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) &&
		ptp_operation_issupported(params, PTP_OC_NIKON_GetEvent)
	) {
		do {
			C_PTP_REP (ptp_check_event (params));
			while (ptp_get_one_event (params, &event)) {
				back_off_wait = 0;
				GP_LOG_D ("event.Code is %x / param %lx", event.Code, (unsigned long)event.Param1);
				switch (event.Code) {
				case PTP_EC_ObjectAdded: {
					PTPObject	*ob;
					uint16_t	ofc;

					if (!event.Param1 || (event.Param1 == 0xffff0001))
						goto downloadnow;

#if 0
					/* if we have the object already loaded, no need to add it here */
					/* but in dual mode capture at empty startup we can
					 * encounter that the second image is not loaded */
					if (PTP_RC_OK == ptp_find_object_in_cache(params, event.Param1, &ob))
						continue;
#endif
					ret = ptp_object_want (params, event.Param1, PTPOBJECT_OBJECTINFO_LOADED, &ob);
					if (ret != PTP_RC_OK)
						break;
					log_objectinfo(params, &ob->oi);

					C_MEM (path = calloc(1, sizeof(CameraFilePath)));

					ofc = ob->oi.ObjectFormat;

					if (ob->oi.StorageID == 0) {
						/* We would always get the same filename,
						 * which will confuse the frontends */
						if (strstr(ob->oi.Filename,".NEF"))
							sprintf (path->name, "capt%04d.nef", params->capcnt++);
						else
							sprintf (path->name, "capt%04d.jpg", params->capcnt++);
						free (ob->oi.Filename);
						C_MEM (ob->oi.Filename = strdup (path->name));
						strcpy (path->folder,"/");
						/* TODO: @msmeissn the following goto will leak the `path` memory and
						 * makes @axxel wonder what the above code is supposed to achieve.*/
						GP_LOG_D("FIXME: memory leaking code path entered\n");
						goto downloadnow;
					}

					CR (add_object_to_fs_and_path (camera, event.Param1, path, context));

					if (ofc == PTP_OFC_Association) { /* new folder! */
						*eventtype = GP_EVENT_FOLDER_ADDED;
						gp_filesystem_reset (camera->fs); /* FIXME: implement more lightweight folder add */
					} else {
						*eventtype = GP_EVENT_FILE_ADDED;
					}
					*eventdata = path;
					return GP_OK;
				}
				case PTP_EC_Nikon_ObjectAddedInSDRAM: {
					PTPObjectInfo	oi;
					uint32_t newobject;
downloadnow:
					newobject = event.Param1;
					if (!newobject) newobject = 0xffff0001;
					ret = ptp_getobjectinfo (params, newobject, &oi);
					if (ret != PTP_RC_OK)
						continue;
					log_objectinfo(params, &oi);
					C_MEM (path = calloc(1, sizeof(CameraFilePath)));
					strcpy (path->folder,"/");
					ret = gp_file_new(&file);
					if (ret!=GP_OK) return ret;
					if (oi.ObjectFormat != PTP_OFC_EXIF_JPEG) {
						GP_LOG_D ("raw? ofc is 0x%04x, name is %s", oi.ObjectFormat,oi.Filename);
						sprintf (path->name, "capt%04d.nef", params->capcnt++);
						gp_file_set_mime_type (file, "image/x-nikon-nef"); /* FIXME */
					} else {
						sprintf (path->name, "capt%04d.jpg", params->capcnt++);
						gp_file_set_mime_type (file, GP_MIME_JPEG);
					}
					gp_file_set_mtime (file, time(NULL));

					GP_LOG_D ("trying to get object size=0x%lx", (unsigned long)oi.ObjectSize);
					C_PTP_REP (ptp_getobject (params, oi.Handle, (unsigned char**)&ximage));
					ret = gp_file_set_data_and_size(file, (char*)ximage, oi.ObjectSize);
					if (ret != GP_OK) {
						ptp_free_objectinfo (&oi);
						gp_file_free (file);
						return ret;
					}
					ptp_free_objectinfo (&oi);
					ret = gp_filesystem_append(camera->fs, path->folder, path->name, context);
					if (ret != GP_OK) {
						gp_file_free (file);
						return ret;
					}
					ret = gp_filesystem_set_file_noop(camera->fs, path->folder, path->name, GP_FILE_TYPE_NORMAL, file, context);
					if (ret != GP_OK) {
						gp_file_free (file);
						return ret;
					}
					*eventtype = GP_EVENT_FILE_ADDED;
					*eventdata = path;
					/* We have now handed over the file, disclaim responsibility by unref. */
					gp_file_unref (file);
					return GP_OK;
				}
				case PTP_EC_Nikon_CaptureCompleteRecInSdram:
				case PTP_EC_CaptureComplete:
					if (params->inliveview) {
						GP_LOG_D ("Capture complete ... restarting liveview");
						ret = ptp_nikon_start_liveview (params);
					}
					*eventtype = GP_EVENT_CAPTURE_COMPLETE;
					*eventdata = NULL;
					return GP_OK;
				default:
					goto handleregular;
				}
			}
			gp_context_idle (context);
		} while (waiting_for_timeout (&back_off_wait, event_start, timeout));

		*eventtype = GP_EVENT_TIMEOUT;
		return GP_OK;
	}

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_SONY) &&
		ptp_operation_issupported(params, PTP_OC_SONY_SDIO_ControlDevice)
	) {
		PTPObjectInfo		oi;
		PTPDevicePropDesc	dpd;

		do {
			/* Check if the captured image counter was bumped before checking events to
			 * avoid the timeout ... */

			/* Check if there are pending images for download. If yes, synthesize a FILE ADDED event */
			C_PTP (ptp_sony_getalldevicepropdesc (params)); /* avoid caching */
			C_PTP (ptp_generic_getdevicepropdesc (params, PTP_DPC_SONY_ObjectInMemory, &dpd));
			GP_LOG_D ("DEBUG== 0xd215 after capture = %d", dpd.CurrentValue.u16);

			/* if prop 0xd215 is above 0x8000, the object in RAM is available at location 0xffffc001 */
			if (dpd.CurrentValue.u16 > 0x8000) {
				GP_LOG_D ("SONY ObjectInMemory count change seen, retrieving file");

				ret = ptp_getobjectinfo (params, 0xffffc001, &oi);
				if (ret != PTP_RC_OK)
					goto sonyout;
				log_objectinfo(params, &oi);
				C_MEM (path = calloc(1, sizeof(CameraFilePath)));
				strcpy (path->folder,"/");
				ret = gp_file_new(&file);
				if (ret != GP_OK) {
					ptp_free_devicepropdesc (&dpd);
					ptp_free_objectinfo (&oi);
					return ret;
				}
				if (oi.ObjectFormat != PTP_OFC_EXIF_JPEG) {
					GP_LOG_D ("raw? ofc is 0x%04x, name is %s", oi.ObjectFormat,oi.Filename);
					if (oi.Filename && strlen(oi.Filename) > 4) {
						sprintf (path->name, "capt_%s", oi.Filename);  // capt prefix is mandatory when deleting file
					} else {
						sprintf (path->name, "capt%04d.arw", params->capcnt++);
					}
					gp_file_set_mime_type (file, "image/x-sony-arw"); /* FIXME */
				} else {
					if (oi.Filename && strlen(oi.Filename) > 4) {
						sprintf (path->name, "capt_%s", oi.Filename);  // capt prefix is mandatory when deleting file
					} else {
						sprintf (path->name, "capt%04d.jpg", params->capcnt++);
					}
					gp_file_set_mime_type (file, GP_MIME_JPEG);
				}
				gp_file_set_mtime (file, time(NULL));

				GP_LOG_D ("trying to get object size=0x%lx", (unsigned long)oi.ObjectSize);
				C_PTP_REP (ptp_getobject (params, oi.Handle, (unsigned char**)&ximage));
				ret = gp_file_set_data_and_size(file, (char*)ximage, oi.ObjectSize);
				if (ret != GP_OK) {
					gp_file_free (file);
					ptp_free_devicepropdesc (&dpd);
					ptp_free_objectinfo (&oi);
					return ret;
				}
				ret = gp_filesystem_append(camera->fs, path->folder, path->name, context);
				if (ret != GP_OK) {
					gp_file_free (file);
					ptp_free_devicepropdesc (&dpd);
					ptp_free_objectinfo (&oi);
					return ret;
				}
				ret = gp_filesystem_set_file_noop(camera->fs, path->folder, path->name, GP_FILE_TYPE_NORMAL, file, context);
				if (ret != GP_OK) {
					gp_file_free (file);
					ptp_free_devicepropdesc (&dpd);
					ptp_free_objectinfo (&oi);
					return ret;
				}

				memset (&info, 0, sizeof (info));
				/* we also get the fs info for free, so just set it */
				info.file.fields = GP_FILE_INFO_TYPE |
						GP_FILE_INFO_WIDTH | GP_FILE_INFO_HEIGHT |
						GP_FILE_INFO_SIZE | GP_FILE_INFO_MTIME;
				strcpy_mime (info.file.type, params->deviceinfo.VendorExtensionID, oi.ObjectFormat);
				info.file.width		= oi.ImagePixWidth;
				info.file.height	= oi.ImagePixHeight;
				info.file.size		= oi.ObjectSize;
				info.file.mtime		= time(NULL);

				info.preview.fields = GP_FILE_INFO_TYPE |
						GP_FILE_INFO_WIDTH | GP_FILE_INFO_HEIGHT |
						GP_FILE_INFO_SIZE;
				strcpy_mime (info.preview.type, params->deviceinfo.VendorExtensionID, oi.ThumbFormat);
				info.preview.width	= oi.ThumbPixWidth;
				info.preview.height	= oi.ThumbPixHeight;
				info.preview.size	= oi.ThumbSize;
				GP_LOG_D ("setting fileinfo in fs");
				gp_filesystem_set_info_noop(camera->fs, path->folder, path->name, info, context);

				*eventtype = GP_EVENT_FILE_ADDED;
				*eventdata = path;
				/* We have now handed over the file, disclaim responsibility by unref. */
				gp_file_unref (file);

				/* Synthesize a capture complete event, if this was the last image. */
				if (dpd.CurrentValue.u16 == 0x8001) {
					event.Code = PTP_EC_CaptureComplete;
					event.Nparam = 0;
					ptp_add_event (params, &event);
				}
				ptp_free_devicepropdesc (&dpd);
				ptp_free_objectinfo (&oi);
				return GP_OK;
			}
sonyout:
			ptp_free_devicepropdesc (&dpd);
			/* If not, check for events and handle them */
			if (time_since(event_start) > timeout-100) {
				/* if there is less than 0.1 seconds, just check the
				 * queue. with libusb1 this can still make progress,
				 * as above bulk calls will check and queue new ptp events
				 * async */
				C_PTP_REP (ptp_check_event_queue(params));
			} else {
				C_PTP_REP (ptp_check_event(params));
			}
			if (ptp_get_one_event (params, &event))
				goto handleregular;
			gp_context_idle (context);
		} while (waiting_for_timeout (&back_off_wait, event_start, timeout));

		*eventtype = GP_EVENT_TIMEOUT;
		return GP_OK;
	}
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_FUJI) &&
		ptp_property_issupported(params, PTP_DPC_FUJI_CurrentState)
	) {
		PTPPropValue propval;

		/* reenable event wait mode */
		if (have_prop(camera, params->deviceinfo.VendorExtensionID, PTP_DPC_FUJI_PriorityMode)) {
			propval.u16 = 0x0001;
			LOG_ON_PTP_E (ptp_setdevicepropvalue (params, PTP_DPC_FUJI_PriorityMode, &propval, PTP_DTC_UINT16));
		}

		/* current strategy ... as the camera (currently) does not send us ObjectAdded events for some reason...
		 * we just synthesize them for the generic PTP event handler code */
		do {
			PTPObjectHandles	handles = {0};

			if (ptp_get_one_event (params, &event))
				goto handleregular;
			C_PTP (ptp_getobjecthandles (params, PTP_HANDLER_SPECIAL, 0x000000, 0x000000, &handles));
			for_each (uint32_t*, phandle, handles) {
				PTPObject	*ob;
				PTPObjectInfo	oi;

				if (params->inliveview == 1 && *phandle == 0x80000001) /* Ignore preview image object handle while liveview is active */
					continue;
				if (PTP_RC_OK == ptp_find_object_in_cache (params, *phandle, &ob)) /* already have it */
					continue;
				/* might be a just deleted entry , seen in https://github.com/gphoto/gphoto2/issues/456 */
				memset (&oi,0,sizeof(oi));
				if (PTP_RC_DeviceBusy == ptp_getobjectinfo (params, *phandle, &oi))
					continue;
				ptp_free_objectinfo (&oi);
				event.Code = PTP_EC_ObjectAdded;
				event.Param1 = *phandle;
				free_array (&handles);
				goto handleregular;
			}
			free_array (&handles);
			C_PTP_REP (ptp_check_event(params));
		} while (waiting_for_timeout (&back_off_wait, event_start, timeout));
		*eventtype = GP_EVENT_TIMEOUT;
		return GP_OK;
	}

	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_SONY) &&
		ptp_operation_issupported(params, PTP_OC_SONY_QX_GetAllDevicePropData)
	) {
		do {
			PTPObjectInfo		oi;

			C_PTP (ptp_sony_qx_getalldevicepropdesc (params)); /* avoid caching */

			/* FIXME: here the code for image addition */

			/* If not, check for events and handle them */
			if (time_since(event_start) > timeout-100) {
				/* if there is less than 0.1 seconds, just check the
				 * queue. with libusb1 this can still make progress,
				 * as above bulk calls will check and queue new ptp events
				 * async */
				C_PTP_REP (ptp_check_event_queue(params));
			} else {
				C_PTP_REP (ptp_check_event(params));
			}
			if (ptp_get_one_event (params, &event))
				goto handleregular;
			oi.ObjectFormat = 0;
			C_PTP (ptp_getobjectinfo (params, 0xffffc001, &oi));
			if (oi.ObjectFormat) {
				log_objectinfo(params, &oi);
				C_MEM (path = calloc(1, sizeof(CameraFilePath)));
				strcpy (path->folder,"/");
				ret = gp_file_new(&file);
				if (ret!=GP_OK)
					return ret;
				if (oi.ObjectFormat != PTP_OFC_EXIF_JPEG) {
					GP_LOG_D ("raw? ofc is 0x%04x, name is %s", oi.ObjectFormat,oi.Filename);
					sprintf (path->name, "capt%04d.arw", params->capcnt++);
					gp_file_set_mime_type (file, "image/x-sony-arw"); /* FIXME */
				} else {
					sprintf (path->name, "capt%04d.jpg", params->capcnt++);
					gp_file_set_mime_type (file, GP_MIME_JPEG);
				}
				gp_file_set_mtime (file, time(NULL));

				GP_LOG_D ("trying to get object size=0x%lx", (unsigned long)oi.ObjectSize);
				C_PTP_REP (ptp_getobject (params, oi.Handle, (unsigned char**)&ximage));
				ret = gp_file_set_data_and_size(file, (char*)ximage, oi.ObjectSize);
				if (ret != GP_OK) {
					ptp_free_objectinfo (&oi);
					gp_file_free (file);
					return ret;
				}
				ptp_free_objectinfo (&oi);
				ret = gp_filesystem_append(camera->fs, path->folder, path->name, context);
				if (ret != GP_OK) {
					gp_file_free (file);
					return ret;
				}
				ret = gp_filesystem_set_file_noop(camera->fs, path->folder, path->name, GP_FILE_TYPE_NORMAL, file, context);
				if (ret != GP_OK) {
					gp_file_free (file);
					return ret;
				}
				*eventtype = GP_EVENT_FILE_ADDED;
				*eventdata = path;
				/* We have now handed over the file, disclaim responsibility by unref. */
				gp_file_unref (file);
				return GP_OK;
			}
			gp_context_idle (context);
		} while (waiting_for_timeout (&back_off_wait, event_start, timeout));

		*eventtype = GP_EVENT_TIMEOUT;
		return GP_OK;
	}
	if 	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_GP_OLYMPUS_OMD)
	{
		uint32_t newobject = 0;
		do {
			C_PTP_REP (ptp_check_event (params));

			while (ptp_get_one_event(params, &event)) {
				GP_LOG_D ("received event Code %04x, Param 1 %08x", event.Code, event.Param1);
				switch (event.Code) {
				case PTP_EC_Olympus_ObjectAdded:
				case PTP_EC_Olympus_ObjectAdded_New:
				case PTP_EC_ObjectAdded:
					newobject = event.Param1;
					goto downloadomdfile;
				case PTP_EC_Olympus_DevicePropChanged:
				case PTP_EC_Olympus_DevicePropChanged_New: {
					char			*name, *content;
					PTPDevicePropDesc	dpd;

					*eventtype = GP_EVENT_UNKNOWN;
					/* cached devprop should have been flushed I think... */
					C_PTP_REP (ptp_generic_getdevicepropdesc (params, event.Param1&0xffff, &dpd));

					ret = camera_lookup_by_property(camera, &dpd, &name, &content, context);
					if (ret == GP_OK) {
						*eventdata = aprintf("PTP Property %04x changed, \"%s\" to \"%s\"", event.Param1 & 0xffff, name, content?content:"");
						free (name);
						free (content);
					} else {
						*eventdata = aprintf("PTP Property %04x changed", event.Param1 & 0xffff);
					}
					ptp_free_devicepropdesc (&dpd);
					return GP_OK;
				}
				default:
					*eventtype = GP_EVENT_UNKNOWN;
					*eventdata = aprintf("PTP Event %04x, Param1 %08x", event.Code, event.Param1);
					return GP_OK;
				}
			}
		}  while (waiting_for_timeout (&back_off_wait, event_start, timeout));

downloadomdfile:
		if (newobject != 0) {
			C_MEM (path = calloc(1, sizeof(CameraFilePath)));
			CR (add_object_to_fs_and_path (camera, newobject, path, context));

			*eventtype = GP_EVENT_FILE_ADDED;
			*eventdata = path;
			return GP_OK;
		}
		*eventtype = GP_EVENT_TIMEOUT;
		return GP_OK;
	}

	/* Wait for the whole timeout period */
	CR (gp_port_get_timeout (camera->port, &oldtimeout));
	CR (gp_port_set_timeout (camera->port, timeout));
	C_PTP_REP (ptp_wait_event(params));
	CR (gp_port_set_timeout (camera->port, oldtimeout));

	/* FIXME: Might be another error, but usually is a timeout */
	if (ptp_get_one_event (params, &event)) {
		goto handleregular;
	}

	*eventtype = GP_EVENT_TIMEOUT;
	return GP_OK;

handleregular:
	if (params->deviceinfo.VendorExtensionID == PTP_VENDOR_PANASONIC) {
		switch (event.Code) {
		case PTP_EC_PANASONIC_ObjectAdded:
			GP_LOG_D ("PANASONIC_ObjectAdded -> PTP_EC_ObjectAdded");
			event.Code = PTP_EC_ObjectAdded;
			break;
		}
	}
	if (params->deviceinfo.VendorExtensionID == PTP_VENDOR_SONY) {
		switch (event.Code) {
		/* We are handling this in the above Sony case. events might
		 * come to early (or too late, as we handled it above)
		 * and retrieving the image will crash the camera. */
		case PTP_EC_Sony_ObjectAdded: {
#if 0
			PTPObjectInfo	oi;

			C_MEM (path = calloc(1, sizeof(CameraFilePath)));
			C_PTP (ptp_getobjectinfo (params, event.Param1, &oi));

			sprintf (path->folder,"/");
			if (oi.ObjectFormat == PTP_OFC_SONY_RAW)
				sprintf (path->name, "capt%04d.arw", params->capcnt++);
			else
				sprintf (path->name, "capt%04d.jpg", params->capcnt++);

			CR (add_objectid_and_upload (camera, path, context, event.Param1, &oi));

			ptp_free_objectinfo (&oi);
			*eventtype = GP_EVENT_FILE_ADDED;
			*eventdata = path;
			return GP_OK;
#endif
			break;
		}
		case PTP_EC_Sony_DevicePropChanged: /* same as DevicePropChanged, just go there */
			event.Code = PTP_EC_DevicePropChanged;
			break;
		}
		/*fallthrough*/
	}
	switch (event.Code) {
	case PTP_EC_CaptureComplete:
		*eventtype = GP_EVENT_CAPTURE_COMPLETE;
		*eventdata = NULL;
		break;
	case PTP_EC_ObjectAdded: {
		PTPObject	*ob;

		C_MEM (path = calloc(1, sizeof(CameraFilePath)));

		CR (add_object_to_fs_and_path (camera, event.Param1, path, context));

		C_PTP (ptp_find_object_in_cache (params, event.Param1, &ob));

		/* Duplicate suppression (#142): if the synchronous capture path
		 * already downloaded and announced this handle, do not emit a
		 * second FILE_ADDED. pgphoto SIGSEGVs on the duplicate (2/2
		 * observed); the producer must not hand it out twice. Report
		 * TIMEOUT (nothing new) and let the caller poll again. */
		if (ob->flags & PTPOBJECT_ANNOUNCED) {
			GP_LOG_D ("ObjectAdded 0x%08x already announced by the "
				  "capture path; suppressing duplicate "
				  "FILE_ADDED (issue #142)", event.Param1);
			free (path);
			*eventtype = GP_EVENT_TIMEOUT;
			*eventdata = NULL;
			break;
		}
		ob->flags |= PTPOBJECT_ANNOUNCED;

		if (ob->oi.ObjectFormat == PTP_OFC_Association) { /* new folder! */
			*eventtype = GP_EVENT_FOLDER_ADDED;
			*eventdata = path;
			gp_filesystem_reset (camera->fs); /* FIXME: implement more lightweight folder add */
		} else {
			*eventtype = GP_EVENT_FILE_ADDED;
			*eventdata = path;
		}
		break;
	}
	case PTP_EC_DeviceInfoChanged: {
		PTPDeviceInfo refreshed;
		uint16_t refresh_ret;

		*eventtype = GP_EVENT_UNKNOWN;
		*eventdata = aprintf("PTP Deviceinfo changed");
		/* Read into a temporary and replace atomically, matching the
		 * post-vendor-enable refresh in camera_init. Writing straight into
		 * params->deviceinfo leaked the old arrays (ptp_unpack_DI memsets
		 * the struct) and, on a failed or partial re-read, left the cache
		 * zeroed -- after which ptp_operation_issupported() denied
		 * operations the body advertises (issue #170: DeleteObject missing
		 * from the cache at delete time). On failure keep the last good
		 * DeviceInfo rather than destroying it. */
		memset (&refreshed, 0, sizeof (refreshed));
		refresh_ret = ptp_getdeviceinfo (params, &refreshed);
		if (refresh_ret == PTP_RC_OK) {
			ptp_free_deviceinfo (&params->deviceinfo);
			params->deviceinfo = refreshed;
			CR (fixup_cached_deviceinfo (camera, &params->deviceinfo));
		} else {
			ptp_free_deviceinfo (&refreshed);
			GP_LOG_E ("DeviceInfoChanged re-read failed with 0x%04x; "
				  "keeping the previous cached DeviceInfo", refresh_ret);
		}
		print_debug_deviceinfo(params, &params->deviceinfo);
		break;
	}
	case PTP_EC_DevicePropChanged: {
		char			*name, *content;
		PTPDevicePropDesc	dpd;

		*eventtype = GP_EVENT_UNKNOWN;
		/* cached devprop should have been flushed I think... */
		ret = ptp_generic_getdevicepropdesc (params, event.Param1, &dpd);

		/* Nikon Z6 II reports a prop changed event 501c, but getdevicepropdesc fails with devicepropnot supported
		 * (reported via email)
		 */
		if (ret == PTP_RC_DevicePropNotSupported) {
			*eventdata = aprintf("PTP Property %08x changed", event.Param1);
			break;
		}
		if (ret != PTP_RC_OK)
			C_PTP_REP (ret);

		ret = camera_lookup_by_property(camera, &dpd, &name, &content, context);
		if (ret == GP_OK) {
			*eventdata = aprintf("PTP Property %08x changed, \"%s\" to \"%s\"", event.Param1, name, content?content:"");
			free (name);
			free (content);
		} else {
			*eventdata = aprintf("PTP Property %08x changed", event.Param1);
		}
		ptp_free_devicepropdesc (&dpd);
		break;
	}
	case PTP_EC_ObjectInfoChanged: {
		PTPObject	*ob;
		uint32_t	oldstorage, oldparent;
		char		*oldfn;

		C_PTP (ptp_find_object_in_cache (params, event.Param1, &ob));
		/* objectinfo might not even be loaded yet, but this could be 0 / NULL ... but the compare will trigger */
		oldparent = ob->oi.ParentObject;
		oldstorage = ob->oi.StorageID;
		C_MEM (oldfn = strdup(ob->oi.Filename?ob->oi.Filename:"<null>"));

		ob->flags &= ~PTPOBJECT_OBJECTINFO_LOADED;


		C_MEM (path = calloc(1, sizeof(CameraFilePath)));

		CR (add_object_to_fs_and_path (camera, event.Param1, path, context));

		C_PTP (ptp_find_object_in_cache (params, event.Param1, &ob));

		/* did the location or name of the file changed in the filesystem? Then we can only reset the fs and refetch the layout */
		if (	(oldparent != ob->oi.ParentObject) &&
			(oldstorage != ob->oi.StorageID) &&
			(strcmp(oldfn,ob->oi.Filename) != 0)
		)
			gp_filesystem_reset (camera->fs);
		free (oldfn);

		if (ob->oi.ObjectFormat == PTP_OFC_Association) { /* new folder? would be weird here? */
			*eventtype = GP_EVENT_FOLDER_ADDED;
		} else {
			*eventtype = GP_EVENT_FILE_CHANGED;
			gp_filesystem_set_info_dirty (camera->fs, path->folder, path->name, context);
		}
		*eventdata = path;
		break;
	}
	case PTP_EC_ObjectRemoved:
		ptp_remove_object_from_cache(params, event.Param1);
		gp_filesystem_reset (camera->fs);
		*eventtype = GP_EVENT_UNKNOWN;
		*eventdata = aprintf("PTP ObjectRemoved, Param1 %08x", event.Param1);
		break;
	case PTP_EC_StoreAdded:
		gp_filesystem_reset (camera->fs);
		*eventtype = GP_EVENT_UNKNOWN;
		*eventdata = aprintf("PTP StoreAdded, Param1 %08x", event.Param1);
		break;
	case PTP_EC_StoreRemoved:
		gp_filesystem_reset (camera->fs);
		*eventtype = GP_EVENT_UNKNOWN;
		*eventdata = aprintf("PTP StoreRemoved, Param1 %08x", event.Param1);
		break;
	default:
		*eventtype = GP_EVENT_UNKNOWN;
		*eventdata = aprintf("PTP Event %04x, Param1 %08x", event.Code, event.Param1);
		break;
	}
	return GP_OK;
}

static int ptp_max(int a, int b) {
	if (a > b) return a;
	return b;
}

static int
snprintf_ptp_property (char *txt, int spaceleft, PTPPropValue *data, uint16_t dt)
{
	if (dt == PTP_DTC_STR)
		return snprintf (txt, spaceleft, "'%s'", data->str);
	if (dt & PTP_DTC_ARRAY_MASK) {
		unsigned int i;
		const char *origtxt = txt;
#define SPACE_LEFT ptp_max(0, (origtxt + spaceleft - txt))

		txt += snprintf (txt, SPACE_LEFT, "a[%d] ", data->a.count);
		unsigned int n_to_print = data->a.count;
		if (n_to_print > 64)
			n_to_print = 64;
		for ( i=0; i<n_to_print; i++) {
			txt += snprintf_ptp_property (txt, SPACE_LEFT, &data->a.v[i], dt & ~PTP_DTC_ARRAY_MASK);
			if (i!=n_to_print-1)
				txt += snprintf (txt, SPACE_LEFT, ",");
		}
		if (n_to_print < data->a.count)
			txt += snprintf (txt, SPACE_LEFT, ", ...");
		return txt - origtxt;
#undef SPACE_LEFT
	} else {
		switch (dt) {
		case PTP_DTC_UNDEF:  return snprintf (txt, spaceleft, "Undefined");
		case PTP_DTC_INT8:   return snprintf (txt, spaceleft, "%d", data->i8);
		case PTP_DTC_UINT8:  return snprintf (txt, spaceleft, "%u", data->u8);
		case PTP_DTC_INT16:  return snprintf (txt, spaceleft, "%d", data->i16);
		case PTP_DTC_UINT16: return snprintf (txt, spaceleft, "%u", data->u16);
		case PTP_DTC_INT32:  return snprintf (txt, spaceleft, "%d", data->i32);
		case PTP_DTC_UINT32: return snprintf (txt, spaceleft, "%u", data->u32);
		case PTP_DTC_INT64:  return snprintf (txt, spaceleft, "%lu", data->u64);
		case PTP_DTC_UINT64: return snprintf (txt, spaceleft, "%ld", data->i64);
	/*
		PTP_DTC_INT128
		PTP_DTC_UINT128
	*/
		default:             return snprintf (txt, spaceleft, "Unknown %x", dt);
		}
	}
	return 0;
}

#if 0 /* leave out ... is confusing -P downloads */
#pragma pack(1)
struct canon_theme_entry {
	uint16_t	unknown1;
	uint32_t	offset;
	uint32_t	length;
	uint8_t		name[8];
	char		unknown2[8];
};

static int
canon_theme_get (CameraFilesystem *fs, const char *folder, const char *filename,
		 CameraFileType type, CameraFile *file, void *data,
		 GPContext *context)
{
	Camera		*camera = (Camera*)data;
	PTPParams	*params = &camera->pl->params;
	unsigned char	*xdata;
	unsigned int	size;
	int i;
	struct canon_theme_entry	*ent;

	SET_CONTEXT(camera, context);

	C_PTP_REP (ptp_canon_get_customize_data (params, 1, &xdata, &size));

	C_PARAMS (size >= 42+sizeof(struct canon_theme_entry)*5);

	ent = (struct canon_theme_entry*)(xdata+42);
	for (i=0;i<5;i++) {
		fprintf(stderr,"entry %d: unknown1 = %x\n", i, ent[i].unknown1);
		fprintf(stderr,"entry %d: off = %d\n", i, ent[i].offset);
		fprintf(stderr,"entry %d: len = %d\n", i, ent[i].length);
		fprintf(stderr,"entry %d: name = %s\n", i, ent[i].name);
	}
	CR (gp_file_set_data_and_size (file, (char*)xdata, size));
	return (GP_OK);
}

static int
canon_theme_put (CameraFilesystem *fs, const char *folder, CameraFile *file,
		void *data, GPContext *context)
{
	/* not yet */
	return (GP_OK);
}
#endif

static int
nikon_curve_get (CameraFilesystem *fs, const char *folder, const char *filename,
		 CameraFileType type, CameraFile *file, void *data,
		 GPContext *context)
{
	Camera		*camera = (Camera*)data;
	PTPParams	*params = &camera->pl->params;
	unsigned char	*xdata;
	unsigned int	size;
	int		n;
	PTPNIKONCurveData	*tonecurve;
	char		*ntcfile;
	char		*charptr;
	double		*doubleptr;
	SET_CONTEXT(camera, context);

	C_PTP_REP (ptp_nikon_curve_download (params, &xdata, &size));

	tonecurve = (PTPNIKONCurveData *) xdata;
	C_MEM (ntcfile = malloc(2000));
	memcpy(ntcfile,"\x9d\xdc\x7d\x00\x65\xd4\x11\xd1\x91\x94\x44\x45\x53\x54\x00\x00\xff\x05\xbb\x02\x00\x00\x01\x04\x00\x00\x00\x00\x00\x00\x00\x00\x00\x9d\xdc\x7d\x03\x65\xd4\x11\xd1\x91\x94\x44\x45\x53\x54\x00\x00\x00\x00\x00\x00\xff\x03\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xff\x00\x00\x00\xff\x00\x00\x00\xff\x00\x00\x00", 92);
	doubleptr=(double *) &ntcfile[92];
	*doubleptr++ = (double) tonecurve->XAxisStartPoint/255;
	*doubleptr++ = (double) tonecurve->XAxisEndPoint/255;
	*doubleptr++ = (double) tonecurve->MidPointIntegerPart
			+ tonecurve->MidPointDecimalPart/100;
	*doubleptr++ = (double) tonecurve->YAxisStartPoint/255;
	*doubleptr++ = (double) tonecurve->YAxisEndPoint/255;
	charptr=(char*) doubleptr;
	*charptr++ = (char) tonecurve->NCoordinates;
	memcpy(charptr, "\x00\x00\x00", 3);
	charptr +=3;
	doubleptr = (double *) charptr;
	for(n=0;n<tonecurve->NCoordinates;n++) {
		*doubleptr = (double) tonecurve->CurveCoordinates[n].X/255;
		doubleptr = &doubleptr[1];
		*doubleptr = (double) tonecurve->CurveCoordinates[n].Y/255;
		doubleptr = &doubleptr[1];
	}
	*doubleptr++ = (double) 0;
	charptr = (char*) doubleptr;
	memcpy(charptr,"\x9d\xdc\x7d\x03\x65\xd4\x11\xd1\x91\x94\x44\x45\x53\x54\x00\x00\x01\x00\x00\x00\xff\x03\x00\xff\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xff\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xf0\x3f\x02\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\x00\x00\x9d\xdc\x7d\x03\x65\xd4\x11\xd1\x91\x94\x44\x45\x53\x54\x00\x00\x02\x00\x00\x00\xff\x03\x00\x00\x00\x00\x00\xff\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xff\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xf0\x3f\x02\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\x00\x00\x9d\xdc\x7d\x03\x65\xd4\x11\xd1\x91\x94\x44\x45\x53\x54\x00\x00\x03\x00\x00\x00\xff\x03\x00\x00\x00\x00\x00\x00\x00\x00\x00\xff\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xff\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xf0\x3f\x02\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\xf0\x3f\x00\x00\x00\x00\x00\x00\x00\x00",429);
	charptr += 429;
	CR (gp_file_set_data_and_size (file, ntcfile, (long)charptr - (long)ntcfile));
	/* do not free ntcfile, it is managed by filesys now */
	free (xdata);
	return (GP_OK);
}

static int
nikon_curve_put (CameraFilesystem *fs, const char *folder, CameraFile *file,
		void *data, GPContext *context)
{
	/* not yet */
	return (GP_OK);
}

static int
camera_summary (Camera* camera, CameraText* summary, GPContext *context)
{
	unsigned int i, j;
	uint16_t ret;
	char *txt, *txt_marker;
	PTPParams *params = &(camera->pl->params);
	PTPDeviceInfo pdi;

	SET_CONTEXT(camera, context);

	txt = summary->text;

#define SPACE_LEFT ptp_max(0, summary->text + sizeof (summary->text) - txt)
#define APPEND_TXT( ... ) txt += snprintf (txt, SPACE_LEFT, __VA_ARGS__)

	APPEND_TXT (_("Manufacturer: %s\n"),params->deviceinfo.Manufacturer);
	APPEND_TXT (_("Model: %s\n"),params->deviceinfo.Model);
	APPEND_TXT (_("  Version: %s\n"),params->deviceinfo.DeviceVersion);
	if (params->deviceinfo.SerialNumber)
		APPEND_TXT (_("  Serial Number: %s\n"),params->deviceinfo.SerialNumber);
	if (params->deviceinfo.VendorExtensionID) {
		APPEND_TXT (_("Vendor Extension ID: 0x%x (%d.%d)\n"),
			params->deviceinfo.VendorExtensionID,
			params->deviceinfo.VendorExtensionVersion/100,
			params->deviceinfo.VendorExtensionVersion%100
		);
		if (params->deviceinfo.VendorExtensionDesc)
			APPEND_TXT (_("Vendor Extension Description: %s\n"),params->deviceinfo.VendorExtensionDesc);
	}
	if (params->deviceinfo.StandardVersion != 100)
		APPEND_TXT (_("PTP Standard Version: %d.%d\n"),
			params->deviceinfo.StandardVersion/100,
			params->deviceinfo.StandardVersion%100
		);
	if (params->deviceinfo.FunctionalMode)
		APPEND_TXT (_("Functional Mode: 0x%04x\n"),params->deviceinfo.FunctionalMode);

/* Dump Formats */
	APPEND_TXT (_("\nCapture Formats: "));

	for (i=0;i<params->deviceinfo.CaptureFormats_len;i++) {
		txt += ptp_render_ofc (params, params->deviceinfo.CaptureFormats[i], SPACE_LEFT, txt);
		if (i<params->deviceinfo.CaptureFormats_len-1)
			APPEND_TXT (" ");
	}
	APPEND_TXT ("\n");

	APPEND_TXT (_("Display Formats: "));
	for (i=0;i<params->deviceinfo.ImageFormats_len;i++) {
		txt += ptp_render_ofc (params, params->deviceinfo.ImageFormats[i], SPACE_LEFT, txt);
		if (i<params->deviceinfo.ImageFormats_len-1)
			APPEND_TXT (", ");
	}
	APPEND_TXT ("\n");

	/* PTP 1.1 streams */
	if (	ptp_operation_issupported(params,PTP_OC_GetStreamInfo) &&
		ptp_property_issupported(params, PTP_DPC_SupportedStreams)
	)  {
		PTPPropValue propval;

		ret = ptp_getdevicepropvalue (params, PTP_DPC_SupportedStreams, &propval, PTP_DTC_UINT32);
		if (ret == PTP_RC_OK) {
			APPEND_TXT (_("\nStreams:"));
			APPEND_TXT ("%08x", propval.u32);
			APPEND_TXT ("\n");
			for (i=0;i<31;i++) {
				PTPStreamInfo streaminfo;

				if ((1<<i) & propval.u32) {
					APPEND_TXT ("\t");
					switch (i) {
					case 0:  APPEND_TXT (_("Video")); break;
					case 1:  APPEND_TXT (_("Audio")); break;
					default: APPEND_TXT ("%d", i);    break;
					}
					ret = ptp_getstreaminfo (params, i, &streaminfo);
					if (ret == PTP_RC_OK) {
						APPEND_TXT( ": dss: %lud, timeres: %lud, fhsize: %d, fmxsize: %d, phsize: %d, pmsize: %d, palign: %d\n",
							streaminfo.DatasetSize,
							streaminfo.TimeResolution,
							streaminfo.FrameHeaderSize,
							streaminfo.FrameMaxSize,
							streaminfo.PacketHeaderSize,
							streaminfo.PacketMaxSize,
							streaminfo.PacketAlignment
						);
					} else APPEND_TXT (": error 0x%04x on getstreaminfo\n", ret);
				}
			}
		}
	}

	if (is_mtp_capable (camera) &&
	    ptp_operation_issupported(params,PTP_OC_MTP_GetObjectPropsSupported)
	) {
		APPEND_TXT (_("Supported MTP Object Properties:\n"));
		for (i=0;i<params->deviceinfo.ImageFormats_len;i++) {
			uint16_t *props = NULL;
			uint32_t propcnt = 0;

			APPEND_TXT ("\t");
			txt += ptp_render_ofc (params, params->deviceinfo.ImageFormats[i], SPACE_LEFT, txt);
			APPEND_TXT ("/%04x:", params->deviceinfo.ImageFormats[i]);

			ret = ptp_mtp_getobjectpropssupported (params, params->deviceinfo.ImageFormats[i], &propcnt, &props);
			if (ret != PTP_RC_OK) {
				APPEND_TXT (_(" PTP error %04x on query"), ret);
			} else {
				for (j=0;j<propcnt;j++) {
					APPEND_TXT (" %04x/",props[j]);
					txt += ptp_render_mtp_propname(props[j],SPACE_LEFT,txt);
				}
				free(props);
			}
			APPEND_TXT ("\n");
		}
	}

/* Dump out dynamic capabilities */
	APPEND_TXT (_("\nDevice Capabilities:\n"));

	/* First line for file operations */
		APPEND_TXT (_("\tFile Download, "));
		if (ptp_operation_issupported(params,PTP_OC_DeleteObject))
			APPEND_TXT (_("File Deletion, "));
		else
			APPEND_TXT (_("No File Deletion, "));

		if (ptp_operation_issupported(params,PTP_OC_SendObject))
			APPEND_TXT (_("File Upload\n"));
		else
			APPEND_TXT (_("No File Upload\n"));

	/* Second line for capture */
		if (ptp_operation_issupported(params,PTP_OC_InitiateCapture))
			APPEND_TXT (_("\tGeneric Image Capture, "));
		else
			APPEND_TXT (_("\tNo Image Capture, "));
		if (ptp_operation_issupported(params,PTP_OC_InitiateOpenCapture))
			APPEND_TXT (_("Open Capture, "));
		else
			APPEND_TXT (_("No Open Capture, "));

		txt_marker = txt;
		switch (params->deviceinfo.VendorExtensionID) {
		case PTP_VENDOR_CANON:
			if (ptp_operation_issupported(params, PTP_OC_CANON_ViewfinderOn))
				APPEND_TXT (_("Canon Capture, "));
			if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteRelease))
				APPEND_TXT (_("Canon EOS Capture, "));
			if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn))
				APPEND_TXT (_("Canon EOS Capture 2, "));
			break;
		case PTP_VENDOR_NIKON:
			if (ptp_operation_issupported(params, PTP_OC_NIKON_InitiateCaptureRecInSdram))
				APPEND_TXT (_("Nikon Capture 1, "));
			if (ptp_operation_issupported(params, PTP_OC_NIKON_AfCaptureSDRAM))
				APPEND_TXT (_("Nikon Capture 2, "));
			if (ptp_operation_issupported(params, PTP_OC_NIKON_InitiateCaptureRecInMedia))
				APPEND_TXT (_("Nikon Capture 3, "));
			break;
		case PTP_VENDOR_SONY:
			if (ptp_operation_issupported(params, PTP_OC_SONY_SDIO_ControlDevice))
				APPEND_TXT (_("Sony Capture, "));
			break;
		default:
			/* does not belong to good vendor ... needs another detection */
			if (params->device_flags & DEVICE_FLAG_OLYMPUS_XML_WRAPPED)
				APPEND_TXT (_("Olympus E XML Capture, "));
			break;
		}
		if (txt_marker == txt)
			APPEND_TXT (_("No vendor specific capture\n"));
		else
		{
			/* replace the trailing ", " with a "\n" */
			txt -= 2;
			APPEND_TXT ("\n");
		}

	/* Third line for Wifi support, but just leave it out if not there. */
		if ((params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) &&
		     ptp_operation_issupported(params, PTP_OC_NIKON_GetProfileAllData))
			APPEND_TXT (_("\tNikon Wifi support\n"));

		if ((params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
		     ptp_operation_issupported(params, PTP_OC_CANON_GetMACAddress))
			APPEND_TXT (_("\tCanon Wifi support\n"));

/* Dump storage information */

	if (ptp_operation_issupported(params,PTP_OC_GetStorageIDs) &&
	    ptp_operation_issupported(params,PTP_OC_GetStorageInfo)
	) {
		APPEND_TXT (_("\nStorage Devices Summary:\n"));

		for_each (uint32_t*, psid, params->storageids) {
			char tmpname[20], *s;
			PTPStorageInfo storageinfo;

			APPEND_TXT ("store_%08x:\n",(unsigned int)*psid);

			C_PTP_REP (ptp_getstorageinfo(params, *psid, &storageinfo));
			APPEND_TXT (_("\tStorageDescription: %s\n"),
				storageinfo.StorageDescription?storageinfo.StorageDescription:_("None")
			);
			APPEND_TXT (_("\tVolumeLabel: %s\n"),
				storageinfo.VolumeLabel?storageinfo.VolumeLabel:_("None")
			);

			switch (storageinfo.StorageType) {
			case PTP_ST_Undefined: s = _("Undefined"); break;
			case PTP_ST_FixedROM: s = _("Builtin ROM"); break;
			case PTP_ST_RemovableROM: s = _("Removable ROM"); break;
			case PTP_ST_FixedRAM: s = _("Builtin RAM"); break;
			case PTP_ST_RemovableRAM: s = _("Removable RAM (memory card)"); break;
			default:
				snprintf(tmpname, sizeof(tmpname), _("Unknown: 0x%04x\n"), storageinfo.StorageType);
				s = tmpname;
				break;
			}
			APPEND_TXT (_("\tStorage Type: %s\n"), s);

			switch (storageinfo.FilesystemType) {
			case PTP_FST_Undefined: s = _("Undefined"); break;
			case PTP_FST_GenericFlat: s = _("Generic Flat"); break;
			case PTP_FST_GenericHierarchical: s = _("Generic Hierarchical"); break;
			case PTP_FST_DCF: s = _("Digital Camera Layout (DCIM)"); break;
			default:
				snprintf(tmpname, sizeof(tmpname), _("Unknown: 0x%04x\n"), storageinfo.FilesystemType);
				s = tmpname;
				break;
			}
			APPEND_TXT (_("\tFilesystemtype: %s\n"), s);

			switch (storageinfo.AccessCapability) {
			case PTP_AC_ReadWrite: s = _("Read-Write"); break;
			case PTP_AC_ReadOnly: s = _("Read-Only"); break;
			case PTP_AC_ReadOnly_with_Object_Deletion: s = _("Read Only with Object deletion"); break;
			default:
				snprintf(tmpname, sizeof(tmpname), _("Unknown: 0x%04x\n"), storageinfo.AccessCapability);
				s = tmpname;
				break;
			}
			APPEND_TXT (_("\tAccess Capability: %s\n"), s);
			APPEND_TXT (_("\tMaximum Capability: %llu (%lu MB)\n"),
				(unsigned long long)storageinfo.MaxCapability,
				(unsigned long)(storageinfo.MaxCapability/1024/1024)
			);
			APPEND_TXT (_("\tFree Space (Bytes): %llu (%lu MB)\n"),
				(unsigned long long)storageinfo.FreeSpaceInBytes,
				(unsigned long)(storageinfo.FreeSpaceInBytes/1024/1024)
			);
			APPEND_TXT (_("\tFree Space (Images): %d\n"), (unsigned int)storageinfo.FreeSpaceInImages);
			free (storageinfo.StorageDescription);
			free (storageinfo.VolumeLabel);
		}
	}

	APPEND_TXT (_("\nDevice Property Summary:\n"));
	/* The information is cached. However, the canon firmware changes
	 * the available properties in capture mode.
	 */
	C_PTP_REP (ptp_getdeviceinfo (params, &pdi));
	CR (fixup_cached_deviceinfo (camera, &pdi));
	for (i=0;i<pdi.DeviceProps_len;i++) {
		PTPDevicePropDesc dpd;
		unsigned int dpc = pdi.DeviceProps[i];
		const char *propname = ptp_get_property_description (params, dpc);

		/* drop the "EOS_" prefix */
		if (propname && strncmp(propname, "EOS_", 4) == 0)
			propname += 4;

		/* string registered for i18n in ptp.c. */
		APPEND_TXT ("%-25s (%04x", propname ? _(propname) : N_("[Unknown Property]"), dpc);

		/* Do not read the 0xd201 property (found on Creative Zen series).
		 * It seems to cause hangs.
		 */
		if (params->deviceinfo.VendorExtensionID==PTP_VENDOR_MICROSOFT) {
			if (dpc == 0xd201) {
				APPEND_TXT ("): %s", _("not read out\n"));
				continue;
			}
		}

		memset (&dpd, 0, sizeof (dpd));
		ret = ptp_generic_getdevicepropdesc (params, dpc, &dpd);
		if (ret == PTP_RC_OK) {
			APPEND_TXT (" %s %s): ", dpd.GetSet ? "rw" : "ro", ptp_data_type_name(params, dpd.DataType));
			switch (dpd.FormFlag) {
			case PTP_DPFF_None:	break;
			case PTP_DPFF_Range: {
				APPEND_TXT ("Range [");
				txt += snprintf_ptp_property (txt, SPACE_LEFT, &dpd.FORM.Range.MinValue, dpd.DataType);
				APPEND_TXT (" - ");
				txt += snprintf_ptp_property (txt, SPACE_LEFT, &dpd.FORM.Range.MaxValue, dpd.DataType);
				APPEND_TXT (", step ");
				txt += snprintf_ptp_property (txt, SPACE_LEFT, &dpd.FORM.Range.StepSize, dpd.DataType);
				APPEND_TXT ("] value: ");
				break;
			}
			case PTP_DPFF_Enumeration:
				APPEND_TXT ("Enumeration [");
				if ((dpd.DataType & PTP_DTC_ARRAY_MASK) == PTP_DTC_ARRAY_MASK)
					APPEND_TXT ("\n\t");
				for (j = 0; j<dpd.FORM.Enum.NumberOfValues; j++) {
					txt += snprintf_ptp_property (txt, SPACE_LEFT, dpd.FORM.Enum.SupportedValue+j, dpd.DataType);
					if (j+1 != dpd.FORM.Enum.NumberOfValues) {
						APPEND_TXT (",");
						if ((dpd.DataType & PTP_DTC_ARRAY_MASK) == PTP_DTC_ARRAY_MASK)
							APPEND_TXT ("\n\t");
					}
				}
				if ((dpd.DataType & PTP_DTC_ARRAY_MASK) == PTP_DTC_ARRAY_MASK)
					APPEND_TXT ("\n\t");
				APPEND_TXT ("] value: ");
				break;
			}
			txt_marker = txt;
			txt += ptp_render_property_value(params, dpc, &dpd, SPACE_LEFT, txt);
			if (txt != txt_marker) {
				APPEND_TXT (" (");
				txt += snprintf_ptp_property (txt, SPACE_LEFT, &dpd.CurrentValue, dpd.DataType);
				APPEND_TXT (")");
			} else {
				txt += snprintf_ptp_property (txt, SPACE_LEFT, &dpd.CurrentValue, dpd.DataType);
			}
		} else {
			APPEND_TXT (" -- ---): ");
			APPEND_TXT (_("PTP error %04x on query"), ret);
		}
		APPEND_TXT ("\n");
		ptp_free_devicepropdesc (&dpd);
	}
	ptp_free_deviceinfo (&pdi);
	return (GP_OK);
#undef SPACE_LEFT
#undef APPEND_TXT
}

static uint32_t
find_child (PTPParams *params, const char *path, uint32_t storage, uint32_t handle, PTPObject **retob)
{
	uint16_t ret;
	uint32_t found_child;

	const char *slash = strchr (path, '/');
	size_t filename_len = slash ? (size_t)(slash - path) : strlen(path);

	PTPObjectHandles handles = {0};
	ret = ptp_list_folder (params, storage, handle, &handles);
	if (ret != PTP_RC_OK)
		return PTP_HANDLER_SPECIAL;

	for_each (uint32_t*, poid, handles) {
		PTPObject *ob;
		if (PTP_RC_OK != ptp_object_want (params, *poid, PTPOBJECT_PARENTOBJECT_LOADED, &ob)) // refresh
			continue; /* object might have been deleted but ObjectRemoved event not handled, yet */
		if (ob->oi.ParentObject != handle)
			continue;

		if (PTP_RC_OK != ptp_object_want (params, *poid, PTPOBJECT_OBJECTINFO_LOADED, &ob)) // refresh
			continue; /* object might have been deleted but ObjectRemoved event not handled, yet */
		if (!strncmp (ob->oi.Filename, path, filename_len)) {
			if (retob)
				*retob = ob;
			found_child = *poid;
			free_array (&handles);
			return found_child;
		}
	}
	free_array (&handles);
	/* else not found */
	return PTP_HANDLER_SPECIAL;
}

static uint32_t
folder_to_handle(PTPParams *params, const char *folder, uint32_t storage, uint32_t parent, PTPObject **retob)
{
	GP_LOG_D("(folder='%s', storage=0x%08x, parent=0x%08x)", folder, storage, parent);
	if (retob) *retob = NULL;
	if (!strlen(folder) || !strcmp(folder, "/"))
		return PTP_HANDLER_ROOT;

	if (folder[0] == '/')
		folder++;

	uint32_t child = find_child (params, folder, storage, parent, retob);
	if (child == PTP_HANDLER_SPECIAL) {
		GP_LOG_D("could not find (sub-)path '%s' below storage=%08x / handle=%08x", folder, storage, parent);
		return child;
	}

	folder = strchr(folder, '/');
	if (folder && folder[1] != 0)
		return folder_to_handle(params, folder + 1, storage, child, retob);
	else
		return child;
}

static int
find_storage_and_handle_from_path(PTPParams *params, const char *folder, uint32_t *storage_id, uint32_t *handle)
{
	/* Parse the storage prefix, e.g. "/store_xxxxxxxx"*/
	if (strncmp(folder, "/"STORAGE_FOLDER_PREFIX, strlen("/"STORAGE_FOLDER_PREFIX)) ||
	    strlen(folder) < strlen("/"STORAGE_FOLDER_PREFIX) + 8
	) {
		gp_context_error (ptp_context_get (params->data), _("You need to specify a folder starting with /store_xxxxxxxxx/"));
		return GP_ERROR;
	}

	*storage_id = strtoul(folder + strlen("/"STORAGE_FOLDER_PREFIX), NULL, 16);
	folder += strlen("/"STORAGE_FOLDER_PREFIX) + 8;

	*handle = folder_to_handle(params, folder, *storage_id, 0, NULL);

	return GP_OK;
}

static int
generic_list_func (PTPParams *params, const char *folder, int is_directory, CameraList *list)
{
	/* Look for objects that are either files or directories.
	 * Currently we specify *any* PTP association as directory.
	 */

	uint32_t storage, parent;

	CR (find_storage_and_handle_from_path(params, folder, &storage, &parent));

	/* list this directory */
	PTPObjectHandles handles = {0};
	C_PTP (ptp_list_folder (params, storage, parent, &handles));
	GP_LOG_D ("ptp_list_folder(storage=0x%08x, handle=0x%08x) found %d object handles", storage, parent, handles.len);

	for_each (uint32_t*, phandle, handles) {
		PTPObject	*ob;
		if (PTP_RC_OK != ptp_object_want (params, *phandle, PTPOBJECT_PARENTOBJECT_LOADED, &ob)) { // refresh
			GP_LOG_D ("could not find object 0x%08x, possibly deleted on camera", *phandle);
			continue; /* object might have been deleted but ObjectRemoved event not handled, yet */
		}

		/* If a filtered ptp_getobjecthandles in ptp_list_folder is not supported by the device,
		 * we might end up having handles for all objects in 'handles', therefore we check the parent */
		if ((ob->oi.ParentObject != parent))
			continue;

		if (!(ob->flags & PTPOBJECT_OBJECTINFO_LOADED))
			if (PTP_RC_OK != ptp_object_want (params, *phandle, PTPOBJECT_OBJECTINFO_LOADED, &ob)) { // refresh
				GP_LOG_D ("could not find object 0x%08x, possibly deleted on camera", *phandle);
				continue; /* object might have been deleted but ObjectRemoved event not handled, yet */
			}

		/* only looking for directories or files */
		if (is_directory != (ob->oi.ObjectFormat == PTP_OFC_Association))
			continue;

		if (!ob->oi.Filename)
			continue;

		/* GP_LOG_D ("adding 0x%08x to folder", ob->oid); */

#if 0 /* TODO: Axel disabled this for its performance panalty and questionable value. */
		/* HP Photosmart 850, the camera tends to duplicate filename in the list.
		* Original patch by clement.rezvoy@gmail.com */
		/* search backwards, likely gets hits faster. */
		/* FIXME Marcus: This is also O(n^2) ... bad for large directories. */
		if (GP_OK == gp_list_find_by_name(list, NULL, ob->oi.Filename)) {
			GP_LOG_E (
				"Duplicate entry '%s' in folder '%s'. Ignoring nth entry.\n",
				ob->oi.Filename, folder);
			continue;
		}
#endif
		CR(gp_list_append (list, ob->oi.Filename, NULL));
	}

	GP_LOG_D ("returning list with %d %s entries", gp_list_count(list), is_directory ? "directory" : "file");
	free_array (&handles);

	return GP_OK;
}

static int
file_list_func (CameraFilesystem *fs, const char *folder, CameraList *list,
		void *data, GPContext *context)
{
	PTPParams *params = &((Camera *)data)->pl->params;
	int i;

	SET_CONTEXT_P(params, context);
	GP_LOG_D ("file_list_func(%s)", folder);

	/* Physical PTP objects do not live in root.  Pentax tether outputs do:
	 * they have already been transferred and finalized, and the retained
	 * publication ledger is their authoritative session-owned namespace. */
	if (!strcmp(folder, "/")) {
		return pentax_capture_publications_list (params, list);
	}

	if (!strcmp(folder, "/special")) {
		for_each (special_file*, psf, special_files)
			CR (gp_list_append (list, psf->name, NULL));
		return (GP_OK);
	}

	return generic_list_func(params, folder, FALSE, list);
}

static int
folder_list_func (CameraFilesystem *fs, const char *folder, CameraList *list,
		void *data, GPContext *context)
{
	PTPParams *params = &((Camera *)data)->pl->params;

	SET_CONTEXT_P(params, context);
	GP_LOG_D ("folder_list_func(%s)", folder);

	/* add storage pseudofolders in root folder */
	if (!strcmp(folder, "/")) {
		/* use the cached storageids. they should be valid after camera_init */
		if (ptp_operation_issupported(params,PTP_OC_GetStorageIDs)) {
			char fname[PTP_MAXSTRLEN];
			for_each (uint32_t*, psid, params->storageids) {
				snprintf(fname, sizeof(fname), STORAGE_FOLDER_PREFIX"%08x", *psid);
				CR (gp_list_append (list, fname, NULL));
			}
		} else {
			gp_list_append (list, STORAGE_FOLDER_PREFIX"deadbeef", NULL);
		}
		if (special_files.len)
			CR (gp_list_append (list, "special", NULL));
		return (GP_OK);
	}

	if (!strcmp(folder, "/special")) {
		/* no folders in here */
		return (GP_OK);
	}

	return generic_list_func(params, folder, TRUE, list);
}

/* To avoid roundtrips for querying prop desc
 * that are uninteresting for us we list all
 * that are exposed by PTP anyway (and are r/o).
 */
static unsigned short uninteresting_props [] = {
	PTP_OPC_StorageID,
	PTP_OPC_ObjectFormat,
	PTP_OPC_ProtectionStatus,
	PTP_OPC_ObjectSize,
	PTP_OPC_AssociationType,
	PTP_OPC_AssociationDesc,
	PTP_OPC_ParentObject
};

static int
ptp_mtp_render_metadata (
	PTPParams *params, uint32_t handle, uint16_t ofc, CameraFile *file
) {
	uint16_t ret, *props = NULL;
	uint32_t propcnt = 0;
	unsigned int j;
	PTPObject	*ob;

	C_PTP (ptp_object_want (params, handle, PTPOBJECT_MTPPROPLIST_LOADED, &ob));

	/* ... use little helper call to see if we missed anything in the global
	 * retrieval. */
	C_PTP (ptp_mtp_getobjectpropssupported (params, ofc, &propcnt, &props));

	if (ob->mtp_props.len) { /* use the fast method, without device access since cached.*/
		char		propname[256];
		char		text[256];
		unsigned int	i, n;

		for_each (MTPObjectProp*, xpl, ob->mtp_props) {
			for (i=0;i<ARRAYSIZE(uninteresting_props);i++)
				if (uninteresting_props[i] == xpl->PropCode)
					break;
			/* Is uninteresting. */
			if (i != ARRAYSIZE(uninteresting_props))
				continue;

			for(i=0;i<propcnt;i++) {
				/* Mark handled property as 0 */
				if (props[i] == xpl->PropCode) {
					props[i]=0;
					break;
				}
			}

			n = ptp_render_mtp_propname(xpl->PropCode, sizeof(propname), propname);
			gp_file_append (file, "<", 1);
			gp_file_append (file, propname, n);
			gp_file_append (file, ">", 1);

			switch (xpl->DataType) {
			case PTP_DTC_STR:   snprintf (text, sizeof(text), "%s", xpl->Value.str?xpl->Value.str:""); break;
			case PTP_DTC_INT64:  sprintf (text, "%ld", xpl->Value.i64); break;
			case PTP_DTC_INT32:  sprintf (text, "%d", xpl->Value.i32); break;
			case PTP_DTC_INT16:  sprintf (text, "%d", xpl->Value.i16); break;
			case PTP_DTC_INT8:   sprintf (text, "%d", xpl->Value.i8); break;
			case PTP_DTC_UINT64: sprintf (text, "%lu", xpl->Value.u64); break;
			case PTP_DTC_UINT32: sprintf (text, "%u", xpl->Value.u32); break;
			case PTP_DTC_UINT16: sprintf (text, "%u", xpl->Value.u16); break;
			case PTP_DTC_UINT8:  sprintf (text, "%u", xpl->Value.u8); break;
			default:             sprintf (text, "Unknown type %d", xpl->DataType); break;
			}
			gp_file_append (file, text, strlen(text));
			gp_file_append (file, "</", 2);
			gp_file_append (file, propname, n);
			gp_file_append (file, ">\n", 2);
		}
		/* fallthrough */
	}

	for (j=0;j<propcnt;j++) {
		char			propname[256];
		char			text[256];
		PTPObjectPropDesc	opd;
		int 			i, n;

		if (!props[j]) continue; /* handle above */

		for (i=ARRAYSIZE(uninteresting_props);i--;)
			if (uninteresting_props[i] == props[j])
				break;
		if (i != -1) /* Is uninteresting. */
			continue;

		n = ptp_render_mtp_propname(props[j], sizeof(propname), propname);
		gp_file_append (file, "<", 1);
		gp_file_append (file, propname, n);
		gp_file_append (file, ">", 1);

		ret = LOG_ON_PTP_E (ptp_mtp_getobjectpropdesc (params, props[j], ofc, &opd));
		if (ret == PTP_RC_OK) {
			PTPPropValue	pv;
			ret = ptp_mtp_getobjectpropvalue (params, handle, props[j], &pv, opd.DataType);
			if (ret != PTP_RC_OK) {
				sprintf (text, "failure to retrieve %x for handle %x, ret %x", props[j], handle, ret);
			} else {
				switch (opd.DataType) {
				case PTP_DTC_STR:   snprintf (text, sizeof(text), "%s", pv.str?pv.str:""); break;
				case PTP_DTC_INT64:  sprintf (text, "%ld", pv.i64); break;
				case PTP_DTC_INT32:  sprintf (text, "%d", pv.i32); break;
				case PTP_DTC_INT16:  sprintf (text, "%d", pv.i16); break;
				case PTP_DTC_INT8:   sprintf (text, "%d", pv.i8); break;
				case PTP_DTC_UINT64: sprintf (text, "%lu", pv.u64); break;
				case PTP_DTC_UINT32: sprintf (text, "%u", pv.u32); break;
				case PTP_DTC_UINT16: sprintf (text, "%u", pv.u16); break;
				case PTP_DTC_UINT8:  sprintf (text, "%u", pv.u8); break;
				default:             sprintf (text, "Unknown type %d", opd.DataType); break;
				}
			}
			gp_file_append (file, text, strlen(text));
		}
		gp_file_append (file, "</", 2);
		gp_file_append (file, propname, n);
		gp_file_append (file, ">\n", 2);

	}
	free(props);
	return (GP_OK);
}

/* To avoid roundtrips for querying prop desc if it is R/O
 * we list all that are by standard means R/O.
 */
static unsigned short readonly_props [] = {
	PTP_OPC_StorageID,
	PTP_OPC_ObjectFormat,
	PTP_OPC_ProtectionStatus,
	PTP_OPC_ObjectSize,
	PTP_OPC_AssociationType,
	PTP_OPC_AssociationDesc,
	PTP_OPC_ParentObject,
	PTP_OPC_PersistantUniqueObjectIdentifier,
	PTP_OPC_DateAdded,
	PTP_OPC_CorruptOrUnplayable,
	PTP_OPC_RepresentativeSampleFormat,
	PTP_OPC_RepresentativeSampleSize,
	PTP_OPC_RepresentativeSampleHeight,
	PTP_OPC_RepresentativeSampleWidth,
	PTP_OPC_RepresentativeSampleDuration
};

static int
ptp_mtp_parse_metadata (
	PTPParams *params, uint32_t handle, uint16_t ofc, CameraFile *file
) {
	uint16_t ret, *props = NULL;
	uint32_t propcnt = 0;
	char	*filedata = NULL;
	unsigned long	filesize = 0;
	unsigned int j;

	if (gp_file_get_data_and_size (file, (const char**)&filedata, &filesize) < GP_OK)
		return (GP_ERROR);

	C_PTP (ptp_mtp_getobjectpropssupported (params, ofc, &propcnt, &props));

	for (j=0;j<propcnt;j++) {
		char			propname[256],propname2[256+4];
		char			*begin, *end, *content;
		PTPObjectPropDesc	opd;
		int 			i;
		PTPPropValue		pv;

		for (i=ARRAYSIZE(readonly_props);i--;)
			if (readonly_props[i] == props[j])
				break;
		if (i != -1) /* Is read/only */
			continue;
		ptp_render_mtp_propname(props[j], sizeof(propname), propname);
		sprintf (propname2, "<%s>", propname);
		begin= strstr (filedata, propname2);
		if (!begin) continue;
		begin += strlen(propname2);
		sprintf (propname2, "</%s>", propname);
		end = strstr (begin, propname2);
		if (!end) continue;
		*end = '\0';
		C_MEM (content = strdup(begin));
		if (!content) {
			free (props);
			C_MEM (content);
		}
		*end = '<';
		GP_LOG_D ("found tag %s, content %s", propname, content);
		ret = LOG_ON_PTP_E (ptp_mtp_getobjectpropdesc (params, props[j], ofc, &opd));
		if (ret != PTP_RC_OK) {
			free (content); content = NULL;
			continue;
		}
		if (opd.GetSet == 0) {
			GP_LOG_D ("Tag %s is read only, sorry.", propname);
			free (content); content = NULL;
			continue;
		}
		switch (opd.DataType) {
		case PTP_DTC_STR:    pv.str = content; break;
		case PTP_DTC_INT32:  sscanf (content, "%d", &pv.i32); break;
		case PTP_DTC_INT16:  sscanf (content, "%hd", &pv.i16); break;
		case PTP_DTC_INT8:   sscanf (content, "%hhd", &pv.i8); break;
		case PTP_DTC_UINT32: sscanf (content, "%u", &pv.u32); break;
		case PTP_DTC_UINT16: sscanf (content, "%hu", &pv.u16); break;
		case PTP_DTC_UINT8:  sscanf (content, "%hhu", &pv.u8); break;
		default:
			GP_LOG_E ("mtp parser: Unknown DataType %d, content %s", opd.DataType, content);
			free (content); content = NULL;
			continue;
			break;
		}
		ret = ptp_mtp_setobjectpropvalue (params, handle, props[j], &pv, opd.DataType);
		free (content); content = NULL;
	}
	free(props);
	return (GP_OK);
}

static int
mtp_get_playlist_string(
	Camera *camera, uint32_t handle, char **xcontent, int *xcontentlen
) {
	PTPParams *params = &camera->pl->params;
	ArrayU32	object_handles;
	int		contentlen = 0;
	char		*content = NULL;

	C_PTP (ptp_mtp_getobjectreferences (params, handle, &object_handles.val, &object_handles.len));

	for_each (uint32_t*, phandle, object_handles) {
		PTPObject *ob;
		C_PTP (ptp_object_want (params, *phandle, PTPOBJECT_OBJECTINFO_LOADED, &ob)); // add/refresh

		CameraFilePath path;
		find_object_path(camera, &ob, &path);

		C_MEM (content = realloc (content, contentlen + strlen(path.folder) + 1 + strlen(path.name) + 1 + 1));
		int len = sprintf("%s/%s\n", content + contentlen, path.folder, path.name);
		if (len < 0)
			return GP_ERROR;
		contentlen += len;
	}
	free_array (&object_handles);
	if (!content)
		C_MEM (content = calloc(1, 1));
	if (xcontent)
		*xcontent = content;
	else
		free (content);
	*xcontentlen = contentlen;
	return (GP_OK);
}

static int
mtp_put_playlist(
	Camera *camera, char *content, int contentlen, PTPObjectInfo *oi, GPContext *context
) {
	char 		*s = content;
	unsigned char	data[1];
	uint32_t	storage = 0, handle, playlistid;
	uint32_t	*oids = NULL;
	int		nrofoids = 0;
	PTPParams 	*params = &camera->pl->params;

	while (*s) {
		char *t = strchr(s,'\n');
		char *fn, *filename;
		if (t) {
			C_MEM (fn = malloc (t-s+1));
			memcpy (fn, s, t-s);
			fn[t-s]='\0';
		} else {
			C_MEM (fn = strdup(s));
		}
		filename = strrchr (fn,'/');
		if (!filename) {
			free (fn);
			if (!t) break;
			s = t+1;
			continue;
		}
		*filename = '\0';filename++;

		CR (find_storage_and_handle_from_path(params, fn, &storage, &handle));
		handle = find_child(params, filename, storage, handle, NULL);
		if (handle != PTP_HANDLER_SPECIAL) {
			C_MEM (oids = realloc(oids, sizeof(oids[0])*(nrofoids+1)));
			oids[nrofoids] = handle;
			nrofoids++;
		} else {
			/*fprintf (stderr,"%s/%s NOT FOUND!\n", fn, filename);*/
			GP_LOG_E ("Object %s/%s not found on device.", fn, filename);
		}
		free (fn);
		if (!t) break;
		s = t+1;
	}
	oi->ObjectSize = 1;
	oi->ObjectFormat = PTP_OFC_MTP_AbstractAudioVideoPlaylist;
	C_PTP_MSG (ptp_sendobjectinfo(&camera->pl->params, &storage, &oi->ParentObject, &playlistid, oi),
		   "failed sendobjectinfo of playlist.");
	C_PTP_MSG (ptp_sendobject(&camera->pl->params, (unsigned char*)data, 1),
		   "failed dummy sendobject of playlist.");
	C_PTP (ptp_mtp_setobjectreferences (&camera->pl->params, playlistid, oids, nrofoids));
	free (oids);
	/* update internal structures */
	C_PTP (ptp_add_object_to_cache(params, playlistid));
	return GP_OK;
}

static int
mtp_get_playlist(
	Camera *camera, CameraFile *file, uint32_t handle, GPContext *context
) {
	char	*content;
	int	contentlen;

	CR (mtp_get_playlist_string( camera, handle, &content, &contentlen));
	/* takes ownership of content */
	return gp_file_set_data_and_size (file, content, contentlen);
}

typedef struct {
	CameraFile	*file;
} PTPCFHandlerPrivate;

static uint16_t
gpfile_getfunc (PTPParams *params, void *xpriv,
	unsigned long wantlen, unsigned char *bytes,
	unsigned long *gotlen
) {
	PTPCFHandlerPrivate* priv = (PTPCFHandlerPrivate*)xpriv;
	int ret;
	size_t	gotlensize;

	ret = gp_file_slurp (priv->file, (char*)bytes, wantlen, &gotlensize);
	*gotlen = gotlensize;
	if (ret != GP_OK)
		return PTP_ERROR_IO;
	return PTP_RC_OK;
}

static uint16_t
gpfile_putfunc (PTPParams *params, void *xpriv,
	unsigned long sendlen, unsigned char *bytes
) {
	PTPCFHandlerPrivate* priv= (PTPCFHandlerPrivate*)xpriv;
	int ret;

	ret = gp_file_append (priv->file, (char*)bytes, sendlen);
	if (ret != GP_OK)
		return PTP_ERROR_IO;
	return PTP_RC_OK;
}

uint16_t
ptp_init_camerafile_handler (PTPDataHandler *handler, CameraFile *file) {
	PTPCFHandlerPrivate* priv = malloc (sizeof(PTPCFHandlerPrivate));
	if (!priv) return PTP_RC_GeneralError;
	handler->priv = priv;
	handler->getfunc = gpfile_getfunc;
	handler->putfunc = gpfile_putfunc;
	priv->file = file;
	return PTP_RC_OK;
}

uint16_t
ptp_exit_camerafile_handler (PTPDataHandler *handler) {
	free (handler->priv);
	return PTP_RC_OK;
}


static int
read_file_func (CameraFilesystem *fs, const char *folder, const char *filename,
		CameraFileType type,
		uint64_t offset64, char *buf, uint64_t *size64,
		void *data, GPContext *context)
{
	Camera *camera = data;
	PTPParams *params = &camera->pl->params;
	/* Note that "image" points to unsigned chars whereas all the other
	 * functions which set image return pointers to chars.
	 * However, we calculate a number of unsigned values in this function,
	 * so we cannot make it signed either.
	 * Therefore, sometimes a "ximage" char* helper, since wild casts of pointers
	 * confuse the compilers aliasing mechanisms.
	 * If you do not like that, feel free to clean up the datatypes.
	 * (TODO for Marcus and 2.2 ;)
	 */
	uint32_t handle;
	uint32_t storage;
	uint64_t obj_size;
	uint32_t offset32 = offset64, size32 = *size64;
	PTPObject *ob;

	SET_CONTEXT_P(params, context);

	C_PARAMS_MSG (*size64 <= 0xffffffff, "size exceeds 32bit");
	C_PARAMS_MSG (strcmp (folder, "/special"), "file not found");

	if (!ptp_operation_issupported(params, PTP_OC_GetPartialObject) &&
		!(	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_MTP) &&
			ptp_operation_issupported(params, PTP_OC_ANDROID_GetPartialObject64)
		)
	)
		return GP_ERROR_NOT_SUPPORTED;

	if (!(  (params->deviceinfo.VendorExtensionID == PTP_VENDOR_MTP) &&
		ptp_operation_issupported(params, PTP_OC_ANDROID_GetPartialObject64)) && (offset64 > 0xffffffff) ) {
		GP_LOG_E ("Invalid parameters: offset exceeds 32 bits but the device doesn't support GetPartialObject64.");
		return GP_ERROR_NOT_SUPPORTED;
	}

	CR (find_storage_and_handle_from_path(params, folder, &storage, &handle));
	handle = find_child(params, filename, storage, handle, &ob);
	if (handle == PTP_HANDLER_SPECIAL) {
		gp_context_error (context, _("File '%s/%s' does not exist."), folder, filename);
		return GP_ERROR_BAD_PARAMETERS;
	}
	GP_LOG_D ("Reading %u bytes from file '%s' at offset %lu.", size32, filename, offset64);
	switch (type) {
	default:
		return GP_ERROR_NOT_SUPPORTED;
	case GP_FILE_TYPE_NORMAL: {
		uint16_t	ret;
		unsigned char	*xdata;

		/* We do not allow downloading unknown type files as in most
		cases they are special file (like firmware or control) which
		sometimes _cannot_ be downloaded. doing so we avoid errors.*/
		/* however this avoids the possibility to download files on
		 * Androids ... doh. Let reenable it again. */
		if (ob->oi.ObjectFormat == PTP_OFC_Association
	/*
			|| (ob->oi.ObjectFormat == PTP_OFC_Undefined &&
				((ob->oi.ThumbFormat == PTP_OFC_Undefined) ||
				 (ob->oi.ThumbFormat == 0)
			)
			) */
		)
			return (GP_ERROR_NOT_SUPPORTED);

		if (is_mtp_capable (camera) &&
		    (ob->oi.ObjectFormat == PTP_OFC_MTP_AbstractAudioVideoPlaylist))
			return (GP_ERROR_NOT_SUPPORTED);

		obj_size = ob->oi.ObjectSize;
		if (!obj_size)
			return GP_ERROR_NOT_SUPPORTED;

		if (offset64 >= obj_size) {
			*size64 = 0;
			return GP_OK;
		} else if (size32 + offset64 > obj_size) {
			size32 = obj_size - offset64;
		}

		if ((params->deviceinfo.VendorExtensionID == PTP_VENDOR_MTP) &&
			ptp_operation_issupported(params, PTP_OC_ANDROID_GetPartialObject64)
		) {
			ret = ptp_android_getpartialobject64(params, handle, offset64, size32, &xdata, &size32);
		} else {
			ret = ptp_getpartialobject(params, handle, offset32, size32, &xdata, &size32);
		}
		if (ret == PTP_ERROR_CANCEL)
			return GP_ERROR_CANCEL;
		C_PTP_REP (ret);
		*size64 = size32;
		memcpy (buf, xdata, size32);
		free (xdata);
		/* clear the "new" flag on Canons */
		if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
			(ob->canon_flags & 0x20) &&
			ptp_operation_issupported(params,PTP_OC_CANON_SetObjectArchive)
		) {
			/* seems just a byte (0x20 - new) */
			/* can fail on some models, like S5. Ignore errors. */
			ret = LOG_ON_PTP_E (ptp_canon_setobjectarchive (params, handle, ob->canon_flags & ~0x20));
			if (ret == PTP_RC_OK)
				ob->canon_flags &= ~0x20;
		} else if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
			(ob->canon_flags & 0x20) &&
			ptp_operation_issupported(params,PTP_OC_CANON_EOS_SetObjectAttributes)
		) {
			/* seems just a byte (0x20 - new) */
			/* can fail on some models, like S5. Ignore errors. */
			ret = LOG_ON_PTP_E (ptp_canon_eos_setobjectattributes(params, handle, ob->canon_flags & ~0x20));
			if (ret == PTP_RC_OK)
				ob->canon_flags &= ~0x20;
		}
		}
		break;
	}
	return GP_OK;
}

static int
get_file_func (CameraFilesystem *fs, const char *folder, const char *filename,
	       CameraFileType type, CameraFile *file, void *data,
	       GPContext *context)
{
	Camera *camera = data;
	/* Note that "image" points to unsigned chars whereas all the other
	 * functions which set image return pointers to chars.
	 * However, we calculate a number of unsigned values in this function,
	 * so we cannot make it signed either.
	 * Therefore, sometimes a "ximage" char* helper, since wild casts of pointers
	 * confuse the compilers aliasing mechanisms.
	 * If you do not like that, feel free to clean up the datatypes.
	 * (TODO for Marcus and 2.2 ;)
	 */
	uint32_t handle;
	uint64_t size;
	uint32_t storage;
	PTPObject *ob;
	PTPParams *params = &camera->pl->params;
	CameraFile *publication;

	SET_CONTEXT_P(params, context);
	/* The retained payload is the normal capture output.  Only serve it for
	 * GP_FILE_TYPE_NORMAL: a derivative request (EXIF/RAW/preview) must keep
	 * its existing type-specific behaviour instead of silently receiving the
	 * full normal file. */
	publication = pentax_capture_publication_find_for_type (params, folder,
		filename, type);
	if (publication) {
		GP_LOG_D ("Serving retained Pentax capture publication generation %llu: %s/%s",
			(unsigned long long)params->pentax.capture_publication_generation,
			folder, filename);
		return gp_file_copy (file, publication);
	}

#if 0
	/* The new Canons like to switch themselves off in the middle. */
	if (params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) {
		if (ptp_operation_issupported(params, PTP_OC_CANON_KeepDeviceOn))
			ptp_canon_keepdeviceon (params);
	}
#endif

	if (!strcmp (folder, "/special")) {
		for_each (special_file*, psf, special_files)
			if (!strcmp (psf->name, filename))
				return psf->getfunc (fs, folder, filename, type, file, data, context);
		return GP_ERROR_BAD_PARAMETERS; /* file not found */
	}

	CR (find_storage_and_handle_from_path(params, folder, &storage, &handle));
	handle = find_child(params, filename, storage, handle, &ob);
	if (handle == PTP_HANDLER_SPECIAL) {
		gp_context_error (context, _("File '%s/%s' does not exist."), folder, filename);
		return GP_ERROR_BAD_PARAMETERS;
	}
	if (ob->oi.ModificationDate != 0)
		gp_file_set_mtime (file, ob->oi.ModificationDate);
	else
		gp_file_set_mtime (file, ob->oi.CaptureDate);

	GP_LOG_D ("Getting file '%s'.", filename);
	switch (type) {
	case	GP_FILE_TYPE_EXIF: {
		uint32_t offset, xlen, maxbytes;
		unsigned char 	*ximage = NULL;

		/* Check if we have partial downloads. Otherwise we can just hope
		 * upstream downloads the whole image to get EXIF data. */
		if (!ptp_operation_issupported(params, PTP_OC_GetPartialObject))
			return (GP_ERROR_NOT_SUPPORTED);
		/* Device may hang is a partial read is attempted beyond the file */
		if (ob->oi.ObjectSize < 10)
			return (GP_ERROR_NOT_SUPPORTED);

		/* We only support JPEG / EXIF format ... others might hang. */
		if (ob->oi.ObjectFormat != PTP_OFC_EXIF_JPEG)
			return (GP_ERROR_NOT_SUPPORTED);

		/* Note: Could also use Canon partial downloads */
		C_PTP_REP (ptp_getpartialobject (params,
			handle, 0, 10, &ximage, &xlen));

		if (!((ximage[0] == 0xff) && (ximage[1] == 0xd8))) {	/* SOI */
			free (ximage);
			return (GP_ERROR_NOT_SUPPORTED);
		}
		if (!((ximage[2] == 0xff) && (ximage[3] == 0xe1))) {	/* App1 */
			free (ximage);
			return (GP_ERROR_NOT_SUPPORTED);
		}
		if (0 != memcmp(ximage+6, "Exif", 4)) {
			free (ximage);
			return (GP_ERROR_NOT_SUPPORTED);
		}
		offset = 2;
		maxbytes = (ximage[4] << 8) + ximage[5] + 2;
		free (ximage);
		ximage = NULL;
		C_PTP_REP (ptp_getpartialobject (params,
			handle, offset, maxbytes, &ximage, &xlen));
		CR (gp_file_set_data_and_size (file, (char*)ximage, xlen));
		break;
	}
	case	GP_FILE_TYPE_PREVIEW: {
		unsigned char	*ximage = NULL;
		unsigned int	xlen = 0;
		char		buf[200];

		/* If thumb size is 0, and the ofc is not an image type (0x38xx or 0xb8xx)
		 * then there is no thumbnail at all... */
		size=ob->oi.ThumbSize;
		if((size==0) && (
			((ob->oi.ObjectFormat & 0x7800) != 0x3800) &&
			((ob->oi.ObjectFormat != PTP_OFC_CANON_CRW)) &&
			((ob->oi.ObjectFormat != PTP_OFC_CANON_MOV)) &&
			((ob->oi.ObjectFormat != PTP_OFC_CANON_MOV2)) &&
			((ob->oi.ObjectFormat != PTP_OFC_CANON_CRW3)) &&
			((ob->oi.ObjectFormat != PTP_OFC_CANON_CR3))
		))
			return GP_ERROR_NOT_SUPPORTED;

		if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON)	&&
			ptp_operation_issupported(params,PTP_OC_NIKON_GetLargeThumb)	&&
			(GP_OK == gp_setting_get("ptp2","thumbsize",buf))		&&
			!strcmp(buf,"large")
		) {
			C_PTP_REP (ptp_nikon_getlargethumb(params, handle, &ximage, &xlen));
		} else {
			C_PTP_REP (ptp_getthumb(params, handle, &ximage, &xlen));
		}

		set_mimetype (file, params->deviceinfo.VendorExtensionID, ob->oi.ThumbFormat);
		CR (gp_file_set_data_and_size (file, (char*)ximage, xlen));
		break;
	}
	case	GP_FILE_TYPE_METADATA:
		if (is_mtp_capable (camera) &&
		    ptp_operation_issupported(params,PTP_OC_MTP_GetObjectPropsSupported)
		)
			return ptp_mtp_render_metadata (params,handle,ob->oi.ObjectFormat,file);
		return (GP_ERROR_NOT_SUPPORTED);
	default: {
		if (ob->oi.ObjectFormat == PTP_OFC_Association)
			return GP_ERROR_NOT_SUPPORTED;

		/* We do not allow downloading unknown type files as in most
		 * cases they are special file (like firmware or control) which
		 * sometimes _cannot_ be downloaded. doing so we avoid errors.
		 * Allow all types from MTP devices, like phones.
		 */
		if (	!is_mtp_capable (camera) &&
			(ob->oi.ObjectFormat == PTP_OFC_Undefined &&
				((ob->oi.ThumbFormat == PTP_OFC_Undefined) ||
				 (ob->oi.ThumbFormat == 0)
			)
			)
		)
			return (GP_ERROR_NOT_SUPPORTED);

		if (is_mtp_capable (camera) &&
		    (ob->oi.ObjectFormat == PTP_OFC_MTP_AbstractAudioVideoPlaylist))
			return mtp_get_playlist (camera, file, handle, context);

		size=ob->oi.ObjectSize;
#define BLOBSIZE 1*1024*1024
		if (size > 0xffffffffUL) {	/* larger than 4GB */
			if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) &&
				(ptp_operation_issupported(params,PTP_OC_NIKON_GetPartialObjectEx))
			) {
#define NIKONBLOBSIZE 10*1024*1024
				unsigned char	*ximage = NULL;
				uint64_t 	offset = 0;

				while (offset < size) {
					uint64_t	xsize = size - offset;
					uint32_t	xlen;

					if (xsize > NIKONBLOBSIZE)
						xsize = NIKONBLOBSIZE;
					C_PTP_REP (ptp_nikon_getpartialobjectex (params, handle, offset, xsize, &ximage, &xlen));
					gp_file_append (file, (char*)ximage, xlen);
					free (ximage);
					ximage = NULL;
					offset += xlen;
					if (!xlen) {
						GP_LOG_E ("nikon_getpartialobject loop: offset=%ld, size is %ld, xlen returned is 0?", offset, size);
						break;
					}
				}
				goto done;
			}
			/* fallthrough to the ptp_getobject method */
		}
		/* We also need this for Nikon D850 and very big RAWs (>40 MB) */
		/* Try the generic method first, EOS R does not like the second for some reason */
		/* FUJI seems unhappy about getpartialobject too, see https://github.com/gphoto/libgphoto2/issues/653 */
		if (	(ptp_operation_issupported(params,PTP_OC_GetPartialObject))	&&
			(size > BLOBSIZE) && (size <= 0xffffffffUL)			&&
			(params->deviceinfo.VendorExtensionID != PTP_VENDOR_FUJI)
		) {
				unsigned char	*ximage = NULL;
				uint32_t 	offset = 0;

				while (offset < size) {
					uint32_t	xsize = size - offset;
					uint32_t	xlen;

					if (xsize > BLOBSIZE)
						xsize = BLOBSIZE;
					C_PTP_REP (ptp_getpartialobject (params, handle, offset, xsize, &ximage, &xlen));
					gp_file_append (file, (char*)ximage, xlen);
					free (ximage);
					ximage = NULL;
					offset += xlen;
					if (!xlen) {
						GP_LOG_E ("getpartialobject loop: offset=%d, size is %ld, xlen returned is 0?", offset, size);
						break;
					}
				}
				goto done;
		}
		/* EOS software uses 1MB blobs, use that too... EOS R does not like 5MB blobs */
		if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
			(ptp_operation_issupported(params,PTP_OC_CANON_EOS_GetPartialObject)) &&
			(size > BLOBSIZE)
		) {
				unsigned char	*ximage = NULL;
				uint32_t 	offset = 0;

				while (offset < size) {
					uint32_t	xsize = size - offset;

					if (xsize > BLOBSIZE)
						xsize = BLOBSIZE;
					C_PTP_REP (ptp_getpartialobject (params, handle, offset, xsize, &ximage, &xsize));
					gp_file_append (file, (char*)ximage, xsize);
					free (ximage);
					ximage = NULL;
					offset += xsize;
					if (!xsize) {
						GP_LOG_E ("getpartialobject loop: offset=%d, size is %ld, xlen returned is 0?", offset, size);
						break;
					}
				}
				goto done;
		}
#undef BLOBSIZE
		if (size) {
			uint16_t	ret;
			PTPDataHandler	handler;

			ptp_init_camerafile_handler (&handler, file);
			ret = ptp_getobject_to_handler(params, handle, &handler);
			ptp_exit_camerafile_handler (&handler);
			if (ret == PTP_ERROR_CANCEL)
				return GP_ERROR_CANCEL;
			C_PTP_REP (ret);
		} else {
			unsigned char *ximage = NULL;
			/* Do not download 0 sized files.
			 * It is not necessary and even breaks for some camera special files.
			 */
			C_MEM (ximage = malloc(1));
			CR (gp_file_set_data_and_size (file, (char*)ximage, size));
		}
done:

		/* clear the "new" flag on Canons */
		if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
			(ob->canon_flags & 0x20) &&
			ptp_operation_issupported(params,PTP_OC_CANON_SetObjectArchive)
		) {
			uint16_t	ret;

			/* seems just a byte (0x20 - new) */
			/* can fail on some models, like S5. Ignore errors. */
			ret = LOG_ON_PTP_E (ptp_canon_setobjectarchive (params, handle, ob->canon_flags & ~0x20));
			if (ret == PTP_RC_OK)
				ob->canon_flags &= ~0x20;
		} else if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
			(ob->canon_flags & 0x20) &&
			ptp_operation_issupported(params,PTP_OC_CANON_EOS_SetObjectAttributes)
		) {
			uint16_t	ret;

			/* seems just a byte (0x20 - new) */
			/* can fail on some models, like S5. Ignore errors. */
			ret = LOG_ON_PTP_E (ptp_canon_eos_setobjectattributes(params, handle, ob->canon_flags & ~0x20));
			if (ret == PTP_RC_OK)
				ob->canon_flags &= ~0x20;
		}
		break;
	}
	}
	return set_mimetype (file, params->deviceinfo.VendorExtensionID, ob->oi.ObjectFormat);
}

static int
put_file_func (CameraFilesystem *fs, const char *folder, const char *filename,
		CameraFileType type, CameraFile *file, void *data, GPContext *context)
{
	Camera *camera = data;
	PTPObjectInfo oi;
	uint32_t parent;
	uint32_t storage;
	uint32_t handle;
	unsigned long intsize;
	PTPParams* params = &camera->pl->params;

	SET_CONTEXT_P(params, context);
	camera->pl->checkevents = TRUE;

	GP_LOG_D ("folder=%s, filename=%s", folder, filename);

	if (!strcmp (folder, "/special")) {
		for_each (special_file*, psf, special_files)
			if (!strcmp (psf->name, filename))
				return psf->putfunc (fs, folder, file, data, context);
		return GP_ERROR_BAD_PARAMETERS; /* file not found */
	}
	memset(&oi, 0, sizeof (PTPObjectInfo));
	if (type == GP_FILE_TYPE_METADATA) {
		if (is_mtp_capable (camera) &&
		    ptp_operation_issupported(params,PTP_OC_MTP_GetObjectPropsSupported)
		) {
			PTPObject	*ob;

			CR (find_storage_and_handle_from_path(params, folder, &storage, &handle));
			handle = find_child(params, filename, storage, handle, &ob);
			if (handle == PTP_HANDLER_SPECIAL) {
				gp_context_error (context, _("File '%s/%s' does not exist."), folder, filename);
				return (GP_ERROR_BAD_PARAMETERS);
			}
			return ptp_mtp_parse_metadata (params,handle,ob->oi.ObjectFormat,file);
		}
		gp_context_error (context, _("Metadata only supported for MTP devices."));
		return GP_ERROR_NOT_SUPPORTED;
	}
	C_PARAMS (type == GP_FILE_TYPE_NORMAL);
	CR (find_storage_and_handle_from_path(params, folder, &storage, &parent));

	/* if you desire to put file to root folder, you have to use
	 * 0xffffffff instead of 0x00000000 (which means responder decide).
	 */
	if (parent==PTP_HANDLER_ROOT) parent=PTP_HANDLER_SPECIAL;

	/* We don't really want a file to exist with the same name twice. */
	handle = find_child (params, filename, storage, parent, NULL);
	if (handle != PTP_HANDLER_SPECIAL) {
		GP_LOG_D ("%s/%s exists.", folder, filename);
		return GP_ERROR_FILE_EXISTS;
	}

	oi.Filename=(char *)filename;
	oi.ObjectFormat = get_mimetype(camera, file, params->deviceinfo.VendorExtensionID);
	oi.ParentObject = parent;
	gp_file_get_mtime(file, &oi.ModificationDate);

	if (is_mtp_capable (camera) &&
	    (	strstr(filename,".zpl") || strstr(filename, ".pla") )) {
		char *object;
		gp_file_get_data_and_size (file, (const char**)&object, &intsize);
		return mtp_put_playlist (camera, object, intsize, &oi, context);
	}

	/* If the device is using PTP_VENDOR_EASTMAN_KODAK extension try
	 * PTP_OC_EK_SendFileObject.
	 */
	gp_file_get_data_and_size (file, NULL, &intsize);
	oi.ObjectSize = intsize;
	if ((params->deviceinfo.VendorExtensionID==PTP_VENDOR_EASTMAN_KODAK) &&
		(ptp_operation_issupported(params, PTP_OC_EK_SendFileObject)))
	{
		PTPDataHandler handler;
		C_PTP_REP (ptp_ek_sendfileobjectinfo (params, &storage,
			&parent, &handle, &oi));
		ptp_init_camerafile_handler (&handler, file);
		C_PTP_REP (ptp_ek_sendfileobject_from_handler (params, &handler, intsize));
		ptp_exit_camerafile_handler (&handler);
	} else if (ptp_operation_issupported(params, PTP_OC_SendObjectInfo)) {
		uint16_t	ret;
		PTPDataHandler handler;

		C_PTP_REP (ptp_sendobjectinfo (params, &storage,
			&parent, &handle, &oi));
		ptp_init_camerafile_handler (&handler, file);
		ret = ptp_sendobject_from_handler (params, &handler, intsize);
		ptp_exit_camerafile_handler (&handler);
		if (ret == PTP_ERROR_CANCEL)
			return (GP_ERROR_CANCEL);
		C_PTP_REP (ret);
	} else {
		GP_LOG_D ("The device does not support uploading files.");
		return GP_ERROR_NOT_SUPPORTED;
	}
	/* update internal structures */
	C_PTP (ptp_add_object_to_cache(params, handle));
	return GP_OK;
}

static int
delete_file_func (CameraFilesystem *fs, const char *folder,
			const char *filename, void *data, GPContext *context)
{
	Camera *camera = data;
	uint32_t	storage;
	PTPParams *params = &camera->pl->params;
	int handled, ret;

	SET_CONTEXT_P(params, context);

	if (!strcmp (folder, "/special"))
		return GP_ERROR_NOT_SUPPORTED;

	/* Pentax research capture publishes the transferred candidate as a
	 * virtual file in "/" after deleting it camera-side with 0x900e.
	 * A caller deleting that virtual entry (for example gphoto2 after
	 * --capture-image-and-download) must not be routed through the real
	 * storage-path resolver, which only accepts /store_xxxxxxxxx/. */
	ret = pentax_capture_publication_delete_virtual (params, folder, filename,
		&handled);
	if (handled) {
		/* A deleted virtual publication must not survive a later filesystem
		 * refresh: drop it from the retention ledger as well, otherwise the
		 * root listing would resurrect it and it would stay downloadable
		 * until the next admitted capture or session exit. */
		return ret;
	}

	/* virtual file created by Nikon special capture */
	if (	((params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) ||
		 (params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) ||
		 (params->deviceinfo.VendorExtensionID == PTP_VENDOR_FUJI) ||
		 (params->deviceinfo.VendorExtensionID == PTP_VENDOR_GP_OLYMPUS_OMD) ||
		 (params->deviceinfo.VendorExtensionID == PTP_VENDOR_GP_SIGMAFP) ||
		 (params->deviceinfo.VendorExtensionID == PTP_VENDOR_SONY) ||
		 (params->device_flags & DEVICE_FLAG_OLYMPUS_XML_WRAPPED)) &&
		!strncmp (filename, "capt", 4)
	)
		return GP_OK;
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_GP_SIGMAFP) &&
		!strncmp (filename,  "SDIM", 4)
	)
		return GP_OK;

	if (!pentax_delete_object_is_supported (params->pentax.model_no,
		params->pentax.vendor_mode_enabled,
		ptp_operation_issupported (params, PTP_OC_DeleteObject),
		params->pentax.delete_object_supported_before_vendor))
		return GP_ERROR_NOT_SUPPORTED;

	camera->pl->checkevents = TRUE;
	C_PTP_REP (ptp_check_event (params));
	uint32_t handle;
	CR (find_storage_and_handle_from_path(params, folder, &storage, &handle));
	handle = find_child(params, filename, storage, handle, NULL);

	/* Pentax vendor capture publishes a virtual fs entry for a file
	 * whose camera-side candidate was already deleted via opcode
	 * 0x900e; there is no PTP object to remove. Treat "not found"
	 * as success so callers (e.g. gphoto2 CLI post-capture cleanup)
	 * do not report a spurious error (issue #31). */
	if (handle == PTP_HANDLER_SPECIAL)
		return GP_OK;

	C_PTP (ptp_deleteobject(params, handle, 0));

	/* On some Canon firmwares, a DeleteObject causes a ObjectRemoved event
	 * to be sent. At least on Digital IXUS II and PowerShot A85. But
	 * not on 350D.
	 */
	if (DELETE_SENDS_EVENT(params) &&
	    ptp_event_issupported(params, PTP_EC_ObjectRemoved)) {
		PTPContainer event;

		ptp_check_event (params); /* ignore errors */
		while (ptp_get_one_event (params, &event)) {
			if (event.Code == PTP_EC_ObjectRemoved)
				break;
		}
		/* FIXME: need to handle folder additions during capture-image-and-download */
	}
	return (GP_OK);
}

static int
remove_dir_func (CameraFilesystem *fs, const char *folder,
			const char *foldername, void *data, GPContext *context)
{
	Camera *camera = data;
	uint32_t storage;
	PTPParams *params = &camera->pl->params;

	SET_CONTEXT_P(params, context);

	if (!pentax_delete_object_is_supported (params->pentax.model_no,
		params->pentax.vendor_mode_enabled,
		ptp_operation_issupported (params, PTP_OC_DeleteObject),
		params->pentax.delete_object_supported_before_vendor))
		return GP_ERROR_NOT_SUPPORTED;
	camera->pl->checkevents = TRUE;
	C_PTP_REP (ptp_check_event (params));
	uint32_t handle;
	CR (find_storage_and_handle_from_path(params, folder, &storage, &handle));
	handle = find_child(params, foldername, storage, handle, NULL);
	if (handle == PTP_HANDLER_SPECIAL)
		return GP_ERROR;
	C_PTP_REP (ptp_deleteobject(params, handle, 0));
	return (GP_OK);
}

static int
set_info_func (CameraFilesystem *fs, const char *folder, const char *filename,
	       CameraFileInfo info, void *data, GPContext *context)
{
	Camera *camera = data;
	PTPObject *ob;
	uint32_t handle;
	uint32_t storage;
	PTPParams *params = &camera->pl->params;

	SET_CONTEXT_P(params, context);

	C_PARAMS (strcmp (folder, "/special"));

	camera->pl->checkevents = TRUE;
	CR (find_storage_and_handle_from_path(params, folder, &storage, &handle));
	handle = find_child(params, filename, storage, handle, &ob);
	if (handle == PTP_HANDLER_SPECIAL)
		return GP_ERROR;

	if (info.file.fields & GP_FILE_INFO_PERMISSIONS) {
		uint16_t newprot;

		if ((info.file.permissions & GP_FILE_PERM_DELETE) != GP_FILE_PERM_DELETE)
			newprot = PTP_PS_ReadOnly;
		else
			newprot = PTP_PS_NoProtection;
		if (ob->oi.ProtectionStatus != newprot) {
			if (!ptp_operation_issupported(params, PTP_OC_SetObjectProtection)) {
				gp_context_error (context, _("Device does not support setting object protection."));
				return (GP_ERROR_NOT_SUPPORTED);
			}
			C_PTP_REP_MSG (ptp_setobjectprotection (params, handle, newprot),
				       _("Device failed to set object protection to %d"), newprot);
			ob->oi.ProtectionStatus = newprot; /* should actually reread objectinfo to be sure, but lets not. */
		}
		info.file.fields &= ~GP_FILE_INFO_PERMISSIONS;
		/* fall through */
	}
	/* ... no more cases implemented yet */
	return (GP_OK);
}

static int
get_info_func (CameraFilesystem *fs, const char *folder, const char *filename,
	       CameraFileInfo *info, void *data, GPContext *context)
{
	Camera *camera = data;
	PTPObject *ob;
	uint32_t handle, storage;
	PTPParams *params = &camera->pl->params;

	SET_CONTEXT_P(params, context);

	C_PARAMS (strcmp (folder, "/special"));

	CR (find_storage_and_handle_from_path(params, folder, &storage, &handle));
	handle = find_child(params, filename, storage, handle, &ob);
	if (handle == PTP_HANDLER_SPECIAL)
		return GP_ERROR;

	info->file.fields = GP_FILE_INFO_SIZE|GP_FILE_INFO_TYPE|GP_FILE_INFO_MTIME;
	info->file.size   = ob->oi.ObjectSize;

	if (params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) {
		info->file.fields |= GP_FILE_INFO_STATUS;
		if (ob->canon_flags & 0x20)
			info->file.status = GP_FILE_STATUS_NOT_DOWNLOADED;
		else
			info->file.status = GP_FILE_STATUS_DOWNLOADED;
	}

	/* MTP playlists have their own size calculation */
	if (is_mtp_capable (camera) &&
	    (ob->oi.ObjectFormat == PTP_OFC_MTP_AbstractAudioVideoPlaylist)) {
		int contentlen;
		CR (mtp_get_playlist_string (camera, handle, NULL, &contentlen));
		info->file.size = contentlen;
	}

	strcpy_mime (info->file.type, params->deviceinfo.VendorExtensionID, ob->oi.ObjectFormat);
	if (ob->oi.ModificationDate != 0) {
		info->file.mtime = ob->oi.ModificationDate;
	} else {
		info->file.mtime = ob->oi.CaptureDate;
	}

	switch (ob->oi.ProtectionStatus) {
	case PTP_PS_NoProtection:
		info->file.fields	|= GP_FILE_INFO_PERMISSIONS;
		info->file.permissions	 = GP_FILE_PERM_READ|GP_FILE_PERM_DELETE;
		break;
	case PTP_PS_ReadOnly:
		info->file.fields	|= GP_FILE_INFO_PERMISSIONS;
		info->file.permissions	 = GP_FILE_PERM_READ;
		break;
	default:
		GP_LOG_E ("mapping protection to gp perm failed, prot is %x", ob->oi.ProtectionStatus);
		break;
	}

	/* if object is an image */
	if ((ob->oi.ObjectFormat & 0x0800) != 0) {
		info->preview.fields = 0;
		strcpy_mime(info->preview.type, params->deviceinfo.VendorExtensionID, ob->oi.ThumbFormat);
		if (strlen(info->preview.type)) {
			info->preview.fields |= GP_FILE_INFO_TYPE;
		}
		if (ob->oi.ThumbSize) {
			info->preview.size   = ob->oi.ThumbSize;
			info->preview.fields |= GP_FILE_INFO_SIZE;
		}
		if (ob->oi.ThumbPixWidth) {
			info->preview.width  = ob->oi.ThumbPixWidth;
			info->preview.fields |= GP_FILE_INFO_WIDTH;
		}
		if (ob->oi.ThumbPixHeight) {
			info->preview.height  = ob->oi.ThumbPixHeight;
			info->preview.fields |= GP_FILE_INFO_HEIGHT;
		}
		if (ob->oi.ImagePixWidth) {
			info->file.width  = ob->oi.ImagePixWidth;
			info->file.fields |= GP_FILE_INFO_WIDTH;
		}
		if (ob->oi.ImagePixHeight) {
			info->file.height  = ob->oi.ImagePixHeight;
			info->file.fields |= GP_FILE_INFO_HEIGHT;
		}
	}
	return (GP_OK);
}

static int
make_dir_func (CameraFilesystem *fs, const char *folder, const char *foldername,
	       void *data, GPContext *context)
{
	Camera *camera = data;
	PTPObjectInfo oi;
	uint32_t parent;
	uint32_t storage;
	uint32_t handle;
	PTPParams* params = &camera->pl->params;

	if (!strcmp (folder, "/special"))
		return GP_ERROR_NOT_SUPPORTED;

	SET_CONTEXT_P(params, context);
	camera->pl->checkevents = TRUE;

	memset(&oi, 0, sizeof (PTPObjectInfo));
	CR (find_storage_and_handle_from_path(params, folder, &storage, &parent));

	/* if you desire to make dir in 'root' folder, you have to use
	 * 0xffffffff instead of 0x00000000 (which means responder decide).
	 */
	if (parent==PTP_HANDLER_ROOT) parent=PTP_HANDLER_SPECIAL;

	handle = folder_to_handle (params, foldername, storage, parent, NULL);
	if (handle != PTP_HANDLER_SPECIAL)
		return GP_ERROR_DIRECTORY_EXISTS;

	oi.Filename=(char *)foldername;

	oi.ObjectFormat=PTP_OFC_Association;
	oi.ProtectionStatus=PTP_PS_NoProtection;
	oi.AssociationType=PTP_AT_GenericFolder;

	if ((params->deviceinfo.VendorExtensionID == PTP_VENDOR_EASTMAN_KODAK) &&
		(ptp_operation_issupported(params, PTP_OC_EK_SendFileObjectInfo))
	){
		C_PTP_REP (ptp_ek_sendfileobjectinfo (params, &storage, &parent, &handle, &oi));
	} else if (ptp_operation_issupported(params, PTP_OC_SendObjectInfo)) {
		C_PTP_REP (ptp_sendobjectinfo (params, &storage, &parent, &handle, &oi));
	} else {
		GP_LOG_D ("The device does not support creating a folder.");
		return GP_ERROR_NOT_SUPPORTED;
	}
	/* update internal structures */
	C_PTP (ptp_add_object_to_cache(params, handle));
	return GP_OK;
}

static int
storage_info_func (CameraFilesystem *fs,
		CameraStorageInformation **sinfos,
		int *nrofsinfos,
		void *data, GPContext *context
) {
	Camera *camera 		= data;
	PTPParams *params 	= &camera->pl->params;
	PTPStorageInfo		si;
	PTPStorageIDs		sids = {0};
	unsigned int		i,n;
	CameraStorageInformation*sif;

	if (!ptp_operation_issupported (params, PTP_OC_GetStorageIDs))
		return (GP_ERROR_NOT_SUPPORTED);

	SET_CONTEXT_P(params, context);
	C_PTP (ptp_getstorageids (params, &sids));
	n = 0;
	C_MEM (*sinfos = calloc (sids.len, sizeof (CameraStorageInformation)));
	for (i = 0; i<sids.len; i++) {
		sif = (*sinfos)+n;

		C_PTP (ptp_getstorageinfo (params, sids.val[i], &si));
		sif->fields |= GP_STORAGEINFO_BASE;
		sprintf (sif->basedir, "/"STORAGE_FOLDER_PREFIX"%08x", sids.val[i]);

		if (si.VolumeLabel && strlen(si.VolumeLabel)) {
			sif->fields |= GP_STORAGEINFO_LABEL;
			strcpy (sif->label, si.VolumeLabel);
		}
		if (si.StorageDescription && strlen(si.StorageDescription)) {
			sif->fields |= GP_STORAGEINFO_DESCRIPTION;
			strcpy (sif->description, si.StorageDescription);
		}
		sif->fields |= GP_STORAGEINFO_STORAGETYPE;
		switch (si.StorageType) {
		case PTP_ST_Undefined:    sif->type = GP_STORAGEINFO_ST_UNKNOWN; break;
		case PTP_ST_FixedROM:     sif->type = GP_STORAGEINFO_ST_FIXED_ROM; break;
		case PTP_ST_FixedRAM:     sif->type = GP_STORAGEINFO_ST_FIXED_RAM; break;
		case PTP_ST_RemovableRAM: sif->type = GP_STORAGEINFO_ST_REMOVABLE_RAM; break;
		case PTP_ST_RemovableROM: sif->type = GP_STORAGEINFO_ST_REMOVABLE_ROM; break;
		default:
			GP_LOG_D ("unknown storagetype 0x%x", si.StorageType);
			sif->type = GP_STORAGEINFO_ST_UNKNOWN;
			break;
		}
		sif->fields |= GP_STORAGEINFO_ACCESS;
		switch (si.AccessCapability) {
		case PTP_AC_ReadWrite:                     sif->access = GP_STORAGEINFO_AC_READWRITE; break;
		case PTP_AC_ReadOnly:                      sif->access = GP_STORAGEINFO_AC_READONLY; break;
		case PTP_AC_ReadOnly_with_Object_Deletion: sif->access = GP_STORAGEINFO_AC_READONLY_WITH_DELETE; break;
		default:
			GP_LOG_D ("unknown accesstype 0x%x", si.AccessCapability);
			sif->access = GP_STORAGEINFO_AC_READWRITE;
			break;
		}
		sif->fields |= GP_STORAGEINFO_FILESYSTEMTYPE;
		switch (si.FilesystemType) {
		default:
		case PTP_FST_Undefined:           sif->fstype = GP_STORAGEINFO_FST_UNDEFINED; break;
		case PTP_FST_GenericFlat:         sif->fstype = GP_STORAGEINFO_FST_GENERICFLAT; break;
		case PTP_FST_GenericHierarchical: sif->fstype = GP_STORAGEINFO_FST_GENERICHIERARCHICAL; break;
		case PTP_FST_DCF:                 sif->fstype = GP_STORAGEINFO_FST_DCF; break;
		}
		if (si.MaxCapability != 0xffffffff) {
			sif->fields |= GP_STORAGEINFO_MAXCAPACITY;
			sif->capacitykbytes = si.MaxCapability / 1024;
		}
		if (si.FreeSpaceInBytes != 0xffffffff) {
			sif->fields |= GP_STORAGEINFO_FREESPACEKBYTES;
			sif->freekbytes = si.FreeSpaceInBytes / 1024;
		}
		if (si.FreeSpaceInImages != 0xffffffff) {
			sif->fields |= GP_STORAGEINFO_FREESPACEIMAGES;
			sif->freeimages = si.FreeSpaceInImages;
		}
		free (si.StorageDescription);
		free (si.VolumeLabel);

		n++;
	}
	free_array (&sids);
	*nrofsinfos = n;
	return (GP_OK);
}

static void
log_objectinfo(PTPParams *params, PTPObjectInfo *oi) {
	GP_LOG_D ("ObjectInfo for '%s':", oi->Filename);
	GP_LOG_D ("  ObjectHandle: 0x%08x", oi->Handle);
	GP_LOG_D ("  StorageID: 0x%08x", oi->StorageID);
	GP_LOG_D ("  ObjectFormat: 0x%04x", oi->ObjectFormat);
	GP_LOG_D ("  ProtectionStatus: 0x%04x", oi->ProtectionStatus);
	GP_LOG_D ("  ObjectSize: %ld", (unsigned long)oi->ObjectSize);
	GP_LOG_D ("  ThumbFormat: 0x%04x", oi->ThumbFormat);
	GP_LOG_D ("  ThumbSize: %d", oi->ThumbSize);
	GP_LOG_D ("  ThumbPixWidth: %d", oi->ThumbPixWidth);
	GP_LOG_D ("  ThumbPixHeight: %d", oi->ThumbPixHeight);
	GP_LOG_D ("  ImagePixWidth: %d", oi->ImagePixWidth);
	GP_LOG_D ("  ImagePixHeight: %d", oi->ImagePixHeight);
	GP_LOG_D ("  ImageBitDepth: %d", oi->ImageBitDepth);
	GP_LOG_D ("  ParentObject: 0x%08x", oi->ParentObject);
	GP_LOG_D ("  AssociationType: 0x%04x", oi->AssociationType);
	GP_LOG_D ("  AssociationDesc: 0x%08x", oi->AssociationDesc);
	GP_LOG_D ("  SequenceNumber: 0x%08x", oi->SequenceNumber);
	GP_LOG_D ("  ModificationDate: 0x%08lx", (unsigned long)oi->ModificationDate);
	GP_LOG_D ("  CaptureDate: 0x%08lx", (unsigned long)oi->CaptureDate);
}

static CameraFilesystemFuncs fsfuncs = {
	.file_list_func		= file_list_func,
	.folder_list_func	= folder_list_func,
	.get_info_func		= get_info_func,
	.set_info_func		= set_info_func,
	.get_file_func		= get_file_func,
	.read_file_func		= read_file_func,
	.del_file_func		= delete_file_func,
	.put_file_func		= put_file_func,
	.make_dir_func		= make_dir_func,
	.remove_dir_func	= remove_dir_func,
	.storage_info_func	= storage_info_func
};

/* Observational reconciliation after SessionAlreadyOpened on a research
 * Pentax body: a previous process may have left vendor mode enabled, PC
 * live view running, or an exposure/candidate in flight. Observe only —
 * never reset state that could destroy an in-flight user exposure
 * (issue #33). */
static int
pentax_reconcile_reused_session (PTPParams *params, GPContext *context)
{
	unsigned char *data = NULL;
	unsigned int size = 0;
	PTPPropValue value;
	int live_view_idle = 0;
	uint16_t conditions_rc;

	/* positive_evidence: some observation positively showed another owner or an
	 * outstanding output (live view active, unsafe activity flags, an active
	 * exposure, a pending transfer candidate). conditions_unknown: GetAllConditions
	 * could not be read at all. Only the second case may be recovered by
	 * reconnecting blind; see pentax_recover_stale_session(). */
	int positive_evidence = 0;
	int conditions_unknown = 0;
	PentaxReconcileDecision decision = PENTAX_RECONCILE_UNREADABLE;

	params->pentax.green_pre_enable_unknown = 0;
	GP_LOG_D ("Observing Pentax camera state at session initialization");
	gp_context_status (context,
		_("Observing Pentax camera state."));

	/* Only PC-LV-capable bodies expose the LV-mode property (IT2 gates it the
	 * same way). On models without PC-LV support (K-1 II family) the property
	 * is a null placeholder that can never be read; treating that unreadable
	 * read as positive evidence of another owner armed recovery-required on
	 * every cold session and the body then refused electronic focus drive
	 * (issue #171). For those models LV state is not-applicable here: the
	 * GetAllConditions observation below still decides idle/unsafe. */
	if (pentax_model_supports_pc_live_view (params->pentax.model_no)) {
		if (PTP_RC_OK == ptp_getdevicepropvalue (params,
				PTP_DPC_PENTAX_UsbLiveViewMode, &value, PTP_DTC_UINT8)) {
			params->pentax.live_view_original_value = value.u8;
			params->pentax.live_view_original_valid = 1;
			live_view_idle = (value.u8 == 0);
			if (value.u8 == 1) {
				params->inliveview = 1;
				positive_evidence = 1;
				GP_LOG_D ("reconciliation: PC live view is active; "
					"original d035=%u recorded", value.u8);
			}
		} else {
			/* An unreadable LV-mode property on a PC-LV-capable body is
			 * unknown, not idle. Deliberately NOT treated as recoverable:
			 * the documented reconnect applies to an unreadable
			 * GetAllConditions, and a blind close/reset here could drop a
			 * live view another client is still using. */
			positive_evidence = 1;
			GP_LOG_E ("reconciliation: could not read d035");
		}
	} else {
		/* Not-applicable counts as idle for this observation: there is no
		 * PC-LV property to be active, and the conditions read below is
		 * the sole idle/unsafe decider. Without this, live_view_idle
		 * stays 0 and reconcile reports not-idle on every K-1 II
		 * session regardless of conditions. */
		live_view_idle = 1;
		GP_LOG_D ("reconciliation: model %u has no PC-LV property; "
			"LV state not applicable", params->pentax.model_no);
	}

	conditions_rc = ptp_pentax_get_all_conditions (params, &data, &size);
	if (conditions_rc == PTP_RC_OK) {
		uint32_t candidate = 0;

		decision = pentax_reconcile_conditions (data, size, &candidate);
		switch (decision) {
		case PENTAX_RECONCILE_UNSAFE:
			GP_LOG_E ("reconciliation: camera is in an unsafe "
				"activity state (flags 0x%08x, op state %u); "
				"refusing capture until idle",
				pentax_get_u32le (data + 104),
				pentax_get_u32le (data + 24));
			params->pentax.recovery_required = 1;
			/* Positively observed busy: a blind reconnect must never clear this. */
			positive_evidence = 1;
			break;
		case PENTAX_RECONCILE_STALE_CANDIDATE:
			GP_LOG_D ("reconciliation: stale transfer candidate %u "
				"present; capture will recover or refuse it",
				candidate);
			params->pentax.candidate_handle = candidate;
			/* An unowned output exists. Never clear blind. */
			positive_evidence = 1;
			break;
		case PENTAX_RECONCILE_UNREADABLE:
			GP_LOG_E ("reconciliation: GetAllConditions unreadable; "
				"marking session recovery-required");
			params->pentax.recovery_required = 1;
			/* Short payload: state unknown, not observed busy. */
			conditions_unknown = 1;
			break;
		default: /* IDLE */
			break;
		}
	} else {
		/* IT2 Connect enables vendor mode before reading conditions.
		 * Keep the recovery barrier, but distinguish the observed K-1 II
		 * pre-enable refusal from a busy body or a transport failure. */
		params->pentax.green_pre_enable_unknown =
			conditions_rc == PTP_RC_UnknownVendorCode &&
			params->pentax.model_no == PENTAX_MODEL_K1_MARK_II &&
			params->pentax.usb_product == 0x0183 && live_view_idle &&
			!positive_evidence && !params->pentax.vendor_mode_enabled &&
			!params->pentax.recovery_required && !params->pentax.capture_output_pending;
		GP_LOG_E ("reconciliation: GetAllConditions unreadable; "
			"marking session recovery-required");
		params->pentax.recovery_required = 1;
		/* The transport answered nothing. State is unknown, not busy.
		 * This is the branch that deadlocks stale-session recovery. */
		conditions_unknown = 1;
	}
	free (data);

	/* Record why a barrier exists so pentax_recover_stale_session() can tell an
	 * unobservable session from one that is positively busy. Only the former may
	 * be recovered by reconnecting; positive evidence of another owner always
	 * keeps the refusal. This never clears recovery_required. */
	params->pentax.recovery_conditions_unreadable =
		(conditions_unknown && !positive_evidence) ? 1 : 0;

	/* Neither observation proves vendor-mode ownership (issue #30).
	 * In particular an unreadable probe must not clear an unknown state.
	 * Idle here means both observations succeeded, with no live view or
	 * pending transfer; it is not permission to clear a prior barrier. */
	return live_view_idle && decision == PENTAX_RECONCILE_IDLE;
}

/* Opt-in recovery of a session whose state cannot be observed at all.
 *
 * Default OFF: with the variable unset or anything other than "1", stale-session
 * recovery behaves exactly as it always has and refuses when conditions are
 * unreadable, so a release build is unchanged.
 *
 * The fault this addresses is circular. docs/pentax/CAPTURE-RECOVERY.md records
 * the recovery for "GetAllConditions failed / short payload" as restoring a
 * readable PTP session, but pentax_recover_stale_session() demanded a readable
 * observation *before* it would perform the close/reset/reopen that restores one.
 * A session left resident by a killed appliance process answers nothing, so the
 * precondition could never be satisfied and the camera stayed dead until reboot.
 * Field logs show this recurring: v104 K-1 II liveview, v117 K-1 II regression and
 * the 2026-11-30 K-3 III dead-camera round all contain
 * "Pentax state is busy or unknown; refusing session close and USB reset."
 *
 * Safety is preserved in two ways. Only an *unreadable* observation is accepted;
 * positive evidence of another owner -- unsafe activity flags, an active
 * exposure, a pending transfer candidate, live view in use -- still refuses, so
 * no unowned output can be discarded and no shutter is replayed. And the capture
 * barrier itself stays armed: recovery_required is not cleared here, so strict
 * admission still refuses InitiateCapture until a fresh complete probe proves the
 * body idle. What this changes is that the session becomes usable again instead
 * of needing a reboot.
 */
static int
pentax_recover_unreadable_session_enabled (void)
{
	const char *e = getenv ("LIBGPHOTO2_PENTAX_RECOVER_UNREADABLE_SESSION");
	return e && !strcmp (e, "1");
}

/* The core unloads the camlib without calling camera_exit after failed init.
 * Release our host allocations without issuing cleanup PTP commands against
 * a possibly busy/unowned session. Never turn the original failure into OK. */
static int
pentax_failed_session_init (Camera *camera, int result)
{
	PTPParams *params = &camera->pl->params;
	ptp_free_params (params);
#if defined(HAVE_ICONV) && defined(HAVE_LANGINFO_H)
	if (params->cd_ucs2_to_locale != (iconv_t)-1) iconv_close (params->cd_ucs2_to_locale);
	if (params->cd_locale_to_ucs2 != (iconv_t)-1) iconv_close (params->cd_locale_to_ucs2);
#endif
	if (camera->port->type == GP_PORT_PTPIP)
		ptp_ptpip_disconnect (params);
	ptp_context_set (params->data, NULL);
	free (params->data);
	free (camera->pl);
	camera->pl = NULL;
	return result;
}

/* This is the existing appliance reconnect sequence, not an IT2 command
 * sequence or a diagnostic reset. Only camera_init, reached after the core
 * successfully opens/claims the USB interface, may call it. PTP/IP and SCSI
 * do not provide that ownership invariant here and are refused. */
static int
pentax_recover_stale_session (Camera *camera, GPContext *context, uint32_t sessionid)
{
	PTPParams *params = &camera->pl->params;
	uint16_t ret;
	int result;
	int observed_idle;
	int unreadable_recovery = 0;
	/* A barrier that was already armed before this recovery attempt may have
	 * come from positive evidence in an earlier call, which the flag cannot
	 * distinguish. Such a barrier is never discharged here: idle must not erase
	 * an earlier barrier. */
	int pre_armed = params->pentax.recovery_required;

	if (camera->port->type != GP_PORT_USB) {
		params->pentax.recovery_required = 1;
		gp_context_error (context, _("Pentax session recovery requires exclusive USB ownership."));
		return GP_ERROR_CAMERA_BUSY;
	}
	observed_idle = pentax_reconcile_reused_session (params, context);
	if (!observed_idle || params->pentax.recovery_required) {
		params->pentax.recovery_required = 1;
		/* A session whose conditions could not be read at all is unknown, not
		 * observed busy. docs/pentax/CAPTURE-RECOVERY.md gives the recovery for
		 * that case as restoring a readable PTP session -- which is precisely the
		 * close/reset/reopen below. This gate used to demand a readable session
		 * before performing it, so the two could never both hold and the camera
		 * stayed dead until a reboot. Proceed only when nothing positively
		 * indicated another owner, and only when explicitly opted in.
		 * recovery_required stays armed either way: capture remains refused until
		 * a fresh complete probe proves the body idle, so no unowned output can be
		 * discarded and no shutter is replayed. */
		if (!params->pentax.recovery_conditions_unreadable ||
		    !pentax_recover_unreadable_session_enabled ()) {
			gp_context_error (context, _("Pentax state is busy or unknown; refusing session close and USB reset."));
			return GP_ERROR_CAMERA_BUSY;
		}
		unreadable_recovery = 1;
		GP_LOG_E ("reconciliation: conditions unreadable and no positive evidence "
			"of another owner; reconnecting to restore a readable session "
			"(capture stays refused until a fresh probe proves idle)");
	}

	/* Preserve the evidenced idle close/reset/reopen ordering. Stop on the
	 * first failure, never reset after a failed close or adopt a failed open. */
	ret = ptp_closesession (params);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	result = gp_port_reset (camera->port);
	if (result < GP_OK)
		return result;
	sleep (2);
	ret = ptp_opensession (params, sessionid);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);

	/* A reopened session is not proof of camera quiescence. Do not clear
	 * earlier evidence or send vendor enable following a failed observation. */
	observed_idle = pentax_reconcile_reused_session (params, context);
	if (!observed_idle || params->pentax.recovery_required) {
		/* The reconnect may itself have restored a readable session. When the
		 * fresh observation proves the body idle and live view is not in use, and
		 * recovery_required was armed only because conditions could not be read
		 * before the reconnect, that barrier is discharged -- the same rule the
		 * capture path applies via pentax_recovery_probe_can_clear(). Without this
		 * the reconnect would succeed but camera_init would still fail, leaving the
		 * camera unusable. Anything positively observed (unsafe activity, a pending
		 * candidate, live view in use, an outstanding output obligation) keeps the
		 * refusal, a barrier that was already armed before this attempt keeps it, and
		 * a session that is still unreadable after reconnect also keeps it, so this
		 * never loops. */
		if (pre_armed || !unreadable_recovery || !observed_idle ||
		    params->pentax.recovery_conditions_unreadable ||
		    params->pentax.capture_output_pending) {
			params->pentax.recovery_required = 1;
			gp_context_error (context, _("Pentax state after reconnect is busy or unknown; refusing initialization."));
			return GP_ERROR_CAMERA_BUSY;
		}
		params->pentax.recovery_required = 0;
		GP_LOG_E ("reconciliation: session readable and camera idle after "
			"reconnect; recovery barrier discharged");
	}
	return GP_OK;
}

int
camera_init (Camera *camera, GPContext *context)
{
	CameraAbilities a;
	unsigned int i;
	int ret, tries = 0;
	PTPParams *params;
	char *curloc, *camloc;
	GPPortSettings	settings;
	uint32_t	sessionid;
	char		buf[20];
	int 		start_timeout = USB_START_TIMEOUT;
	int 		canon_start_timeout = USB_CANON_START_TIMEOUT;
	int		pentax_candidate;

	gp_port_get_settings (camera->port, &settings);
	/* Make sure our port is either USB or PTP/IP. */
	if (	(camera->port->type != GP_PORT_USB)	&&
		(camera->port->type != GP_PORT_PTPIP)	&&
		(camera->port->type != GP_PORT_USB_SCSI)
	) {
		gp_context_error (context, _("Currently, PTP is only implemented for "
			"USB and PTP/IP cameras currently, port type %x"), camera->port->type);
		return (GP_ERROR_UNKNOWN_PORT);
	}

	camera->functions->about = camera_about;
	camera->functions->exit = camera_exit;
	camera->functions->trigger_capture = camera_trigger_capture;
	camera->functions->capture = camera_capture;
	camera->functions->capture_preview = camera_capture_preview;
	camera->functions->summary = camera_summary;
	camera->functions->get_config = camera_get_config;
	camera->functions->get_single_config = camera_get_single_config;
	camera->functions->set_single_config = camera_set_single_config;
	camera->functions->set_config = camera_set_config;
	camera->functions->list_config = camera_list_config;
	camera->functions->wait_for_event = camera_wait_for_event;
  camera->functions->get_extra_capture_files = camera_get_extra_capture_files;
	C_MEM (camera->pl = calloc (1, sizeof (CameraPrivateLibrary)));
	params = &camera->pl->params;
	params->debug_func = ptp_debug_func;
	params->error_func = ptp_error_func;
	C_MEM (params->data = calloc (1, sizeof (PTPData)));
	ptp_context_owner_init (params->data);
	((PTPData *) params->data)->camera = camera;
	params->byteorder = PTP_DL_LE;
	if (params->byteorder == PTP_DL_LE)
		camloc = "UCS-2LE";
	else
		camloc = "UCS-2BE";

	gp_camera_get_abilities(camera, &a);
	pentax_candidate = (a.usb_vendor == 0x25fb) &&
		pentax_pid_is_research_capable (a.usb_product);

#if defined(HAVE_ICONV) && defined(HAVE_LANGINFO_H)
	curloc = nl_langinfo (CODESET);
	if (!curloc) curloc="UTF-8";
	params->cd_ucs2_to_locale = iconv_open(curloc, camloc);
	params->cd_locale_to_ucs2 = iconv_open(camloc, curloc);
	if ((params->cd_ucs2_to_locale == (iconv_t) -1) ||
	    (params->cd_locale_to_ucs2 == (iconv_t) -1)) {
		GP_LOG_E ("Failed to create iconv converter.");
		/* we can fallback */
		/*return (GP_ERROR_OS_FAILURE);*/
	}
#endif

	for (i = 0; i<ARRAYSIZE(models); i++) {
		if ((a.usb_vendor == models[i].usb_vendor) &&
		    (a.usb_product == models[i].usb_product)) {
			params->device_flags = models[i].device_flags;
			break;
		}
		/* do not run the funny MTP stuff on the cameras for now */
		params->device_flags |= DEVICE_FLAG_BROKEN_MTPGETOBJPROPLIST_ALL;
		params->device_flags |= DEVICE_FLAG_BROKEN_MTPGETOBJPROPLIST;
	}
	/* map the libmtp flags to ours. Currently its just 1 flag. */
	for (i = 0; i<ARRAYSIZE(mtp_models); i++) {
		if ((a.usb_vendor == mtp_models[i].usb_vendor) &&
		    (a.usb_product == mtp_models[i].usb_product)) {
			params->device_flags = mtp_models[i].flags;
			break;
		}
	}


	switch (camera->port->type) {
	case GP_PORT_USB:
		params->sendreq_func	= ptp_usb_sendreq;
		params->senddata_func	= ptp_usb_senddata;
		params->getresp_func	= ptp_usb_getresp;
		params->getdata_func	= ptp_usb_getdata;
		params->event_wait	= ptp_usb_event_wait;
		params->event_check	= ptp_usb_event_check;
		params->event_check_queue	= ptp_usb_event_check_queue;
		params->cancelreq_func	= ptp_usb_control_cancel_request;
		params->maxpacketsize 	= settings.usb.maxpacketsize;
		GP_LOG_D ("maxpacketsize %d", settings.usb.maxpacketsize);
		if (params->device_flags & DEVICE_FLAG_OLYMPUS_XML_WRAPPED) {
#ifdef HAVE_LIBXML2
			GP_LOG_D ("Entering Olympus USB Mass Storage XML Wrapped Mode.\n");
			olympus_setup (params);
#else
			gp_context_error (context, _("Olympus wrapped XML support is currently only available with libxml2 support built in."));				\
			return GP_ERROR;
#endif
		}
		break;
	case GP_PORT_PTPIP: {
		GPPortInfo	info;
		char 		*xpath;

#if defined(HAVE_LIBWS232) && defined(WIN32)
		WORD wsaVersionWanted = MAKEWORD(1, 1);
		WSADATA wsaData;
		if (WSAStartup(wsaVersionWanted, &wsaData)) {
			GP_LOG_E("WSAStartup failed.");
			return GP_ERROR;
		}
#endif

		ret = gp_port_get_info (camera->port, &info);
		if (ret != GP_OK) {
			GP_LOG_E ("Failed to get port info?");
			return ret;
		}
		gp_port_info_get_path (info, &xpath);

		if (strstr(a.model,"Fuji")) {
			ret = ptp_fujiptpip_connect (params, xpath);
			if (ret != GP_OK) {
				GP_LOG_E ("Failed to connect.");
				return ret;
			}
			params->sendreq_func	= ptp_fujiptpip_sendreq;
			params->senddata_func	= ptp_fujiptpip_senddata;
			params->getresp_func	= ptp_fujiptpip_getresp;
			params->getdata_func	= ptp_fujiptpip_getdata;
			params->event_wait	= ptp_fujiptpip_event_wait;
			params->event_check	= ptp_fujiptpip_event_check;
			params->event_check_queue	= ptp_fujiptpip_event_check_queue;
		} else {
			ret = ptp_ptpip_connect (params, xpath);
			if (ret != GP_OK) {
				GP_LOG_E ("Failed to connect.");
				return ret;
			}
			params->sendreq_func	= ptp_ptpip_sendreq;
			params->senddata_func	= ptp_ptpip_senddata;
			params->getresp_func	= ptp_ptpip_getresp;
			params->getdata_func	= ptp_ptpip_getdata;
			params->event_wait	= ptp_ptpip_event_wait;
			params->event_check	= ptp_ptpip_event_check;
			params->event_check_queue	= ptp_ptpip_event_check_queue;
		}
		break;
	}
	default:
		break;
	}
	if (!params->maxpacketsize)
		params->maxpacketsize = 64; /* assume USB 1.0 */

	/* Read configurable timeouts */
#define XT(val,def) 					\
	if ((GP_OK == gp_setting_get("ptp2",#val,buf)))	\
		sscanf(buf, "%d", &val);		\
	if (!val) val = def;
	XT(normal_timeout,USB_NORMAL_TIMEOUT);
	XT(capture_timeout,USB_TIMEOUT_CAPTURE);

	/* Choose a shorter timeout on initial setup to avoid
	 * having the user wait too long.
	 */
	if (a.usb_vendor == 0x4a9) { /* CANON */
		/* our special canon friends get a shorter timeout, sinc ethey
		 * occasionally need 2 retries. */
		XT(canon_start_timeout,USB_CANON_START_TIMEOUT);
		CR (gp_port_set_timeout (camera->port, canon_start_timeout));
	} else {
		XT(start_timeout,USB_START_TIMEOUT);
		CR (gp_port_set_timeout (camera->port, start_timeout));
	}
#undef XT
	if ((GP_OK == gp_setting_get("ptp2","cachetime",buf))) {
		sscanf(buf, "%d", &params->cachetime);
		GP_LOG_D("read cachetime %d", params->cachetime);
	} else {
		params->cachetime = 2; /* 2 seconds */
	}

	/* Establish a connection to the camera */
	SET_CONTEXT(camera, context);

	tries = 0;
	sessionid = 1;
	while (1) {
		ret = LOG_ON_PTP_E (ptp_opensession (params, sessionid));
		if (ret == PTP_RC_OK)
			break;
		if (ret == PTP_RC_SessionAlreadyOpened) {
			/* A previous process still owns the session. For
			 * research Pentax bodies observe leftover state
			 * before treating this as a fresh start (issue #33). */
			if (pentax_candidate) {
				gp_context_status (context, _("The camera reported an already open Pentax session."));
				ret = pentax_recover_stale_session (camera, context, sessionid);
				if (ret < GP_OK)
					return pentax_failed_session_init (camera, ret);
			}
			break;
		}

		tries++;
		if (pentax_candidate)
			gp_context_error (context,
				_("Pentax init stage OpenSession attempt %d, session %u, returned 0x%04x."),
				tries, sessionid, ret);

		if (ret==PTP_RC_InvalidTransactionID) {
			sessionid++;
			/* Try a couple sessionids starting with 1 */
			if (tries < 10)
				continue;

			if (!pentax_candidate && tries < 11 && camera->port->type == GP_PORT_USB) {
				/* Try whacking PTP device */
				ptp_usb_control_device_reset_request (&camera->pl->params);
				sessionid = 1;
				continue;
			}
		} else if (pentax_candidate &&
			pentax_session_error_needs_close_reset (ret, tries)) {
			/* Transport errors do not establish idle state or ownership.
			 * Apply the same observation barrier as SessionAlreadyOpened. */
			ret = pentax_recover_stale_session (camera, context, sessionid);
			if (ret < GP_OK)
				return pentax_failed_session_init (camera, ret);
			break;
		} else if (!pentax_candidate && ((ret == PTP_ERROR_RESP_EXPECTED) ||
			   (ret == PTP_ERROR_IO) || (ret == 0x02fa))) {
			/* Preserve generic-camera historical recovery. */
			if (tries < 3 && camera->port->type == GP_PORT_USB)
				ptp_usb_control_device_reset_request (params);
		}

		if (tries < 3)
			continue;

		/* FIXME: deviceinfo is not read yet ... (see macro)*/
		if (pentax_candidate)
			return pentax_failed_session_init (camera, translate_ptp_result (ret));
		C_PTP_REP (ret);
	}
	/* We have cameras where a response takes 15 seconds(!), so make
	 * post init timeouts longer */
	CR (gp_port_set_timeout (camera->port, normal_timeout));

	if (params->device_flags & DEVICE_FLAG_OLYMPUS_XML_WRAPPED) {
		unsigned char	*data;
		unsigned int	len;
		PTPObjectInfo	oi;
		uint32_t	parenthandle,storagehandle, handle;

		GP_LOG_D ("Sending empty XDISCVRY.X3C file to camera ... ");

		storagehandle = 0x80000001;
		parenthandle = 0;
		handle = 0;

		memset (&oi, 0, sizeof (oi));
		oi.ObjectFormat = PTP_OFC_Script;
		oi.StorageID    = 0x80000001;
		oi.Filename     = "XDISCVRY.X3C";
		oi.ObjectSize   = 0;
		C_PTP_REP (ptp_sendobjectinfo (params, &storagehandle, &parenthandle, &handle, &oi));

		GP_LOG_D ("olympus getcameraid\n");
		C_PTP_REP (ptp_olympus_getcameraid (params, &data, &len));

		GP_LOG_D ("olympus setcameracontrolmode\n");
		C_PTP_REP (ptp_olympus_setcameracontrolmode (params, 1));

		GP_LOG_D ("olympus opensession\n");
		C_PTP_REP (ptp_olympus_opensession (params, &data, &len));
	}

#if 1
	/* Special fuji wlan init code */
	if ((camera->port->type == GP_PORT_PTPIP)  && strstr(a.model,"Fuji")) {
		PTPPropValue	propval;
		GPPortInfo	info;
		char 		*xpath;

		ret = gp_port_get_info (camera->port, &info);
		if (ret != GP_OK) {
			GP_LOG_E ("Failed to get port info?");
			return ret;
		}
		gp_port_info_get_path (info, &xpath);

		params->byteorder = PTP_DL_LE;

		propval.u16 = 5;
		C_PTP_REP (ptp_setdevicepropvalue(params, PTP_DPC_FUJI_InitSequence, &propval, PTP_DTC_UINT16));

		/* We send back the version we get from the camera */
		C_PTP_REP (ptp_getdevicepropvalue(params, PTP_DPC_FUJI_AppVersion, &propval, PTP_DTC_UINT32));
		GP_LOG_D("FUJI AppVersion is %d", propval.u32);
		C_PTP_REP (ptp_setdevicepropvalue(params, PTP_DPC_FUJI_AppVersion, &propval, PTP_DTC_UINT32));

		C_PTP_REP (ptp_initiateopencapture(params, 0x00000000, 0x00000000)); /* this will get the event queue started */
		ptp_fujiptpip_init_event(params, xpath);
	}
#endif
	/* Seems HP does not like getdevinfo outside of session
	   although it's legal to do so */
	/* get device info */
	ret = ptp_getdeviceinfo (params, &params->deviceinfo);
	if (ret != PTP_RC_OK) {
		if (pentax_candidate)
			gp_context_error (context,
				_("Pentax init stage initial GetDeviceInfo returned 0x%04x."), ret);
		C_PTP_REP (ret);
	}

	print_debug_deviceinfo(params, &params->deviceinfo);

	ret = fixup_cached_deviceinfo (camera, &params->deviceinfo);
	if (ret < GP_OK) {
		if (pentax_candidate)
			gp_context_error (context,
				_("Pentax init stage initial DeviceInfo cache fixup returned %d."), ret);
		return ret;
	}

	print_debug_deviceinfo(params, &params->deviceinfo);
	pentax_identify_supported_model (params, &a);
	params->pentax.delete_object_supported_before_vendor =
		params->pentax.supported_model &&
		params->pentax.model_no == PENTAX_MODEL_K1_MARK_II &&
		ptp_operation_issupported (params, PTP_OC_DeleteObject);

	if (params->pentax.supported_model) {
		/* Reconcile from camera-observed state on every connect,
		 * not only on SessionAlreadyOpened: a previous process may
		 * have left vendor mode enabled or an exposure in flight,
		 * and its in-memory flags died with it (issue #30). */
		pentax_reconcile_reused_session (params, context);
	}

	if (params->pentax.supported_model) {
		uint32_t function_flags = 0;

		ret = ptp_pentax_set_vendor_mode (params,
			params->pentax.model_no, 1,
			params->pentax.vendor_ext_version, &function_flags);
		if (ret == PTP_RC_OK) {
			gp_context_status (context,
				_("Pentax init stage vendor enable succeeded; function flags 0x%08x."),
				function_flags);
			PTPDeviceInfo refreshed = {0};
			uint16_t refresh_ret;

			params->pentax.function_flags = function_flags;
			params->pentax.vendor_mode_enabled = 1;
			params->pentax.vendor_mode_unknown = 0;
			GP_LOG_D ("Pentax vendor mode enabled, function flags 0x%08x",
				function_flags);
			/* K-3 III firmware 2.20 exposes its vendor property list only
			 * after 0x9001 succeeds. Refresh atomically so a failed read keeps
			 * the valid pre-vendor DeviceInfo and rolls the mode back. */
			refresh_ret = ptp_getdeviceinfo (params, &refreshed);
			if (refresh_ret != PTP_RC_OK) {
				uint32_t ignored_flags = 0;
				uint16_t rollback;

				ptp_free_deviceinfo (&refreshed);
				rollback = ptp_pentax_set_vendor_mode (params,
					params->pentax.model_no, 0,
					params->pentax.vendor_ext_version, &ignored_flags);
				if (rollback == PTP_RC_OK) {
					params->pentax.vendor_mode_enabled = 0;
					params->pentax.vendor_mode_unknown = 0;
				} else {
					/* The disable itself failed: the camera
					 * may still be in vendor mode. Do not
					 * claim a known-good state (issue #30). */
					params->pentax.vendor_mode_unknown = 1;
					GP_LOG_E ("Pentax vendor mode rollback failed with 0x%04x; "
						"camera state unknown", rollback);
				}
				params->pentax.function_flags = 0;
				GP_LOG_E ("Pentax post-enable DeviceInfo refresh failed with 0x%04x; vendor mode rolled back",
					refresh_ret);
				gp_context_error (context,
					_("Pentax init stage post-enable GetDeviceInfo returned 0x%04x; vendor mode was rolled back."),
					refresh_ret);
			} else {
				ptp_free_deviceinfo (&params->deviceinfo);
				params->deviceinfo = refreshed;
				ret = fixup_cached_deviceinfo (camera, &params->deviceinfo);
				if (ret < GP_OK) {
					uint32_t ignored_flags = 0;
					uint16_t rollback;

					rollback = ptp_pentax_set_vendor_mode (params,
						params->pentax.model_no, 0,
						params->pentax.vendor_ext_version, &ignored_flags);
					if (rollback == PTP_RC_OK) {
						params->pentax.vendor_mode_enabled = 0;
						params->pentax.vendor_mode_unknown = 0;
					} else {
						params->pentax.vendor_mode_unknown = 1;
						GP_LOG_E ("Pentax vendor mode rollback failed with 0x%04x; "
							"camera state unknown", rollback);
					}
					params->pentax.function_flags = 0;
					return ret;
				}
			}
		} else {
			GP_LOG_E ("Pentax vendor mode enable failed with 0x%04x", ret);
			gp_context_error (context,
				_("Pentax init stage vendor enable returned 0x%04x; "
				  "vendor capture/preview/config are unavailable for this session."),
				ret);
			/* Research-capable bodies advertise capture/preview/
			 * config abilities; continuing in generic PTP would
			 * present a capability contract the runtime cannot
			 * honour (issue #31). */
			if (pentax_candidate)
				return translate_ptp_result (ret);
		}
	}

	switch (params->deviceinfo.VendorExtensionID) {
	case PTP_VENDOR_PENTAX:
		break;
	case PTP_VENDOR_CANON:
#if 0
		if (ptp_operation_issupported(params, PTP_OC_CANON_ThemeDownload)) {
			add_special_file("startimage.jpg",	canon_theme_get, canon_theme_put);
			add_special_file("startsound.wav",	canon_theme_get, canon_theme_put);
			add_special_file("operation.wav",	canon_theme_get, canon_theme_put);
			add_special_file("shutterrelease.wav",	canon_theme_get, canon_theme_put);
			add_special_file("selftimer.wav",	canon_theme_get, canon_theme_put);
		}
#endif

		/* If CHDK is present and enabled, this will go and overwrite the function tables again */
		if (	ptp_operation_issupported(params, PTP_OC_CHDK) &&
			(GP_OK == gp_setting_get("ptp2","chdk",buf)) &&
			!strcmp(buf,"on")
		)
			return chdk_init (camera, context);

		if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_SetRemoteMode)) {
			if (is_canon_eos_m(params)) {
				int mode = 0x15;	/* default for EOS M and newer Powershot SX */

				if (!strcmp(params->deviceinfo.Model,"Canon EOS M6 Mark II")) mode = 0x1;
				if (!strcmp(params->deviceinfo.Model,"Canon PowerShot SX720 HS")) mode = 0x11;
				if (!strcmp(params->deviceinfo.Model,"Canon PowerShot SX600 HS")) mode = 0x11;

				/* according to reporter only needed in config.c part
				if (!strcmp(params->deviceinfo.Model,"Canon PowerShot G5 X")) mode = 0x11;
				*/
				C_PTP (ptp_canon_eos_setremotemode(params, mode));
				/* Setting remote mode changes device info on EOS M2,
				   so have to reget it */
				C_PTP (ptp_getdeviceinfo(&camera->pl->params, &camera->pl->params.deviceinfo));
				print_debug_deviceinfo(params, &params->deviceinfo);
				CR (fixup_cached_deviceinfo (camera, &camera->pl->params.deviceinfo));
				print_debug_deviceinfo(params, &params->deviceinfo);
			} else {
				C_PTP (ptp_canon_eos_setremotemode(params, 1));
			}
		}
		/* enable software setting of the mode dial (ignore potential error) */
		if (ptp_operation_issupported(params, PTP_OC_CANON_SetModeDialDisable)) {
			ptp_canon_setmodedialdisable(params, 1);
		}
		break;
	case PTP_VENDOR_NIKON:
		if (ptp_operation_issupported(params, PTP_OC_NIKON_CurveDownload))
			add_special_file("curve.ntc", nikon_curve_get, nikon_curve_put);
		break;
	case PTP_VENDOR_SONY:
		/* Some Sony cameras expect this before filesytem reading is available. */
		if (camera->port->type == GP_PORT_PTPIP) {
				if (ptp_operation_issupported(params, 0x9280)
					&& ptp_operation_issupported(params, 0x9281)) {
				C_PTP (ptp_sony_9280(params, 0x4,2,2,0,0,1,1));
				C_PTP (ptp_sony_9281(params, 0x4));
			}
		}
		/* Other setup already done in fixup_cached_deviceinfo */
		break;
	case PTP_VENDOR_FUJI:
		CR (camera_prepare_capture (camera, context));
		break;
	case PTP_VENDOR_GP_SIGMAFP:
		if (ptp_operation_issupported(params, 0x9035)) {
			unsigned char *xdata = NULL;
			unsigned int xsize = 0;
			C_PTP (ptp_sigma_fp_9035 (params, &xdata, &xsize));
			GP_LOG_DATA ((char*)xdata, xsize, "9035 output");
			free (xdata);

			C_PTP (ptp_sigma_fp_getcamcansetinfo5 (params, &xdata, &xsize));
			GP_LOG_DATA ((char*)xdata, xsize, "getcamcansetinfo5 output");
			free (xdata);

			C_PTP (ptp_sigma_fp_getdatagroup1 (params, &xdata, &xsize));
			GP_LOG_DATA ((char*)xdata, xsize, "getdatagroup1 output");
			free (xdata);

			C_PTP (ptp_sigma_fp_getdatagroup2 (params, &xdata, &xsize));
			GP_LOG_DATA ((char*)xdata, xsize, "getdatagroup2 output");
			free (xdata);

			C_PTP (ptp_sigma_fp_getdatagroup3 (params, &xdata, &xsize));
			GP_LOG_DATA ((char*)xdata, xsize, "getdatagroup3 output");
			free (xdata);

			C_PTP (ptp_sigma_fp_getdatagroup4 (params, &xdata, &xsize));
			GP_LOG_DATA ((char*)xdata, xsize, "getdatagroup4 output");
			free (xdata);

			C_PTP (ptp_sigma_fp_getdatagroup5 (params, &xdata, &xsize));
			GP_LOG_DATA ((char*)xdata, xsize, "getdatagroup5 output");
			free (xdata);

			C_PTP (ptp_sigma_fp_getdatagroup6 (params, &xdata, &xsize));
			GP_LOG_DATA ((char*)xdata, xsize, "getdatagroup6 output");
			free (xdata);

			C_PTP (ptp_sigma_fp_getcamdatagroupfocus (params, &xdata, &xsize));
			GP_LOG_DATA ((char*)xdata, xsize, "getdatagroupfocus output");
			free (xdata);

			C_PTP (ptp_sigma_fp_getcamdatagroupmovie (params, &xdata, &xsize));
			GP_LOG_DATA ((char*)xdata, xsize, "getdatagroupmovie output");
			free (xdata);
		}
		break;
	case PTP_VENDOR_GP_LEICA:
		if (ptp_operation_issupported(params, PTP_OC_LEICA_LEOpenSession)) {
			PTPDeviceInfo	pdi;

			C_PTP (ptp_leica_leopensession (params, 0));	/* arguments might not be complete */
			C_PTP_REP (ptp_getdeviceinfo (params, &pdi));
			CR (fixup_cached_deviceinfo (camera, &pdi));
			print_debug_deviceinfo(params, &params->deviceinfo);
		}
		break;
	default:
		break;
	}

#if 0
	/* new ptp 1.1 command, implemented in the newer iphone firmware */
	{
		unsigned char *data;
		ptp_getfilesystemmanifest (params, 0x00010001, 0, 0, &data);
	}
#endif

	/* read the root directory to avoid the "DCIM WRONG ROOT" bugs */
	CR (gp_filesystem_set_funcs (camera->fs, &fsfuncs, camera));

	/* initialize the storage ids in Params */
	if ((!params->storageids.len) && (ptp_operation_issupported(params, PTP_OC_GetStorageIDs)))
		ptp_getstorageids(params, &params->storageids);

	if (a.usb_vendor == 0x05ac) {	/* Apple iOS 10.2 hack */
		int 		timeout;
		PTPContainer	event;

		/* Background:
		 * Untrusted computer gets a storage id of 0xfeedface.
		 * Once the ipad user allows / trusts the computer in a popup dialog,
		 * this storage removed and the actual storage is being addded
		 * StoreRemoved 0xfeedface and StoreAdded 0x.... events are seen.
		 */

		/* Wait for a valid storage id , starting with 0x0001???? */
		/* wait for 3 events or 9 seconds at most */
		tries = 3;
		gp_port_get_timeout (camera->port, &timeout);
		gp_port_set_timeout (camera->port, 3000);
		while (tries--) {
			/* 0xfeedface and 0x00000000 seem bad storageid values for iPhones */
			/* The event handling code in ptp.c will refresh the storage list if
			 * it sees the correct events */
			if (params->storageids.len && (
				(params->storageids.val[0] != 0xfeedface) &&
				(params->storageids.val[0] != 0x00000000)
			))
				break;
			C_PTP_REP (ptp_wait_event (params));
			while (ptp_get_one_event (params, &event)) {
				GP_LOG_D ("Initial ptp event 0x%x (param1=%x)", event.Code, event.Param1);
				/* the ptp stack should refresh the storage array */
				if (event.Code == PTP_EC_StoreAdded)
					break;
			}
		}
		gp_port_set_timeout (camera->port, timeout);
	}

	/* initial reading of the root directory of each storage, which serves 2 purposes:
	 * a) the ptp_list_folder caching of root queries depends on this being done once
	 * b) this is needed for some reason for Canons EOS 1500D to not hang
	 */
	if (params->storageids.len == 0) {
		/* if ptp_getstorageids failed or was not available, use the catch-all storageID
		 * (whether this code is ever called is unclear and simply added as a precaution) */

		/* skip ptp_list_folder calls with storage equal to PTP_HANDLER_SPECIAL for sony cameras -
		 * this is not supported on any sony cameras (mode 3 cameras will return a failure - mode 2 will hang) */
		if (params->deviceinfo.VendorExtensionID != PTP_VENDOR_SONY) {
			ptp_list_folder(params, PTP_HANDLER_SPECIAL, PTP_HANDLER_SPECIAL, NULL);
		}
	} else {
		for_each (uint32_t*, psid, params->storageids) {
			if (*psid != 0x80000001)
				ptp_list_folder (params, *psid, PTP_HANDLER_SPECIAL, NULL);
		}
	}

	/* moved down here in case the filesystem needs to first be initialized as the Olympus app does */
	if (params->deviceinfo.VendorExtensionID == PTP_VENDOR_GP_OLYMPUS_OMD) {

		GP_LOG_D ("Initializing Olympus ... ");
		ptp_olympus_init_pc_mode(params);

		/* try to refetch the storage ids, set before only has 0x00000001 */
		free_array (&params->storageids);
		C_PTP (ptp_getstorageids(params, &params->storageids));

		/*
		if(params->storageids.len > 0) { // Olympus app gets storage info for first item, so emulating here
			PTPStorageInfo storageinfo;
			ptp_getstorageinfo(params, params->storageids.val[0], &storageinfo);
		}

		PTPPropValue	propval;
		if (!strncmp(params->deviceinfo.Model,"E-M5",4)) {
			ptp_olympus_init_pc_mode(params);
		}
		ptp_olympus_omd_init(params);
		propval.u16 = 2;
		ptp_setdevicepropvalue(params, 0xD078, &propval, PTP_DTC_UINT16);
		if (!strncmp(params->deviceinfo.Model,"E-M1",4)) {
			propval.u16 = 2; // save to camera's card
			ptp_setdevicepropvalue(params, 0xD0DC, &propval, PTP_DTC_UINT16);
			//propval.u16 = 1;
			//ptp_setdevicepropvalue(params, 0xD052, &propval, PTP_DTC_UINT16);
			ptp_check_event_handle (params, 0);
			ptp_olympus_init_pc_mode(params);
		}
		*/
	}

	SET_CONTEXT(camera, NULL);

	GP_LOG_D("camera_init done\n");
	return GP_OK;
}
