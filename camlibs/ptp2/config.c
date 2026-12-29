/* config.c
 *
 * Copyright (C) 2003-2024 Marcus Meissner <marcus@jet.franken.de>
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
#include "config.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#ifdef WIN32
# include <winsock.h>
#else
# include <sys/socket.h>
# include <netinet/in.h>
# include <arpa/inet.h>
#endif
#include <sys/types.h>
#include <unistd.h>

#include <gphoto2/gphoto2-library.h>
#include <gphoto2/gphoto2-port-log.h>
#include <gphoto2/gphoto2-setting.h>

#include "libgphoto2/i18n.h"

#include "ptp.h"
#include "ptp-bugs.h"
#include "ptp-private.h"
#include "pentax-utils.h"

#ifdef __GNUC__
# define __unused__ __attribute__((unused))
#else
# define __unused__
#endif

#define	SET_CONTEXT(camera, ctx) ptp_context_set ((PTPData *) camera->pl->params.data, ctx)

static int
config_vendor_matches (Camera *camera, uint16_t vendor)
{
	return (camera->pl->params.deviceinfo.VendorExtensionID == vendor) ||
		((vendor == PTP_VENDOR_PENTAX) &&
		 camera->pl->params.pentax.vendor_mode_enabled);
}

int
have_prop(Camera *camera, uint16_t vendor, uint32_t prop) {
	unsigned int i;
	int vendor_matches = config_vendor_matches (camera, vendor);

	/* prop 0 matches */
	if (!prop && vendor_matches)
		return 1;

	if (	((prop & 0x7000) == 0x5000) ||
		(NIKON_1(&camera->pl->params) && ((prop & 0xf000) == 0xf000))
	) { /* properties */
		for (i=0; i<camera->pl->params.deviceinfo.DeviceProps_len; i++) {
			if (prop != camera->pl->params.deviceinfo.DeviceProps[i])
				continue;
			if ((prop & 0xf000) == 0x5000) { /* generic property */
				if (!vendor || vendor_matches)
					return 1;
			}
			if (vendor_matches)
				return 1;
		}
		/* The K-1 II advertises only five properties in DeviceInfo but answers
		 * GetDevicePropDesc for standard ones it omits, with fully populated
		 * settable descriptors.  Offer exactly the properties proven on hardware
		 * rather than widening the gate: 0x5010 reads back INT16 / GETANDSET /
		 * Enumeration with enum-count=31 and 0x5005 reads back UINT16 /
		 * GETANDSET / Enumeration with enum-count=18, both matching the datatypes
		 * these menu entries expect (issue #233).  Restricted to vendor 0 so only
		 * the generic handlers are selected: the menu table also carries
		 * PTP_DPC_ExposureBiasCompensation tagged PTP_VENDOR_SONY with
		 * _put_Sony_ExpCompensation, and that entry is listed before the generic
		 * one, so a vendor-agnostic bypass would bind a Sony writer to this body. */
		if ((!vendor || vendor_matches) &&
		    camera->pl->params.pentax.supported_model &&
		    camera->pl->params.pentax.vendor_mode_enabled &&
		    pentax_model_answers_undeclared_generic_props (
			    camera->pl->params.pentax.model_no) &&
		    (prop == PTP_DPC_ExposureBiasCompensation ||
		     prop == PTP_DPC_WhiteBalance))
			return 1;
	}
	if ((prop & 0x7000) == 0x1000) { /* commands */
		/* The K-1 family does not advertise PTP_OC_PENTAX_FocusControl
		 * (0x9016) in DeviceInfo, but Image Transmitter 2 sends it
		 * anyway and the hardware honours it.  Let the old-focus
		 * drive widgets through the gate; the put function still
		 * enforces the AF-mode precondition. */
		if (vendor == PTP_VENDOR_PENTAX && prop == PTP_OC_PENTAX_FocusControl &&
		    camera->pl->params.pentax.supported_model &&
		    !pentax_model_uses_new_focus (camera->pl->params.pentax.model_no))
			return 1;
		/* Image Transmitter 2 sends the Pentax held-Bulb pair directly;
		 * several bodies do not list 0x9012 in DeviceInfo even though it is
		 * the corresponding vendor command.  The getter remains research-build
		 * gated, and the put path performs the stricter mode/state checks. */
		if (vendor == PTP_VENDOR_PENTAX &&
		    prop == PTP_OC_PENTAX_TerminateCapture &&
		    camera->pl->params.pentax.supported_model &&
		    camera->pl->params.pentax.vendor_mode_enabled)
			return 1;
		for (i=0; i<camera->pl->params.deviceinfo.Operations_len; i++) {

			if (prop != camera->pl->params.deviceinfo.Operations[i])
				continue;
			if ((prop & 0xf000) == 0x1000) /* generic property */
				return 1;
			if (vendor_matches)
				return 1;
		}
	}
	return 0;
}

static int
camera_prepare_chdk_capture(Camera *camera, GPContext *context) {
	PTPParams		*params = &camera->pl->params;
	int 			scriptid = 0, major = 0,minor = 0;
	unsigned int		status;
	int			luastatus;
	ptp_chdk_script_msg	*msg = NULL;
	char *lua		=
PTP_CHDK_LUA_SERIALIZE
"if not get_mode() then\n\
        switch_mode_usb(1)\n\
        local i=0\n\
        while not get_mode() and i < 300 do\n\
                sleep(10)\n\
                i=i+1\n\
        end\n\
        if not get_mode() then\n\
                return false, 'switch failed'\n\
        end\n\
        return true\n\
end\n\
return false,'already in rec'\n\
";
	C_PTP (ptp_chdk_get_version (params, &major, &minor));
	GP_LOG_D ("CHDK %d.%d", major, minor);

	GP_LOG_D ("calling lua script %s", lua);
	C_PTP (ptp_chdk_exec_lua(params, lua, 0, &scriptid, &luastatus));
	GP_LOG_D ("called script. script id %d, status %d", scriptid, luastatus);

	while (1) {
		C_PTP (ptp_chdk_get_script_status(params, &status));
		GP_LOG_D ("script status %x", status);

		if (status & PTP_CHDK_SCRIPT_STATUS_MSG) {
			C_PTP (ptp_chdk_read_script_msg(params, &msg));
			GP_LOG_D ("message script id %d, type %d, subtype %d", msg->script_id, msg->type, msg->subtype);
			GP_LOG_D ("message script %s", msg->data);
			free (msg);
		}

		if (!(status & PTP_CHDK_SCRIPT_STATUS_RUN))
			break;
		usleep(100000);
	}
	return GP_OK;
}

static int
camera_unprepare_chdk_capture(Camera *camera, GPContext *context) {
	PTPParams		*params = &camera->pl->params;
	int 			scriptid = 0, status = 0;
	ptp_chdk_script_msg	*msg = NULL;
	char *lua		=
PTP_CHDK_LUA_SERIALIZE
"if get_mode() then\n\
        switch_mode_usb(0)\n\
        local i=0\n\
        while get_mode() and i < 300 do\n\
                sleep(10)\n\
                i=i+1\n\
        end\n\
        if get_mode() then\n\
                return false, 'switch failed'\n\
        end\n\
        return true\n\
end\n\
return false,'already in play'\n\
";
	GP_LOG_D ("calling lua script %s", lua);
	C_PTP (ptp_chdk_exec_lua(params, lua, 0, &scriptid, &status));
	C_PTP (ptp_chdk_read_script_msg(params, &msg));

	GP_LOG_D ("called script. script id %d, status %d", scriptid, status);
	GP_LOG_D ("message script id %d, type %d, subtype %d", msg->script_id, msg->type, msg->subtype);
	GP_LOG_D ("message script %s", msg->data);
	free (msg);
	if (!status) {
		gp_context_error(context,_("CHDK did not leave recording mode."));
		return GP_ERROR;
	}
	return GP_OK;
}

static int
camera_prepare_canon_powershot_capture(Camera *camera, GPContext *context) {
	uint16_t	ret;
	PTPContainer	event;
	PTPPropValue	propval;
	PTPParams	*params = &camera->pl->params;
	int 		found, oldtimeout;

	if (ptp_property_issupported(params, PTP_DPC_CANON_FlashMode)) {
		GP_LOG_D ("Canon capture mode is already set up.");
		C_PTP (ptp_getdevicepropvalue(params, PTP_DPC_CANON_EventEmulateMode, &propval, PTP_DTC_UINT16));
		GP_LOG_D ("Event emulate mode 0x%04x", propval.u16);
		params->canon_event_mode = propval.u16;
		return GP_OK;
	}

	propval.u16 = 0;
	C_PTP (ptp_getdevicepropvalue(params, PTP_DPC_CANON_EventEmulateMode, &propval, PTP_DTC_UINT16));
	GP_LOG_D ("prop 0xd045 value is 0x%04x",propval.u16);

	propval.u16=1;
	C_PTP (ptp_setdevicepropvalue(params, PTP_DPC_CANON_EventEmulateMode, &propval, PTP_DTC_UINT16));
	params->canon_event_mode = propval.u16;
	C_PTP (ptp_getdevicepropvalue(params, PTP_DPC_CANON_SizeOfOutputDataFromCamera, &propval, PTP_DTC_UINT32));
	GP_LOG_D ("prop PTP_DPC_CANON_SizeOfOutputDataFromCamera value is %d",propval.u32);
	C_PTP (ptp_getdevicepropvalue(params, PTP_DPC_CANON_SizeOfInputDataToCamera, &propval, PTP_DTC_UINT32));
	GP_LOG_D ("prop PTP_DPC_CANON_SizeOfInputDataToCamera value is %d",propval.u32);

	C_PTP (ptp_getdeviceinfo (params, &params->deviceinfo));
	C_PTP (ptp_getdeviceinfo (params, &params->deviceinfo));
	CR (fixup_cached_deviceinfo (camera, &params->deviceinfo));

	C_PTP (ptp_getdevicepropvalue(params, PTP_DPC_CANON_SizeOfOutputDataFromCamera, &propval, PTP_DTC_UINT32));
	GP_LOG_D ("prop PTP_DPC_CANON_SizeOfOutputDataFromCamera value is %d",propval.u32);
	C_PTP (ptp_getdevicepropvalue(params, PTP_DPC_CANON_SizeOfInputDataToCamera, &propval, PTP_DTC_UINT32));
	GP_LOG_D ("prop PTP_DPC_CANON_SizeOfInputDataToCamera value is %d",propval.u32);
	C_PTP (ptp_getdeviceinfo (params, &params->deviceinfo));
	CR (fixup_cached_deviceinfo (camera, &params->deviceinfo));
	C_PTP (ptp_getdevicepropvalue(params, PTP_DPC_CANON_EventEmulateMode, &propval, PTP_DTC_UINT16));
	params->canon_event_mode = propval.u16;
	GP_LOG_D ("prop 0xd045 value is 0x%04x",propval.u16);

	GP_LOG_D ("Magic code ends.");

	GP_LOG_D ("Setting prop. EventEmulateMode to 7.");
/* interrupt  9013 get event
 1     Yes      No
 2     Yes      No
 3     Yes      Yes
 4     Yes      Yes
 5     Yes      Yes
 6     No       No
 7     No       Yes
 */
	propval.u16 = 7;
	C_PTP (ptp_setdevicepropvalue(params, PTP_DPC_CANON_EventEmulateMode, &propval, PTP_DTC_UINT16));
	params->canon_event_mode = propval.u16;

	ret = ptp_canon_startshootingmode (params);
	if (ret == PTP_RC_CANON_A009) {
		/* I think this means ... already in capture mode */
		return GP_OK;
	}
	if (ret != PTP_RC_OK) {
		GP_LOG_E ("'ptp_canon_startshootingmode (params)' failed: 0x%04x", ret);
		C_PTP_REP (ret);
	}
	gp_port_get_timeout (camera->port, &oldtimeout);
	gp_port_set_timeout (camera->port, 1000);

	/* Catch the event telling us the mode was switched ... */
	/* If we were prepared already, it will be 5*50*1000 wait, so 1/4 second ... hmm */
	found = 0;
	while (found++<10) {
		ret = ptp_check_event (params);
		if (ret != PTP_RC_OK)
			break;

		while (ptp_get_one_event (params, &event)) {
			GP_LOG_D ("Event: 0x%x", event.Code);
			if ((event.Code==0xc00c) ||
			    (event.Code==PTP_EC_StorageInfoChanged)) {
				GP_LOG_D ("Event: Entered shooting mode.");
				found = 1;
				break;
			}
		}
		usleep(50*1000);
	}

#if 0
	gp_port_set_timeout (camera->port, oldtimeout);
	if (ptp_operation_issupported(params, PTP_OC_CANON_ViewfinderOn)) {
		ret = ptp_canon_viewfinderon (params);
		if (ret != PTP_RC_OK)
			GP_LOG_E ("Canon enable viewfinder failed: %d", ret);
		/* ignore errors here */
	}
	gp_port_set_timeout (camera->port, 1000);
#endif

	/* Reget device info, they change on the Canons. */
	C_PTP (ptp_getdeviceinfo(&camera->pl->params, &camera->pl->params.deviceinfo));
	CR (fixup_cached_deviceinfo (camera, &camera->pl->params.deviceinfo));
	gp_port_set_timeout (camera->port, oldtimeout);
	return GP_OK;
}

int
camera_canon_eos_update_capture_target(Camera *camera, GPContext *context, int value) {
	PTPParams		*params = &camera->pl->params;
	char			buf[200];
	PTPPropValue		ct_val;
	PTPDevicePropDesc	dpd;
	int			cardval = -1;

	memset(&dpd,0,sizeof(dpd));
	if (!have_eos_prop(params, PTP_VENDOR_CANON, PTP_DPC_CANON_EOS_CaptureDestination) ) {
		GP_LOG_D ("No CaptureDestination property?");
		return GP_OK;
	}
	C_PTP (ptp_canon_eos_getdevicepropdesc (params,PTP_DPC_CANON_EOS_CaptureDestination, &dpd));

	/* Look for the correct value of the card mode */
	if (value != PTP_CANON_EOS_CAPTUREDEST_HD) {
		if (dpd.FormFlag == PTP_DPFF_Enumeration) {
			unsigned int	i;
			for (i=0;i<dpd.FORM.Enum.NumberOfValues;i++) {
				if (dpd.FORM.Enum.SupportedValue[i].u32 != PTP_CANON_EOS_CAPTUREDEST_HD) {
					cardval = dpd.FORM.Enum.SupportedValue[i].u32;
					break;
				}
			}
			GP_LOG_D ("Card value is %d",cardval);
		}
		if (cardval == -1) {
			/* https://github.com/gphoto/gphoto2/issues/383 ... we dont get an enum, but the value is 2 ... */
			if (dpd.CurrentValue.u32 != PTP_CANON_EOS_CAPTUREDEST_HD) {
				cardval = dpd.CurrentValue.u32;
			} else {
				GP_LOG_D ("NO Card found - falling back to SDRAM!");
				cardval = PTP_CANON_EOS_CAPTUREDEST_HD;
			}
		}
	}

	if (value == 1)
		value = cardval;

	/* -1 == use setting from config-file, 1 == card, 4 == ram*/
	ct_val.u32 = (value == -1)
		     ? (GP_OK == gp_setting_get("ptp2","capturetarget",buf)) && strcmp(buf,"sdram") ? cardval : PTP_CANON_EOS_CAPTUREDEST_HD
		     : value;

	/* otherwise we get DeviceBusy for some reason */
	if (ct_val.u32 != dpd.CurrentValue.u32) {
		C_PTP_MSG (ptp_canon_eos_setdevicepropvalue (params, PTP_DPC_CANON_EOS_CaptureDestination, &ct_val, PTP_DTC_UINT32),
			   "setdevicepropvalue of capturetarget to 0x%x failed", ct_val.u32);
		if (ct_val.u32 == PTP_CANON_EOS_CAPTUREDEST_HD) {
			uint16_t	ret;
#if 0
			int		eos_uilocked = params->eos_uilocked;

			/* if we want to download the image from the device, we need to tell the camera
			 * that we have enough space left. */
			/* this might be a trigger value for "no space" -Marcus
			ret = ptp_canon_eos_pchddcapacity(params, 0x7fffffff, 0x00001000, 0x00000001);
			 */

			if (!eos_uilocked)
				LOG_ON_PTP_E (ptp_canon_eos_setuilock (params));
#endif
			ret = ptp_canon_eos_pchddcapacity(params, 0x0fffffff, 0x00001000, 0x00000001);
#if 0
			if (!eos_uilocked)
				LOG_ON_PTP_E (ptp_canon_eos_resetuilock (params));
#endif
			/* not so bad if its just busy, would also fail later. */
			if (ret == PTP_RC_DeviceBusy) ret = PTP_RC_OK;
			C_PTP (ret);
			/* Tricky ... eos1200d seems to take a while to register this change and the first capture
			 * when it is still switching might be going down the drain. */
			while (1) {
				C_PTP (ptp_check_eos_events (params));
				C_PTP (ptp_canon_eos_getdevicepropdesc (params,PTP_DPC_CANON_EOS_AvailableShots, &dpd));
				if (dpd.CurrentValue.u32 > 0)
					break;
			}
		}
	} else {
		GP_LOG_D ("optimized ... setdevicepropvalue of capturetarget to 0x%x not done as it was set already.", ct_val.u32 );
	}
	ptp_free_devicepropdesc (&dpd);
	return GP_OK;
}

static int
camera_prepare_canon_eos_capture(Camera *camera, GPContext *context) {
	PTPParams	*params = &camera->pl->params;
	int		tries;

	GP_LOG_D ("preparing EOS capture...");

	if (is_canon_eos_m(params)) {
		int mode = 0x15;	/* default for EOS M and newer Powershot SX */

		if (!strcmp(params->deviceinfo.Model,"Canon PowerShot SX540 HS")) mode = 0x11;	/* testing for https://github.com/gphoto/libgphoto2/issues/360 */
		if (!strcmp(params->deviceinfo.Model,"Canon PowerShot SX600 HS")) goto skip;

		if (!strcmp(params->deviceinfo.Model,"Canon PowerShot G5 X")) mode = 0x11;
		if (!strcmp(params->deviceinfo.Model,"Canon EOS M6 Mark II")) mode = 0x1;
		C_PTP (ptp_canon_eos_setremotemode(params, mode));
	} else {
		C_PTP (ptp_canon_eos_setremotemode(params, 1));
	}
skip:
	C_PTP (ptp_canon_eos_seteventmode(params, 1));
	params->eos_camerastatus = -1;	/* aka unknown */

	if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_SetRequestOLCInfoGroup))
		C_PTP (ptp_canon_eos_setrequestolcinfogroup(params, 0x00001fff));

	/* Get the initial bulk set of event data */
	C_PTP (ptp_check_eos_events (params));

	if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_RequestDevicePropValue)) {
		/* request additional properties */
		/* if one of this is not present GeneralError will be returned, so only check
		 * and log, but do not error return */
		LOG_ON_PTP_E (ptp_canon_eos_requestdevicepropvalue (params, PTP_DPC_CANON_EOS_Owner));
		LOG_ON_PTP_E (ptp_canon_eos_requestdevicepropvalue (params, PTP_DPC_CANON_EOS_Artist));
		LOG_ON_PTP_E (ptp_canon_eos_requestdevicepropvalue (params, PTP_DPC_CANON_EOS_Copyright));
		LOG_ON_PTP_E (ptp_canon_eos_requestdevicepropvalue (params, PTP_DPC_CANON_EOS_SerialNumber));

/*		LOG_ON_PTP_E (ptp_canon_eos_requestdevicepropvalue (params, PTP_DPC_CANON_EOS_DPOFVersion)); */
/*		LOG_ON_PTP_E (ptp_canon_eos_requestdevicepropvalue (params, PTP_DPC_CANON_EOS_MyMenuList)); */
/*		LOG_ON_PTP_E (ptp_canon_eos_requestdevicepropvalue (params, PTP_DPC_CANON_EOS_LensAdjustParams)); */
	}
	if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_GetDeviceInfoEx)) {
		PTPCanonEOSDeviceInfo x;
		unsigned int i;

		C_PTP (ptp_canon_eos_getdeviceinfo (params, &x));
		for (i=0;i<x.Events_len;i++)
			GP_LOG_D ("event: %04x", x.Events[i]);
		for (i=0;i<x.DeviceProps_len;i++)
			GP_LOG_D ("deviceprop: %04x", x.DeviceProps[i]);
		for (i=0;i<x.unk_len;i++)
			GP_LOG_D ("unk: %04x", x.unk[i]);
		ptp_canon_eos_free_deviceinfo (&x);
	}

	/* The new EOS occasionally returned an empty event set ... likely because we are too fast. try again some times. */
	C_PTP (ptp_check_eos_events (params));
	tries = 10;
	while (--tries && !have_eos_prop(params,PTP_VENDOR_CANON,PTP_DPC_CANON_EOS_EVFOutputDevice)) {
		GP_LOG_D("evfoutput device not found, retrying");
		usleep(50*1000);
		C_PTP (ptp_check_eos_events (params));
	}

	CR (camera_canon_eos_update_capture_target( camera, context, -1 ));

	ptp_free_deviceinfo (&params->deviceinfo);
	C_PTP (ptp_getdeviceinfo(params, &params->deviceinfo));
	CR (fixup_cached_deviceinfo (camera, &params->deviceinfo));

	/* TODO: the following block of code seems to have no effect, remove? */
	PTPStorageIDs sids;
	C_PTP (ptp_canon_eos_getstorageids(params, &sids));
	if (sids.len >= 1) {
		unsigned char *sdata;
		unsigned int slen;
		C_PTP (ptp_canon_eos_getstorageinfo(params, sids.val[0], &sdata, &slen));
		free (sdata);
	}
	free_array(&sids);

	/* FIXME: 9114 call missing here! */

	/* Get the second bulk set of 0x9116 property data */
	C_PTP (ptp_check_eos_events (params));
	params->eos_captureenabled = 1;

	/* Initialize time for camera_keep_device_on polling */
	params->starttime = time_now();

	/* run this only on EOS M, not on PowerShot SX */
	/* I lost track where it is needed.
	 * Need it:
	 * + EOS M10
	 * + PowerShot SX 720HS
	 * + PowerShot G9x mark II
	 *
	 * NOT NEEDED for EOS M6 Mark II ... this behaves like a regular EOS no-M and will disable tethering if we set output=8.
	 */
	if (	is_canon_eos_m (params) &&
		(strcmp(params->deviceinfo.Model,"Canon EOS M6 Mark II") != 0)&&
		(strcmp(params->deviceinfo.Model,"Canon EOS M50m2") != 0)
	) {
		/* This code is needed on EOS m3 at least. might not be needed on others ... mess :/ */
		PTPPropValue ct_val;

		GP_LOG_D ("EOS M detected");

		C_PTP (ptp_canon_eos_seteventmode(params, 2));
		ct_val.u32 = 0x0008;
		C_PTP (ptp_canon_eos_setdevicepropvalue (params, PTP_DPC_CANON_EOS_EVFOutputDevice, &ct_val, PTP_DTC_UINT32));

#ifndef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
		usleep(1000*1000); /* 1 second */
#endif

		C_PTP (ptp_check_eos_events (params));
	}
	return GP_OK;
}

int
camera_prepare_capture (Camera *camera, GPContext *context)
{
	PTPParams		*params = &camera->pl->params;

	GP_LOG_D ("prepare_capture");
	switch (params->deviceinfo.VendorExtensionID) {
	case PTP_VENDOR_FUJI: {
		PTPPropValue propval;

		/* without the firmware update ... not an error... */
		if (!have_prop (camera, PTP_VENDOR_FUJI, PTP_DPC_FUJI_PriorityMode))
			return GP_OK;

		/* timelapse does:
			* d38c -> 1	(PC Mode)
			* d207 -> 2	(USB control)
			*/

		propval.u16 = 0x0001;
		LOG_ON_PTP_E (ptp_setdevicepropvalue (params, 0xd38c, &propval, PTP_DTC_UINT16));

		if (have_prop(camera, params->deviceinfo.VendorExtensionID, PTP_DPC_FUJI_PriorityMode)) {
			propval.u16 = 0x0002;
			LOG_ON_PTP_E (ptp_setdevicepropvalue (params, PTP_DPC_FUJI_PriorityMode, &propval, PTP_DTC_UINT16));
		}

		return GP_OK;
	}
	case PTP_VENDOR_CANON:
		if (ptp_operation_issupported(params, PTP_OC_CANON_InitiateReleaseControl))
			return camera_prepare_canon_powershot_capture(camera,context);

		if (ptp_operation_issupported(params, PTP_OC_CHDK))
			return camera_prepare_chdk_capture(camera,context);

		if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteRelease) ||
		    ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn)
		)
			return camera_prepare_canon_eos_capture(camera,context);
		gp_context_error(context, _("Sorry, your Canon camera does not support Canon capture"));
		return GP_ERROR_NOT_SUPPORTED;
	case PTP_VENDOR_PANASONIC: {
		char buf[1024];
		if ((GP_OK != gp_setting_get("ptp2","capturetarget",buf)) || !strcmp(buf,"sdram"))
			C_PTP (ptp_panasonic_setcapturetarget(params, 1));
		else
			C_PTP (ptp_panasonic_setcapturetarget(params, 0));
		break;
	}
	default:
		/* generic capture does not need preparation */
		return GP_OK;
	}
	return GP_OK;
}

static int
camera_unprepare_canon_powershot_capture(Camera *camera, GPContext *context) {
	PTPParams		*params = &camera->pl->params;

	C_PTP (ptp_canon_endshootingmode (params));

	if (ptp_operation_issupported(params, PTP_OC_CANON_ViewfinderOff)) {
		if (params->canon_viewfinder_on) {
			params->canon_viewfinder_on = 0;
			LOG_ON_PTP_E (ptp_canon_viewfinderoff (params));
			/* ignore errors here */
		}
	}
	/* Reget device info, they change on the Canons. */
	C_PTP (ptp_getdeviceinfo(params, &params->deviceinfo));
	CR (fixup_cached_deviceinfo (camera, &params->deviceinfo));
	return GP_OK;
}

static int
camera_unprepare_canon_eos_capture(Camera *camera, GPContext *context) {
	PTPParams		*params = &camera->pl->params;

	/* just in case we had autofocus running */
	if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_AfCancel))
		CR (ptp_canon_eos_afcancel(params));

	if (is_canon_eos_m (params)) {
		PTPPropValue ct_val;

		ct_val.u32 = 0x0000;
		C_PTP (ptp_canon_eos_setdevicepropvalue (params, PTP_DPC_CANON_EOS_EVFOutputDevice, &ct_val, PTP_DTC_UINT32));
	}

	/* then emits 911b and 911c ... not done yet ... */
	CR (camera_canon_eos_update_capture_target(camera, context, 1));

	if (ptp_operation_issupported(&camera->pl->params, PTP_OC_CANON_EOS_ResetUILock)) {
		if (params->eos_uilocked) {
			LOG_ON_PTP_E (ptp_canon_eos_resetuilock (params));
			params->eos_uilocked = 0;
		}
	}

	/* Drain the rest set of the event data */
	C_PTP (ptp_check_eos_events (params));
	/* Resets the camera state */
	C_PTP (ptp_canon_eos_setremotemode(params, 0));
	/* Enables camera display for some reason. */
	C_PTP (ptp_canon_eos_setremotemode(params, 1));
	C_PTP (ptp_canon_eos_seteventmode(params, 0));
	params->eos_captureenabled = 0;
	return GP_OK;
}

int
camera_unprepare_capture (Camera *camera, GPContext *context)
{
	GP_LOG_D ("Unprepare_capture");
	switch (camera->pl->params.deviceinfo.VendorExtensionID) {
	case PTP_VENDOR_CANON:
		if (ptp_operation_issupported(&camera->pl->params, PTP_OC_CANON_TerminateReleaseControl))
			return camera_unprepare_canon_powershot_capture (camera, context);

		if (ptp_operation_issupported(&camera->pl->params, PTP_OC_CHDK))
			return camera_unprepare_chdk_capture(camera,context);

		if (ptp_operation_issupported(&camera->pl->params, PTP_OC_CANON_EOS_RemoteRelease) ||
		    ptp_operation_issupported(&camera->pl->params, PTP_OC_CANON_EOS_RemoteReleaseOn)
		)
			return camera_unprepare_canon_eos_capture (camera, context);

		gp_context_error(context,
		_("Sorry, your Canon camera does not support Canon capture"));
		return GP_ERROR_NOT_SUPPORTED;
	case PTP_VENDOR_FUJI: {
		PTPPropValue propval;
		PTPParams *params = &camera->pl->params;

		if (params->inliveview) {
			C_PTP_REP (ptp_terminateopencapture (params, params->opencapture_transid));
			params->inliveview = 0;
		}

		if (have_prop(camera, params->deviceinfo.VendorExtensionID, PTP_DPC_FUJI_PriorityMode)) {
			propval.u16 = 0x0001;
			C_PTP (ptp_setdevicepropvalue (params, PTP_DPC_FUJI_PriorityMode, &propval, PTP_DTC_UINT16));
		}

		return GP_OK;
	}
	default:
		/* generic capture does not need unpreparation */
		return GP_OK;
	}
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
		if (	(res != PTP_RC_DeviceBusy) &&
			(res != PTP_RC_NIKON_Bulb_Release_Busy)
		)
			return res;
		if (waitms) usleep(waitms*1000)/*wait a bit*/;
	} while (tries--);
	return res;
}

struct submenu;
#define CONFIG_GET_ARGS Camera *camera, CameraWidget **widget, struct submenu* menu, PTPDevicePropDesc *dpd
#define CONFIG_GET_NAMES camera, widget, menu, dpd
typedef int (*get_func)(CONFIG_GET_ARGS);
#define CONFIG_PUT_ARGS Camera *camera, CameraWidget *widget, PTPPropValue *propval, PTPDevicePropDesc *dpd, int *alreadyset
#define CONFIG_PUT_NAMES camera, widget, propval, dpd, alreadyset
typedef int (*put_func)(CONFIG_PUT_ARGS);

struct menu;
#define CONFIG_MENU_GET_ARGS Camera *camera, CameraWidget **widget, struct menu* menu
typedef int (*get_menu_func)(CONFIG_MENU_GET_ARGS);
#define CONFIG_MENU_PUT_ARGS Camera *camera, CameraWidget *widget
typedef int (*put_menu_func)(CONFIG_MENU_PUT_ARGS);

struct submenu {
	char 		*label;
	char		*name;
	uint32_t	propid;
	uint16_t	vendorid;
	uint32_t	type;	/* for 32bit alignment */
	get_func	getfunc;
	put_func	putfunc;
};

struct menu {
	char		*label;
	char		*name;

	uint16_t	usb_vendorid;
	uint16_t	usb_productid;

	/* Either: Standard menu */
	struct	submenu	*submenus;
	/* Or: Non-standard menu with custom behaviour */
	get_menu_func	getfunc;
	put_menu_func	putfunc;
};

/* Generic helper function for:
 *
 * ENUM xINTxx properties, with potential vendor specific variables. \
 */
#define GENERIC_TABLE(bits,type,dpc) \
struct deviceproptable##bits {		\
	char		*label;		\
	type		value;		\
	uint16_t	vendor_id;	\
};\
\
static int \
_get_Generic##bits##Table(CONFIG_GET_ARGS, struct deviceproptable##bits * tbl, int tblsize) { \
	int i, j; \
	int isset = FALSE, isset2 = FALSE; \
 \
	if (!(dpd->FormFlag & (PTP_DPFF_Enumeration|PTP_DPFF_Range))) { \
		GP_LOG_D ("no enumeration/range in %sbit table code... going on", #bits); \
	} \
	if (dpd->DataType != dpc) { \
		GP_LOG_D ("no %s prop in %sbit table code", #bits, #bits); \
		return GP_ERROR; \
	} \
 \
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget); \
	gp_widget_set_name (*widget, menu->name); \
	if (dpd->FormFlag & PTP_DPFF_Enumeration) { \
		if (!dpd->FORM.Enum.NumberOfValues) { \
			/* fill in with all values we have in the table. */ \
			for (j=0;j<tblsize;j++) { \
				if ((tbl[j].vendor_id == 0) || \
				    config_vendor_matches (camera, tbl[j].vendor_id) \
				) { \
					gp_widget_add_choice (*widget, _(tbl[j].label)); \
					if (tbl[j].value == dpd->CurrentValue.bits) { \
						gp_widget_set_value (*widget, _(tbl[j].label)); \
						isset2 = TRUE; \
					} \
				} \
			} \
			/* fallthrough in case we do not have currentvalue in the table. isset2 = FALSE */ \
		} \
		for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) { \
			isset = FALSE; \
			for (j=0;j<tblsize;j++) { \
				if ((tbl[j].value == dpd->FORM.Enum.SupportedValue[i].bits) && \
				    ((tbl[j].vendor_id == 0) || \
				     config_vendor_matches (camera, tbl[j].vendor_id)) \
				) { \
					gp_widget_add_choice (*widget, _(tbl[j].label)); \
					if (tbl[j].value == dpd->CurrentValue.bits) { \
						isset2 = TRUE; \
						gp_widget_set_value (*widget, _(tbl[j].label)); \
					} \
					isset = TRUE; \
					break; \
				} \
			} \
			if (!isset) { \
				char buf[200]; \
				sprintf(buf, _("Unknown value %04x"), dpd->FORM.Enum.SupportedValue[i].bits); \
				gp_widget_add_choice (*widget, buf); \
				if (dpd->FORM.Enum.SupportedValue[i].bits == dpd->CurrentValue.bits) { \
					isset2 = TRUE; \
					gp_widget_set_value (*widget, buf); \
				} \
			} \
		} \
	} \
	if (dpd->FormFlag & PTP_DPFF_Range) { \
		type r;	\
		for (	r = dpd->FORM.Range.MinValue.bits; \
			r<=dpd->FORM.Range.MaxValue.bits; \
			r+= dpd->FORM.Range.StepSize.bits \
		) { \
			isset = FALSE; \
			for (j=0;j<tblsize;j++) { \
				if ((tbl[j].value == r) && \
				    ((tbl[j].vendor_id == 0) || \
				     config_vendor_matches (camera, tbl[j].vendor_id)) \
				) { \
					gp_widget_add_choice (*widget, _(tbl[j].label)); \
					if (r == dpd->CurrentValue.bits) { \
						isset2 = TRUE; \
						gp_widget_set_value (*widget, _(tbl[j].label)); \
					} \
					isset = TRUE; \
					break; \
				} \
			} \
			if (!isset) { \
				char buf[200]; \
				sprintf(buf, _("Unknown value %04x"), r); \
				gp_widget_add_choice (*widget, buf); \
				if (r == dpd->CurrentValue.bits) { \
					isset2 = TRUE; \
					gp_widget_set_value (*widget, buf); \
				} \
			} \
 \
			/* device might report stepsize 0. but we do at least 1 round */ \
			if (dpd->FORM.Range.StepSize.bits == 0) \
				break; \
		} \
	} \
	if (!isset2) { \
		for (j=0;j<tblsize;j++) { \
			if (((tbl[j].vendor_id == 0) || \
			     config_vendor_matches (camera, tbl[j].vendor_id)) && \
			     (tbl[j].value == dpd->CurrentValue.bits) \
			) { \
				gp_widget_add_choice (*widget, _(tbl[j].label)); \
				isset2 = TRUE; \
				gp_widget_set_value (*widget, _(tbl[j].label)); \
			} \
		} \
		if (!isset2) { \
			char buf[200]; \
			sprintf(buf, _("Unknown value %04x"), dpd->CurrentValue.bits); \
			gp_widget_add_choice (*widget, buf); \
			gp_widget_set_value (*widget, buf); \
		} \
	} \
	return (GP_OK); \
} \
\
\
static int \
_put_Generic##bits##Table(CONFIG_PUT_ARGS, struct deviceproptable##bits * tbl, int tblsize) { \
	char *value; \
	int i, intval, j; \
	int foundvalue = 0; \
	type bits##val = 0; \
 \
	CR (gp_widget_get_value (widget, &value)); \
	for (i=0;i<tblsize;i++) { \
		if ((!strcmp(_(tbl[i].label),value) || !strcmp(tbl[i].label,value)) && \
		    ((tbl[i].vendor_id == 0) || config_vendor_matches (camera, tbl[i].vendor_id)) \
		) { \
			bits##val = tbl[i].value; \
			foundvalue = 1; \
		 \
			if (dpd->FormFlag & PTP_DPFF_Enumeration) { \
				for (j = 0; j<dpd->FORM.Enum.NumberOfValues; j++) { \
					if (bits##val == dpd->FORM.Enum.SupportedValue[j].bits) { \
						GP_LOG_D ("FOUND right value for %s in the enumeration at val %04x", value, bits##val); \
						propval->bits = bits##val; \
						return GP_OK; \
					} \
				} \
				GP_LOG_D ("did not find the right value for %s in the enumeration at val %04x... continuing", value, bits##val); \
				/* continue looking, but with this value as fallback */ \
			} else { \
				GP_LOG_D ("not an enumeration ... return %s as %04x", value, bits##val); \
				propval->bits = bits##val; \
				return GP_OK; \
			} \
		} \
	} \
	if (foundvalue) { \
		GP_LOG_D ("Using fallback, not found in enum... return %s as %04x", value, bits##val); \
		propval->bits = bits##val; \
		return GP_OK; \
	} \
	if (!sscanf(value, _("Unknown value %04x"), &intval)) { \
		GP_LOG_E ("failed to find value %s in list", value); \
		return GP_ERROR; \
	} \
	GP_LOG_D ("Using fallback, not found in enum... return %s as %04x", value, bits##val); \
	propval->bits = intval; \
	return GP_OK; \
}

GENERIC_TABLE(u32,uint32_t,PTP_DTC_UINT32)
GENERIC_TABLE(u16,uint16_t,PTP_DTC_UINT16)
GENERIC_TABLE(i16,int16_t, PTP_DTC_INT16)
GENERIC_TABLE(u8, uint8_t, PTP_DTC_UINT8)
GENERIC_TABLE(i8, int8_t,  PTP_DTC_INT8)

#define GENERIC16TABLE(name,tbl) 			\
static int						\
_get_##name(CONFIG_GET_ARGS) {				\
	return _get_Genericu16Table(CONFIG_GET_NAMES,	\
		tbl,ARRAYSIZE(tbl)		\
	);						\
}							\
							\
static int __unused__					\
_put_##name(CONFIG_PUT_ARGS) {				\
	return _put_Genericu16Table(CONFIG_PUT_NAMES,	\
		tbl,ARRAYSIZE(tbl)		\
	);						\
}

#define GENERIC32TABLE(name,tbl) 			\
static int						\
_get_##name(CONFIG_GET_ARGS) {				\
	return _get_Genericu32Table(CONFIG_GET_NAMES,	\
		tbl,ARRAYSIZE(tbl)		\
	);						\
}							\
							\
static int __unused__					\
_put_##name(CONFIG_PUT_ARGS) {				\
	return _put_Genericu32Table(CONFIG_PUT_NAMES,	\
		tbl,ARRAYSIZE(tbl)		\
	);						\
}

#define GENERICI16TABLE(name,tbl) 			\
static int						\
_get_##name(CONFIG_GET_ARGS) {				\
	return _get_Generici16Table(CONFIG_GET_NAMES,	\
		tbl,ARRAYSIZE(tbl)		\
	);						\
}							\
							\
static int __unused__					\
_put_##name(CONFIG_PUT_ARGS) {				\
	return _put_Generici16Table(CONFIG_PUT_NAMES,	\
		tbl,ARRAYSIZE(tbl)		\
	);						\
}

#define GENERIC8TABLE(name,tbl) 			\
static int						\
_get_##name(CONFIG_GET_ARGS) {				\
	return _get_Genericu8Table(CONFIG_GET_NAMES,	\
		tbl,ARRAYSIZE(tbl)		\
	);						\
}							\
							\
static int __unused__					\
_put_##name(CONFIG_PUT_ARGS) {				\
	return _put_Genericu8Table(CONFIG_PUT_NAMES,	\
		tbl,ARRAYSIZE(tbl)		\
	);						\
}

#define GENERICI8TABLE(name,tbl) 			\
static int						\
_get_##name(CONFIG_GET_ARGS) {				\
	return _get_Generici8Table(CONFIG_GET_NAMES,	\
		tbl,ARRAYSIZE(tbl)		\
	);						\
}							\
							\
static int __unused__					\
_put_##name(CONFIG_PUT_ARGS) {				\
	return _put_Generici8Table(CONFIG_PUT_NAMES,	\
		tbl,ARRAYSIZE(tbl)		\
	);						\
}

static int
_get_AUINT8_as_CHAR_ARRAY(CONFIG_GET_ARGS) {
	unsigned int	j;
	char 		value[128];

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (dpd->DataType != PTP_DTC_AUINT8) {
		sprintf (value,_("unexpected datatype %i"),dpd->DataType);
	} else {
		memset(value,0,sizeof(value));
		for (j=0;j<dpd->CurrentValue.a.count;j++)
			value[j] = dpd->CurrentValue.a.v[j].u8;
	}
	gp_widget_set_value (*widget,value);
	return (GP_OK);
}

static int
_get_STR(CONFIG_GET_ARGS) {
	char value[64];

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (dpd->DataType != PTP_DTC_STR) {
		sprintf (value,_("unexpected datatype %i"),dpd->DataType);
		gp_widget_set_value (*widget,value);
	} else {
		gp_widget_set_value (*widget,dpd->CurrentValue.str);
	}
	return (GP_OK);
}

static int
_get_STR_ENUMList (CONFIG_GET_ARGS) {
	int j;

	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return GP_ERROR;
	if (dpd->DataType != PTP_DTC_STR)
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (j=0;j<dpd->FORM.Enum.NumberOfValues; j++)
		gp_widget_add_choice (*widget,dpd->FORM.Enum.SupportedValue[j].str);
	gp_widget_set_value (*widget,dpd->CurrentValue.str);
	return GP_OK;
}

static int
_put_STR(CONFIG_PUT_ARGS) {
	const char *string;

	CR (gp_widget_get_value(widget, &string));
	C_MEM (propval->str = strdup (string));
	return (GP_OK);
}

static int
_put_AUINT8_as_CHAR_ARRAY(CONFIG_PUT_ARGS) {
	char	*value;
	unsigned int i;

	CR (gp_widget_get_value(widget, &value));
	memset(propval,0,sizeof(PTPPropValue));
	/* add \0 ? */
	C_MEM (propval->a.v = calloc((strlen(value)+1),sizeof(PTPPropValue)));
	propval->a.count = strlen(value)+1;
	for (i=0;i<strlen(value)+1;i++)
		propval->a.v[i].u8 = value[i];
	return (GP_OK);
}

static int
_get_Range_INT8(CONFIG_GET_ARGS) {
	float CurrentValue;

	if (dpd->FormFlag != PTP_DPFF_Range)
		return (GP_ERROR_NOT_SUPPORTED);
	if (dpd->DataType != PTP_DTC_INT8)
		return (GP_ERROR_NOT_SUPPORTED);
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name ( *widget, menu->name);
	CurrentValue = (float) dpd->CurrentValue.i8;
	gp_widget_set_range ( *widget, (float) dpd->FORM.Range.MinValue.i8, (float) dpd->FORM.Range.MaxValue.i8, (float) dpd->FORM.Range.StepSize.i8);
	gp_widget_set_value ( *widget, &CurrentValue);
	return (GP_OK);
}


static int
_put_Range_INT8(CONFIG_PUT_ARGS) {
	float f;

	CR (gp_widget_get_value(widget, &f));
	propval->i8 = (int) f;
	return (GP_OK);
}

static int
_get_Range_UINT8(CONFIG_GET_ARGS) {
	float CurrentValue;

	if (dpd->FormFlag != PTP_DPFF_Range)
		return (GP_ERROR_NOT_SUPPORTED);
	if (dpd->DataType != PTP_DTC_UINT8)
		return (GP_ERROR_NOT_SUPPORTED);
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name ( *widget, menu->name);
	CurrentValue = (float) dpd->CurrentValue.u8;
	gp_widget_set_range ( *widget, (float) dpd->FORM.Range.MinValue.u8, (float) dpd->FORM.Range.MaxValue.u8, (float) dpd->FORM.Range.StepSize.u8);
	gp_widget_set_value ( *widget, &CurrentValue);
	return (GP_OK);
}


static int
_put_Range_UINT8(CONFIG_PUT_ARGS) {
	float f;

	CR (gp_widget_get_value(widget, &f));
	propval->u8 = (int) f;
	return (GP_OK);
}

static int
_get_Fuji_Totalcount(CONFIG_GET_ARGS) {
	char buf[20];

	sprintf(buf,"%d",dpd->CurrentValue.u32 >> 16);
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget, buf);
	return	GP_OK;
}

/* generic int getter */
static int
_get_INT(CONFIG_GET_ARGS) {
	char value[64];
	float	rvalue = 0;

	switch (dpd->DataType) {
	case PTP_DTC_UINT32: sprintf (value, "%u", dpd->CurrentValue.u32 ); rvalue = dpd->CurrentValue.u32; break;
	case PTP_DTC_INT32:  sprintf (value, "%d", dpd->CurrentValue.i32 ); rvalue = dpd->CurrentValue.i32; break;
	case PTP_DTC_UINT16: sprintf (value, "%u", dpd->CurrentValue.u16 ); rvalue = dpd->CurrentValue.u16; break;
	case PTP_DTC_INT16:  sprintf (value, "%d", dpd->CurrentValue.i16 ); rvalue = dpd->CurrentValue.i16; break;
	case PTP_DTC_UINT8:  sprintf (value, "%u", dpd->CurrentValue.u8  ); rvalue = dpd->CurrentValue.u8;  break;
	case PTP_DTC_INT8:   sprintf (value, "%d", dpd->CurrentValue.i8  ); rvalue = dpd->CurrentValue.i8;  break;
	default:
		sprintf (value,_("unexpected datatype %i"),dpd->DataType);
		return GP_ERROR;
	}
	if (dpd->FormFlag == PTP_DPFF_Enumeration) {
		gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
		gp_widget_set_name (*widget, menu->name);
		gp_widget_set_value (*widget, value); /* text */
	} else {
		if (dpd->FormFlag == PTP_DPFF_Range) {
			gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
			gp_widget_set_name (*widget, menu->name);
			gp_widget_set_value (*widget, &rvalue); /* float */
		} else {
			gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
			gp_widget_set_name (*widget, menu->name);
			gp_widget_set_value (*widget, value); /* text */
		}
	}

	if (dpd->FormFlag == PTP_DPFF_Enumeration) {
		int i;

		for (i=0;i<dpd->FORM.Enum.NumberOfValues;i++) {
			switch (dpd->DataType) {
			case PTP_DTC_UINT32:	sprintf (value, "%u", dpd->FORM.Enum.SupportedValue[i].u32 ); break;
			case PTP_DTC_INT32:	sprintf (value, "%d", dpd->FORM.Enum.SupportedValue[i].i32 ); break;
			case PTP_DTC_UINT16:	sprintf (value, "%u", dpd->FORM.Enum.SupportedValue[i].u16 ); break;
			case PTP_DTC_INT16:	sprintf (value, "%d", dpd->FORM.Enum.SupportedValue[i].i16 ); break;
			case PTP_DTC_UINT8:	sprintf (value, "%u", dpd->FORM.Enum.SupportedValue[i].u8  ); break;
			case PTP_DTC_INT8:	sprintf (value, "%d", dpd->FORM.Enum.SupportedValue[i].i8  ); break;
			default: sprintf (value,_("unexpected datatype %i"),dpd->DataType); return GP_ERROR;
			}
			gp_widget_add_choice (*widget,value);
		}
	}
	if (dpd->FormFlag == PTP_DPFF_Range) {
		float b = 0, t = 0, s = 0;

#define X(type,u) case type: b = (float)dpd->FORM.Range.MinValue.u; t = (float)dpd->FORM.Range.MaxValue.u; s = (float)dpd->FORM.Range.StepSize.u; break;
		switch (dpd->DataType) {
		X(PTP_DTC_UINT32,u32)
		X(PTP_DTC_INT32,i32)
		X(PTP_DTC_UINT16,u16)
		X(PTP_DTC_INT16,i16)
		X(PTP_DTC_UINT8,u8)
		X(PTP_DTC_INT8,i8)
		}
#undef X
		gp_widget_set_range (*widget, b, t, s);
	}
	return GP_OK;
}

static int
_put_INT(CONFIG_PUT_ARGS) {
	if (dpd->FormFlag == PTP_DPFF_Range) {
		float f;

		CR (gp_widget_get_value(widget, &f));
		switch (dpd->DataType) {
		case PTP_DTC_UINT32:	propval->u32 = f; break;
		case PTP_DTC_INT32:	propval->i32 = f; break;
		case PTP_DTC_UINT16:	propval->u16 = f; break;
		case PTP_DTC_INT16:	propval->i16 = f; break;
		case PTP_DTC_UINT8:	propval->u8 = f; break;
		case PTP_DTC_INT8:	propval->i8 = f; break;
		}
		return GP_OK;
	} else {
		char *value;
		unsigned int u;
		int i;

		CR (gp_widget_get_value(widget, &value));

		switch (dpd->DataType) {
		case PTP_DTC_UINT32:
		case PTP_DTC_UINT16:
		case PTP_DTC_UINT8:
			C_PARAMS (1 == sscanf (value, "%u", &u ));
			break;
		case PTP_DTC_INT32:
		case PTP_DTC_INT16:
		case PTP_DTC_INT8:
			C_PARAMS (1 == sscanf (value, "%d", &i ));
			break;
		default:
			return GP_ERROR;
		}
		switch (dpd->DataType) {
		case PTP_DTC_UINT32: propval->u32 = u; break;
		case PTP_DTC_INT32:  propval->i32 = i; break;
		case PTP_DTC_UINT16: propval->u16 = u; break;
		case PTP_DTC_INT16:  propval->i16 = i; break;
		case PTP_DTC_UINT8:  propval->u8  = u; break;
		case PTP_DTC_INT8:   propval->i8  = i; break;
		}
	}
	return GP_OK;
}

static int
_get_Nikon_FlashReady(CONFIG_GET_ARGS) {
	if (dpd->FormFlag != PTP_DPFF_Range)
		return GP_ERROR_NOT_SUPPORTED;
	if (dpd->DataType != PTP_DTC_UINT8)
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name ( *widget, menu->name);
	gp_widget_add_choice (*widget,_("Not ready"));
	gp_widget_add_choice (*widget,_("Ready"));
	gp_widget_set_value ( *widget, (dpd->CurrentValue.u8?_("Ready"):_("Not ready")));
	return GP_OK;
}

static int
_get_Nikon_OnOff_UINT8(CONFIG_GET_ARGS) {
	if (dpd->FormFlag != PTP_DPFF_Range)
		return (GP_ERROR_NOT_SUPPORTED);
	if (dpd->DataType != PTP_DTC_UINT8)
		return (GP_ERROR_NOT_SUPPORTED);
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name ( *widget, menu->name);
	gp_widget_add_choice (*widget,_("On"));
	gp_widget_add_choice (*widget,_("Off"));
	gp_widget_set_value ( *widget, (dpd->CurrentValue.u8?_("On"):_("Off")));
	return (GP_OK);
}

static int
_put_Nikon_OnOff_UINT8(CONFIG_PUT_ARGS) {
	char *value;

	CR (gp_widget_get_value(widget, &value));
	if(!strcmp(value,_("On"))) {
		propval->u8 = 1;
		return (GP_OK);
	}
	if(!strcmp(value,_("Off"))) {
		propval->u8 = 0;
		return (GP_OK);
	}
	return (GP_ERROR);
}

static int
_get_Nikon_OffOn_UINT8(CONFIG_GET_ARGS) {
	if (dpd->FormFlag != PTP_DPFF_Range)
		return (GP_ERROR_NOT_SUPPORTED);
	if (dpd->DataType != PTP_DTC_UINT8)
		return (GP_ERROR_NOT_SUPPORTED);
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name ( *widget, menu->name);
	gp_widget_add_choice (*widget,_("On"));
	gp_widget_add_choice (*widget,_("Off"));
	gp_widget_set_value ( *widget, (!dpd->CurrentValue.u8?_("On"):_("Off")));
	return (GP_OK);
}

static int
_put_Nikon_OffOn_UINT8(CONFIG_PUT_ARGS) {
	char *value;

	CR (gp_widget_get_value(widget, &value));
	if(!strcmp(value,_("On"))) {
		propval->u8 = 0;
		return (GP_OK);
	}
	if(!strcmp(value,_("Off"))) {
		propval->u8 = 1;
		return (GP_OK);
	}
	return (GP_ERROR);
}

#define PUT_SONY_VALUE_(bits,inttype) 								\
static int										\
_put_sony_value_##bits (PTPParams*params, uint16_t prop, inttype value,int useenumorder) {	\
	GPContext 		*context = ptp_context_get (params->data);		\
	PTPDevicePropDesc	dpd;							\
	PTPPropValue		propval;						\
	inttype			origval;						\
	time_t			start,end;						\
	int			tries = 100;	/* 100 steps allowed towards the new value */	\
	int			firstloop = 1;						\
											\
	GP_LOG_D("setting 0x%04x to 0x%08x", prop, value);				\
											\
	C_PTP_REP (ptp_sony_getalldevicepropdesc (params));				\
	C_PTP_REP (ptp_generic_getdevicepropdesc (params, prop, &dpd));			\
	if (value == dpd.CurrentValue.bits) {						\
		GP_LOG_D("value is already 0x%08x", value);				\
		return GP_OK;								\
	}										\
fallback:										\
	useenumorder = useenumorder && (dpd.FormFlag & PTP_DPFF_Enumeration) && dpd.FORM.Enum.NumberOfValues; \
	do {										\
		int posorig = -1, posnew = -1, posnow = -1; \
		origval = dpd.CurrentValue.bits;					\
		/* if it is a ENUM, the camera will walk through the ENUM */		\
		if (useenumorder) {		\
			int i;				\
											\
			for (i=0;i<dpd.FORM.Enum.NumberOfValues;i++) {			\
				if (origval == dpd.FORM.Enum.SupportedValue[i].bits)	\
					posorig = i;					\
				if (value == dpd.FORM.Enum.SupportedValue[i].bits)	\
					posnew = i;					\
				if ((posnew != -1) && (posorig != -1))			\
					break;						\
			}								\
			if (posnew == -1) {						\
				gp_context_error (context, _("Target value is not in enumeration."));\
				return GP_ERROR_BAD_PARAMETERS;				\
			}								\
			GP_LOG_D("posnew %d, posorig %d, value %d", posnew, posorig, value);	\
			if (posnew == posorig)						\
				break;							\
			/*								\
			Note: Sony seems to report values in an enum that are not	\
			actually supported under certain configurations (e.g. ISO).	\
			If we use `posnew - posorig` to ask camera to jump to the	\
			required position, it will end up overshooting, and on the next	\
			cycle will try to move by the same `posnew - posorig` in the	\
			opposite direction, overshoot again, and so on infinitely.	\
			Instead, we have to ask camera to +/- values one by one and read	\
			back the value it _actually_ switched to each time.		\
			Update: try the large jump first, if that does not work, use single jumps \
			*/ 								\
			if (posnew > posorig)						\
				propval.u8 = firstloop?(posnew-posorig):0x01;		\
			else								\
				propval.u8 = firstloop?(0x100-(posorig-posnew)):0xff;	\
			firstloop = 0;							\
		} else {								\
			if (value == origval)						\
				break;							\
			if (value > origval)						\
				propval.u8 = 0x01;					\
			else								\
				propval.u8 = 0xff;					\
		}									\
		C_PTP_REP (ptp_sony_setdevicecontrolvalueb (params, prop, &propval, PTP_DTC_UINT8 ));\
											\
		GP_LOG_D ("value is (0x%x vs target 0x%x)", origval, value);		\
											\
		/* we tell the camera to do it, but it takes around 0.7 seconds for the SLT-A58 */	\
		time(&start);								\
		do {									\
			C_PTP_REP (ptp_sony_getalldevicepropdesc (params));		\
			C_PTP_REP (ptp_generic_getdevicepropdesc (params, prop, &dpd));	\
											\
			if (dpd.CurrentValue.bits == value) {				\
				GP_LOG_D ("Value matched!");				\
				break;							\
			}								\
			if (dpd.CurrentValue.bits != origval) {				\
				GP_LOG_D ("value changed (0x%x vs 0x%x vs target 0x%x), next step....", dpd.CurrentValue.bits, origval, value);\
				break;							\
			}								\
											\
			usleep(200*1000);						\
											\
			time(&end);							\
		} while (end-start <= 3);						\
											\
		int overshoot = 0; \
		if (useenumorder) { \
			for (int i=0;i<dpd.FORM.Enum.NumberOfValues;i++) {			\
				if (dpd.CurrentValue.bits == dpd.FORM.Enum.SupportedValue[i].bits) {	\
					posnow = i;					\
					break;						\
				}							\
			}								\
			GP_LOG_D("posnow %d, value %d", posnow, dpd.CurrentValue.bits);	\
											\
			/*								\
			 If we made a small +-1 adjustment, check for overshoot.	\
			 However, use enum position instead of value itself for comparisons as enums		\
			 are not always sorted (e.g. Auto ISO has higher numerical value but comes earlier).	\
			*/								\
			overshoot = ((propval.u8 == 0x01) && (posnow > posnew)) || ((propval.u8 == 0xff) && (posnow < posnew)); \
		} else { 								\
			overshoot = ((propval.u8 == 0x01) && (dpd.CurrentValue.bits > value)) || ((propval.u8 == 0xff) && (dpd.CurrentValue.bits < value)); \
		} 									\
											\
		if (overshoot) {							\
			GP_LOG_D ("We overshooted value, maybe not exact match possible. Break!");	\
			break;								\
		}									\
											\
		if (dpd.CurrentValue.bits == value) {					\
			GP_LOG_D ("Value matched!");					\
			break;								\
		}									\
		if (dpd.CurrentValue.bits == origval) {					\
			GP_LOG_D ("value did not change (0x%x vs 0x%x vs target 0x%x), not good ...", dpd.CurrentValue.bits, origval, value);\
			break;								\
		}									\
		/* We did not get there. Did we hit 0? */				\
		if (useenumorder) {							\
			if (posnow == -1) {						\
				GP_LOG_D ("Now value is not in enumeration, falling back to ordered tries.");\
				useenumorder = 0;					\
				goto fallback;						\
			}								\
			if ((posnow == 0) && (propval.u8 == 0xff)) {			\
				gp_context_error (context, _("Sony was not able to set the new value, is it valid?"));	\
				GP_LOG_D ("hit bottom of enumeration, not good.");	\
				return GP_ERROR;					\
			}								\
			if ((posnow == dpd.FORM.Enum.NumberOfValues-1) && (propval.u8 == 0x01)) {			\
				GP_LOG_D ("hit top of enumeration, not good.");		\
				gp_context_error (context, _("Sony was not able to set the new value, is it valid?"));	\
				return GP_ERROR;					\
			}								\
		} 									\
	} while (tries--);/* occasionally we fail, make an escape path */		\
	return GP_OK;									\
}

PUT_SONY_VALUE_(u16,uint16_t) /* _put_sony_value_u16 */
PUT_SONY_VALUE_(i16,int16_t) /* _put_sony_value_i16 */
PUT_SONY_VALUE_(u32,uint32_t) /* _put_sony_value_u32 */

static int
_get_CANON_FirmwareVersion(CONFIG_GET_ARGS) {
	char value[64];

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (dpd->DataType != PTP_DTC_UINT32) {
		sprintf (value,_("unexpected datatype %i"),dpd->DataType);
	} else {
		uint32_t x = dpd->CurrentValue.u32;
		sprintf (value,"%d.%d.%d.%d",((x&0xff000000)>>24),((x&0xff0000)>>16),((x&0xff00)>>8),x&0xff);
	}
	gp_widget_set_value (*widget,value);
	return (GP_OK);
}

static struct deviceproptableu16 whitebalance[] = {
	{ N_("Manual"),			0x0001, 0 },
	{ N_("Automatic"),		0x0002, 0 },
	{ N_("One-push Automatic"),	0x0003, 0 },
	{ N_("Daylight"),		0x0004, 0 },
	{ N_("Fluorescent"),		0x0005, 0 },
	{ N_("Tungsten"),		0x0006, 0 },
	{ N_("Flash"),			0x0007, 0 },
	{ N_("Cloudy"),			0x8010, PTP_VENDOR_NIKON },
	{ N_("Shade"),			0x8011, PTP_VENDOR_NIKON },
	{ N_("Color Temperature"),	0x8012, PTP_VENDOR_NIKON },
	{ N_("Preset"),			0x8013, PTP_VENDOR_NIKON },
	{ N_("Off"),			0x8014, PTP_VENDOR_NIKON },
	{ N_("Natural light auto"),	0x8016, PTP_VENDOR_NIKON },

	{ N_("Fluorescent Lamp 1"),	0x8001, PTP_VENDOR_FUJI },
	{ N_("Fluorescent Lamp 2"),	0x8002, PTP_VENDOR_FUJI },
	{ N_("Fluorescent Lamp 3"),	0x8003, PTP_VENDOR_FUJI },
	{ N_("Fluorescent Lamp 4"),	0x8004, PTP_VENDOR_FUJI },
	{ N_("Fluorescent Lamp 5"),	0x8005, PTP_VENDOR_FUJI },
	{ N_("Shade"),			0x8006, PTP_VENDOR_FUJI },
	{ N_("Choose Color Temperature"),0x8007, PTP_VENDOR_FUJI },
	{ N_("Preset Custom 1"),	0x8008, PTP_VENDOR_FUJI },
	{ N_("Preset Custom 2"),	0x8009, PTP_VENDOR_FUJI },
	{ N_("Preset Custom 3"),	0x800a, PTP_VENDOR_FUJI },
	{ N_("Preset Custom 4"),	0x800b, PTP_VENDOR_FUJI },
	{ N_("Preset Custom 5"),	0x800c, PTP_VENDOR_FUJI },

	{ N_("Shade"),			0x8011, PTP_VENDOR_SONY },
	{ N_("Cloudy"),			0x8010, PTP_VENDOR_SONY },
	{ N_("Fluorescent: Warm White"),0x8001, PTP_VENDOR_SONY },
	{ N_("Fluorescent: Cold White"),0x8002, PTP_VENDOR_SONY },
	{ N_("Fluorescent: Day White"),	0x8003, PTP_VENDOR_SONY },
	{ N_("Fluorescent: Daylight"),	0x8004, PTP_VENDOR_SONY },
	{ N_("Choose Color Temperature"),0x8012, PTP_VENDOR_SONY },
	{ N_("Preset 1"),		0x8020, PTP_VENDOR_SONY },
	{ N_("Preset 2"),		0x8021, PTP_VENDOR_SONY },
	{ N_("Preset 3"),		0x8022, PTP_VENDOR_SONY },
	{ N_("Preset"),			0x8023, PTP_VENDOR_SONY },
	{ N_("Underwater: Auto"),	0x8030, PTP_VENDOR_SONY },

	{ N_("Shade"),			0x8001, PTP_VENDOR_PENTAX },
	{ N_("Cloudy"),			0x8002, PTP_VENDOR_PENTAX },
	{ N_("Tungsten 2"),		0x8020, PTP_VENDOR_PENTAX },
	{ N_("Fluorescent: Daylight"),	0x8003, PTP_VENDOR_PENTAX },
	{ N_("Fluorescent: Day White"),	0x8004, PTP_VENDOR_PENTAX },
	{ N_("Fluorescent: White"),	0x8005, PTP_VENDOR_PENTAX },
	{ N_("Fluorescent: Tungsten"),	0x8006, PTP_VENDOR_PENTAX },
};
GENERIC16TABLE(WhiteBalance,whitebalance)

static struct deviceproptableu16 olympus_whitebalance[] = {
	{ N_("Automatic"),		0x0001, 0 },
	{ N_("Daylight"),		0x0002, 0 },
	{ N_("Shade"),			0x0003, 0 },
	{ N_("Cloudy"),			0x0004, 0 },
	{ N_("Tungsten"),		0x0005, 0 },
	{ N_("Fluorescent"),		0x0006, 0 },
	{ N_("Underwater"),		0x0007, 0 },
	{ N_("Flash"),			0x0008, 0 },
	{ N_("Preset 1"),		0x0009, 0 },
	{ N_("Preset 2"),		0x000a, 0 },
	{ N_("Preset 3"),		0x000b, 0 },
	{ N_("Preset 4"),		0x000c, 0 },
	{ N_("Custom"),			0x000d, 0 },
};
GENERIC16TABLE(Olympus_WhiteBalance,olympus_whitebalance)

static struct deviceproptableu16 fuji_imageformat[] = {
	{ N_("RAW"),			1,	PTP_VENDOR_FUJI },
	{ N_("JPEG Fine"),		2,	PTP_VENDOR_FUJI },
	{ N_("JPEG Normal"),		3,	PTP_VENDOR_FUJI },
	{ N_("RAW + JPEG Fine"),	4,	PTP_VENDOR_FUJI },
	{ N_("RAW + JPEG Normal"),	5,	PTP_VENDOR_FUJI },
};
GENERIC16TABLE(Fuji_ImageFormat,fuji_imageformat)

static struct deviceproptableu16 fuji_graineffect[] = {
	{ N_("Weak Small"),	2,	PTP_VENDOR_FUJI },
	{ N_("Strong Small"),	3,	PTP_VENDOR_FUJI },
	{ N_("Weak Large"),	4,	PTP_VENDOR_FUJI },
	{ N_("Strong Large"),	5,	PTP_VENDOR_FUJI },
	{ N_("Off Small"),	6,	PTP_VENDOR_FUJI },
	{ N_("Off Large"),	7,	PTP_VENDOR_FUJI },
};
GENERIC16TABLE(Fuji_GrainEffect,fuji_graineffect)

static struct deviceproptableu16 olympus_imageformat[] = {
	{ N_("RAW"),			0x020,	PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("Large Fine JPEG"),	0x101,	PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("Large Normal JPEG"),	0x102,	PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("Medium Normal JPEG"),	0x103,	PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("Small Normal JPEG"),	0x104,	PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("Large Fine JPEG+RAW"),	0x121,	PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("Large Normal JPEG+RAW"),	0x122,	PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("Medium Normal JPEG+RAW"),	0x123,	PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("Small Normal JPEG+RAW"),	0x124,	PTP_VENDOR_GP_OLYMPUS_OMD },
};
GENERIC16TABLE(Olympus_Imageformat,olympus_imageformat)

static struct deviceproptableu16 fuji_releasemode[] = {
	{ N_("Single frame"),		1,	PTP_VENDOR_FUJI },
	{ N_("Continuous low speed"),	2,	PTP_VENDOR_FUJI },
	{ N_("Continuous high speed"),	3,	PTP_VENDOR_FUJI },
	{ N_("Self-timer"),		4,	PTP_VENDOR_FUJI },
	{ N_("Mup Mirror up"),		5,	PTP_VENDOR_FUJI },
};
GENERIC16TABLE(Fuji_ReleaseMode,fuji_releasemode)

static struct deviceproptableu32 sony3_capturemode[] = {
	{ N_("Single Shot"),				0x00000001, 	0 },
	{ N_("Continuous Shooting Hi"),			0x00010002, 	0 },
	{ N_("Continuous Shooting Hi+"),		0x00018010, 	0 },
	{ N_("Continuous Shooting Hi-Live"),		0x00018011, 	0 },
	{ N_("Continuous Shooting Lo"),			0x00018012, 	0 },
	{ N_("Continuous Shooting"),			0x00018013, 	0 },
	{ N_("Continuous Shooting Speed Priority"),	0x00018014, 	0 },
	{ N_("Continuous Shooting Mid"), 		0x00018015, 	0 },
	{ N_("Continuous Shooting Mid-Live"),		0x00018016, 	0 },
	{ N_("Continuous Shooting Lo-Live"),		0x00018017, 	0 },
	{ N_("Timelapse"),				0x00020003, 	0 },
	{ N_("Self Timer 5 Sec."),			0x00038003, 	0 },
	{ N_("Self Timer 10 Sec."),			0x00038004, 	0 },
	{ N_("Self Timer 2 Sec."),			0x00038005, 	0 },
	{ N_("Continuous Bracket 0.3 EV 2 Img. +"),	0x0004C237,	0 },
	{ N_("Continuous Bracket 0.3 EV 2 Img. -"),	0x0004C23F,	0 },
	{ N_("Continuous Bracket 0.3 EV 3 Img."),	0x00048337,	0 },
	{ N_("Continuous Bracket 0.3 EV 5 Img."),	0x00048537,	0 },
	{ N_("Continuous Bracket 0.3 EV 7 Img."),	0x00048737,	0 },
	{ N_("Continuous Bracket 0.3 EV 9 Img."),	0x00048937,	0 },
	{ N_("Continuous Bracket 0.5 EV 2 Img. +"),	0x0004C257,	0 },
	{ N_("Continuous Bracket 0.5 EV 2 Img. -"),	0x0004C25F,	0 },
	{ N_("Continuous Bracket 0.5 EV 3 Img."),	0x00048357,	0 },
	{ N_("Continuous Bracket 0.5 EV 5 Img."),	0x00048557,	0 },
	{ N_("Continuous Bracket 0.5 EV 7 Img."),	0x00048757,	0 },
	{ N_("Continuous Bracket 0.5 EV 9 Img."),	0x00048957,	0 },
	{ N_("Continuous Bracket 0.7 EV 2 Img. +"),	0x0004C277,	0 },
	{ N_("Continuous Bracket 0.7 EV 2 Img. -"),	0x0004C27F,	0 },
	{ N_("Continuous Bracket 0.7 EV 3 Img."),	0x00048377,	0 },
	{ N_("Continuous Bracket 0.7 EV 5 Img."),	0x00048577,	0 },
	{ N_("Continuous Bracket 0.7 EV 7 Img."),	0x00048777,	0 },
	{ N_("Continuous Bracket 0.7 EV 9 Img."),	0x00048977,	0 },
	{ N_("Continuous Bracket 1.0 EV 2 Img. +"),	0x0004C211,	0 },
	{ N_("Continuous Bracket 1.0 EV 2 Img. -"),	0x0004C219,	0 },
	{ N_("Continuous Bracket 1.0 EV 3 Img."),	0x00048311,	0 },
	{ N_("Continuous Bracket 1.0 EV 5 Img."),	0x00048511,	0 },
	{ N_("Continuous Bracket 1.0 EV 7 Img."),	0x00048711,	0 },
	{ N_("Continuous Bracket 1.0 EV 9 Img."),	0x00048911,	0 },
	{ N_("Continuous Bracket 1.3 EV 2 Img. +"),	0x0004C241,	0 },
	{ N_("Continuous Bracket 1.3 EV 2 Img. -"),	0x0004C249,	0 },
	{ N_("Continuous Bracket 1.3 EV 3 Img."),	0x00048341,	0 },
	{ N_("Continuous Bracket 1.3 EV 5 Img."),	0x00048541,	0 },
	{ N_("Continuous Bracket 1.3 EV 7 Img."),	0x00048741,	0 },
	{ N_("Continuous Bracket 1.5 EV 2 Img. +"),	0x0004C261,	0 },
	{ N_("Continuous Bracket 1.5 EV 2 Img. -"),	0x0004C269,	0 },
	{ N_("Continuous Bracket 1.5 EV 3 Img."), 	0x00048361,	0 },
	{ N_("Continuous Bracket 1.5 EV 5 Img."), 	0x00048561,	0 },
	{ N_("Continuous Bracket 1.5 EV 7 Img."), 	0x00048761,	0 },
	{ N_("Continuous Bracket 1.7 EV 2 Img. +"),	0x0004C281,	0 },
	{ N_("Continuous Bracket 1.7 EV 2 Img. -"),	0x0004C289,	0 },
	{ N_("Continuous Bracket 1.7 EV 3 Img."),	0x00048381,	0 },
	{ N_("Continuous Bracket 1.7 EV 5 Img."),	0x00048581,	0 },
	{ N_("Continuous Bracket 1.7 EV 7 Img."),	0x00048781,	0 },
	{ N_("Continuous Bracket 2.0 EV 2 Img. +"),	0x0004C221,	0 },
	{ N_("Continuous Bracket 2.0 EV 2 Img. -"),	0x0004C229,	0 },
	{ N_("Continuous Bracket 2.0 EV 3 Img."),	0x00048321,	0 },
	{ N_("Continuous Bracket 2.0 EV 5 Img."),	0x00048521,	0 },
	{ N_("Continuous Bracket 2.0 EV 7 Img."),	0x00048721,	0 },
	{ N_("Continuous Bracket 2.3 EV 2 Img. +"),	0x0004C251,	0 },
	{ N_("Continuous Bracket 2.3 EV 2 Img. -"),	0x0004C259,	0 },
	{ N_("Continuous Bracket 2.3 EV 3 Img."), 	0x00048351,	0 },
	{ N_("Continuous Bracket 2.3 EV 5 Img."), 	0x00048551,	0 },
	{ N_("Continuous Bracket 2.5 EV 2 Img. +"),	0x0004C271,	0 },
	{ N_("Continuous Bracket 2.5 EV 2 Img. -"),	0x0004C279,	0 },
	{ N_("Continuous Bracket 2.5 EV 3 Img."), 	0x00048371,	0 },
	{ N_("Continuous Bracket 2.5 EV 5 Img."), 	0x00048571,	0 },
	{ N_("Continuous Bracket 2.7 EV 2 Img. +"), 	0x0004C291,	0 },
	{ N_("Continuous Bracket 2.7 EV 2 Img. -"), 	0x0004C299,	0 },
	{ N_("Continuous Bracket 2.7 EV 3 Img."), 	0x00048391,	0 },
	{ N_("Continuous Bracket 2.7 EV 5 Img."), 	0x00048591,	0 },
	{ N_("Continuous Bracket 3.0 EV 2 Img. +"), 	0x0004C231,	0 },
	{ N_("Continuous Bracket 3.0 EV 2 Img. -"), 	0x0004C239,	0 },
	{ N_("Continuous Bracket 3.0 EV 3 Img."), 	0x00048331,	0 },
	{ N_("Continuous Bracket 3.0 EV 5 Img."), 	0x00048531,	0 },
	{ N_("Single Bracket 0.3 EV 2 Img. +"), 	0x0005C236,	0 },
	{ N_("Single Bracket 0.3 EV 2 Img. -"), 	0x0005C23E,	0 },
	{ N_("Single Bracket 0.3 EV 3 Img."), 		0x00058336,	0 },
	{ N_("Single Bracket 0.3 EV 5 Img."), 		0x00058536,	0 },
	{ N_("Single Bracket 0.3 EV 7 Img."), 		0x00058736,	0 },
	{ N_("Single Bracket 0.3 EV 9 Img."), 		0x00058936,	0 },
	{ N_("Single Bracket 0.5 EV 2 Img. +"), 	0x0005C256,	0 },
	{ N_("Single Bracket 0.5 EV 2 Img. -"), 	0x0005C25E,	0 },
	{ N_("Single Bracket 0.5 EV 3 Img."), 		0x00058356,	0 },
	{ N_("Single Bracket 0.5 EV 5 Img."), 		0x00058556,	0 },
	{ N_("Single Bracket 0.5 EV 7 Img."), 		0x00058756,	0 },
	{ N_("Single Bracket 0.5 EV 9 Img."), 		0x00058956,	0 },
	{ N_("Single Bracket 0.7 EV 2 Img. +"), 	0x0005C276,	0 },
	{ N_("Single Bracket 0.7 EV 2 Img. -"), 	0x0005C27E,	0 },
	{ N_("Single Bracket 0.7 EV 3 Img."), 		0x00058376,	0 },
	{ N_("Single Bracket 0.7 EV 5 Img."), 		0x00058576,	0 },
	{ N_("Single Bracket 0.7 EV 7 Img."), 		0x00058776,	0 },
	{ N_("Single Bracket 0.7 EV 9 Img."), 		0x00058976,	0 },
	{ N_("Single Bracket 1.0 EV 2 Img. +"), 	0x0005C210,	0 },
	{ N_("Single Bracket 1.0 EV 2 Img. -"), 	0x0005C218,	0 },
	{ N_("Single Bracket 1.0 EV 3 Img."), 		0x00058310,	0 },
	{ N_("Single Bracket 1.0 EV 5 Img."), 		0x00058510,	0 },
	{ N_("Single Bracket 1.0 EV 7 Img."), 		0x00058710,	0 },
	{ N_("Single Bracket 1.0 EV 9 Img."), 		0x00058910,	0 },
	{ N_("Single Bracket 1.3 EV 2 Img. +"), 	0x0005C240,	0 },
	{ N_("Single Bracket 1.3 EV 2 Img. -"), 	0x0005C248,	0 },
	{ N_("Single Bracket 1.3 EV 3 Img."), 		0x00058340,	0 },
	{ N_("Single Bracket 1.3 EV 5 Img."), 		0x00058540,	0 },
	{ N_("Single Bracket 1.3 EV 7 Img."), 		0x00058740,	0 },
	{ N_("Single Bracket 1.5 EV 2 Img. +"), 	0x0005C260,	0 },
	{ N_("Single Bracket 1.5 EV 2 Img. -"), 	0x0005C268,	0 },
	{ N_("Single Bracket 1.5 EV 3 Img."), 		0x00058360,	0 },
	{ N_("Single Bracket 1.5 EV 5 Img."), 		0x00058560,	0 },
	{ N_("Single Bracket 1.5 EV 7 Img."), 		0x00058760,	0 },
	{ N_("Single Bracket 1.7 EV 2 Img. +"), 	0x0005C280,	0 },
	{ N_("Single Bracket 1.7 EV 2 Img. -"), 	0x0005C288,	0 },
	{ N_("Single Bracket 1.7 EV 3 Img."),		0x00058380,	0 },
	{ N_("Single Bracket 1.7 EV 5 Img."),		0x00058580,	0 },
	{ N_("Single Bracket 1.7 EV 7 Img."),		0x00058780,	0 },
	{ N_("Single Bracket 2.0 EV 2 Img. +"),		0x0005C220,	0 },
	{ N_("Single Bracket 2.0 EV 2 Img. -"),		0x0005C228,	0 },
	{ N_("Single Bracket 2.0 EV 3 Img."),		0x00058320,	0 },
	{ N_("Single Bracket 2.0 EV 5 Img."),		0x00058520,	0 },
	{ N_("Single Bracket 2.0 EV 7 Img."),		0x00058720,	0 },
	{ N_("Single Bracket 2.3 EV 2 Img. +"),		0x0005C250,	0 },
	{ N_("Single Bracket 2.3 EV 2 Img. -"),		0x0005C258,	0 },
	{ N_("Single Bracket 2.3 EV 3 Img."),		0x00058350,	0 },
	{ N_("Single Bracket 2.3 EV 5 Img."),		0x00058550,	0 },
	{ N_("Single Bracket 2.5 EV 2 Img. +"),		0x0005C270,	0 },
	{ N_("Single Bracket 2.5 EV 2 Img. -"),		0x0005C278,	0 },
	{ N_("Single Bracket 2.5 EV 3 Img."),		0x00058370,	0 },
	{ N_("Single Bracket 2.5 EV 5 Img."),		0x00058570,	0 },
	{ N_("Single Bracket 2.7 EV 2 Img. +"),		0x0005C290,	0 },
	{ N_("Single Bracket 2.7 EV 2 Img. -"),		0x0005C298,	0 },
	{ N_("Single Bracket 2.7 EV 3 Img."),		0x00058390,	0 },
	{ N_("Single Bracket 2.7 EV 5 Img."),		0x00058590,	0 },
	{ N_("Single Bracket 3.0 EV 2 Img. +"),		0x0005C230,	0 },
	{ N_("Single Bracket 3.0 EV 2 Img. -"),		0x0005C238,	0 },
	{ N_("Single Bracket 3.0 EV 3 Img."),		0x00058330,	0 },
	{ N_("Single Bracket 3.0 EV 5 Img."),		0x00058530,	0 },
	{ N_("White Balance Bracket Lo"),		0x00068018, 	0 },
	{ N_("White Balance Bracket Hi"),		0x00068028, 	0 },
	{ N_("DRO Bracket Lo"),				0x00078019,	0 },
	{ N_("DRO Bracket Hi"),				0x00078029,	0 },
	{ N_("LPF Bracket"),				0x0007801A,	0 },
	{ N_("Remote Commander"),			0x0007800A,	0 },
	{ N_("Mirror Up"),				0x0007800B,	0 },
	{ N_("Self Portrait 1 Person"),			0x00078006,	0 },
	{ N_("Self Portrait 2 People"),			0x00078007,	0 },
	{ N_("Continuous Self Timer 3 Img."),		0x00088008,	0 },
	{ N_("Continuous Self Timer 5 Img."),		0x00088009,	0 },
	{ N_("Continuous Self Timer 3 Img. 5 Sec."),	0x0008800C,	0 },
	{ N_("Continuous Self Timer 5 Img. 5 Sec."),	0x0008800D,	0 },
	{ N_("Continuous Self Timer 3 Img. 2 Sec."),	0x0008800E,	0 },
	{ N_("Continuous Self Timer 5 Img. 2 Sec."),	0x0008800F,	0 },
	{ N_("Spot Burst Shooting Lo"),			0x00098030,	0 },
	{ N_("Spot Burst Shooting Mid"),		0x00098031,	0 },
	{ N_("Spot Burst Shooting Hi"),			0x00098032,	0 },
	{ N_("Focus Bracket"),				0x000A8040,	0 },
};
GENERIC32TABLE(Sony3_CaptureMode,sony3_capturemode)

static struct deviceproptableu16 fuji_filmsimulation[] = {
	{ N_("PROVIA/Standard"),            1,	PTP_VENDOR_FUJI },
	{ N_("Velvia/Vivid"),               2,	PTP_VENDOR_FUJI },
	{ N_("ASTIA/Soft"),                 3,	PTP_VENDOR_FUJI },
	{ N_("PRO Neg.Hi"),                 4,	PTP_VENDOR_FUJI },
	{ N_("PRO Neg.Std"),                5,	PTP_VENDOR_FUJI },
	{ N_("Black & White"),              6,	PTP_VENDOR_FUJI },
	{ N_("Black & White+Ye Filter"),    7,	PTP_VENDOR_FUJI },
	{ N_("Black & White+R Filter"),     8,	PTP_VENDOR_FUJI },
	{ N_("Black & White+G Filter"),     9,	PTP_VENDOR_FUJI },
	{ N_("Sepia"),                      10,	PTP_VENDOR_FUJI },
	{ N_("Classic Chrome"),             11,	PTP_VENDOR_FUJI },
	{ N_("ACROS"),                      12,	PTP_VENDOR_FUJI },
	{ N_("ACROS+Ye Filter"),            13,	PTP_VENDOR_FUJI },
	{ N_("ACROS+R Filter,"),            14,	PTP_VENDOR_FUJI },
	{ N_("ACROS+G Filter"),             15,	PTP_VENDOR_FUJI },
	{ N_("ETERNA/Cinema"),              16,	PTP_VENDOR_FUJI },
	{ N_("Classic Neg"),                17,	PTP_VENDOR_FUJI },
	{ N_("ETERNA BLEACH BYPASS"),       18,	PTP_VENDOR_FUJI },
};
GENERIC16TABLE(Fuji_FilmSimulation,fuji_filmsimulation)

static struct deviceproptableu16 fuji_prioritymode[] = {
	{ N_("Camera"),	1,	PTP_VENDOR_FUJI },
	{ N_("USB"),	2,	PTP_VENDOR_FUJI },
};
GENERIC16TABLE(Fuji_PriorityMode,fuji_prioritymode)

static int
_get_ExpCompensation(CONFIG_GET_ARGS) {
	int j;
	char buf[13];

	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return GP_ERROR;
	if (dpd->DataType != PTP_DTC_INT16)
		return GP_ERROR;
	/* An enumeration that advertises no values is not a usable control.
	 *
	 * Evidence: patcher #269 measured exposurecompensation returning a widget
	 * with choices=0 on a live K-3 III (USB 25fb:0189), reproducibly 3/3, while
	 * iso/aperture/whitebalance/shutter all returned populated lists in the same
	 * session.  That symptom pins the descriptor shape by deduction rather than
	 * by a direct GetDevicePropDesc capture: this function returns GP_ERROR
	 * unless FormFlag is Enumeration and DataType is INT16, so a widget that was
	 * created at all must have had both -- leaving NumberOfValues == 0 as the only
	 * remaining explanation for zero choices.  Treat that descriptor as unusable
	 * and fail closed, which is the same policy _pentax_prop_get already applies
	 * to vendor properties.  Do not promote this to a confirmed descriptor dump
	 * until GetDevicePropDesc is captured on the body. */
	if (dpd->FORM.Enum.NumberOfValues == 0)
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (j=0;j<dpd->FORM.Enum.NumberOfValues; j++) {
		sprintf(buf, "%g", dpd->FORM.Enum.SupportedValue[j].i16/1000.0);
		gp_widget_add_choice (*widget,buf);
	}
	sprintf(buf, "%g", dpd->CurrentValue.i16/1000.0);
	gp_widget_set_value (*widget,buf);
	return GP_OK;
}

static int
_put_ExpCompensation(CONFIG_PUT_ARGS) {
	char	*value;
	float	x;
	int16_t	val, targetval = 0;
	int	mindist = 65535, j;

	CR (gp_widget_get_value(widget, &value));
	if (1 != sscanf(value,"%g", &x))
		return GP_ERROR;

	/* float processing is not always hitting the right values, but close */
	val = x*1000.0;
	for (j=0;j<dpd->FORM.Enum.NumberOfValues; j++) {
		if (abs(dpd->FORM.Enum.SupportedValue[j].i16 - val) < mindist) {
			mindist = abs(dpd->FORM.Enum.SupportedValue[j].i16 - val);
			targetval = dpd->FORM.Enum.SupportedValue[j].i16;
		}
	}
	propval->i16 = targetval;
	return GP_OK ;
}

/* old method, uses stepping */
static int
_put_Sony_ExpCompensation(CONFIG_PUT_ARGS) {
	int ret;

	ret = _put_ExpCompensation(CONFIG_PUT_NAMES);
	if (ret != GP_OK) return ret;
	*alreadyset = 1;
	return _put_sony_value_i16 (&camera->pl->params, dpd->DevicePropCode, propval->i16, 0);
}

/* new method, can set directly */
static int
_put_Sony_ExpCompensation2(CONFIG_PUT_ARGS) {
	int ret;

	ret = _put_ExpCompensation(CONFIG_PUT_NAMES);
	if (ret != GP_OK) return ret;
	*alreadyset = 1;
	return translate_ptp_result (ptp_sony_setdevicecontrolvaluea (&camera->pl->params, dpd->DevicePropCode, propval, PTP_DTC_INT16));
}

static int
_get_Olympus_ExpCompensation(CONFIG_GET_ARGS) {
	int j;
	char buf[13];

	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return GP_ERROR;
	if (dpd->DataType != PTP_DTC_UINT16)
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (j=0;j<dpd->FORM.Enum.NumberOfValues; j++) {
		sprintf(buf, "%g", dpd->FORM.Enum.SupportedValue[j].i16/1000.0);
		gp_widget_add_choice (*widget,buf);
	}
	sprintf(buf, "%g", dpd->CurrentValue.i16/1000.0);
	gp_widget_set_value (*widget,buf);
	return GP_OK;
}

static int
_put_Olympus_ExpCompensation(CONFIG_PUT_ARGS) {
	char	*value;
	float	x;
	int16_t	val, targetval = 0;
	int	mindist = 65535, j;

	CR (gp_widget_get_value(widget, &value));
	if (1 != sscanf(value,"%g", &x))
		return GP_ERROR;

	/* float processing is not always hitting the right values, but close */
	val = x*1000.0;
	for (j=0;j<dpd->FORM.Enum.NumberOfValues; j++) {
		if (abs(dpd->FORM.Enum.SupportedValue[j].i16 - val) < mindist) {
			mindist = abs(dpd->FORM.Enum.SupportedValue[j].i16 - val);
			targetval = dpd->FORM.Enum.SupportedValue[j].i16;
		}
	}
	propval->i16 = targetval;
	return GP_OK ;
}


static struct deviceproptableu16 canon_assistlight[] = {
	{ N_("On"),	0x0000, PTP_VENDOR_CANON },
	{ N_("Off"),	0x0001, PTP_VENDOR_CANON },
};
GENERIC16TABLE(Canon_AssistLight,canon_assistlight)

static struct deviceproptableu16 canon_autorotation[] = {
	{ N_("On"),	0x0000, PTP_VENDOR_CANON },
	{ N_("Off"),	0x0001, PTP_VENDOR_CANON },
};
GENERIC16TABLE(Canon_AutoRotation,canon_autorotation)

static struct deviceproptableu16 canon_beepmode[] = {
	{ N_("Off"),	0x00, PTP_VENDOR_CANON },
	{ N_("On"),	0x01, PTP_VENDOR_CANON },
};
GENERIC16TABLE(Canon_BeepMode,canon_beepmode)

static int
_get_Canon_ZoomRange(CONFIG_GET_ARGS) {
	float	f, t, b, s;

	if (!(dpd->FormFlag & PTP_DPFF_Range))
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	f = (float)dpd->CurrentValue.u16;
	b = (float)dpd->FORM.Range.MinValue.u16;
	t = (float)dpd->FORM.Range.MaxValue.u16;
	s = (float)dpd->FORM.Range.StepSize.u16;
	gp_widget_set_range (*widget, b, t, s);
	gp_widget_set_value (*widget, &f);
	return GP_OK;
}

static int
_put_Canon_ZoomRange(CONFIG_PUT_ARGS)
{
	float	f;

	CR (gp_widget_get_value(widget, &f));
	propval->u16 = (unsigned short)f;
	return (GP_OK);
}

static int
_get_Canon_EOS_ZoomRange(CONFIG_GET_ARGS) {
	float	f, t, b, s;

/*
	if (!(dpd->FormFlag & PTP_DPFF_Range))
		return GP_ERROR;
*/
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	f = (float)dpd->CurrentValue.u32;
	b = 0.0;
	t = 1000.0;
	s = 1.0;
	gp_widget_set_range (*widget, b, t, s);
	gp_widget_set_value (*widget, &f);
	return GP_OK;
}

static int
_put_Canon_EOS_ZoomRange(CONFIG_PUT_ARGS)
{
	float	f;

	CR (gp_widget_get_value(widget, &f));
	propval->u32 = (unsigned int)f;
	return GP_OK;
}


/* This seems perhaps focal length * 1.000.000 */
static int
_get_Sony_Zoom(CONFIG_GET_ARGS) {
	float	f, t, b, s;

	if (dpd->DataType != PTP_DTC_UINT32)
		return GP_ERROR;
	if (!(dpd->FormFlag & PTP_DPFF_Range))
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	f = (float)dpd->CurrentValue.u32 / 1000000;
	b = (float)dpd->FORM.Range.MinValue.u32 / 1000000;
	t = (float)dpd->FORM.Range.MaxValue.u32 / 1000000;
	s = 1;
	gp_widget_set_range (*widget, b, t, s);
	gp_widget_set_value (*widget, &f);
	return GP_OK;
}

static int
_put_Sony_Zoom(CONFIG_PUT_ARGS)
{
	float	f;
	PTPParams *params = &camera->pl->params;

	CR (gp_widget_get_value(widget, &f));
	propval->u32 = (uint32_t)f*1000000;
	*alreadyset = 1;
	return _put_sony_value_u32(params, PTP_DPC_SONY_Zoom, propval->u32, 0);
}

static int
_get_Nikon_WBBias(CONFIG_GET_ARGS) {
	float	f, t, b, s;

	if (dpd->DataType != PTP_DTC_INT8)
		return GP_ERROR;
	if (!(dpd->FormFlag & PTP_DPFF_Range))
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	f = (float)dpd->CurrentValue.i8;
	b = (float)dpd->FORM.Range.MinValue.i8;
	t = (float)dpd->FORM.Range.MaxValue.i8;
	s = (float)dpd->FORM.Range.StepSize.i8;
	gp_widget_set_range (*widget, b, t, s);
	gp_widget_set_value (*widget, &f);
	return (GP_OK);
}

static int
_put_Nikon_WBBias(CONFIG_PUT_ARGS)
{
	float	f;

	CR (gp_widget_get_value(widget, &f));
	propval->i8 = (signed char)f;
	return (GP_OK);
}

/* This can get type 1 (INT8) , 2 (UINT8) and 4 (UINT16) */
static int
_get_Nikon_UWBBias(CONFIG_GET_ARGS) {
	float	f, t, b, s;

	if (!(dpd->FormFlag & PTP_DPFF_Range))
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	switch (dpd->DataType) {
	case PTP_DTC_UINT16:
		f = (float)dpd->CurrentValue.u16;
		b = (float)dpd->FORM.Range.MinValue.u16;
		t = (float)dpd->FORM.Range.MaxValue.u16;
		s = (float)dpd->FORM.Range.StepSize.u16;
		break;
	case PTP_DTC_UINT8:
		f = (float)dpd->CurrentValue.u8;
		b = (float)dpd->FORM.Range.MinValue.u8;
		t = (float)dpd->FORM.Range.MaxValue.u8;
		s = (float)dpd->FORM.Range.StepSize.u8;
		break;
	case PTP_DTC_INT8:
		f = (float)dpd->CurrentValue.i8;
		b = (float)dpd->FORM.Range.MinValue.i8;
		t = (float)dpd->FORM.Range.MaxValue.i8;
		s = (float)dpd->FORM.Range.StepSize.i8;
		break;
	default:
		return GP_ERROR;
	}
	gp_widget_set_range (*widget, b, t, s);
	gp_widget_set_value (*widget, &f);
	return GP_OK;
}

static int
_put_Nikon_UWBBias(CONFIG_PUT_ARGS)
{
	float	f;

	CR (gp_widget_get_value(widget, &f));
	switch (dpd->DataType) {
	case PTP_DTC_UINT16: propval->u16 = (unsigned short)f; break;
	case PTP_DTC_UINT8:  propval->u8  = (unsigned char)f;  break;
	case PTP_DTC_INT8:   propval->i8  = (char)f;           break;
	default:
		return GP_ERROR;
	}
	return GP_OK;
}

static int
_get_Nikon_WBBiasPresetVal(CONFIG_GET_ARGS) {
	char buf[20];

	if (dpd->DataType != PTP_DTC_UINT32)
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	sprintf (buf, "%d", dpd->CurrentValue.u32);
	gp_widget_set_value (*widget, buf);
	return (GP_OK);
}
static int
_get_Nikon_WBBiasPreset(CONFIG_GET_ARGS) {
	char buf[20];
	int i;

	if (dpd->DataType != PTP_DTC_UINT8)
		return (GP_ERROR);
	if (!(dpd->FormFlag & PTP_DPFF_Range))
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	for (i = dpd->FORM.Range.MinValue.u8; i < dpd->FORM.Range.MaxValue.u8; i++) {
		sprintf (buf, "%d", i);
		gp_widget_add_choice (*widget, buf);
		if (i == dpd->CurrentValue.u8)
			gp_widget_set_value (*widget, buf);
	}
	return (GP_OK);
}

static int
_put_Nikon_WBBiasPreset(CONFIG_PUT_ARGS) {
	int	ret;
	char	*val;

	CR (gp_widget_get_value(widget, &val));
	sscanf (val, "%u", &ret);
	propval->u8 = ret;
	return (GP_OK);
}

static int
_get_Nikon_HueAdjustment(CONFIG_GET_ARGS) {
	float	f, t, b, s;

	if (dpd->DataType != PTP_DTC_INT8)
		return (GP_ERROR);
	if (dpd->FormFlag & PTP_DPFF_Range) {
		gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
		gp_widget_set_name (*widget,menu->name);
		f = (float)dpd->CurrentValue.i8;
		b = (float)dpd->FORM.Range.MinValue.i8;
		t = (float)dpd->FORM.Range.MaxValue.i8;
		s = (float)dpd->FORM.Range.StepSize.i8;
		gp_widget_set_range (*widget, b, t, s);
		gp_widget_set_value (*widget, &f);
		return (GP_OK);
	}
	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		char buf[20];
		int i, isset = FALSE;

		gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
		gp_widget_set_name (*widget,menu->name);
		for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) {

			sprintf (buf, "%d", dpd->FORM.Enum.SupportedValue[i].i8);
			gp_widget_add_choice (*widget, buf);
			if (dpd->FORM.Enum.SupportedValue[i].i8 == dpd->CurrentValue.i8) {
				gp_widget_set_value (*widget, buf);
				isset = TRUE;
			}
		}
		if (!isset && (dpd->FORM.Enum.NumberOfValues > 0)) {
			sprintf (buf, "%d", dpd->FORM.Enum.SupportedValue[0].i8);
			gp_widget_set_value (*widget, buf);
		}
		return (GP_OK);
	}
	return (GP_ERROR);
}

static int
_put_Nikon_HueAdjustment(CONFIG_PUT_ARGS)
{
	if (dpd->FormFlag & PTP_DPFF_Range) {
		float	f = 0.0;
		CR (gp_widget_get_value(widget, &f));
		propval->i8 = (signed char)f;
		return (GP_OK);
	}
	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		char *val;
		int ival;

		CR (gp_widget_get_value(widget, &val));
		sscanf (val, "%d", &ival);
		propval->i8 = ival;
		return (GP_OK);
	}
	return (GP_ERROR);
}

static int
_get_Nikon_MovieLoopLength(CONFIG_GET_ARGS) {

	if (dpd->DataType != PTP_DTC_UINT32)
		return GP_ERROR;

	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		char buf[20];
		int i, isset = FALSE;

		gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
		gp_widget_set_name (*widget,menu->name);
		for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) {

			sprintf (buf, "%d", dpd->FORM.Enum.SupportedValue[i].u32/10);
			gp_widget_add_choice (*widget, buf);
			if (dpd->FORM.Enum.SupportedValue[i].u32 == dpd->CurrentValue.u32) {
				gp_widget_set_value (*widget, buf);
				isset = TRUE;
			}
		}
		if (!isset && (dpd->FORM.Enum.NumberOfValues > 0)) {
			sprintf (buf, "%d", dpd->FORM.Enum.SupportedValue[0].u32/10);
			gp_widget_set_value (*widget, buf);
		}
		return GP_OK;
	}
	return GP_ERROR;
}

static int
_put_Nikon_MovieLoopLength(CONFIG_PUT_ARGS)
{
	char *val;
	int ival;

	CR (gp_widget_get_value(widget, &val));
	sscanf (val, "%d", &ival);
	propval->u32 = ival*10;
	return GP_OK;
}


static struct deviceproptableu8 canon_quality[] = {
	{ N_("undefined"),	0x00, 0 },
	{ N_("economy"),	0x01, 0 },
	{ N_("normal"),		0x02, 0 },
	{ N_("fine"),		0x03, 0 },
	{ N_("lossless"),	0x04, 0 },
	{ N_("superfine"),	0x05, 0 },
};
GENERIC8TABLE(Canon_Quality,canon_quality)

static struct deviceproptableu8 canon_fullview_fileformat[] = {
	{ N_("Undefined"),	0x00, 0 },
	{ N_("JPEG"),		0x01, 0 },
	{ N_("CRW"),		0x02, 0 },
};
GENERIC8TABLE(Canon_Capture_Format,canon_fullview_fileformat)

static struct deviceproptableu8 canon_shootmode[] = {
	{ N_("Auto"),		0x01, 0 },
	{ N_("TV"),		0x02, 0 },
	{ N_("AV"),		0x03, 0 },
	{ N_("Manual"),		0x04, 0 },
	{ N_("A_DEP"),		0x05, 0 },
	{ N_("M_DEP"),		0x06, 0 },
	{ N_("Bulb"),		0x07, 0 },
	/* Marcus: The SDK has more listed, but I have never seen them
	 * enumerated by the cameras. Lets leave them out for now. */
};
GENERIC8TABLE(Canon_ShootMode,canon_shootmode)

static struct deviceproptableu16 canon_eos_autoexposuremode[] = {
	{ N_("P"),		0x0000, 0 },
	{ N_("TV"),		0x0001, 0 },
	{ N_("AV"),		0x0002, 0 },
	{ N_("Manual"),		0x0003, 0 },
	{ N_("Bulb"),		0x0004, 0 },
	{ N_("A_DEP"),		0x0005, 0 },
	{ N_("DEP"),		0x0006, 0 },
	{ N_("Custom"),		0x0007, 0 },
	{ N_("Lock"),		0x0008, 0 },
	{ N_("Green"),		0x0009, 0 },
	{ N_("Night Portrait"),	0x000a, 0 },
	{ N_("Sports"),		0x000b, 0 },
	{ N_("Portrait"),	0x000c, 0 },
	{ N_("Landscape"),	0x000d, 0 },
	{ N_("Closeup"),	0x000e, 0 },
	{ N_("Flash Off"),	0x000f, 0 },

	{ N_("C2"),			0x0010, 0 },
	{ N_("C3"),			0x0011, 0 },
	{ N_("Creative Auto"),		0x0013, 0 },
	{ N_("Movie"),			0x0014, 0 },
	{ N_("Auto"),			0x0016, 0 },	/* EOS M6 Mark 2 */
	{ N_("Handheld Night Scene"),	0x0017, 0 },	/* EOS M6 Mark 2 */
	{ N_("HDR Backlight Control"),	0x0018, 0 },	/* EOS M6 Mark 2 */
	{ N_("SCN"),			0x0019, 0 },
	{ N_("Food"),			0x001b, 0 },	/* EOS M6 Mark 2 */
	{ N_("Grainy B/W"),		0x001e, 0 },	/* EOS M6 Mark 2 */
	{ N_("Soft focus"),		0x001f, 0 },	/* EOS M6 Mark 2 */
	{ N_("Toy camera effect"),	0x0020, 0 },	/* EOS M6 Mark 2 */
	{ N_("Fish-eye effect"),	0x0021, 0 },	/* EOS M6 Mark 2 */
	{ N_("Water painting effect"),	0x0022, 0 },	/* EOS M6 Mark 2 */
	{ N_("Miniature effect"),	0x0023, 0 },	/* EOS M6 Mark 2 */
	{ N_("HDR art standard"),	0x0024, 0 },	/* EOS M6 Mark 2 */
	{ N_("HDR art vivid"),		0x0025, 0 },	/* EOS M6 Mark 2 */
	{ N_("HDR art bold"),		0x0026, 0 },	/* EOS M6 Mark 2 */
	{ N_("HDR art embossed"),	0x0027, 0 },	/* EOS M6 Mark 2 */
	{ N_("Panning"),		0x002d, 0 },	/* EOS M6 Mark 2 */
	{ N_("HDR"),			0x0031, 0 },
	{ N_("Self Portrait"),		0x0032, 0 },	/* EOS M6 Mark 2 */
	{ N_("Hybrid Auto"),		0x0033, 0 },	/* EOS M6 Mark 2 */
	{ N_("Smooth skin"),		0x0034, 0 },	/* EOS M6 Mark 2 */
	{ N_("Fv"),			0x0037, 0 },	/* EOS M6 Mark 2 */
};
GENERIC16TABLE(Canon_EOS_AutoExposureMode,canon_eos_autoexposuremode)

static struct deviceproptableu32 canon_eos_alomode[] = {
	{ N_("Standard"),				0x10000, 0 },
	{ N_("Standard (disabled in manual exposure)"),	0x00000, 0 },
	{ N_("Low"),					0x10101, 0 },
	{ N_("Low (disabled in manual exposure)"),	0x00101, 0 },
	{ N_("Off"),					0x10303, 0 },
	{ N_("Off (disabled in manual exposure)"),	0x00303, 0 },
	{ N_("High"),					0x10202, 0 },
	{ N_("High (disabled in manual exposure)"),	0x00202, 0 },
	{ N_("x1"),	0x1, 0 },
	{ N_("x2"),	0x2, 0 },
	{ N_("x3"),	0x3, 0 },
};
GENERIC32TABLE(Canon_EOS_AloMode,canon_eos_alomode)

static struct deviceproptableu8 canon_flash[] = {
	{ N_("off"),				0, 0 },
	{ N_("auto"),				1, 0 },
	{ N_("on"),				2, 0 },
	{ N_("red eye suppression"),		3, 0 },
	{ N_("fill in"), 			4, 0 },
	{ N_("auto + red eye suppression"),	5, 0 },
	{ N_("on + red eye suppression"),	6, 0 },
};
GENERIC8TABLE(Canon_FlashMode,canon_flash)

static struct deviceproptableu8 nikon_internalflashmode[] = {
	{ N_("iTTL"),		0, 0 },
	{ N_("Manual"),		1, 0 },
	{ N_("Commander"),	2, 0 },
	{ N_("Repeating"),	3, 0 }, /* stroboskop */
};
GENERIC8TABLE(Nikon_InternalFlashMode,nikon_internalflashmode)

static struct deviceproptableu8 nikon_flashcommandermode[] = {
	{ N_("TTL"),		0, 0 },
	{ N_("Auto Aperture"),	1, 0 },
	{ N_("Full Manual"),	2, 0 },
};
GENERIC8TABLE(Nikon_FlashCommanderMode,nikon_flashcommandermode)

static struct deviceproptableu8 nikon_liveviewsize[] = {
	{ N_("QVGA"),		1, 0 },
	{ N_("VGA"),		2, 0 },
	{ N_("XGA"),		3, 0 },
};
GENERIC8TABLE(Nikon_LiveViewSize,nikon_liveviewsize)

static struct deviceproptableu16 fuji_liveviewsize[] = {
	{ N_("XGA"),		1, 0 },
	{ N_("VGA"),		2, 0 },
	{ N_("QVGA"),		3, 0 },
};
GENERIC16TABLE(Fuji_LiveViewSize,fuji_liveviewsize)

static struct deviceproptableu8 sony_qx_liveviewsize[] = {
	{ "640x480",		1, 0 },
	{ "1024x768",		2, 0 },
	{ "1920x1280",		3, 0 },
};
GENERIC8TABLE(Sony_QX_LiveViewSize,sony_qx_liveviewsize)

static struct deviceproptableu8 sony_prioritymode[] = {
	{ N_("Camera"),		0, 0 },
	{ N_("Application"),	1, 0 },
};
GENERIC8TABLE(Sony_PriorityMode,sony_prioritymode)

static int
_get_Canon_LiveViewSize(CONFIG_GET_ARGS) {
	unsigned int i;
	unsigned int have = 0;
	char buf[20];

	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return GP_ERROR;
	if (dpd->DataType != PTP_DTC_UINT32)
		return GP_ERROR;
/* actually it is a flag value, 1 = TFT, 2 = PC, 4 = MOBILE, 8 = MOBILE2 */

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i=0;i<dpd->FORM.Enum.NumberOfValues;i++) {
		if ((dpd->FORM.Enum.SupportedValue[i].u32 & 0xe) == 0x2) {
			if (!(have & 0x2))
				gp_widget_add_choice (*widget, _("Large"));
			have |= 0x2;
			continue;
		}
		if ((dpd->FORM.Enum.SupportedValue[i].u32 & 0xe) == 0x4) {
			if (!(have & 0x4))
				gp_widget_add_choice (*widget, _("Medium"));
			have |= 0x4;
			continue;
		}
		if ((dpd->FORM.Enum.SupportedValue[i].u32 & 0xe) == 0x8) {
			if (!(have & 0x8))
				gp_widget_add_choice (*widget, _("Small"));
			have |= 0x8;
			continue;
		}
	}
	if ((dpd->CurrentValue.u32 & 0xe) == 0x8) { gp_widget_set_value (*widget, _("Small")); return GP_OK; }
	if ((dpd->CurrentValue.u32 & 0xe) == 0x4) { gp_widget_set_value (*widget, _("Medium")); return GP_OK; }
	if ((dpd->CurrentValue.u32 & 0xe) == 0x2) { gp_widget_set_value (*widget, _("Large")); return GP_OK; }
	sprintf(buf,"val %x", dpd->CurrentValue.u32);
	gp_widget_set_value (*widget, buf);
	return GP_OK;
}

static int
_put_Canon_LiveViewSize(CONFIG_PUT_ARGS) {
	char		*val;
	unsigned int	outputval = 0;

	CR (gp_widget_get_value (widget, &val));
	if (!strcmp(val,_("Large"))) { outputval = 0x2; }
	if (!strcmp(val,_("Medium"))) { outputval = 0x4; }
	if (!strcmp(val,_("Small"))) { outputval = 0x8; }

	if (outputval == 0)
		return GP_ERROR_BAD_PARAMETERS;
	/* replace the current outputsize, but keep the TFT flag */
	propval->u32 = (dpd->CurrentValue.u32 & ~0xe) | outputval;
	return GP_OK;
}

static struct deviceproptableu8 nikon_flashcommanderpower[] = {
	{ N_("Full"),		0, 0 },
	{ "1/2",		1, 0 },
	{ "1/4",		2, 0 },
	{ "1/8",		3, 0 },
	{ "1/16",		4, 0 },
	{ "1/32",		5, 0 },
	{ "1/64",		6, 0 },
	{ "1/128",		7, 0 },
};
GENERIC8TABLE(Nikon_FlashCommanderPower,nikon_flashcommanderpower)

/* 0xd1d3 */
static struct deviceproptableu8 nikon_flashcommandchannel[] = {
	{ "1",		0, 0 },
	{ "2",		1, 0 },
	{ "3",		2, 0 },
	{ "4",		3, 0 },
};
GENERIC8TABLE(Nikon_FlashCommandChannel,nikon_flashcommandchannel)

/* 0xd1d4 */
static struct deviceproptableu8 nikon_flashcommandselfmode[] = {
	{ N_("TTL"),		0, 0 },
	{ N_("Manual"),		1, 0 },
	{ N_("Off"),		2, 0 },
};
GENERIC8TABLE(Nikon_FlashCommandSelfMode,nikon_flashcommandselfmode)

/* 0xd1d5, 0xd1d8, 0xd1da */
static struct deviceproptableu8 nikon_flashcommandXcompensation[] = {
	{ "-3.0",		0, 0 },
	{ "-2.7",		1, 0 },
	{ "-2.3",		2, 0 },
	{ "-2.0",		3, 0 },
	{ "-1.7",		4, 0 },
	{ "-1.3",		5, 0 },
	{ "-1.0",		6, 0 },
	{ "-0.7",		7, 0 },
	{ "-0.3",		8, 0 },
	{ "0.0",		9, 0 },
	{ "0.3",		10, 0 },
	{ "0.7",		11, 0 },
	{ "1.0",		12, 0 },
	{ "1.3",		13, 0 },
	{ "1.7",		14, 0 },
	{ "2.0",		15, 0 },
	{ "2.3",		16, 0 },
	{ "2.7",		17, 0 },
	{ "3.0",		18, 0 },
};
GENERIC8TABLE(Nikon_FlashCommandXCompensation,nikon_flashcommandXcompensation)

/* 0xd1d5, 0xd1d9, 0xd1dc */
static struct deviceproptableu8 nikon_flashcommandXvalue[] = {
	{ N_("Full"),		0, 0 },
	{ "1/1.3",		1, 0 },
	{ "1/1.7",		2, 0 },
	{ "1/2",		3, 0 },
	{ "1/2.5",		4, 0 },
	{ "1/3.2",		5, 0 },
	{ "1/4",		6, 0 },
	{ "1/5",		7, 0 },
	{ "1/6.4",		8, 0 },
	{ "1/8",		9, 0 },
	{ "1/10",		10, 0 },
	{ "1/13",		11, 0 },
	{ "1/16",		12, 0 },
	{ "1/20",		13, 0 },
	{ "1/25",		14, 0 },
	{ "1/32",		15, 0 },
	{ "1/40",		16, 0 },
	{ "1/50",		17, 0 },
	{ "1/64",		18, 0 },
	{ "1/80",		19, 0 },
	{ "1/100",		20, 0 },
	{ "1/128",		21, 0 },
};
GENERIC8TABLE(Nikon_FlashCommandXValue,nikon_flashcommandXvalue)


/* 0xd1d7, 0xd1da */
static struct deviceproptableu8 nikon_flashcommandXmode[] = {
	{ N_("TTL"),		0, 0 },
	{ N_("Auto Aperture"),	1, 0 },
	{ N_("Manual"),		2, 0 },
	{ N_("Off"),		3, 0 },
};
GENERIC8TABLE(Nikon_FlashCommandXMode,nikon_flashcommandXmode)


static struct deviceproptableu8 nikon_afmode[] = {
	{ N_("AF-S"),		0, 0 },
	{ N_("AF-C"),		1, 0 },
	{ N_("AF-A"),		2, 0 },
	{ N_("MF (fixed)"),	3, 0 },
	{ N_("MF (selection)"),	4, 0 },
	/* more for newer */
};
GENERIC8TABLE(Nikon_AFMode,nikon_afmode)

static struct deviceproptableu8 nikon_videomode[] = {
	{ N_("NTSC"),		0, 0 },
	{ N_("PAL"),		1, 0 },
};
GENERIC8TABLE(Nikon_VideoMode,nikon_videomode)

static struct deviceproptableu8 flash_modemanualpower[] = {
	{ N_("Full"),	0x00, 0 },
	{ "1/2",	0x01, 0 },
	{ "1/4",	0x02, 0 },
	{ "1/8",	0x03, 0 },
	{ "1/16",	0x04, 0 },
	{ "1/32",	0x05, 0 },
};
GENERIC8TABLE(Nikon_FlashModeManualPower,flash_modemanualpower)

static struct deviceproptableu8 canon_meteringmode[] = {
	{ N_("Center-weighted"),		0, 0 },
	{ N_("Spot"),				1, 0 },
	{ N_("Average"),			2, 0 },
	{ N_("Evaluative"),			3, 0 },
	{ N_("Partial"),			4, 0 },
	{ N_("Center-weighted average"),	5, 0 },
	{ N_("Spot metering interlocked with AF frame"),	6, 0 },
	{ N_("Multi spot"),			7, 0 },
};
GENERIC8TABLE(Canon_MeteringMode,canon_meteringmode)

static struct deviceproptableu8 canon_eos_picturestyle[] = {
	{ N_("Standard"),	0x81, 0 },
	{ N_("Portrait"),	0x82, 0 },
	{ N_("Landscape"),	0x83, 0 },
	{ N_("Neutral"),	0x84, 0 },
	{ N_("Faithful"),	0x85, 0 },
	{ N_("Monochrome"),	0x86, 0 },
	{ N_("Auto"),		0x87, 0 }, /*Canon EOS 5D Mark III*/
	{ N_("Fine detail"),	0x88, 0 },
	{ N_("User defined 1"),	0x21, 0 },
	{ N_("User defined 2"),	0x22, 0 },
	{ N_("User defined 3"),	0x23, 0 },
};
GENERIC8TABLE(Canon_EOS_PictureStyle,canon_eos_picturestyle)

static struct deviceproptableu16 canon_shutterspeed[] = {
	{ "auto",	0x0000,0 },
	{ "bulb",	0x0004,0 },
	{ "bulb",	0x000c,0 },
	{ "30",		0x0010,0 },
	{ "25",		0x0013,0 },
	{ "20.3",	0x0014,0 }, /* + 1/3 */
	{ "20",		0x0015,0 },
	{ "15",		0x0018,0 },
	{ "13",		0x001b,0 },
	{ "10",		0x001c,0 },
	{ "10.3",	0x001d,0 }, /* 10.4 */
	{ "8",		0x0020,0 },
	{ "6.3",	0x0023,0 }, /* + 1/3 */
	{ "6",		0x0024,0 },
	{ "5",		0x0025,0 },
	{ "4",		0x0028,0 },
	{ "3.2",	0x002b,0 },
	{ "3",		0x002c,0 },
	{ "2.5",	0x002d,0 },
	{ "2",		0x0030,0 },
	{ "1.6",	0x0033,0 },
	{ "1.5",	0x0034,0 },
	{ "1.3",	0x0035,0 },
	{ "1",		0x0038,0 },
	{ "0.8",	0x003b,0 },
	{ "0.7",	0x003c,0 },
	{ "0.6",	0x003d,0 },
	{ "0.5",	0x0040,0 },
	{ "0.4",	0x0043,0 },
	{ "0.3",	0x0044,0 },
	{ "0.3",	0x0045,0 }, /* 1/3 */
	{ "1/4",	0x0048,0 },
	{ "1/5",	0x004b,0 },
	{ "1/6",	0x004c,0 },
	{ "1/6",	0x004d,0 }, /* 1/3? */
	{ "1/8",	0x0050,0 },
	{ "1/10",	0x0053,0 }, /* 1/3? */
	{ "1/10",	0x0054,0 },
	{ "1/13",	0x0055,0 },
	{ "1/15",	0x0058,0 },
	{ "1/20",	0x005b,0 }, /* 1/3? */
	{ "1/20",	0x005c,0 },
	{ "1/25",	0x005d,0 },
	{ "1/30",	0x0060,0 },
	{ "1/40",	0x0063,0 },
	{ "1/45",	0x0064,0 },
	{ "1/50",	0x0065,0 },
	{ "1/60",	0x0068,0 },
	{ "1/80",	0x006b,0 },
	{ "1/90",	0x006c,0 },
	{ "1/100",	0x006d,0 },
	{ "1/125",	0x0070,0 },
	{ "1/160",	0x0073,0 },
	{ "1/180",	0x0074,0 },
	{ "1/200",	0x0075,0 },
	{ "1/250",	0x0078,0 },
	{ "1/320",	0x007b,0 },
	{ "1/350",	0x007c,0 },
	{ "1/400",	0x007d,0 },
	{ "1/500",	0x0080,0 },
	{ "1/640",	0x0083,0 },
	{ "1/750",	0x0084,0 },
	{ "1/800",	0x0085,0 },
	{ "1/1000",	0x0088,0 },
	{ "1/1250",	0x008b,0 },
	{ "1/1500",	0x008c,0 },
	{ "1/1600",	0x008d,0 },
	{ "1/2000",	0x0090,0 },
	{ "1/2500",	0x0093,0 },
	{ "1/3000",	0x0094,0 },
	{ "1/3200",	0x0095,0 },
	{ "1/4000",	0x0098,0 },
	{ "1/5000",	0x009b,0 },
	{ "1/6000",	0x009c,0 },
	{ "1/6400",	0x009d,0 },
	{ "1/8000",	0x00a0,0 },
	{ "1/16000",	0x00a8,0 },
};
GENERIC16TABLE(Canon_ShutterSpeed,canon_shutterspeed)


static struct deviceproptableu16 canon_focuspoints[] = {
	{ N_("Focusing Point on Center Only, Manual"),	0x1000, 0 },
	{ N_("Focusing Point on Center Only, Auto"),	0x1001, 0 },
	{ N_("Multiple Focusing Points (No Specification), Manual"),	0x3000, 0 },
	{ N_("Multiple Focusing Points, Auto"),		0x3001, 0 },
	{ N_("Multiple Focusing Points (Right)"),	0x3002, 0 },
	{ N_("Multiple Focusing Points (Center)"),	0x3003, 0 },
	{ N_("Multiple Focusing Points (Left)"),	0x3004, 0 },
};
GENERIC16TABLE(Canon_FocusingPoint,canon_focuspoints)

static struct deviceproptableu8 canon_size[] = {
	{ N_("Large"),		0x00, 0 },
	{ N_("Medium 1"),	0x01, 0 },
	{ N_("Medium 2"),	0x03, 0 },
	{ N_("Medium 3"),	0x07, 0 },
	{ N_("Small"),		0x02, 0 },
};
GENERIC8TABLE(Canon_Size,canon_size)

static struct deviceproptableu8 sony_size[] = {
	{ N_("Large"),		0x01, 0 },
	{ N_("Medium"),		0x02, 0 },
	{ N_("Small"),		0x03, 0 },
};
GENERIC8TABLE(Sony_ImageSize,sony_size)

static struct deviceproptableu8 nikon1_size[] = {
	{ N_("Small"),		0x00, 0 },
	{ N_("Medium"),		0x01, 0 },
	{ N_("Large"),		0x02, 0 },
};
GENERIC8TABLE(Nikon1_ImageSize,nikon1_size)

static struct deviceproptableu8 sony_aspectratio[] = {
	{ N_("3:2"),		0x01, 0 },
	{ N_("16:9"),		0x02, 0 },
	{ N_("4:3"),		0x03, 0 },
	{ N_("1:1"),		0x04, 0 },
};
GENERIC8TABLE(Sony_AspectRatio,sony_aspectratio)

/* values are from 6D */
static struct deviceproptableu32 canon_eos_aspectratio[] = {
	{ "3:2",	0x0000, 0},
	{ "1:1",	0x0001, 0},
	{ "4:3",	0x0002, 0},
	{ "16:9",	0x0007, 0},
	{ "1.6x",	0x000d, 0}, /* guess , EOS R */
};
GENERIC32TABLE(Canon_EOS_AspectRatio,canon_eos_aspectratio)

/* actually in 1/10s of a second, but only 3 values in use */
static struct deviceproptableu16 canon_selftimer[] = {
	{ N_("Not used"),	0,	0 },
	{ N_("10 seconds"),	100,	0 },
	{ N_("2 seconds"), 	20,	0 },
};
GENERIC16TABLE(Canon_SelfTimer,canon_selftimer)

/* actually it is a flag value, 1 = TFT, 2 = PC, 4 = MOBILE, 8 = MOBILE2 */
static struct deviceproptableu32 canon_eos_cameraoutput[] = {
	{ N_("Off"),		0, 0 }, /*On 5DM3, LCD/TFT is off, mirror down and optical view finder enabled */
	{ N_("TFT"),		1, 0 },
	{ N_("PC"), 		2, 0 },
	{ N_("TFT + PC"), 	3, 0 },
	{ N_("MOBILE"),		4, 0 },
	{ N_("TFT + MOBILE"),	5, 0 },
	{ N_("PC + MOBILE"),	6, 0 },
	{ N_("TFT + PC + MOBILE"), 7, 0 },
	{ N_("MOBILE2"),	8, 0 },
	{ N_("TFT + MOBILE2"),	9, 0 },
	{ N_("PC + MOBILE2"),	10, 0 },
	{ N_("TFT + PC + MOBILE2"), 11, 0 },
};
GENERIC32TABLE(Canon_EOS_CameraOutput,canon_eos_cameraoutput)

static struct deviceproptableu32 canon_eos_afmethod[] = {
	{ N_("Quick"),			0, 0 },
	{ N_("Live"),			1, 0 },
	{ N_("LiveFace"), 		2, 0 },
	{ N_("LiveMulti"), 		3, 0 },
	{ N_("LiveZone"),		4, 0 },
	{ N_("LiveSingleExpandCross"),	5, 0 },
	{ N_("LiveSingleExpandSurround"),	6, 0 },
	{ N_("LiveZoneLargeH"), 	7, 0 },
	{ N_("LiveZoneLargeV"),		8, 0 },
	{ N_("LiveCatchAF"),		9, 0 },
	{ N_("LiveSpotAF"),		10, 0 },
	{ N_("FlexibleZoneAF1"),	11, 0 },
	{ N_("FlexibleZoneAF2"),	12, 0 },
	{ N_("FlexibleZoneAF3"),	13, 0 },
	{ N_("WholeAreaAF"),		14, 0 },
};
GENERIC32TABLE(Canon_EOS_AFMethod,canon_eos_afmethod)

static struct deviceproptableu16 canon_eos_evfrecordtarget[] = {
	{ N_("None"),		0, 0 },
	{ N_("SDRAM"),		3, 0 },
	{ N_("Card"),		4, 0 },
};
GENERIC16TABLE(Canon_EOS_EVFRecordTarget,canon_eos_evfrecordtarget)

/* values currently unknown */
static struct deviceproptableu16 canon_eos_evfmode[] = {
	{ "0",	0, 0 },
	{ "1",	1, 0 },
};
GENERIC16TABLE(Canon_EOS_EVFMode,canon_eos_evfmode)

#if 0 /* reimplement with viewfinder on/off below */
static struct deviceproptableu8 canon_cameraoutput[] = {
	{ N_("Undefined"),	0, 0 },
	{ N_("LCD"),		1, 0 },
	{ N_("Video OUT"), 	2, 0 },
	{ N_("Off"), 		3, 0 },
};
GENERIC8TABLE(Canon_CameraOutput,canon_cameraoutput)
#endif

static int
_get_Canon_CameraOutput(CONFIG_GET_ARGS) {
	int i,isset=0;
	char buf[30];

	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return (GP_ERROR);
	if (dpd->DataType != PTP_DTC_UINT8)
		return (GP_ERROR);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
		char *x;

		switch (dpd->FORM.Enum.SupportedValue[i].u8) {
		default:sprintf(buf,_("Unknown %d"),dpd->FORM.Enum.SupportedValue[i].u8);
			x=buf;
			break;
		case 1: x=_("LCD");break;
		case 2: x=_("Video OUT");break;
		case 3: x=_("Off");break;
		}
		gp_widget_add_choice (*widget,x);
		if (dpd->FORM.Enum.SupportedValue[i].u8 == dpd->CurrentValue.u8) {
			gp_widget_set_value (*widget,x);
			isset = 1;
		}
	}
	if (!isset) {
		sprintf(buf,_("Unknown %d"),dpd->CurrentValue.u8);
		gp_widget_set_value (*widget,buf);
	}
	return GP_OK;
}

static int
_put_Canon_CameraOutput(CONFIG_PUT_ARGS) {
	int	u, i;
	char	*value;
	PTPParams *params = &camera->pl->params;

	CR (gp_widget_get_value(widget, &value));

	u = -1;
	if (!strcmp(value,_("LCD"))) { u = 1; }
	if (!strcmp(value,_("Video OUT"))) { u = 2; }
	if (!strcmp(value,_("Off"))) { u = 3; }
	if (sscanf(value,_("Unknown %d"),&i)) { u = i; }
	C_PARAMS (u != -1);

	if ((u==1) || (u==2)) {
		if (ptp_operation_issupported(params, PTP_OC_CANON_ViewfinderOn)) {
			if (!params->canon_viewfinder_on)  {
				if (LOG_ON_PTP_E (ptp_canon_viewfinderon (params)) == PTP_RC_OK)
					params->canon_viewfinder_on=1;
			}
		}
	}
	if (u==3) {
		if (ptp_operation_issupported(params, PTP_OC_CANON_ViewfinderOff)) {
			if (params->canon_viewfinder_on)  {
				if (LOG_ON_PTP_E (ptp_canon_viewfinderoff (params)) == PTP_RC_OK)
					params->canon_viewfinder_on=0;
			}
		}
	}
	propval->u8 = u;
	return GP_OK;
}

static struct deviceproptableu16 canon_isospeed[] = {
	{ N_("Factory Default"),0xffff, 0 },
	{ "6",			0x0028, 0 },
	{ "12",			0x0030, 0 },
	{ "25",			0x0038, 0 },
	{ "50",			0x0040, 0 },
	{ "64",			0x0043, 0 },
	{ "80",			0x0045, 0 },
	{ "100",		0x0048, 0 },
	{ "125",		0x004b, 0 },
	{ "160",		0x004d, 0 },
	{ "200",		0x0050, 0 },
	{ "250",		0x0053, 0 },
	{ "320",		0x0055, 0 },
	{ "400",		0x0058, 0 },
	{ "500",		0x005b, 0 },
	{ "640",		0x005d, 0 },
	{ "800",		0x0060, 0 },
	{ "1000",		0x0063, 0 },
	{ "1250",		0x0065, 0 },
	{ "1600",		0x0068, 0 },
	{ "2000",		0x006b, 0 },
	{ "2500",		0x006d, 0 },
	{ "3200",		0x0070, 0 },
	{ "4000",		0x0073, 0 },
	{ "5000",		0x0075, 0 },
	{ "6400",		0x0078, 0 },
	{ "8000",		0x007b, 0 },
	{ "10000",		0x007d, 0 },
	{ "12800",		0x0080, 0 },
	{ "16000",		0x0083, 0 },
	{ "20000",		0x0085, 0 },
	{ "25600",		0x0088, 0 },
	{ "32000",		0x008b, 0 },
	{ "40000",		0x008d, 0 },
	{ "51200",		0x0090, 0 },
	{ "64000",		0x0093, 0 },
	{ "80000",		0x0095, 0 },
	{ "102400",		0x0098, 0 },
	{ "204800",		0x00a0, 0 },
	{ "409600",		0x00a8, 0 },
	{ "819200",		0x00b0, 0 },
	{ N_("Auto"),		0x0000, 0 },
	{ N_("Auto ISO"),	0x0001, 0 },
};
GENERIC16TABLE(Canon_ISO,canon_isospeed)

static struct deviceproptableu8 canon_eos_single_ImageFormats[] = {
	{ N_("RAW"),  0x0c, 0 },
	{ N_("mRAW"), 0x1c, 0 },
	{ N_("sRAW"), 0x2c, 0 },
	{ N_("cRAW"), 0x0b, 0 },

	{ N_("L"),    0x03, 0 },
	{ N_("M"),    0x13, 0 },
	{ N_("S"),    0x23, 0 },
	{ N_("cL"),   0x02, 0 },
	{ N_("cM"),   0x12, 0 },
	{ N_("cS"),   0x22, 0 },
	/* e.g. 5Dm3 */
	{ N_("S1"),   0xd3, 0 },
	{ N_("S2"),   0xe3, 0 },
	{ N_("S3"),   0xf3, 0 },
	{ N_("cS1"),  0xd2, 0 },
	{ N_("cS2"),  0xe2, 0 },
	{ N_("cS3"),  0xf2, 0 },
	/* e.g. 5Ds */
	{ N_("M1"),   0x53, 0 },
	{ N_("M2"),   0x63, 0 },
	{ N_("cM1"),  0x52, 0 },
	{ N_("cM2"),  0x62, 0 },
	/* user/custom compression, e.g. 1DXm2 */
	{ N_("L"),    0x01, 0 },
	{ N_("M1"),   0x51, 0 },
	{ N_("M2"),   0x61, 0 },
	{ N_("S"),    0x21, 0 },
	/* user/custom compression, e.g. R5m2 */
	{ N_("L"),    0x00, 0 },
	{ N_("M"),    0x10, 0 },
	{ N_("S1"),   0xe0, 0 },
	{ N_("S2"),   0xd0, 0 },
};

static const char*
_single_EOS_ImageFormat_name(uint8_t val)
{
	for (unsigned i = 0; i < ARRAYSIZE(canon_eos_single_ImageFormats); ++i)
		if (canon_eos_single_ImageFormats[i].value == val)
			return canon_eos_single_ImageFormats[i].label;
	static char buf[5];
	sprintf (buf, "0x%02x", val);
	return buf;
}

static int
_get_Canon_EOS_ImageFormat(CONFIG_GET_ARGS)
{
	int defaultset = 0;

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (unsigned i = 0; i < dpd->FORM.Enum.NumberOfValues; i++) {
		uint16_t val =  dpd->FORM.Enum.SupportedValue[i].u16;
		uint8_t val1 = (val >> 8) & 0xFF;
		uint8_t val2 = (val >> 0) & 0xFF;

		const char* name1 = _single_EOS_ImageFormat_name(val1);
		const char* name2 = _single_EOS_ImageFormat_name(val2);

		char buf[12] = { 0 };
		strcpy (buf, name1);
		if (val2 != 0xFF)
			sprintf (buf + strlen(buf), " + %s", name2);

		gp_widget_add_choice (*widget, buf);

		if (val == dpd->CurrentValue.u16) {
			defaultset = 1;
			gp_widget_set_value (*widget, buf);
		}
	}
	if (!defaultset) {
		uint16_t val = dpd->CurrentValue.u16;
		uint8_t val1 = (val >> 8) & 0xFF;
		uint8_t val2 = (val >> 0) & 0xFF;

		const char* name1 = _single_EOS_ImageFormat_name(val1);
		const char* name2 = _single_EOS_ImageFormat_name(val2);

		char buf[12] = { 0 };
		strcpy (buf, name1);
		if (val2 != 0xFF)
			sprintf (buf + strlen(buf), " + %s", name2);

		gp_widget_add_choice (*widget, buf);
		gp_widget_set_value (*widget, buf);
	}

	return GP_OK;
}

static uint8_t
_single_EOS_ImageFormat_value(const char *name, size_t n, PTPDevicePropDesc *dpd)
{
	for (unsigned i = 0; i < ARRAYSIZE(canon_eos_single_ImageFormats); ++i)
		if (strncmp (canon_eos_single_ImageFormats[i].label, name, n) == 0)
			for (unsigned j = 0; j < dpd->FORM.Enum.NumberOfValues; ++j)
				if (dpd->FORM.Enum.SupportedValue[j].u16 >> 8 == canon_eos_single_ImageFormats[i].value)
					return canon_eos_single_ImageFormats[i].value;
	return 0xFF;
}

static int
_put_Canon_EOS_ImageFormat(CONFIG_PUT_ARGS) {
	const char*	label;
	gp_widget_get_value(widget, &label);

	const char *sep = strstr(label, " + ");
	size_t n = sep ? (size_t)(sep - label) : strlen(label);

	uint8_t val1 = _single_EOS_ImageFormat_value(label, n, dpd);
	uint8_t val2 = sep ? _single_EOS_ImageFormat_value(sep + 3, -1, dpd) : 0xFF;
	if (val1 == 0xFF) {
		GP_LOG_E("could not find '%s' in list of supported image formats", label);
		return GP_ERROR_BAD_PARAMETERS;
	}
	propval->u16 = val1 << 8 | val2;
	GP_LOG_D("FOUND right value for %s in the enumeration at val %04x", label, propval->u16);

	return GP_OK;
}

static struct deviceproptableu16 canon_eos_aeb[] = {
	{ N_("off"),		0x0000, 0 },
	{ "+/- 1/3",		0x0003, 0 },
	{ "+/- 1/2",		0x0004, 0 },
	{ "+/- 2/3",		0x0005, 0 },
	{ "+/- 1",		0x0008, 0 },
	{ "+/- 1 1/3",		0x000b, 0 },
	{ "+/- 1 1/2",		0x000c, 0 },
	{ "+/- 1 2/3",		0x000d, 0 },
	{ "+/- 2",		0x0010, 0 },
	{ "+/- 2 1/3",		0x0013, 0 },
	{ "+/- 2 1/2",		0x0014, 0 },
	{ "+/- 2 2/3",		0x0015, 0 },
	{ "+/- 3",		0x0018, 0 },
};
GENERIC16TABLE(Canon_EOS_AEB,canon_eos_aeb)

static struct deviceproptableu16 canon_eos_drive_mode[] = {
	{ N_("Single"),			0x0000, 0 },
	{ N_("Continuous"),		0x0001, 0 },
	{ N_("Video"),			0x0002, 0 },
	{ N_("Continuous high speed"),	0x0004, 0 },
	{ N_("Continuous low speed"),	0x0005, 0 },
	{ N_("Single: Silent shooting"),0x0006, 0 },
	{ N_("Continuous timer"),	0x0007, 0 },
	{ N_("Timer 10 sec"),		0x0010, 0 },
	{ N_("Timer 2 sec"),		0x0011, 0 },
	{ N_("Super high speed continuous shooting"),		0x0012, 0 },
	{ N_("Single silent"),		0x0013, 0 },
	{ N_("Continuous silent"),	0x0014, 0 },
	{ N_("Silent HS continuous"),	0x0015, 0 },
	{ N_("Silent LS continuous"),	0x0016, 0 },
};
GENERIC16TABLE(Canon_EOS_DriveMode,canon_eos_drive_mode)

static int
_get_Olympus_ISO(CONFIG_GET_ARGS) {
	int i;

	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return GP_ERROR;
	if (dpd->DataType != PTP_DTC_UINT16)
		return GP_ERROR;

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
		char	buf[20];

		sprintf(buf,"%d",dpd->FORM.Enum.SupportedValue[i].u16);
		if (dpd->FORM.Enum.SupportedValue[i].u16 == 0xffff) { strcpy(buf,_("Auto")); }
		if (dpd->FORM.Enum.SupportedValue[i].u16 == 0xfffd) { strcpy(buf,_("Low")); }
		gp_widget_add_choice (*widget,buf);
		if (dpd->FORM.Enum.SupportedValue[i].u16 == dpd->CurrentValue.u16)
			gp_widget_set_value (*widget,buf);
	}
	return GP_OK;
}

static int
_put_Olympus_ISO(CONFIG_PUT_ARGS)
{
	char *value;
	unsigned int	u;

	CR (gp_widget_get_value(widget, &value));
	if (!strcmp(value,_("Auto"))) {
		propval->u16 = 0xffff;
		return GP_OK;
	}
	if (!strcmp(value,_("Low"))) {
		propval->u16 = 0xfffd;
		return GP_OK;
	}

	if (sscanf(value, "%ud", &u)) {
		propval->u16 = u;
		return GP_OK;
	}
	return GP_ERROR;
}

static int
_get_Olympus_OMD_Bulb(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Olympus_OMD_Bulb(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;
	GPContext *context = ptp_context_get (params->data);

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		int ret = ptp_olympus_omd_bulbstart (params);
		if (ret == PTP_RC_GeneralError) {
			gp_context_error (ptp_context_get (camera->pl->params.data),
			_("For bulb capture to work, make sure the mode dial is switched to 'M' and set 'shutterspeed' to 'bulb'."));
			return translate_ptp_result (ret);
		}
		C_PTP_REP (ret);
	} else {
		C_PTP_REP (ptp_olympus_omd_bulbend (params));
	}
	return GP_OK;
}

static struct deviceproptableu16 fuji_action[] = {
	{ N_("Shoot"),			0x0304, 0 },
	{ N_("Bulb On"),		0x0500, 0 },
	{ N_("Bulb Off"),		0x000c, 0 },
	{ N_("AF"),			0x0200, 0 },
	{ N_("Cancel AF"),		0x0004, 0 },
/* D208 is some kind of control, likely bitmasked. reported like an enum.
 * 0x200 seems to mean focusing?
 * 0x208 capture?
 * camera starts with 0x304
 *
 * After setting usually it does "initiatecapture" to trigger this mode operation.
 *
 * xt2:    0x104,0x200,0x4,0x304,0x500,0xc,0xa000,6,0x9000,2,0x9100,1,0x9300,5
 * xt3:    0x104,0x200,0x4,0x304,0x500,0xc,0xa000,6,0x9000,2,0x9100,1,0x9200,0x40,0x9300,5,0x804,0x80
 * xt30:   0x104,0x200,0x4,0x304,0x500,0xc,0xa000,6,0x9000,2,0x9100,1,0x9200,0x40,0x9300,5
 * xt4:    0x104,0x200,0x4,0x304,0x500,0xc,0x8000,0xa000,6,0x9000,2,0x9100,1,0x9300,5,0xe,0x9200,0x40,0x804,0x80
 * xh1:    0x104,0x200,0x4,0x304,0x500,0xc,0xa000,6,0x9000,2,0x9100,1,0x9300,5
 * gfx100: 0x104,0x200,0x4,0x304,0x500,0xc,0x8000,0xa000,6,0x9000,2,0x9100,1,0x9300,5,0xe,0x9200
 * gfx50r: 0x104,0x200,0x4,0x304,0x500,0xc,0xa000,6,0x9000,2,0x9100,1,0x9300,5,0xe
 * xpro2:  0x104,0x200,0x4,0x304,0x500,0xc,0xa000,6,0x9000,2,0x9100,1
 *
 * 0x304 is for regular capture         SDK_ShootS2toS0 (default) (SDK_Shoot)
 * 0x200 seems for autofocus (s1?)      SDK_ShootS1
 * 0x500 start bulb? 0xc end bulb?      SDK_StartBulb
 * 0xc                                  SDK_EndBulb
 * 0x600                                SDK_1PushAF
 * 0x4                                  SDK_CancelS1
 * 0x300                                SDK_ShootS2
 * 0x8000 might be autowhitebalance
 * working bulb transition (with autofocus):
 * 	0x200 -> wait for d209 turn from 1 to 2 -> 0x500 -> wait BULBTIME seconds -> 0xc
 * seen in fuji webcam traces:
 * 	0x9300 -> wait for d209 turn from 1 to 2 -> 0x0005
 * 	0x9000 -> ? not sure, was polling with d212 ?  -> 0x0002
 */
};
GENERIC16TABLE(Fuji_Action,fuji_action)

static int
_get_Fuji_AFDrive(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Fuji_AFDrive(CONFIG_PUT_ARGS)
{
	PTPParams	*params = &(camera->pl->params);
	GPContext	*context = ptp_context_get (params->data);
	PTPPropValue	pval;
	uint16_t	af_start_code;
	uint16_t	af_stop_code;
	int		ret = GP_OK;

	/* get the focus mode */
	C_PTP_REP (ptp_getdevicepropvalue (params, PTP_DPC_FocusMode, &pval, PTP_DTC_UINT16));

	/* manual-focus mode */
	if (pval.u16 == 0x0001) {
		af_start_code = 0xA000;
		af_stop_code = 0x0006;
		/* otherwise in one of the auto-focus modes */
	} else {
		if (!strcmp(params->deviceinfo.Model, "X-Pro2")) {
			af_start_code = 0x9100;
			af_stop_code = 0x0001;
		} else {
			af_start_code = 0x9300;
			af_stop_code = 0x0005;
		}
	}

	/* Focusing first ... */
	pval.u16 = af_start_code;
	C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &pval, PTP_DTC_UINT16));
	C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));

	if(!strcmp(params->deviceinfo.Model, "X-Pro2")) {
		goto release_focus_lock;
	}


	/* poll camera until it is ready */
	pval.u16 = 0x0001;
	while (pval.u16 == 0x0001) {
		C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_FUJI_AFStatus, &pval, PTP_DTC_UINT16));
		GP_LOG_D ("XXX Ready to shoot? %X", pval.u16);
	}

	/* 2 - means OK apparently, 3 - means failed and initiatecapture will get busy. */
	if (pval.u16 == 3) { /* reported on out of focus */
		gp_context_error (context, _("Fuji Capture failed: Perhaps no auto-focus?"));
		ret = GP_ERROR;
	} else {
		ret = GP_OK;
	}

release_focus_lock:
	/* release focus lock */

	pval.u16 = af_stop_code;
	C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &pval, PTP_DTC_UINT16));
	C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));
	return ret;
}

static int
_get_Fuji_AFDriveManual(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Fuji_AFDriveManual(CONFIG_PUT_ARGS)
{
	PTPParams     *params = &(camera->pl->params);
	GPContext     *context = ptp_context_get (params->data);
	PTPPropValue  pval;
	int ret;

	/* Focusing first ... */
	pval.u16 = 0xA000;
	C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &pval, PTP_DTC_UINT16));
	C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));

	/* poll camera until it is ready */
	pval.u16 = 0x0001;
	while (pval.u16 == 0x0001) {
		C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_FUJI_AFStatus, &pval, PTP_DTC_UINT16));
		GP_LOG_D ("XXX Ready to shoot? %X", pval.u16);
	}

	/* 2 - means OK apparently, 3 - means failed and initiatecapture will get busy. */
	if (pval.u16 == 3) { /* reported on out of focus */
		gp_context_error (context, _("Fuji Capture failed: Perhaps no auto-focus?"));
		ret = GP_ERROR;
	} else {
		ret = GP_OK;
	}

	/* release focus lock */
	pval.u16 = 0x0006;
	C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &pval, PTP_DTC_UINT16));
	C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));
	return ret;
}

static struct deviceproptableu16 fuji_focuspoints[] = {
	{ N_("91 Points (7x13)"),   0x0001, 0 },
	{ N_("325 Points (13x25)"), 0x0002, 0 },
	{ N_("117 Points (9x13)"),  0x0003, 0 },
	{ N_("425 Points (17x25)"), 0x0004, 0 },
};
GENERIC16TABLE(Fuji_FocusPoints,fuji_focuspoints)

static int
_get_Fuji_FocusPoint(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	gp_widget_set_value (*widget, dpd->CurrentValue.str);
	return GP_OK;
}

static int
_put_Fuji_FocusPoint(CONFIG_PUT_ARGS) {
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);
	PTPPropValue pval;

	CR (gp_widget_get_value(widget, &pval.str));
	C_PTP_REP(ptp_setdevicepropvalue(params, PTP_DPC_FUJI_FocusArea4, &pval, PTP_DTC_STR));
	*alreadyset = 1;
	return GP_OK;
}


static int
_get_Fuji_Bulb(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Fuji_Bulb(CONFIG_PUT_ARGS)
{
	PTPParams	*params = &(camera->pl->params);
	int		val;
	GPContext	*context = ptp_context_get (params->data);
	PTPPropValue	pval;

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		/* Focusing first ... */
		pval.u16 = 0x0200;
		C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &pval, PTP_DTC_UINT16));
		C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));

		/* poll camera until it is ready */
		pval.u16 = 0x0001;
		while (pval.u16 == 0x0001) {
			C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_FUJI_AFStatus, &pval, PTP_DTC_UINT16));
			GP_LOG_D ("XXX Ready to shoot? %X", pval.u16);
		}

		/* 2 - means OK apparently, 3 - means failed and initiatecapture will get busy. */
		if (pval.u16 == 3) { /* reported on out of focus */
			gp_context_error (context, _("Fuji Capture failed: Perhaps no auto-focus?"));
			return GP_ERROR;
		}

		/* now start bulb capture */
		pval.u16 = 0x0500;
		C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &pval, PTP_DTC_UINT16));

		C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));
	} else {
		pval.u16 = 0x000c;
		C_PTP_REP (ptp_setdevicepropvalue (params, 0xd208, &pval, PTP_DTC_UINT16));

		C_PTP_REP (ptp_initiatecapture(params, 0x00000000, 0x00000000));
	}
	return GP_OK;
}

#define SONY_ISO_MASK 0x00ffffffU
#define SONY_ISO_NR_SHIFT 24

static void _stringify_Sony_ISO(uint32_t raw_iso, char *buf) {
	char *buf_pos = buf;

	uint32_t base_iso = raw_iso & SONY_ISO_MASK;
	if (base_iso == SONY_ISO_MASK) {
		buf_pos += sprintf(buf_pos,_("Auto ISO"));
	} else {
		buf_pos += sprintf(buf_pos,"%d",base_iso);
	}

	uint8_t noise_reduction = raw_iso >> SONY_ISO_NR_SHIFT;
	if (noise_reduction) {
		buf_pos += sprintf(buf_pos, " ");
		buf_pos += sprintf(buf_pos,_("Multi Frame Noise Reduction"));
		if (noise_reduction == 2) {
			// Distinguish Standard vs High modes for MFNR.
			buf_pos += sprintf(buf_pos,"+");
		}
	}
}

static int _parse_Sony_ISO(const char *buf, uint32_t *raw_iso) {
	const char *s;
	int len;

	if (sscanf(buf, "%d%n", raw_iso, &len) == 0) {
		s = _("Auto ISO");
		len = strlen(s);

		if (strncmp(buf, s, len) != 0) {
			return GP_ERROR_BAD_PARAMETERS;
		}
		*raw_iso = SONY_ISO_MASK;
	}
	buf += len;

	// If this is the end of string, we're done - no MFNR.
	if (*buf == 0)
		return GP_OK;

	// Otherwise value should be followed by space...
	if (*buf != ' ')
		return GP_ERROR_BAD_PARAMETERS;
	buf++;

	// ...and by the actual MFNR string.
	s = _("Multi Frame Noise Reduction");
	len = strlen(s);
	if (strncmp(buf, s, len) != 0)
		return GP_ERROR_BAD_PARAMETERS;
	buf += len;

	uint8_t noise_reduction = 1;

	if (*buf == '+') {
		// If there's a `+`, it's a High mode for MFNR.
		noise_reduction = 2;
		buf++;
	}

	// There is still something unrecognized in the end of the string.
	if (*buf != 0)
		return GP_ERROR_BAD_PARAMETERS;

	*raw_iso |= noise_reduction << SONY_ISO_NR_SHIFT;
	return GP_OK;
}

static int
_get_Sony_ISO(CONFIG_GET_ARGS) {
	int	i,isset=0;
	char	buf[50];

	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return GP_ERROR;
	if (dpd->DataType != PTP_DTC_UINT32)
		return GP_ERROR;

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
		_stringify_Sony_ISO(dpd->FORM.Enum.SupportedValue[i].u32, buf);

		gp_widget_add_choice (*widget,buf);
		if (dpd->FORM.Enum.SupportedValue[i].u32 == dpd->CurrentValue.u32) {
			isset=1;
			gp_widget_set_value (*widget,buf);
		}
	}
	if (!isset) {
		_stringify_Sony_ISO(dpd->CurrentValue.u32, buf);
		gp_widget_set_value (*widget,buf);
	}
	return GP_OK;
}

static int
_put_Sony_ISO(CONFIG_PUT_ARGS) {
	const char *value;
	uint32_t raw_iso;
	PTPParams *params = &(camera->pl->params);

	CR (gp_widget_get_value(widget, &value));
	CR (_parse_Sony_ISO(value, &raw_iso));

	propval->u32 = raw_iso;
	*alreadyset = 1;

	if (params->sony_mode_ver == 2) {
		/* old method, using stepping */
		return _put_sony_value_u32(params, dpd->DevicePropCode, raw_iso, 1);
	} else {
		/* new method, can just set the value via setcontroldevicea */
		return translate_ptp_result(
			ptp_sony_setdevicecontrolvaluea(params, dpd->DevicePropCode, propval, PTP_DTC_UINT32));
	}
}

/* undocumented property available on 2020+ cameras, can just set the value via setcontroldevicea */
static int
_put_Sony_ISO2(CONFIG_PUT_ARGS)
{
	const char 	*value;
	uint32_t	raw_iso;
	PTPParams	*params = &(camera->pl->params);

	CR (gp_widget_get_value(widget, &value));
	CR (_parse_Sony_ISO(value, &raw_iso));

	propval->u32 = raw_iso;

	*alreadyset = 1;
	return translate_ptp_result (ptp_sony_setdevicecontrolvaluea(params, dpd->DevicePropCode, propval, PTP_DTC_UINT32));
}

static int
_put_Sony_QX_ISO(CONFIG_PUT_ARGS)
{
	char 		*value;
	uint32_t	u;

	CR (gp_widget_get_value(widget, &value));
	if (!strcmp(value,_("Auto ISO"))) {
		u = 0x00ffffff;
		goto setiso;
	}
	if (!strcmp(value,_("Auto ISO Multi Frame Noise Reduction"))) {
		u = 0x01ffffff;
		goto setiso;
	}

	if (!sscanf(value, "%ud", &u))
		return GP_ERROR;

	if (strstr(value,_("Multi Frame Noise Reduction")))
		u |= 0x1000000;

setiso:
	propval->u32 = u;

	/*return translate_ptp_result (ptp_sony_qx_setdevicecontrolvaluea(params, dpd->DevicePropCode, propval, PTP_DTC_UINT32));*/

	return GP_OK; /* will be set by generic code */
}


static int
_get_Olympus_AspectRatio(CONFIG_GET_ARGS) {
	int i;

	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return GP_ERROR;
	if (dpd->DataType != PTP_DTC_UINT32)
		return GP_ERROR;

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
		char	buf[20];

		sprintf(buf,"%d:%d",(dpd->FORM.Enum.SupportedValue[i].u32 >> 16), dpd->FORM.Enum.SupportedValue[i].u32 & 0xffff);
		gp_widget_add_choice (*widget,buf);
		if (dpd->FORM.Enum.SupportedValue[i].u32 == dpd->CurrentValue.u32)
			gp_widget_set_value (*widget,buf);
	}
	return GP_OK;
}

static int
_put_Olympus_AspectRatio(CONFIG_PUT_ARGS)
{
	char		*value;
	unsigned int	x,y;

	CR (gp_widget_get_value(widget, &value));

	if (2 == sscanf(value, "%d:%d", &x, &y)) {
		propval->u32 = (x<<16) | y;
		return GP_OK;
	}
	return GP_ERROR;
}


static int
_get_Milliseconds(CONFIG_GET_ARGS) {
	unsigned int i, min, max;

	if (!(dpd->FormFlag & (PTP_DPFF_Range|PTP_DPFF_Enumeration)))
		return (GP_ERROR);
	if ((dpd->DataType != PTP_DTC_UINT32) && (dpd->DataType != PTP_DTC_UINT16))
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		unsigned int t;

		if (dpd->DataType == PTP_DTC_UINT32)
			t = dpd->CurrentValue.u32;
		else
			t = dpd->CurrentValue.u16;
		for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
			char	buf[20];
			unsigned int x;

			if (dpd->DataType == PTP_DTC_UINT32)
				x = dpd->FORM.Enum.SupportedValue[i].u32;
			else
				x = dpd->FORM.Enum.SupportedValue[i].u16;

			sprintf(buf,"%0.3fs",x/1000.0);
			gp_widget_add_choice (*widget,buf);
			if (x == t)
				gp_widget_set_value (*widget,buf);
		}
	}
	if (dpd->FormFlag & PTP_DPFF_Range) {
		unsigned int s;

		if (dpd->DataType == PTP_DTC_UINT32) {
			min = dpd->FORM.Range.MinValue.u32;
			max = dpd->FORM.Range.MaxValue.u32;
			s = dpd->FORM.Range.StepSize.u32;
		} else {
			min = dpd->FORM.Range.MinValue.u16;
			max = dpd->FORM.Range.MaxValue.u16;
			s = dpd->FORM.Range.StepSize.u16;
		}
		for (i=min; i<=max; i+=s) {
			char buf[20];

			sprintf (buf, "%0.3fs", i/1000.0);
			CR (gp_widget_add_choice (*widget, buf));
			if (	((dpd->DataType == PTP_DTC_UINT32) && (dpd->CurrentValue.u32 == i)) ||
				((dpd->DataType == PTP_DTC_UINT16) && (dpd->CurrentValue.u16 == i))
			   )
				CR (gp_widget_set_value (*widget, buf));

			/* device might report stepsize 0. but we do at least 1 round */
			if (s == 0)
				break;
		}

	}
	return GP_OK;
}

static int
_put_Milliseconds(CONFIG_PUT_ARGS)
{
	char *value;
	float	f;

	CR (gp_widget_get_value(widget, &value));

	if (sscanf(value, "%f", &f)) {
		if (dpd->DataType == PTP_DTC_UINT32)
			propval->u32 = f*1000;
		else
			propval->u16 = f*1000;
		return GP_OK;
	}
	return GP_ERROR;
}

static int
_get_FNumber(CONFIG_GET_ARGS) {
	int i;

	GP_LOG_D ("get_FNumber");
	if (!(dpd->FormFlag & (PTP_DPFF_Enumeration|PTP_DPFF_Range)))
		return (GP_ERROR);
	if (dpd->DataType != PTP_DTC_UINT16)
		return (GP_ERROR);

	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
		gp_widget_set_name (*widget, menu->name);

		for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
			char	buf[20];

			sprintf(buf,"f/%g",(dpd->FORM.Enum.SupportedValue[i].u16*1.0)/100.0);
			gp_widget_add_choice (*widget,buf);
			if (dpd->FORM.Enum.SupportedValue[i].u16 == dpd->CurrentValue.u16)
				gp_widget_set_value (*widget,buf);
		}
		GP_LOG_D ("get_FNumber via enum");
	} else { /* Range */
		float value_float;

		gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
		gp_widget_set_name (*widget, menu->name);
		gp_widget_set_range (*widget,
				dpd->FORM.Range.MinValue.u16/100.0,
				dpd->FORM.Range.MaxValue.u16/100.0,
				dpd->FORM.Range.StepSize.u16/100.0
				);
		value_float = dpd->CurrentValue.u16/100.0;
		gp_widget_set_value (*widget, &value_float);
		GP_LOG_D ("get_FNumber via float");
	}
	return GP_OK;
}

static int
_put_FNumber(CONFIG_PUT_ARGS)
{
	int i;

	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		char	*value;
		float	f;

		CR (gp_widget_get_value(widget, &value));
		if (strstr (value, "f/") == value)
			value += strlen("f/");

		for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
			char	buf[20];

			sprintf(buf,"%g",(dpd->FORM.Enum.SupportedValue[i].u16*1.0)/100.0);
			if (!strcmp (buf, value)) {
				propval->u16 = dpd->FORM.Enum.SupportedValue[i].u16;
				return GP_OK;
			}
		}
		if (sscanf(value, "%g", &f)) {
			propval->u16 = f*100;
			return GP_OK;
		}
	} else { /* RANGE uses float */
		float fvalue;

		CR (gp_widget_get_value (widget, &fvalue));
		propval->u16 = fvalue*100;
		return GP_OK;
	}
	return GP_ERROR;
}

/* the common sony f-numbers */
static int sony_fnumbers[] = {
	100,
	110,
	120,
	140,
	160,
	180,
	200,
	220,
	250,
	280,
	320,
	350,
	400,
	450,
	500,
	560,
	630,
	710,
	800,
	900,
	1000,
	1100,
	1300,
	1400,
	1600,
	1800,
	2000,
	2200,
	2500,
	2900,
	3200,
	3600,
	4200,
	4500,
	5000,
	5700,
	6400,
};

static int
_get_Sony_FNumber(CONFIG_GET_ARGS) {
	unsigned int	i, isset = 0;
	char	buf[20];

	GP_LOG_D ("get_Sony_FNumber");
	if (!(dpd->FormFlag & (PTP_DPFF_Enumeration|PTP_DPFF_Range)))
		return GP_ERROR;
	if (dpd->DataType != PTP_DTC_UINT16)
		return GP_ERROR;

	if (dpd->FormFlag & PTP_DPFF_Enumeration)
		return _get_FNumber(CONFIG_GET_NAMES);	/* just use the normal code */

	/* Range */
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i=0;i<ARRAYSIZE(sony_fnumbers); i++) {
		sprintf(buf,"f/%g",sony_fnumbers[i]/100.0);
		gp_widget_add_choice (*widget,buf);
		if (sony_fnumbers[i] == dpd->CurrentValue.u16) {
			isset = 1;
			gp_widget_set_value (*widget,buf);
		}
	}
	if (!isset) {
		sprintf(buf,"f/%g",dpd->CurrentValue.u16/100.0);
		gp_widget_set_value (*widget,buf);
	}
	GP_LOG_D ("get_Sony_FNumber via range and table");
	return GP_OK;
}

static int
_put_Sony_FNumber(CONFIG_PUT_ARGS)
{
	float		fvalue = 0.0;
	char *		value;
	PTPParams	*params = &(camera->pl->params);

	CR (gp_widget_get_value (widget, &value));
	if (strstr (value, "f/") == value)
		value += strlen("f/");
	if (sscanf(value, "%g", &fvalue))
		propval->u16 = fvalue*100;
	else
		return GP_ERROR;
	*alreadyset = 1;

	if (params->sony_mode_ver==3) {
		/* new method, can just set the value via setcontroldevicea */
		return translate_ptp_result(
			ptp_sony_setdevicecontrolvaluea(params, PTP_DPC_FNumber, propval, PTP_DTC_UINT32));
	} else {
		return _put_sony_value_u16(params, PTP_DPC_FNumber, propval->u16, 0);
	}
}

static int
_get_ExpTime(CONFIG_GET_ARGS) {
	int		i;
	PTPParams	*params = &(camera->pl->params);

	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return (GP_ERROR);
	if (dpd->DataType != PTP_DTC_UINT32)
		return (GP_ERROR);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
		char	buf[20];

		if (params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) {
			if (dpd->FORM.Enum.SupportedValue[i].u32 == 0xffffffff) {
				sprintf(buf,_("Bulb"));
				goto choicefound;
			}
			if (dpd->FORM.Enum.SupportedValue[i].u32 == 0xfffffffd) {
				sprintf(buf,_("Time"));
				goto choicefound;
			}
		}
		sprintf (buf,_("%0.4fs"), (1.0*dpd->FORM.Enum.SupportedValue[i].u32)/10000.0);
choicefound:
		gp_widget_add_choice (*widget,buf);
		if (dpd->FORM.Enum.SupportedValue[i].u32 == dpd->CurrentValue.u32)
			gp_widget_set_value (*widget,buf);
	}
	return (GP_OK);
}

static int
_put_ExpTime(CONFIG_PUT_ARGS)
{
	unsigned int	i, delta, xval, ival1, ival2, ival3;
	float		val;
	char		*value;
	PTPParams	*params = &(camera->pl->params);

	CR (gp_widget_get_value (widget, &value));

	if (params->deviceinfo.VendorExtensionID == PTP_VENDOR_NIKON) {
		if (!strcmp(value,_("Bulb"))) {
			propval->u32 = 0xffffffff;
			return GP_OK;
		}
		if (!strcmp(value,_("Time"))) {
			propval->u32 = 0xfffffffd;
			return GP_OK;
		}
	}

	if (sscanf(value,_("%d %d/%d"),&ival1,&ival2,&ival3) == 3) {
		GP_LOG_D ("%d %d/%d case", ival1, ival2, ival3);
		val = ((float)ival1) + ((float)ival2/(float)ival3);
	} else if (sscanf(value,_("%d/%d"),&ival1,&ival2) == 2) {
		GP_LOG_D ("%d/%d case", ival1, ival2);
		val = (float)ival1/(float)ival2;
	} else if (!sscanf(value,_("%f"),&val)) {
		GP_LOG_E ("failed to parse: %s", value);
		return (GP_ERROR);
	} else
		GP_LOG_D ("%fs case", val);
	val = val*10000.0;
	delta = 1000000;
	xval = val;
	/* match the closest value */
	for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
		/*GP_LOG_D ("delta is currently %d, val is %f, supval is %u, abs is %u",delta,val,dpd->FORM.Enum.SupportedValue[i].u32,abs(val - dpd->FORM.Enum.SupportedValue[i].u32));*/
		if (abs((int)(val - dpd->FORM.Enum.SupportedValue[i].u32))<delta) {
			xval = dpd->FORM.Enum.SupportedValue[i].u32;
			delta = abs((int)(val - dpd->FORM.Enum.SupportedValue[i].u32));
		}
	}
	GP_LOG_D ("value %s is %f, closest match was %d",value,val,xval);
	propval->u32 = xval;
	return GP_OK;
}

static int
_get_Video_Framerate(CONFIG_GET_ARGS) {
	char		buf[20];

	if (dpd->DataType != PTP_DTC_UINT32)
		return GP_ERROR;

	if (dpd->FormFlag == PTP_DPFF_Enumeration) {
		gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
		/* value will be set below */
	} else {
		if (dpd->FormFlag == PTP_DPFF_Range) {
			gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
			float val = dpd->CurrentValue.u32 / 1000000.0;
			gp_widget_set_value (*widget, &val);
		} else {
			gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
			sprintf (buf, "%0.4f", (1.0*dpd->CurrentValue.u32) / 1000000.0);
			gp_widget_set_value (*widget, buf);
		}
	}

	gp_widget_set_name (*widget, menu->name);

	if (dpd->FormFlag == PTP_DPFF_Enumeration) {
		int		i;

		for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
			sprintf (buf,"%0.4f", (1.0*dpd->FORM.Enum.SupportedValue[i].u32)/1000000.0);
			gp_widget_add_choice (*widget,buf);
			if (dpd->FORM.Enum.SupportedValue[i].u32 == dpd->CurrentValue.u32)
				gp_widget_set_value (*widget,buf);
		}
	}
	if (dpd->FormFlag == PTP_DPFF_Range) {
		float b, t, s;

		b = (1.0*dpd->FORM.Range.MinValue.u32) / 1000000.0;
		t = (1.0*dpd->FORM.Range.MaxValue.u32) / 1000000.0;
		s = (1.0*dpd->FORM.Range.StepSize.u32) / 1000000.0;
		gp_widget_set_range (*widget, b, t, s);
	}
	return GP_OK;
}

static int
_put_Video_Framerate(CONFIG_PUT_ARGS)
{
	float		val;
	char		*value;

	if (dpd->FormFlag == PTP_DPFF_Range) {
		CR (gp_widget_get_value (widget, &val));
	} else {
		CR (gp_widget_get_value (widget, &value));

		if (!sscanf(value,_("%f"),&val)) {
			GP_LOG_E ("failed to parse: %s", value);
			return GP_ERROR;
		}
	}
	propval->u32 = val * 1000000;
	return GP_OK;
}

static int
_get_Sharpness(CONFIG_GET_ARGS) {
	int i, min, max, t;

	if (!(dpd->FormFlag & (PTP_DPFF_Enumeration|PTP_DPFF_Range)))
		return (GP_ERROR);
	if ((dpd->DataType != PTP_DTC_UINT8) && (dpd->DataType != PTP_DTC_INT8))
		return (GP_ERROR);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	if (dpd->FormFlag & PTP_DPFF_Range) {
		int s;

		if (dpd->DataType == PTP_DTC_UINT8) {
			min = dpd->FORM.Range.MinValue.u8;
			max = dpd->FORM.Range.MaxValue.u8;
			s = dpd->FORM.Range.StepSize.u8;
		} else {
			min = dpd->FORM.Range.MinValue.i8;
			max = dpd->FORM.Range.MaxValue.i8;
			s = dpd->FORM.Range.StepSize.i8;
		}
		if (!s) {
			gp_widget_set_value (*widget, "invalid range, stepping 0");
			return GP_OK;
		}
		for (i=min; i<=max; i+=s) {
			char buf[20];

			if (max != min)
				sprintf (buf, "%d%%", (i-min)*100/(max-min));
			else
				strcpy (buf, "range max=min?");
			gp_widget_add_choice (*widget, buf);
			if (	((dpd->DataType == PTP_DTC_UINT8) && (dpd->CurrentValue.u8 == i)) ||
				((dpd->DataType == PTP_DTC_INT8)  && (dpd->CurrentValue.i8 == i))
			)
				gp_widget_set_value (*widget, buf);
		}
	}

	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		min = 256;
		max = -256;
		for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
			if (dpd->DataType == PTP_DTC_UINT8) {
				if (dpd->FORM.Enum.SupportedValue[i].u8 < min)
					min = dpd->FORM.Enum.SupportedValue[i].u8;
				if (dpd->FORM.Enum.SupportedValue[i].u8 > max)
					max = dpd->FORM.Enum.SupportedValue[i].u8;
			} else {
				if (dpd->FORM.Enum.SupportedValue[i].i8 < min)
					min = dpd->FORM.Enum.SupportedValue[i].i8;
				if (dpd->FORM.Enum.SupportedValue[i].i8 > max)
					max = dpd->FORM.Enum.SupportedValue[i].i8;
			}
		}
		if (dpd->DataType == PTP_DTC_UINT8)
			t = dpd->CurrentValue.u8;
		else
			t = dpd->CurrentValue.i8;
		for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
			char buf[20];
			int x;

			if (dpd->DataType == PTP_DTC_UINT8)
				x = dpd->FORM.Enum.SupportedValue[i].u8;
			else
				x = dpd->FORM.Enum.SupportedValue[i].i8;

			if (max != min)
				sprintf (buf, "%d%%", (x-min)*100/(max-min));
			else
				strcpy (buf, "range max=min?");
			gp_widget_add_choice (*widget, buf);
			if (t == x)
				gp_widget_set_value (*widget, buf);
		}
	}
	return (GP_OK);
}

static int
_put_Sharpness(CONFIG_PUT_ARGS) {
	const char *val;
	int i, min, max, x;

	gp_widget_get_value (widget, &val);
	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		min = 256;
		max = -256;
		for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
			if (dpd->DataType == PTP_DTC_UINT8) {
				if (dpd->FORM.Enum.SupportedValue[i].u8 < min)
					min = dpd->FORM.Enum.SupportedValue[i].u8;
				if (dpd->FORM.Enum.SupportedValue[i].u8 > max)
					max = dpd->FORM.Enum.SupportedValue[i].u8;
			} else {
				if (dpd->FORM.Enum.SupportedValue[i].i8 < min)
					min = dpd->FORM.Enum.SupportedValue[i].i8;
				if (dpd->FORM.Enum.SupportedValue[i].i8 > max)
					max = dpd->FORM.Enum.SupportedValue[i].i8;
			}
		}
		for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
			char buf[20];

			if (dpd->DataType == PTP_DTC_UINT8)
				x = dpd->FORM.Enum.SupportedValue[i].u8;
			else
				x = dpd->FORM.Enum.SupportedValue[i].i8;

			sprintf (buf, "%d%%", (x-min)*100/(max-min));
			if (!strcmp(buf, val)) {
				if (dpd->DataType == PTP_DTC_UINT8)
					propval->u8 = x;
				else
					propval->i8 = x;
				return GP_OK;
			}
		}
	}
	if (dpd->FormFlag & PTP_DPFF_Range) {
		int s;

		if (dpd->DataType == PTP_DTC_UINT8) {
			min = dpd->FORM.Range.MinValue.u8;
			max = dpd->FORM.Range.MaxValue.u8;
			s = dpd->FORM.Range.StepSize.u8;
		} else {
			min = dpd->FORM.Range.MinValue.i8;
			max = dpd->FORM.Range.MaxValue.i8;
			s = dpd->FORM.Range.StepSize.i8;
		}
		for (i=min; i<=max; i+=s) {
			char buf[20];

			sprintf (buf, "%d%%", (i-min)*100/(max-min));
			if (strcmp (buf, val)) {
				if (s == 0)
					break;
				continue;
			}
			if (dpd->DataType == PTP_DTC_UINT8)
				propval->u8 = i;
			else
				propval->i8 = i;
			return GP_OK;
		}
	}
	return GP_ERROR;
}


static struct deviceproptableu16 exposure_program_modes[] = {
	{ "M",			0x0001, 0 },
	{ "P",			0x0002, 0 },
	{ "A",			0x0003, 0 },
	{ "S",			0x0004, 0 },
	{ N_("Creative"),	0x0005, 0 },
	{ N_("Action"),		0x0006, 0 },
	{ N_("Portrait"),	0x0007, 0 },
	{ N_("Auto"),		0x8010, PTP_VENDOR_NIKON},
	{ N_("Portrait"),	0x8011, PTP_VENDOR_NIKON},
	{ N_("Landscape"),	0x8012, PTP_VENDOR_NIKON},
	{ N_("Macro"),		0x8013, PTP_VENDOR_NIKON},
	{ N_("Sports"),		0x8014, PTP_VENDOR_NIKON},
	{ N_("Night Portrait"),	0x8015, PTP_VENDOR_NIKON},
	{ N_("Night Landscape"),0x8016, PTP_VENDOR_NIKON},
	{ N_("Children"),	0x8017, PTP_VENDOR_NIKON},
	{ N_("Automatic (No Flash)"),	0x8018, PTP_VENDOR_NIKON},
	{ N_("U1"),		0x8050, PTP_VENDOR_NIKON},
	{ N_("U2"),		0x8051, PTP_VENDOR_NIKON},
	{ N_("U3"),		0x8052, PTP_VENDOR_NIKON},

	{ N_("Intelligent Auto"),		0x8000, PTP_VENDOR_SONY},
	{ N_("Superior Auto"),			0x8001, PTP_VENDOR_SONY},
	{ N_("Movie (P)"),				0x8050, PTP_VENDOR_SONY},
	{ N_("Movie (A)"),				0x8051, PTP_VENDOR_SONY},
	{ N_("Movie (S)"),				0x8052, PTP_VENDOR_SONY},
	{ N_("Movie (M)"),				0x8053, PTP_VENDOR_SONY},
	{ N_("Movie (Scene)"),			0x8054, PTP_VENDOR_SONY},
	{ N_("Tele-zoom Cont. Priority AE"),	0x8031, PTP_VENDOR_SONY},
	{ N_("Tele-Zoom Cont. Priority AE 10"),	0x8032, PTP_VENDOR_SONY},
	{ N_("3D Sweep Panorama Shooting"),	0x8040, PTP_VENDOR_SONY},
	{ N_("Sweep Panorama"),			0x8041, PTP_VENDOR_SONY},
	{ N_("Intelligent Auto Flash Off"),	0x8060, PTP_VENDOR_SONY},
	{ N_("Sports Action"),			0x8011, PTP_VENDOR_SONY},
	{ N_("Macro"),				0x8015, PTP_VENDOR_SONY},
	{ N_("Landscape"),			0x8014, PTP_VENDOR_SONY},
	{ N_("Sunset"),				0x8012, PTP_VENDOR_SONY},
	{ N_("Night Scene"),			0x8013, PTP_VENDOR_SONY},
	{ N_("Hand-held Twilight"),		0x8016, PTP_VENDOR_SONY},
	{ N_("Night Portrait"),			0x8017, PTP_VENDOR_SONY},
	{ N_("Anti Motion Blur"),		0x8018, PTP_VENDOR_SONY},
	{ N_("Picture Effect"),			0x8070, PTP_VENDOR_SONY},
	{ N_("High Frame Rate (P)"),		0x8080, PTP_VENDOR_SONY},
	{ N_("High Frame Rate (A)"),		0x8081, PTP_VENDOR_SONY},
	{ N_("High Frame Rate (S)"),		0x8082, PTP_VENDOR_SONY},
	{ N_("High Frame Rate (M)"),		0x8083, PTP_VENDOR_SONY},
	{ N_("S&Q Motion (P)"),			0x8084, PTP_VENDOR_SONY}, /* on A7III */
	{ N_("S&Q Motion (A)"),			0x8085, PTP_VENDOR_SONY},
	{ N_("S&Q Motion (S)"),			0x8086, PTP_VENDOR_SONY},
	{ N_("S&Q Motion (M)"),			0x8087, PTP_VENDOR_SONY},
};
GENERIC16TABLE(ExposureProgram,exposure_program_modes)

static struct deviceproptableu32 sony_exposure_program_32_modes[] = {
	{ "M",					0x00000001, 0 },
	{ "P",					0x00010002, 0 },
	{ "A",					0x00020003, 0 },
	{ "S",					0x00030004, 0 },
	{ N_("Creative"),			0x00000005, 0 },
	{ N_("Action"),				0x00000006, 0 },
	{ N_("Portrait"),			0x00000007, 0 },
	{ N_("Intelligent Auto"),		0x00048000, 0 },
	{ N_("Superior Auto"),			0x00048001, 0 },
	{ N_("P_A"),				0x00008008, 0 },
	{ N_("P_S"),				0x00008009, 0 },
	{ N_("Sports Action"),			0x00058011, 0 },
	{ N_("Sunset"),				0x00058012, 0 },
	{ N_("Night Scene"),			0x00058013, 0 },
	{ N_("Landscape"),			0x00058014, 0 },
	{ N_("Macro"),				0x00058015, 0 },
	{ N_("Hand-held Twilight"),		0x00058016, 0 },
	{ N_("Night Portrait"),			0x00058017, 0 },
	{ N_("Anti Motion Blur"),		0x00058018, 0 },
	{ N_("Pet"),				0x00058019, 0 },
	{ N_("Gourmet"),			0x0005801A, 0 },
	{ N_("Fireworks"),			0x0005801B, 0 },
	{ N_("High Sensitivity"),		0x0005801C, 0 },
	{ N_("Memory Recall"),			0x00008020, 0 },
	{ N_("Continuous Priority AE"),		0x00008030, 0 },
	{ N_("High Sensitivity"),		0x0005801C, 0 },
	{ N_("Tele-zoom Cont. Priority AE"),	0x00008031, 0 },
	{ N_("Tele-Zoom Cont. Priority AE 10"),	0x00008032, 0 },
	{ N_("Continuous Priority AE 12"),	0x00008033, 0 },
	{ N_("3D Sweep Panorama Shooting"),	0x00068040, 0 },
	{ N_("Sweep Panorama"),			0x00068041, 0 },
	{ N_("Movie (P)"),			0x00078050, 0 },
	{ N_("Movie (A)"),			0x00078051, 0 },
	{ N_("Movie (S)"),			0x00078052, 0 },
	{ N_("Movie (M)"),			0x00078053, 0 },
	{ N_("Movie (Scene)"),			0x00078054, 0 },
	{ N_("Movie S&Q Motion (P)"),		0x00098059, 0 },
	{ N_("Movie S&Q Motion (A)"),		0x0009805A, 0 },
	{ N_("Movie S&Q Motion (S)"),		0x0009805B, 0 },
	{ N_("Movie S&Q Motion (M)"),		0x0009805C, 0 },
	{ N_("Movie S&Q Motion (Scene)"),	0x0009805D, 0 },
	{ N_("Intelligent Auto Flash Off"),	0x00098060, 0 },
	{ N_("Flash Off"),			0x00008060, 0 },
	{ N_("Picture Effect"),			0x00008070, 0 },
	{ N_("High Frame Rate (P)"),		0x00088080, 0 },
	{ N_("High Frame Rate (A)"),		0x00088081, 0 },
	{ N_("High Frame Rate (S)"),		0x00088082, 0 },
	{ N_("High Frame Rate (M)"),		0x00088083, 0 },
	{ N_("S&Q Motion (P)"),			0x00088084, 0 },
	{ N_("S&Q Motion (A)"),			0x00088085, 0 },
	{ N_("S&Q Motion (S)"),			0x00088086, 0 },
	{ N_("S&Q Motion (M)"),			0x00088087, 0 },
	{ N_("Movie"),				0x000A8088, 0 },
	{ N_("Still"),				0x000A8089, 0 },
	{ N_("F (Movie or S&Q)"),		0x000B808A, 0 },
	{ N_("Movie F Mode"),			0x00078090, 0 },
	{ N_("S&Q F Mode"),			0x00098091, 0 },
	{ N_("Interval REC (Movie) F Mode"),	0x000C8092, 0 },
	{ N_("Interval REC (Movie) (P)"),	0x000C8093, 0 },
	{ N_("Interval REC (Movie) (A)"),	0x000C8094, 0 },
	{ N_("Interval REC (Movie) (S)"),	0x000C8095, 0 },
	{ N_("Interval REC (Movie) (M)"),	0x000C8096, 0 },
	{ N_("Interval REC (Movie) (Auto)"),	0x000C8097, 0 },
};
GENERIC32TABLE(Sony_ExposureProgram_Mode3,sony_exposure_program_32_modes)

static struct deviceproptableu8 nikon_scenemode[] = {
	{ N_("Night landscape"),	0, 0 },
	{ N_("Party/Indoor"),		1, 0 },
	{ N_("Beach/Snow"),		2, 0 },
	{ N_("Sunset"),			3, 0 },
	{ N_("Dusk/Dawn"),		4, 0 },
	{ N_("Pet Portrait"),		5, 0 },
	{ N_("Candlelight"),		6, 0 },
	{ N_("Blossom"),		7, 0 },
	{ N_("Autumn colors"),		8, 0 },
	{ N_("Food"),			9, 0 },
	/* ? */
	{ N_("Portrait"),		13, 0 },
	{ N_("Landscape"),		14, 0 },
	{ N_("Child"),			15, 0 },
	{ N_("Sports"),			16, 0 },
	{ N_("Close up"),		17, 0 },
	{ N_("Night Portrait"),		18, 0 },

};
GENERIC8TABLE(NIKON_SceneMode,nikon_scenemode)

/* Nikon 1 S1 specials in here */
static struct deviceproptableu8 nikon_1_j3_iso[] = {
	/* values from a J3 */
	{ N_("A6400 (160-6400)"),	0x01, 0 },
	{ N_("A3200 (160-3200)"),	0x02, 0 },
	{ N_("A800 (160-800)"),		0x03, 0 },

	/* these same same for all 1 */
	{ "100",	0x0a, 0 },
	{ "110",	0x0b, 0 },
	{ "125",	0x0c, 0 },
	{ "140",	0x0d, 0 },
	{ "160",	0x0e, 0 },
	{ "180",	0x0f, 0 },
	{ "200",	0x10, 0 },
	{ "220",	0x11, 0 },
	{ "250",	0x12, 0 },
	{ "280",	0x13, 0 },
	{ "320",	0x14, 0 },
	{ "360",	0x15, 0 },
	{ "400",	0x16, 0 },
	{ "400",	0x16, 0 },
	{ "450",	0x17, 0 },
	{ "500",	0x18, 0 },
	{ "560",	0x19, 0 },
	{ "640",	0x1a, 0 },
	{ "720",	0x1b, 0 },
	{ "800",	0x1c, 0 },
	{ "900",	0x1d, 0 },
	{ "1000",	0x1e, 0 },
	{ "1100",	0x1f, 0 },
	{ "1250",	0x20, 0 },
	{ "1400",	0x21, 0 },
	{ "1600",	0x22, 0 },
	{ "1800",	0x23, 0 },
	{ "2000",	0x24, 0 },
	{ "2200",	0x25, 0 },
	{ "2500",	0x26, 0 },
	{ "2800",	0x27, 0 },
	{ "3200",	0x28, 0 },
	{ "6400",	0x2e, 0 },
	/* more unknown values */
};
GENERIC8TABLE(Nikon_1_J3_ISO,nikon_1_j3_iso)

/* Nikon 1 S1 specials in here */
static struct deviceproptableu8 nikon_1_s1_iso[] = {
	{ "100",	0x0a, 0 },
	{ "110",	0x0b, 0 },
	{ "125",	0x0c, 0 },
	{ "140",	0x0d, 0 },
	{ "160",	0x0e, 0 },
	{ "180",	0x0f, 0 },
	{ "200",	0x10, 0 },
	{ "220",	0x11, 0 },
	{ "250",	0x12, 0 },
	{ "280",	0x13, 0 },
	{ "320",	0x14, 0 },
	{ "360",	0x15, 0 },
	{ "400",	0x16, 0 },
	{ "450",	0x17, 0 },
	{ "500",	0x18, 0 },
	{ "560",	0x19, 0 },
	{ "640",	0x1a, 0 },
	{ "720",	0x1b, 0 },
	{ "800",	0x1c, 0 },
	{ "900",	0x1d, 0 },
	{ "1000",	0x1e, 0 },
	{ "1100",	0x1f, 0 },
	{ "1250",	0x20, 0 },
	{ "1400",	0x21, 0 },
	{ "1600",	0x22, 0 },
	{ "1800",	0x23, 0 },
	{ "2000",	0x24, 0 },
	{ "2200",	0x25, 0 },
	{ "2500",	0x26, 0 },
	{ "2800",	0x27, 0 },
	{ "3200",	0x28, 0 },
	{ "6400",	0x2e, 0 },
};
GENERIC8TABLE(Nikon_1_S1_ISO,nikon_1_s1_iso)

/* Generic Nikon 1 ISO */
static struct deviceproptableu8 nikon_1_iso[] = {
	{ "ISO Auto 6400",	0x01, 0 },
	{ "ISO Auto 3200",	0x02, 0 },
	{ "ISO Auto 800",	0x03, 0 },
	{ "110",	0x0b, 0 },
	{ "125",	0x0c, 0 },
	{ "140",	0x0d, 0 },
	{ "160",	0x0e, 0 },
	{ "180",	0x0f, 0 },
	{ "200",	0x10, 0 },
	{ "220",	0x11, 0 },
	{ "250",	0x12, 0 },
	{ "280",	0x13, 0 },
	{ "320",	0x14, 0 },
	{ "360",	0x15, 0 },
	{ "400",	0x16, 0 },
	{ "450",	0x17, 0 },
	{ "500",	0x18, 0 },
	{ "560",	0x19, 0 },
	{ "640",	0x1a, 0 },
	{ "720",	0x1b, 0 },
	{ "800",	0x1c, 0 },
	{ "900",	0x1d, 0 },
	{ "1000",	0x1e, 0 },
	{ "1100",	0x1f, 0 },
	{ "1250",	0x20, 0 },
	{ "1400",	0x21, 0 },
	{ "1600",	0x22, 0 },
	{ "1800",	0x23, 0 },
	{ "2000",	0x24, 0 },
	{ "2200",	0x25, 0 },
	{ "2500",	0x26, 0 },
	{ "2800",	0x27, 0 },
	{ "3200",	0x28, 0 },
	{ "6400",	0x2e, 0 },
};
GENERIC8TABLE(Nikon_1_ISO,nikon_1_iso)

static struct deviceproptableu8 nikon_1_whitebalance[] = {
	/* values from a J3 */
	{ N_("Auto"),			0x00, 0 },
	{ N_("Tungsten"),		0x01, 0 },
	{ N_("Fluorescent"),		0x02, 0 },
	{ N_("Daylight"),		0x03, 0 },
	{ N_("Flash"),			0x04, 0 },
	{ N_("Cloudy"),			0x05, 0 },
	{ N_("Shade"),			0x06, 0 },

	/* these are not in the enum range on the j3 ... but reported? */
	{ N_("Water"),			0x0a, 0 },
	{ N_("Preset"),			0x08, 0 },
};
GENERIC8TABLE(Nikon_1_WhiteBalance,nikon_1_whitebalance)

static struct deviceproptableu8 nikon_hdrhighdynamic[] = {
	{ N_("Auto"),	0, 0 },
	{ N_("1 EV"),	1, 0 },
	{ N_("2 EV"),	2, 0 },
	{ N_("3 EV"),	3, 0 },
};
GENERIC8TABLE(Nikon_HDRHighDynamic,nikon_hdrhighdynamic)

static struct deviceproptableu8 nikon_aebracketstep[] = {
	{ N_("1/3 EV"),	0, 0 },
	{ N_("1/2 EV"),	1, 0 },
	{ N_("2/3 EV"),	2, 0 },
	{ N_("1 EV"),	3, 0 },
	{ N_("2 EV"),	4, 0 },
	{ N_("3 EV"),	5, 0 },
};
GENERIC8TABLE(Nikon_AEBracketStep,nikon_aebracketstep)

static struct deviceproptableu8 nikon_wbbracketstep[] = {
	{ N_("1 EV"),	0, 0 },
	{ N_("2 EV"),	1, 0 },
	{ N_("3 EV"),	2, 0 },
};
GENERIC8TABLE(Nikon_WBBracketStep,nikon_wbbracketstep)

static struct deviceproptableu8 nikon_adlbracketstep[] = {
	{ N_("Auto"),		0, 0 },
	{ N_("Low"),		1, 0 },
	{ N_("Normal"),		2, 0 },
	{ N_("High"),		3, 0 },
	{ N_("Extra high"),	4, 0 },
};
GENERIC8TABLE(Nikon_ADLBracketStep,nikon_adlbracketstep)

static struct deviceproptableu8 nikon_bracketpattern[] = {
	{ N_("2 images (normal and under)"),			0, 0 },
	{ N_("2 images (normal and over)"),			1, 0 },
	{ N_("3 images (normal and 2 unders)"),			2, 0 },
	{ N_("3 images (normal and 2 overs)"),			3, 0 },
	{ N_("3 images (normal, under and over)"),		4, 0 },
	{ N_("5 images (normal, 2 unders and 2 overs)"),	5, 0 },
	{ N_("7 images (normal, 3 unders and 3 overs)"),	6, 0 },
	{ N_("9 images (normal, 4 unders and 4 overs)"),	7, 0 },
	{ N_("0 image"),					8, 0 },
};
GENERIC8TABLE(Nikon_BracketPattern,nikon_bracketpattern)

static struct deviceproptableu8 nikon_adlbracketpattern[] = {
	{ N_("2 shots (Off -> User setting)"),				0, 0 },
	{ N_("3 shots (Off -> Low -> User setting)"),			1, 0 },
	{ N_("4 shots (Off -> Low -> Normal -> High)"),			2, 0 },
	{ N_("5 shots (Off -> Low -> Normal -> High -> Extra High)"),	3, 0 },
	{ N_("0 image"),						4, 0 },
};
GENERIC8TABLE(Nikon_ADLBracketPattern,nikon_adlbracketpattern)

static struct deviceproptableu8 nikon_hdrsmoothing[] = {
	{ N_("Auto"),		3, 0 },
	{ N_("Low"),		2, 0 },
	{ N_("Normal"),		1, 0 },
	{ N_("High"),		0, 0 },
	{ N_("Extra high"),	4, 0 },
};
GENERIC8TABLE(Nikon_HDRSmoothing,nikon_hdrsmoothing)

static struct deviceproptableu16 nikon_d7100_exposure_program_modes[] = {
	{ "M",			0x0001, 0 },
	{ "P",			0x0002, 0 },
	{ "A",			0x0003, 0 },
	{ "S",			0x0004, 0 },
	{ N_("Auto"),		0x8010, PTP_VENDOR_NIKON},
	{ N_("Portrait"),	0x8011, PTP_VENDOR_NIKON},
	{ N_("Landscape"),	0x8012, PTP_VENDOR_NIKON},
	{ N_("Macro"),		0x8013, PTP_VENDOR_NIKON},
	{ N_("Sports"),		0x8014, PTP_VENDOR_NIKON},
	{ N_("No Flash"),	0x8016, PTP_VENDOR_NIKON},
	{ N_("Children"),	0x8017, PTP_VENDOR_NIKON},
	{ N_("Scene"),		0x8018, PTP_VENDOR_NIKON},
	{ N_("Effects"),	0x8019, PTP_VENDOR_NIKON},
	{ N_("U1"),		0x8050, PTP_VENDOR_NIKON},
	{ N_("U2"),		0x8051, PTP_VENDOR_NIKON},
};
GENERIC16TABLE(NIKON_D7100_ExposureProgram,nikon_d7100_exposure_program_modes)

static struct deviceproptableu16 nikon_d5100_exposure_program_modes[] = {
	{ "M",			0x0001, 0 },
	{ "P",			0x0002, 0 },
	{ "A",			0x0003, 0 },
	{ "S",			0x0004, 0 },
	{ N_("Auto"),		0x8010, PTP_VENDOR_NIKON},
	{ N_("Portrait"),	0x8011, PTP_VENDOR_NIKON},
	{ N_("Landscape"),	0x8012, PTP_VENDOR_NIKON},
	{ N_("Macro"),		0x8013, PTP_VENDOR_NIKON},
	{ N_("Sports"),		0x8014, PTP_VENDOR_NIKON},
	{ N_("No Flash"),	0x8016, PTP_VENDOR_NIKON},
	{ N_("Children"),	0x8017, PTP_VENDOR_NIKON},
	{ N_("Scene"),		0x8018, PTP_VENDOR_NIKON},
	{ N_("Effects"),	0x8019, PTP_VENDOR_NIKON},
};
GENERIC16TABLE(NIKON_D5100_ExposureProgram,nikon_d5100_exposure_program_modes)

static struct deviceproptableu8 nikon_1_exposure_program_modes[] = {
	{ "P",			0x00, 0 },
	{ "S",			0x01, 0 },
	{ "A",			0x02, 0 },
	{ "M",			0x03, 0 },
	{ N_("Night Landscape"),0x04, 0 },
	{ N_("Night Portrait"),	0x05, 0 },
	{ N_("Back Light"),	0x06, 0 },
	{ N_("Panorama"),	0x07, 0 },
	{ N_("Smoothing"),	0x08, 0 },
	{ N_("Tilt-Shift"),	0x09, 0 },
	{ N_("Select Color"),	0x0a, 0 },
};
GENERIC8TABLE(NIKON_1_ExposureProgram,nikon_1_exposure_program_modes)

/* from z6 sdk */
static struct deviceproptableu8 nikon_usermode[] = {
	{ "P",			19, 0 },
	{ "S",			20, 0 },
	{ "A",			21, 0 },
	{ "M",			22, 0 },
	{ N_("Auto"),		23, 0 },
};
GENERIC8TABLE(NIKON_UserMode,nikon_usermode)

static struct deviceproptableu16 capture_mode[] = {
	{ N_("Single Shot"),		0x0001, 0 },
	{ N_("Burst"),			0x0002, 0 },
	{ N_("Timelapse"),		0x0003, 0 },
	{ N_("Continuous Low Speed"),	0x8010, PTP_VENDOR_NIKON},
	{ N_("Timer"),			0x8011, PTP_VENDOR_NIKON},
	{ N_("Mirror Up"),		0x8012, PTP_VENDOR_NIKON},
	{ N_("Remote"),			0x8013, PTP_VENDOR_NIKON},
	{ N_("Quick Response Remote"),	0x8014, PTP_VENDOR_NIKON}, /* others nikons */
	{ N_("Delayed Remote"),		0x8015, PTP_VENDOR_NIKON}, /* d90 */
	{ N_("Quiet Release"),		0x8016, PTP_VENDOR_NIKON}, /* d5000 */
	{ N_("Continuous Quiet Release"),	0x8018, PTP_VENDOR_NIKON}, /* d850 */

	{ N_("Continuous Low Speed"),	0x8012, PTP_VENDOR_SONY},
	{ N_("Selftimer 2s"),		0x8005, PTP_VENDOR_SONY},
	{ N_("Selftimer 5s"),		0x8003, PTP_VENDOR_SONY},
	{ N_("Selftimer 10s"),		0x8004, PTP_VENDOR_SONY},
	{ N_("Selftimer 10s 3 Pictures"),0x8008, PTP_VENDOR_SONY},
	{ N_("Selftimer 10s 5 Pictures"),0x8009, PTP_VENDOR_SONY},
	{ N_("Selftimer 5s 3 Pictures"),0x800c, PTP_VENDOR_SONY},
	{ N_("Selftimer 5s 5 Pictures"),0x800d, PTP_VENDOR_SONY},
	{ N_("Selftimer 2s 3 Pictures"),0x800e, PTP_VENDOR_SONY},
	{ N_("Selftimer 2s 5 Pictures"),0x800f, PTP_VENDOR_SONY},
	{ N_("Continuous Hi+ Speed"),	0x8010, PTP_VENDOR_SONY}, /* A7III */
	{ N_("Continuous Lo Speed"),	0x8012, PTP_VENDOR_SONY},
	{ N_("Continuous Shooting"),	0x8013, PTP_VENDOR_SONY},
	{ N_("Continuous Speed Priority"),	0x8014, PTP_VENDOR_SONY},
	{ N_("Continuous Med Speed"),		0x8015, PTP_VENDOR_SONY}, /* A7III */

	{ N_("Bracketing C 0.3 Steps 3 Pictures"),	0x8337, PTP_VENDOR_SONY},
	{ N_("Bracketing C 0.3 Steps 5 Pictures"),	0x8537, PTP_VENDOR_SONY},
	{ N_("Bracketing C 0.3 Steps 9 Pictures"),	0x8937, PTP_VENDOR_SONY},

	{ N_("Bracketing C 0.5 Steps 3 Pictures"),	0x8357, PTP_VENDOR_SONY},
	{ N_("Bracketing C 0.5 Steps 5 Pictures"),	0x8557, PTP_VENDOR_SONY},
	{ N_("Bracketing C 0.5 Steps 9 Pictures"),	0x8957, PTP_VENDOR_SONY},

	{ N_("Bracketing C 0.7 Steps 3 Pictures"),	0x8377, PTP_VENDOR_SONY},
	{ N_("Bracketing C 0.7 Steps 5 Pictures"),	0x8577, PTP_VENDOR_SONY},
	{ N_("Bracketing C 0.7 Steps 9 Pictures"),	0x8977, PTP_VENDOR_SONY},

	{ N_("Bracketing C 1.0 Steps 3 Pictures"),	0x8311, PTP_VENDOR_SONY},
	{ N_("Bracketing C 1.0 Steps 5 Pictures"),	0x8511, PTP_VENDOR_SONY},
	{ N_("Bracketing C 1.0 Steps 9 Pictures"),	0x8911, PTP_VENDOR_SONY},

	{ N_("Bracketing C 2.0 Steps 3 Pictures"),	0x8321, PTP_VENDOR_SONY},
	{ N_("Bracketing C 2.0 Steps 5 Pictures"),	0x8521, PTP_VENDOR_SONY},

	{ N_("Bracketing C 3.0 Steps 3 Pictures"),	0x8331, PTP_VENDOR_SONY},
	{ N_("Bracketing C 3.0 Steps 5 Pictures"),	0x8531, PTP_VENDOR_SONY},

	{ N_("Bracketing S 0.3 Steps 3 Pictures"),	0x8336, PTP_VENDOR_SONY},
	{ N_("Bracketing S 0.3 Steps 5 Pictures"),	0x8536, PTP_VENDOR_SONY},
	{ N_("Bracketing S 0.3 Steps 9 Pictures"),	0x8936, PTP_VENDOR_SONY},

	{ N_("Bracketing S 0.5 Steps 3 Pictures"),	0x8356, PTP_VENDOR_SONY},
	{ N_("Bracketing S 0.5 Steps 5 Pictures"),	0x8556, PTP_VENDOR_SONY},
	{ N_("Bracketing S 0.5 Steps 9 Pictures"),	0x8956, PTP_VENDOR_SONY},

	{ N_("Bracketing S 0.7 Steps 3 Pictures"),	0x8376, PTP_VENDOR_SONY},
	{ N_("Bracketing S 0.7 Steps 5 Pictures"),	0x8576, PTP_VENDOR_SONY},
	{ N_("Bracketing S 0.7 Steps 9 Pictures"),	0x8976, PTP_VENDOR_SONY},

	{ N_("Bracketing S 1.0 Steps 3 Pictures"),	0x8310, PTP_VENDOR_SONY},
	{ N_("Bracketing S 1.0 Steps 5 Pictures"),	0x8510, PTP_VENDOR_SONY},
	{ N_("Bracketing S 1.0 Steps 9 Pictures"),	0x8910, PTP_VENDOR_SONY},

	{ N_("Bracketing S 2.0 Steps 3 Pictures"),	0x8320, PTP_VENDOR_SONY},
	{ N_("Bracketing S 2.0 Steps 5 Pictures"),	0x8520, PTP_VENDOR_SONY},
	{ N_("Bracketing S 3.0 Steps 3 Pictures"),	0x8330, PTP_VENDOR_SONY},
	{ N_("Bracketing S 3.0 Steps 5 Pictures"),	0x8530, PTP_VENDOR_SONY},
	{ N_("Bracketing WB Lo"),	0x8018, PTP_VENDOR_SONY},
	{ N_("Bracketing DRO Lo"),	0x8019, PTP_VENDOR_SONY},
	{ N_("Bracketing WB Hi"),	0x8028, PTP_VENDOR_SONY},
	{ N_("Bracketing DRO Hi"),	0x8029, PTP_VENDOR_SONY},
/*
	{ N_("Continuous"),		0x8001, PTP_VENDOR_CASIO},
	{ N_("Prerecord"),		0x8002, PTP_VENDOR_CASIO},
*/
};
GENERIC16TABLE(CaptureMode,capture_mode)

static struct deviceproptableu16 focus_metering[] = {
	{ N_("Centre-spot"),	0x0001, 0 },
	{ N_("Multi-spot"),	0x0002, 0 },
	{ N_("Single Area"),	0x8010, PTP_VENDOR_NIKON},
	{ N_("Closest Subject"),0x8011, PTP_VENDOR_NIKON},
	{ N_("Group Dynamic"),  0x8012, PTP_VENDOR_NIKON},
	{ N_("Single-area AF"),	0x8001, PTP_VENDOR_FUJI},
	{ N_("Dynamic-area AF"),0x8002, PTP_VENDOR_FUJI},
	{ N_("Group-dynamic AF"),0x8003, PTP_VENDOR_FUJI},
	{ N_("Dynamic-area AF with closest subject priority"),0x8004, PTP_VENDOR_FUJI},
};
GENERIC16TABLE(FocusMetering,focus_metering)

static struct deviceproptableu16 nikon_d7100_focus_metering[] = {
	{ N_("Auto"),0x8011, PTP_VENDOR_NIKON},
	{ N_("Single Area"),	0x8010, PTP_VENDOR_NIKON},
	{ N_("Dynamic Area (9)"),	0x0002, 0 },
	{ N_("Dynamic Area (21)"),  0x8013, PTP_VENDOR_NIKON},
	{ N_("Dynamic Area (51)"),  0x8014, PTP_VENDOR_NIKON},
	{ N_("3D Tracking"),  0x8012, PTP_VENDOR_NIKON},
};
GENERIC16TABLE(Nikon_D7100_FocusMetering,nikon_d7100_focus_metering)

static struct deviceproptableu16 nikon_d850_focus_metering[] = {
	{ N_("Dynamic-area AF (25 points)"),0x0002, 	PTP_VENDOR_NIKON},
	{ N_("Single-point AF"),			0x8010, PTP_VENDOR_NIKON},
	{ N_("Auto-area AF"),				0x8011, PTP_VENDOR_NIKON},
	{ N_("3D-tracking"),				0x8012, PTP_VENDOR_NIKON},
	{ N_("Dynamic-area AF (72 points)"),		0x8013, PTP_VENDOR_NIKON},
	{ N_("Dynamic-area AF (153 points)"),		0x8014, PTP_VENDOR_NIKON},
	{ N_("Group-area AF"),				0x8015, PTP_VENDOR_NIKON},
	{ N_("Dynamic-area AF (9 points)"),		0x8016, PTP_VENDOR_NIKON},

	{ N_("Pinpoint AF"),		0x8017, PTP_VENDOR_NIKON}, /* on Z */
	{ N_("Wide-area AF (S)"),	0x8018, PTP_VENDOR_NIKON}, /* on Z */
	{ N_("Wide-area AF (L)"),	0x8019, PTP_VENDOR_NIKON}, /* on Z */
	{ N_("Wide-area AF (C1)"),	0x801e, PTP_VENDOR_NIKON}, /* on Z */
	{ N_("Wide-area AF (C2)"),	0x801f, PTP_VENDOR_NIKON}, /* on Z */
};
GENERIC16TABLE(Nikon_D850_FocusMetering,nikon_d850_focus_metering)

static struct deviceproptableu8 nikon_colormodel[] = {
	{ N_("sRGB (portrait)"),0x00, 0 },
	{ N_("AdobeRGB"),	0x01, 0 },
	{ N_("sRGB (nature)"),	0x02, 0 },
};
GENERIC8TABLE(Nikon_ColorModel,nikon_colormodel)

static struct deviceproptableu8 nikon_colorspace[] = {
	{ N_("sRGB"),		0x00, 0 },
	{ N_("AdobeRGB"),	0x01, 0 },
};
GENERIC8TABLE(Nikon_ColorSpace,nikon_colorspace)

static struct deviceproptableu16 canon_eos_colorspace[] = {
	{ N_("sRGB"), 		0x01, 0 },
	{ N_("AdobeRGB"),	0x02, 0 },
};
GENERIC16TABLE(Canon_EOS_ColorSpace,canon_eos_colorspace)

static struct deviceproptableu8 nikon_evstep[] = {
	{ "1/3",	0, 0 },
	{ "1/2",	1, 0 },
};
GENERIC8TABLE(Nikon_EVStep,nikon_evstep)

static struct deviceproptableu8 nikon_orientation[] = {
	{ "0'",		0, 0 },
	{ "270'",	1, 0 },
	{ "90'",	2, 0 },
	{ "180'",	3, 0 },
};
GENERIC8TABLE(Nikon_CameraOrientation,nikon_orientation)

static struct deviceproptableu16 canon_orientation[] = {
	{ "0'",		0, 0 },
	{ "90'",	1, 0 },
	{ "180'",	2, 0 },
	{ "270'",	3, 0 },
};

static int
_get_Canon_CameraOrientation(CONFIG_GET_ARGS) {
	char	orient[50]; /* needs also to fit the translated string */
	unsigned int	i;

	if (dpd->DataType != PTP_DTC_UINT16)
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (i=0;i<ARRAYSIZE(canon_orientation);i++) {
		if (canon_orientation[i].value != dpd->CurrentValue.u16)
			continue;
		gp_widget_set_value (*widget, canon_orientation[i].label);
		return GP_OK;
	}
	sprintf (orient, _("Unknown value 0x%04x"), dpd->CurrentValue.u16);
	gp_widget_set_value (*widget, orient);
	return GP_OK;
}

static int
_get_Nikon_AngleLevel(CONFIG_GET_ARGS) {
	char	orient[20];

	if (dpd->DataType != PTP_DTC_INT32)
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	sprintf (orient, "%.f'", dpd->CurrentValue.i32/65536.0);
	gp_widget_set_value (*widget, orient);
	return GP_OK;
}


static struct deviceproptableu8 nikon_afsensor[] = {
	{ N_("Centre"),	0x00, 0 },
	{ N_("Top"),	0x01, 0 },
	{ N_("Bottom"),	0x02, 0 },
	{ N_("Left"),	0x03, 0 },
	{ N_("Right"),	0x04, 0 },
};
GENERIC8TABLE(Nikon_AutofocusArea,nikon_afsensor)

static struct deviceproptableu16 sony_focusarea[] = {
		{ N_("Wide"), 0x01, 0 },
		{ N_("Zone"),	0x02, 0 },
		{ N_("Center"),	0x03, 0 },
		{ N_("Flexible Spot: S"),	0x101, 0 },
		{ N_("Flexible Spot: M"),	0x102, 0 },
		{ N_("Flexible Spot: L"),	0x103, 0 },
		{ N_("Expand Flexible Spot"),	0x104, 0 },
		{ N_("Lock-on AF: Wide"),	0x201, 0 },
		{ N_("Lock-on AF: Zone"),	0x202, 0 },
		{ N_("Lock-on AF: Center"),	0x203, 0 },
		{ N_("Lock-on AF: Flexible Spot: S"),	0x204, 0 },
		{ N_("Lock-on AF: Flexible Spot: M"),	0x205, 0 },
		{ N_("Lock-on AF: Flexible Spot: L"),	0x206, 0 },
		{ N_("Lock-on AF: Expand Flexible Spot"),	0x207, 0 },
};
GENERIC16TABLE(Sony_FocusArea,sony_focusarea)

static struct deviceproptableu16 exposure_metering[] = {
	{ N_("Average"),	0x0001, 0 },
	{ N_("Center Weighted"),0x0002, 0 },
	{ N_("Multi Spot"),	0x0003, 0 },
	{ N_("Center Spot"),	0x0004, 0 },
	{ N_("Spot"),		0x8001, PTP_VENDOR_FUJI },
	{ N_("ESP"),		0x8001, PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("Spot+Highlights"),0x8011, PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("Spot+Shadows"),	0x8012, PTP_VENDOR_GP_OLYMPUS_OMD },
	/* next ones taken from A7III */
	{ N_("Multi"),			0x8001, PTP_VENDOR_SONY },
	{ N_("Center"),			0x8002, PTP_VENDOR_SONY },
	{ N_("Entire Screen Avg."),	0x8003, PTP_VENDOR_SONY },
	{ N_("Spot Standard"),		0x8004, PTP_VENDOR_SONY },
	{ N_("Spot Large"),		0x8005, PTP_VENDOR_SONY },
	{ N_("Highlight"),		0x8006, PTP_VENDOR_SONY },
};
GENERIC16TABLE(ExposureMetering,exposure_metering)

static struct deviceproptableu16 flash_mode[] = {
	{ N_("Automatic Flash"),		0x0001, 0 },
	{ N_("Flash off"),			0x0002, 0 },
	{ N_("Fill flash"),			0x0003, 0 },
	{ N_("Red-eye automatic"),		0x0004, 0 },
	{ N_("Red-eye fill"),			0x0005, 0 },
	{ N_("External sync"),			0x0006, 0 },
	{ N_("Auto"),				0x8010, PTP_VENDOR_NIKON},
	{ N_("Auto Slow Sync"),			0x8011, PTP_VENDOR_NIKON},
	{ N_("Rear Curtain Sync + Slow Sync"),	0x8012, PTP_VENDOR_NIKON},
	{ N_("Red-eye Reduction + Slow Sync"),	0x8013, PTP_VENDOR_NIKON},
	{ N_("Front-curtain sync"),			0x8001, PTP_VENDOR_FUJI},
	{ N_("Red-eye reduction"),			0x8002, PTP_VENDOR_FUJI},
	{ N_("Red-eye reduction with slow sync"),	0x8003, PTP_VENDOR_FUJI},
	{ N_("Slow sync"),				0x8004, PTP_VENDOR_FUJI},
	{ N_("Rear-curtain with slow sync"),		0x8005, PTP_VENDOR_FUJI},
	{ N_("Rear-curtain sync"),			0x8006, PTP_VENDOR_FUJI},
	{ N_("Slow Sync"),				0x8001, PTP_VENDOR_SONY},
	{ N_("Rear Curtain Sync"),			0x8003, PTP_VENDOR_SONY},
	{ N_("Wireless Sync"),				0x8004, PTP_VENDOR_SONY},
	{ N_("HSS auto"),				0x8021, PTP_VENDOR_SONY},
	{ N_("HSS fill"),				0x8022, PTP_VENDOR_SONY},
	{ N_("HSS WL"),					0x8024, PTP_VENDOR_SONY},
	{ N_("Slow Slow Sync Red Eye On"),		0x8031, PTP_VENDOR_SONY},
	{ N_("Slow Sync Red Eye Off"),			0x8032, PTP_VENDOR_SONY},
	{ N_("Slow Sync Wireless"),			0x8041, PTP_VENDOR_SONY},
	{ N_("Rear Sync Wireless"),			0x8042, PTP_VENDOR_SONY},
};
GENERIC16TABLE(FlashMode,flash_mode)

static struct deviceproptableu16 effect_modes[] = {
	{ N_("Standard"),	0x0001, 0 },
	{ N_("Black & White"),	0x0002, 0 },
	{ N_("Sepia"),		0x0003, 0 },
};
GENERIC16TABLE(EffectMode,effect_modes)

static struct deviceproptableu8 nikon_effect_modes[] = {
	{ N_("Night Vision"),		0x00, 0 },
	{ N_("Color sketch"),		0x01, 0 },
	{ N_("Miniature effect"),	0x02, 0 },
	{ N_("Selective color"),	0x03, 0 },
	{ N_("Silhouette"),		0x04, 0 },
	{ N_("High key"),		0x05, 0 },
	{ N_("Low key"),		0x06, 0 },
};
GENERIC8TABLE(NIKON_EffectMode,nikon_effect_modes)


static int
_get_FocalLength(CONFIG_GET_ARGS) {
	float value_float , start=0.0, end=0.0, step=0.0;
	int i;

	if (!(dpd->FormFlag & (PTP_DPFF_Range|PTP_DPFF_Enumeration)))
		return (GP_ERROR);
	if (dpd->DataType != PTP_DTC_UINT32)
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		/* Find the range we need. */
		start = 10000.0;
		end = 0.0;
		for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) {
			float cur = dpd->FORM.Enum.SupportedValue[i].u32 / 100.0;

			if (cur < start) start = cur;
			if (cur > end)   end = cur;
		}
		step = 1.0;
	}
	if (dpd->FormFlag & PTP_DPFF_Range) {
		start = dpd->FORM.Range.MinValue.u32/100.0;
		end = dpd->FORM.Range.MaxValue.u32/100.0;
		step = dpd->FORM.Range.StepSize.u32/100.0;
	}
	gp_widget_set_range (*widget, start, end, step);
	value_float = dpd->CurrentValue.u32/100.0;
	gp_widget_set_value (*widget, &value_float);
	return (GP_OK);
}

static int
_put_FocalLength(CONFIG_PUT_ARGS) {
	unsigned int i;
	float value_float;
	uint32_t curdiff, newval;

	CR (gp_widget_get_value (widget, &value_float));
	propval->u32 = 100*value_float;
	if (dpd->FormFlag & PTP_DPFF_Range)
		return GP_OK;
	/* If FocalLength is enumerated, we need to hit the
	 * values exactly, otherwise nothing will happen.
	 * (problem encountered on my Nikon P2)
	 */
	curdiff = 10000;
	newval = propval->u32;
	for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) {
		uint32_t diff = abs((int)(dpd->FORM.Enum.SupportedValue[i].u32  - propval->u32));

		if (diff < curdiff) {
			newval = dpd->FORM.Enum.SupportedValue[i].u32;
			curdiff = diff;
		}
	}
	propval->u32 = newval;
	return GP_OK;
}

static int
_get_Sony_FocalPosition(CONFIG_GET_ARGS) {
	float float_value;

	// Sony focus distance adjust between 0 and 100
	// Camera must be set to manual focus (and if there is a MF/AF toggle on the lens - it may need be set to 'AF')
	// 0   - focus near as possible
	// 100 - focus at infinity
	// Adjust via /actions/manualfocus

	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_range (*widget, 0, 100, 1);
	float_value = dpd->CurrentValue.u8;
	gp_widget_set_value (*widget, &float_value);

	return GP_OK;
}

static int
_get_Sony_FocalDistanceMeters(CONFIG_GET_ARGS)
{
	char text[32];
	text[0] = 0;
	uint32_t value = dpd->CurrentValue.u32;
	// 'value' is in millimeters but only accurate to .1m
	uint32_t valueWhole = value / 1000;
	uint32_t valueDecimal = (value % 1000) / 100; // single decimal
	if (value == 0xffffffff) {
		snprintf(text, sizeof(text), "Infinity");
	} else {
		if (valueDecimal) {
			snprintf(text, sizeof(text), "%u.%um", valueWhole, valueDecimal);
		} else {
			snprintf(text, sizeof(text), "%um", valueWhole);
		}
	}

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget, text);

	return GP_OK;
}

static int
_get_VideoFormat(CONFIG_GET_ARGS) {
	int i, valset = 0;
	char buf[200];

	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return GP_ERROR;

	if (dpd->DataType != PTP_DTC_UINT32)
		return GP_ERROR;

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	/* We use FOURCC values, which should be 4 characters always */

	for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) {
		sprintf (buf, "%c%c%c%c",
			(dpd->FORM.Enum.SupportedValue[i].u32     )  & 0xff,
			(dpd->FORM.Enum.SupportedValue[i].u32 >> 8)  & 0xff,
			(dpd->FORM.Enum.SupportedValue[i].u32 >> 16) & 0xff,
			(dpd->FORM.Enum.SupportedValue[i].u32 >> 24) & 0xff
		);
		gp_widget_add_choice (*widget,buf);
		if (dpd->CurrentValue.u32 == dpd->FORM.Enum.SupportedValue[i].u32) {
			gp_widget_set_value (*widget, buf);
			valset = 1;
		}
	}
	if (!valset) {
		sprintf (buf, "%c%c%c%c",
			(dpd->CurrentValue.u32     )  & 0xff,
			(dpd->CurrentValue.u32 >> 8)  & 0xff,
			(dpd->CurrentValue.u32 >> 16) & 0xff,
			(dpd->CurrentValue.u32 >> 24) & 0xff
		);
		sprintf (buf, _("%d mm"), dpd->CurrentValue.u16);
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
}

static int
_put_VideoFormat(CONFIG_PUT_ARGS) {
	const unsigned char *value_str;

	CR (gp_widget_get_value (widget, &value_str));
	if (strlen((char*)value_str) < 4)
		return GP_ERROR_BAD_PARAMETERS;
	/* we could check if we have it in the ENUM */
	propval->u32 = value_str[0] | (value_str[1] << 8) | (value_str[2] << 16) | (value_str[3] << 24);
	return GP_OK;
}

static int
_get_FocusDistance(CONFIG_GET_ARGS) {
	if (!(dpd->FormFlag & (PTP_DPFF_Range|PTP_DPFF_Enumeration)))
		return (GP_ERROR);

	if (dpd->DataType != PTP_DTC_UINT16)
		return (GP_ERROR);

	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		int i, valset = 0;
		char buf[200];

		gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
		gp_widget_set_name (*widget, menu->name);

		for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) {

			if (dpd->FORM.Enum.SupportedValue[i].u16 == 0xFFFF)
				strcpy (buf, _("infinite"));
			else
				sprintf (buf, _("%d mm"), dpd->FORM.Enum.SupportedValue[i].u16);
			gp_widget_add_choice (*widget,buf);
			if (dpd->CurrentValue.u16 == dpd->FORM.Enum.SupportedValue[i].u16) {
				gp_widget_set_value (*widget, buf);
				valset = 1;
			}
		}
		if (!valset) {
			sprintf (buf, _("%d mm"), dpd->CurrentValue.u16);
			gp_widget_set_value (*widget, buf);
		}
	}
	if (dpd->FormFlag & PTP_DPFF_Range) {
		float value_float , start=0.0, end=0.0, step=0.0;

		gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
		gp_widget_set_name (*widget, menu->name);

		start = dpd->FORM.Range.MinValue.u16/100.0;
		end = dpd->FORM.Range.MaxValue.u16/100.0;
		step = dpd->FORM.Range.StepSize.u16/100.0;
		gp_widget_set_range (*widget, start, end, step);
		value_float = dpd->CurrentValue.u16/100.0;
		gp_widget_set_value (*widget, &value_float);
	}
	return GP_OK;
}

static int
_put_FocusDistance(CONFIG_PUT_ARGS) {
	int val;
	const char *value_str;

	if (dpd->FormFlag & PTP_DPFF_Range) {
		float value_float;

		CR (gp_widget_get_value (widget, &value_float));
		propval->u16 = value_float;
		return GP_OK;
	}
	/* else ENUMeration */
	CR (gp_widget_get_value (widget, &value_str));
	if (!strcmp (value_str, _("infinite"))) {
		propval->u16 = 0xFFFF;
		return GP_OK;
	}
	C_PARAMS (sscanf(value_str, _("%d mm"), &val));
	propval->u16 = val;
	return GP_OK;
}

static int
_get_Nikon_ShutterSpeed(CONFIG_GET_ARGS) {
	int i, valset = 0;
	char buf[200];
	int x,y;

	if (dpd->DataType != PTP_DTC_UINT32)
		return (GP_ERROR);
	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return (GP_ERROR);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) {
		if (dpd->FORM.Enum.SupportedValue[i].u32 == 0xffffffff) {
			sprintf(buf,_("Bulb"));
			goto choicefound;
		}
		if (dpd->FORM.Enum.SupportedValue[i].u32 == 0xfffffffe) {
			sprintf(buf,_("x 200"));
			goto choicefound;
		}
		if (dpd->FORM.Enum.SupportedValue[i].u32 == 0xfffffffd) {
			sprintf(buf,_("Time"));
			goto choicefound;
		}
		x = dpd->FORM.Enum.SupportedValue[i].u32>>16;
		y = dpd->FORM.Enum.SupportedValue[i].u32&0xffff;
		if (y == 1) { /* x/1 */
			sprintf (buf, "%d", x);
		} else {
			sprintf (buf, "%d/%d",x,y);
		}
choicefound:
		gp_widget_add_choice (*widget,buf);
		if (dpd->CurrentValue.u32 == dpd->FORM.Enum.SupportedValue[i].u32) {
			gp_widget_set_value (*widget, buf);
			valset = 1;
		}
	}
	if (!valset) {
		x = dpd->CurrentValue.u32>>16;
		y = dpd->CurrentValue.u32&0xffff;
		if (y == 1) {
			sprintf (buf, "%d",x);
		} else {
			sprintf (buf, "%d/%d",x,y);
		}
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
}

static int
_put_Nikon_ShutterSpeed(CONFIG_PUT_ARGS) {
	int x,y;
	const char *value_str;

	gp_widget_get_value (widget, &value_str);

	if (!strcmp(value_str,_("Bulb"))) {
		propval->u32 = 0xffffffff;
		return GP_OK;
	}
	if (!strcmp(value_str,_("x 200"))) {
		propval->u32 = 0xfffffffe;
		return GP_OK;
	}
	if (!strcmp(value_str,_("Time"))) {
		propval->u32 = 0xfffffffd;
		return GP_OK;
	}

	if (strchr(value_str, '/')) {
		if (2 != sscanf (value_str, "%d/%d", &x, &y))
			return GP_ERROR;
	} else {
		if (!sscanf (value_str, "%d", &x))
			return GP_ERROR;
		y = 1;
	}
	propval->u32 = (x<<16) | y;
	return GP_OK;
}

static int
_get_Olympus_ShutterSpeed(CONFIG_GET_ARGS) {
	int i, valset = 0;
	char buf[200];
	int x,y;

	if (dpd->DataType != PTP_DTC_UINT32)
		return (GP_ERROR);
	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return (GP_ERROR);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) {
		if (dpd->FORM.Enum.SupportedValue[i].u32 == 0xfffffffc) {
			sprintf(buf,_("Bulb"));
			goto choicefound;
		}
		if (dpd->FORM.Enum.SupportedValue[i].u32 == 0xfffffffa) {
		 	sprintf(buf,_("Composite"));
		 	goto choicefound;
		 }
		if (dpd->FORM.Enum.SupportedValue[i].u32 == 0xfffffffb) {
			sprintf(buf,_("Time"));
			goto choicefound;
		}

		x = dpd->FORM.Enum.SupportedValue[i].u32>>16;
		y = dpd->FORM.Enum.SupportedValue[i].u32&0xffff;

		if (((y % 10) == 0) && ((x % 10) == 0)) {
			y /= 10;
			x /= 10;
		}
		if (y == 1) { /* x/1 */
			sprintf (buf, "%d", x);
		} else {
			sprintf (buf, "%d/%d",x,y);
		}

choicefound:

		gp_widget_add_choice (*widget,buf);
		if (dpd->CurrentValue.u32 == dpd->FORM.Enum.SupportedValue[i].u32) {
			gp_widget_set_value (*widget, buf);
			valset = 1;
		}
	}
	if (!valset) {
		x = dpd->CurrentValue.u32>>16;
		y = dpd->CurrentValue.u32&0xffff;
		if (y == 1) {
			sprintf (buf, "%d",x);
		} else {
			sprintf (buf, "%d/%d",x,y);
		}
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
}

static int
_put_Olympus_ShutterSpeed(CONFIG_PUT_ARGS) {
	int x,y;
	const char *value_str;

	gp_widget_get_value (widget, &value_str);

	if (!strcmp(value_str,_("Bulb"))) {
		propval->u32 = 0xfffffffc;
		return GP_OK;
	}
	if (!strcmp(value_str,_("Composite"))) {
	 	propval->u32 = 0xfffffffa;
	 	return GP_OK;
	 }
	if (!strcmp(value_str,_("Time"))) {
		propval->u32 = 0xfffffffb;
		return GP_OK;
	}

	if (strchr(value_str, '/')) {
		if (2 != sscanf (value_str, "%d/%d", &x, &y))
			return GP_ERROR;
	} else {
		if (!sscanf (value_str, "%d", &x))
			return GP_ERROR;
		y = 10;
		x *=10;
	}

	propval->u32 = (x<<16) | y;
	return GP_OK;
}

static int
_get_Ricoh_ShutterSpeed(CONFIG_GET_ARGS) {
	int i, valset = 0;
	char buf[200];

	if (dpd->DataType != PTP_DTC_UINT64)
		return GP_ERROR;
	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return GP_ERROR;

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) {
		if (pentax_format_shutter_speed (dpd->FORM.Enum.SupportedValue[i].u64,
					buf, sizeof (buf)))
			return GP_ERROR;
		gp_widget_add_choice (*widget,buf);
		if (dpd->CurrentValue.u64 == dpd->FORM.Enum.SupportedValue[i].u64) {
			gp_widget_set_value (*widget, buf);
			valset = 1;
		}
	}
	if (!valset) {
		if (pentax_format_shutter_speed (dpd->CurrentValue.u64,
					buf, sizeof (buf)))
			return GP_ERROR;
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
}

static int
_put_Ricoh_ShutterSpeed(CONFIG_PUT_ARGS) {
	int x,y;
	uint32_t duration_seconds, legacy_denominator;
	const char *value_str;

	gp_widget_get_value (widget, &value_str);

	if (!strcmp(value_str,_("Auto"))) {
		propval->u64 = 0;
		return GP_OK;
	}

	if (strchr(value_str, '/')) {
		if (2 != sscanf (value_str, "%d/%d", &y, &x))
			return GP_ERROR;
		propval->u64 = ((uint64_t)x<<32) | y;
		return GP_OK;
	}
	if (pentax_parse_shutter_duration (value_str, &duration_seconds) == 0) {
		/* Whole-second timer value ("02:00" for a 2-minute Bulb): the wire
		 * layout is numerator in the low 32 bits, denominator in the high
		 * 32 bits, so seconds map to (1 << 32) | seconds. */
		propval->u64 = ((uint64_t)1<<32) | duration_seconds;
		return GP_OK;
	}
	if (pentax_parse_legacy_shutter_denominator (value_str,
			&legacy_denominator) != 0)
		return GP_ERROR;
	propval->u64 = ((uint64_t)legacy_denominator<<32) | 1;
	return GP_OK;
}

struct sigma_aperture {
	uint8_t		numval;
	const char*	val;
} sigma_apertures[] = {
	{8,	"1.0"},
	{11,	"1.1"},
	{13,	"1.2"},
	{16,	"1.4"},
	{19,	"1.6"},
	{21,	"1.8"},
	{24,	"2.0"},
	{27,	"2.2"},
	{29,	"2.5"},
	{32,	"2.8"},
	{35,	"3.2"},
	{40,	"4.0"},
	{43,	"4.5"},
	{45,	"5.0"},
	{48,	"5.6"},
	{51,	"6.3"},
	{53,	"7.1"},
	{56,	"8.0"},
	{59,	"9.0"},
	{61,	"10"},
	{64,	"11"},
	{67,	"13"},
	{69,	"14"},
	{72,	"16"},
	{75,	"18"},
	{77,	"20"},
	{80,	"22"},
	{83,	"25"},
	{85,	"29"},
	{88,	"32"},
	{91,	"36"},
	{93,	"40"},
	{96,	"45"},
	{99,	"51"},
	{101,	"57"},
	{104,	"64"},
	{107,	"72"},
	{109,	"81"},
	{112,	"91"},
};

static int
_get_SigmaFP_Aperture(CONFIG_GET_ARGS) {
	char		buf[200];
	unsigned char	*xdata = NULL;
	unsigned int	xsize = 0;
	unsigned int	i, valset = 0;
	unsigned int	aperture;
	PTPParams	*params = &(camera->pl->params);

	/* shutterspeed is in datagroup1, bit 1 presence, offset 4 */
	C_PTP (ptp_sigma_fp_getdatagroup1 (params, &xdata, &xsize));

	/* byte 0: 	count of bytes
	 * byte 1,2: 	bitmask of presence
	 * byte 3... 	start
	 * byte[last]	checksum
	 */

	if ((xsize < 2) || (!(xdata[1] & (1<<1)))) {
		free (xdata);
		return GP_ERROR;
	}
	aperture = xdata[4];
	free (xdata);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i=0;i<ARRAYSIZE(sigma_apertures);i++) {
		gp_widget_add_choice (*widget, _(sigma_apertures[i].val));
		if (aperture == sigma_apertures[i].numval) {
			gp_widget_set_value (*widget, _(sigma_apertures[i].val));
			valset = 1;
		}
	}
	if (!valset) {
		sprintf(buf,"unknown value 0x%x", aperture);
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
}

static int
_put_SigmaFP_Aperture(CONFIG_PUT_ARGS) {
	const char	*value_str;
	unsigned char	datagrp1[22];
	unsigned int	aperture = 0;
	unsigned int	i, chksum = 0, valfound = 0;
	PTPParams	*params = &(camera->pl->params);

	gp_widget_get_value (widget, &value_str);
	memset(datagrp1,0,sizeof(datagrp1));

	for (i=0;i<ARRAYSIZE(sigma_apertures);i++) {
		if (!strcmp(value_str,_(sigma_apertures[i].val))) {
			aperture = sigma_apertures[i].numval;
			valfound = 1;
			break;
		}
	}
	if (!valfound && !sscanf (value_str, "unknown value 0x%x", &aperture)) {
		return GP_ERROR;
	}
	datagrp1[0] = 0x13;
	datagrp1[1] = (1<<1);
	datagrp1[2] = 0;
	datagrp1[3] = 0;
	datagrp1[4] = aperture;
	chksum = 0;
	for (i=0;i<21;i++)
		chksum+=datagrp1[i];
	datagrp1[21] = chksum & 0xff;
	C_PTP (ptp_sigma_fp_setdatagroup1 (params, datagrp1, 22));
	return GP_OK;
}

struct sigma_shutterspeed {
	uint8_t		numval;
	const char*	val;
} sigma_shutterspeeds[] = {
	{8,	N_("bulb")	},
	{16,	"30"		},
	{19,	"25"		},
	{21,	"20"		},
	{24,	"15"		},
	{27,	"13"		},
	{29,	"10"		},
	{32,	"8"		},
	{35,	"6"		},
	{37,	"5"		},
	{40,	"4"		},
	{43,	"3.2"		},
	{44,	"3"		},	/* 1/2 */
	{45,	"2.5"		},
	{48,	"2"		},
	{51,	"1.6"		},
	{53,	"1.3"		},
	{56,	"1"		},
	{59,	"0.8"		},
	{61,	"0.6"		},
	{64,	"0.5"		},
	{67,	"0.4"		},
	{69,	"0.3"		},
	{72,	"1/4"		},
	{75,	"1/5"		},
	{77,	"1/6"		},
	{80,	"1/8"		},
	{83,	"1/10"		},
	{85,	"1/13"		},
	{88,	"1/15"		},
	{91,	"1/20"		},
	{93,	"1/25"		},
	{96,	"1/30"		},
	{99,	"1/40"		},
	{101,	"1/50"		},
	{104,	"1/60"		},
	{107,	"1/80"		},
	{109,	"1/100"		},
	{112,	"1/125"		},
	{115,	"1/160"		},
	{117,	"1/200"		},
	{120,	"1/250"		},
	{123,	"1/320"		},
	{125,	"1/400"		},
	{128,	"1/500"		},
	{131,	"1/640"		},
	{133,	"1/800"		},
	{136,	"1/1000"	},
	{139,	"1/1250"	},
	{141,	"1/1600"	},
	{144,	"1/2000"	},
	{147,	"1/2500"	},
	{149,	"1/3200"	},
	{152,	"1/4000"	},
	{155,	"1/5000"	},
	{157,	"1/6000"	},
	{160,	"1/8000"	},
	{162,	N_("Sync")	},
	{163,	"1/10000"	},
	{165,	"1/12800"	},
	{168,	"1/16000"	},
	{171,	"1/20000"	},
	{173,	"1/25600"	},
	{176,	"1/32000"	},
};

static int
_get_SigmaFP_ShutterSpeed(CONFIG_GET_ARGS) {
	char		buf[200];
	unsigned char	*xdata = NULL;
	unsigned int	xsize = 0;
	unsigned int	i, valset = 0;
	unsigned int	shutterspeed;
	PTPParams	*params = &(camera->pl->params);

	/* shutterspeed is in datagroup1, bit 0 presence */
	C_PTP (ptp_sigma_fp_getdatagroup1 (params, &xdata, &xsize));

	/* byte 0: 	count of bytes
	 * byte 1,2: 	bitmask of presence
	 * byte 3... 	start
	 * byte[last]	checksum
	 */

	if ((xsize < 2) || (!(xdata[1] & (1<<0)))) {
		free (xdata);
		return GP_ERROR;
	}
	shutterspeed = xdata[3];
	free (xdata);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i=0;i<ARRAYSIZE(sigma_shutterspeeds);i++) {
		gp_widget_add_choice (*widget, _(sigma_shutterspeeds[i].val));
		if (shutterspeed == sigma_shutterspeeds[i].numval) {
			gp_widget_set_value (*widget, _(sigma_shutterspeeds[i].val));
			valset = 1;
		}
	}
	if (!valset) {
		sprintf(buf,"unknown value 0x%x", shutterspeed);
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
}

static int
_put_SigmaFP_ShutterSpeed(CONFIG_PUT_ARGS) {
	const char	*value_str;
	unsigned char	datagrp1[22];
	unsigned int	shutterspeed = 0;
	unsigned int	i, chksum = 0, valfound = 0;
	PTPParams	*params = &(camera->pl->params);

	gp_widget_get_value (widget, &value_str);
	memset(datagrp1,0,sizeof(datagrp1));

	for (i=0;i<ARRAYSIZE(sigma_shutterspeeds);i++) {
		if (!strcmp(value_str,_(sigma_shutterspeeds[i].val))) {
			shutterspeed = sigma_shutterspeeds[i].numval;
			valfound = 1;
			break;
		}
	}
	if (!valfound && !sscanf (value_str, "unknown value 0x%x", &shutterspeed)) {
		return GP_ERROR;
	}
	datagrp1[0] = 0x13;
	datagrp1[1] = (1<<0);
	datagrp1[2] = 0;
	datagrp1[3] = shutterspeed;
	chksum = 0;
	for (i=0;i<21;i++)
		chksum+=datagrp1[i];
	datagrp1[21] = chksum & 0xff;
	C_PTP (ptp_sigma_fp_setdatagroup1 (params, datagrp1, 22));
	return GP_OK;
}

/* This list is taken from Sony A58... fill in more if your Sony has more */
static struct sonyshutter {
	int dividend, divisor;
} sony_shuttertable[] = {
	{30,1},
	{25,1},
	{20,1},
	{15,1},
	{13,1},
	{10,1},
	{8,1},
	{6,1},
	{5,1},
	{4,1},
	{32,10},
	{25,10},
	{2,1},
	{16,10},
	{13,10},
	{1,1},
	{8,10},
	{6,10},
	{5,10},
	{4,10},
	{1,3},
	{1,4},
	{1,5},
	{1,6},
	{1,8},
	{1,10},
	{1,13},
	{1,15},
	{1,20},
	{1,25},
	{1,30},
	{1,40},
	{1,50},
	{1,60},
	{1,80},
	{1,100},
	{1,125},
	{1,160},
	{1,200},
	{1,250},
	{1,320},
	{1,400},
	{1,500},
	{1,640},
	{1,800},
	{1,1000},
	{1,1250},
	{1,1600},
	{1,2000},
	{1,2500},
	{1,3200},
	{1,4000},
	/* A7 series */
	{1,5000},
	{1,6400},
	{1,8000},
	/* A9, some RX series cameras */
	{1,10000},
	{1,12500},
	{1,16000},
	{1,20000},
	{1,25000},
	{1,32000},
};

static int
_get_Sony_ShutterSpeed(CONFIG_GET_ARGS) {
	int			x,y;
	char			buf[20];
	PTPParams		*params = &(camera->pl->params);
	GPContext 		*context = ptp_context_get (params->data);

	if (dpd->DataType != PTP_DTC_UINT32)
		return GP_ERROR;

	/* In mode 2 if the following property is available - get the list of shutter speeds from it
	   NOTE 1: In mode 3 this property controls a different setting, so we have to check for mode 2 here
	   NOTE 2: This property is only known to exist on A7R4 when in mode 2, but we now connect to it in mode 3
	           It's possible this property exists on other ~2019 Sony cameras, and we may connect to them in mode 2,
	           so we still check for it. */
	if (params->sony_mode_ver == 2 && have_prop (camera, PTP_VENDOR_SONY, PTP_DPC_SONY_ShutterSpeed2))
		C_PTP_REP (ptp_generic_getdevicepropdesc (params, PTP_DPC_SONY_ShutterSpeed2, dpd));

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	/* new style has an ENUM again */
	if (dpd->FormFlag & PTP_DPFF_Enumeration) {
		unsigned int i;

		for (i=0;i<dpd->FORM.Enum.NumberOfValues;i++) {
			x = dpd->FORM.Enum.SupportedValue[i].u32 >> 16;
			y = dpd->FORM.Enum.SupportedValue[i].u32 & 0xffff;

			// Sony reports high shutter speeds as 300/10, 250/10, etc.
			// Normalize them to integers for better output and to match
			// `sony_shuttertable` format.
			if (y == 10 && x % 10 == 0) {
				x /= 10;
				y = 1;
			}

			if (y == 1)
				sprintf (buf, "%d",x);
			else
				sprintf (buf, "%d/%d",x,y);
			gp_widget_add_choice (*widget, buf);
		}
		gp_widget_add_choice (*widget, _("Bulb"));
	} else {
		unsigned int i;
		/* use our static table */
		for (i=0;i<ARRAYSIZE(sony_shuttertable);i++) {
			x = sony_shuttertable[i].dividend;
			y = sony_shuttertable[i].divisor;
			if (y == 1)
				sprintf (buf, "%d",x);
			else
				sprintf (buf, "%d/%d",x,y);
			gp_widget_add_choice (*widget, buf);
		}
		gp_widget_add_choice (*widget, _("Bulb"));
	}

	if (dpd->CurrentValue.u32 == 0) {
		strcpy(buf,_("Bulb"));
	} else {
		x = dpd->CurrentValue.u32>>16;
		y = dpd->CurrentValue.u32&0xffff;

		// Normalize current value from 300/10, 250/10 etc. to integers too.
		if (y == 10 && x % 10 == 0) {
			x /= 10;
			y = 1;
		}

		if (y == 1)
			sprintf (buf, "%d",x);
		else
			sprintf (buf, "%d/%d",x,y);
	}
	gp_widget_set_value (*widget, buf);
	return GP_OK;
}

static int
_put_Sony_ShutterSpeedMode2(CONFIG_PUT_ARGS) {
	int		x,y,a,b,direction,position_current,position_new;
	const char	*val;
	float 		old,new,current;
	PTPPropValue	value;
	uint32_t	new32, origval;
	PTPParams	*params = &(camera->pl->params);
	GPContext 	*context = ptp_context_get (params->data);
	time_t		start,end;
	unsigned int	i;

	CR (gp_widget_get_value (widget, &val));

	if (dpd->CurrentValue.u32 == 0) {
		x = 65536; y = 1;
	} else {
		x = dpd->CurrentValue.u32>>16;
		y = dpd->CurrentValue.u32&0xffff;
	}
	old = ((float)x)/(float)y;
	current = old;

	if (!strcmp(val,_("Bulb"))) {
		new32 = 0;
		x = 65536; y = 1;
	} else {
		if (2!=sscanf(val, "%d/%d", &x, &y)) {
			if (1==sscanf(val,"%d", &x)) {
				y = 1;
			} else {
				return GP_ERROR_BAD_PARAMETERS;
			}
		}
		new32 = (x<<16)|y;
	}
	/* set directly if this property exists */
	/* NOTE: in mode 3 property 0xD229 is a different setting, but this function is only called in mode 2 */
	if (have_prop (camera, PTP_VENDOR_SONY, PTP_DPC_SONY_ShutterSpeed2)) {
		propval->u32 = new32;
		return translate_ptp_result (ptp_sony_setdevicecontrolvaluea(params, PTP_DPC_SONY_ShutterSpeed2, propval, PTP_DTC_UINT32));
	}
	/* otherwise use stepping */

	new = ((float)x)/(float)y;

	if (old > new) {
		value.u8 = 0x01;
		direction = 1;
	}
	else {
		value.u8 = 0xff;
		direction = -1;
	}

	if (direction == 1) {
		position_new = ARRAYSIZE(sony_shuttertable)-1;

		for (i=0;i<ARRAYSIZE(sony_shuttertable);i++) {
			a = sony_shuttertable[i].dividend;
			b = sony_shuttertable[i].divisor;
			position_new = i;
			if (new >= ((float)a)/(float)b)
				break;
		}
	} else {
		position_new = 0;

		for (i=ARRAYSIZE(sony_shuttertable)-1;i--;) {
			a = sony_shuttertable[i].dividend;
			b = sony_shuttertable[i].divisor;
			position_new = i;
			if (new <= ((float)a)/(float)b)
				break;
		}
	}

	do {
		origval = dpd->CurrentValue.u32;
		if (old == new)
			break;

		for (i=0;i<ARRAYSIZE(sony_shuttertable);i++) {
			a = sony_shuttertable[i].dividend;
			b = sony_shuttertable[i].divisor;
			position_current = i;
			if (current >= ((float)a)/(float)b)
				break;
		}

		/* If something failed, fall back to single step, https://github.com/gphoto/libgphoto2/issues/694 */
		if (position_current == position_new) {
			GP_LOG_D ("posNew and pos_current both %d, fall back to single step", position_current);
			if (old > new) {
				value.u8 = 0x01;
				direction = 1;
			}
			else {
				value.u8 = 0xff;
				direction = -1;
			}
		} else {
			// Calculating jump width
			if (direction > 0)
				value.u8 = 0x00 + position_new - position_current;
			else
				value.u8 = 0x100 + position_new - position_current;
		}

		a = dpd->CurrentValue.u32>>16;
		b = dpd->CurrentValue.u32&0xffff;
		C_PTP_REP (ptp_sony_setdevicecontrolvalueb (params, dpd->DevicePropCode, &value, PTP_DTC_UINT8 ));

		GP_LOG_D ("shutterspeed value is (0x%x vs target 0x%x)", origval, new32);

		/* we tell the camera to do it, but it takes around 0.7 seconds for the SLT-A58 */
		time(&start);
		do {
			C_PTP_REP (ptp_sony_getalldevicepropdesc (params));
			C_PTP_REP (ptp_generic_getdevicepropdesc (params, dpd->DevicePropCode, dpd));

			if (dpd->CurrentValue.u32 == new32) {
				GP_LOG_D ("Value matched!");
				break;
			}
			a = dpd->CurrentValue.u32>>16;
			b = dpd->CurrentValue.u32&0xffff;
			current = ((float)a)/((float)b);

			if ((a*y != 0) && (a*y == b*x)) {
				GP_LOG_D ("Value matched via math(tm) %d/%d == %d/%d!",x,y,a,b);
				break;
			}

			if (dpd->CurrentValue.u32 != origval) {
				GP_LOG_D ("value changed (0x%x vs 0x%x vs target 0x%x), next step....", dpd->CurrentValue.u32, origval, new32);
				break;
			}

			usleep(200*1000);

			time(&end);
		} while (end-start <= 3);

		if (direction > 0 && current <= new) {
			GP_LOG_D ("Overshooted value, maybe choice not available!");
			break;
		}
		if (direction < 0 && current >= new) {
			GP_LOG_D ("Overshooted value, maybe choice not available!");
			break;
		}

		if (dpd->CurrentValue.u32 == new32) {
			GP_LOG_D ("Value matched!");
			break;
		}
		if ((a*y != 0) && (a*y == b*x)) {
			GP_LOG_D ("Value matched via math(tm) %d/%d == %d/%d!",x,y,a,b);
			break;
		}
		if (dpd->CurrentValue.u32 == origval) {
			GP_LOG_D ("value did not change (0x%x vs 0x%x vs target 0x%x), not good ...", dpd->CurrentValue.u32, origval, new32);
			break;
		}
	} while (1);
	*alreadyset = 1;
	propval->u32 = new;
	return GP_OK;
}

static int
_put_Sony_ShutterSpeed(CONFIG_PUT_ARGS) {
	PTPParams	*params = &(camera->pl->params);
	GPContext 	*context = ptp_context_get (params->data);
	int		numerator,denominator,a,b;
	const char	*val;
	PTPPropValue	value;

	if (params->sony_mode_ver == 2) {
		/* old way */
		return _put_Sony_ShutterSpeedMode2(CONFIG_PUT_NAMES);
	}

	CR (gp_widget_get_value (widget, &val));

	if (!strcmp(val,_("Bulb"))) {
		value.u32 = 0; // Docs imply bulb can be set with zero, but this doesn't seem to work...
	} else {
		if (2==sscanf(val, "%d/%d", &a, &b)) {
			numerator = a;
			denominator = b;
		} else if (1==sscanf(val,"%d", &a)) {
			numerator = 10 * a;
			denominator = 10;
		} else {
			return GP_ERROR_BAD_PARAMETERS;
		}
		value.u32 = (numerator<<16)|denominator;
	}

	// Docs say to call SDIO_ControlDevice, but this doesn't work on A7R4.  Either work on A7R5.
	C_PTP_REP (ptp_sony_setdevicecontrolvaluea(params, dpd->DevicePropCode, &value, PTP_DTC_UINT32));
	*alreadyset = 1;
	propval->u32 = value.u32;
	return GP_OK;
}

static int
_get_Nikon_FocalLength(CONFIG_GET_ARGS) {
	char	len[20];

	if (dpd->DataType != PTP_DTC_UINT32)
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	sprintf (len, "%.0f mm", dpd->CurrentValue.u32 * 0.01);
	gp_widget_set_value (*widget, len);
	return (GP_OK);
}

static int
_get_Nikon_ApertureAtFocalLength(CONFIG_GET_ARGS) {
	char	len[20];

	if (dpd->DataType != PTP_DTC_UINT16)
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	sprintf (len, "%.0f", dpd->CurrentValue.u16 * 0.01);
	gp_widget_set_value (*widget, len);
	return (GP_OK);
}

static int
_get_Olympus_Aperture(CONFIG_GET_ARGS) {
	char	len[20];
	int	i;

	if (dpd->DataType != PTP_DTC_UINT16)
		return GP_ERROR;
	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (i=0;i<dpd->FORM.Enum.NumberOfValues; i++) {
		sprintf (len, "%.1f", dpd->FORM.Enum.SupportedValue[i].u16 * 0.1);
		gp_widget_add_choice (*widget, len);
	}
	sprintf (len, "%.1f", dpd->CurrentValue.u16 * 0.1);
	gp_widget_set_value (*widget, len);
	return GP_OK;
}

static int
_put_Olympus_Aperture(CONFIG_PUT_ARGS) {
	char	*val;
	float	f;

	gp_widget_get_value (widget, &val);
	sscanf (val, "%f", &f);
	propval->u16 = 10*f;
	return GP_OK;
}

static int
_get_Nikon_LightMeter(CONFIG_GET_ARGS) {
	char	meter[20];

	if (dpd->DataType != PTP_DTC_INT8)
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	sprintf (meter, "%.1f", dpd->CurrentValue.i8 * 0.08333);
	gp_widget_set_value (*widget, meter);
	return (GP_OK);
}


static int
_get_Nikon_FlashExposureCompensation(CONFIG_GET_ARGS) {
	float value_float;

	if (!(dpd->FormFlag & PTP_DPFF_Range))
		return GP_ERROR;
	if (dpd->DataType != PTP_DTC_INT8)
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_range (*widget,
		dpd->FORM.Range.MinValue.i8/6.0,
		dpd->FORM.Range.MaxValue.i8/6.0,
		dpd->FORM.Range.StepSize.i8/6.0
	);
	value_float = dpd->CurrentValue.i8/6.0;
	gp_widget_set_value (*widget, &value_float);
	return GP_OK;
}

static int
_put_Nikon_FlashExposureCompensation(CONFIG_PUT_ARGS) {
	float val;

	CR (gp_widget_get_value(widget, &val));
	propval->i8 = 6.0*val;
	return GP_OK;
}

static int
_get_Nikon_LowLight(CONFIG_GET_ARGS) {
	float value_float;

	if (!(dpd->FormFlag & PTP_DPFF_Range))
		return (GP_ERROR);
	if (dpd->DataType != PTP_DTC_UINT8)
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_range (*widget,
		dpd->FORM.Range.MinValue.u8,
		dpd->FORM.Range.MaxValue.u8,
		dpd->FORM.Range.StepSize.u8
	);
	value_float = dpd->CurrentValue.u8;
	gp_widget_set_value (*widget, &value_float);
	return (GP_OK);
}

static int
_get_Canon_EOS_WBAdjust(CONFIG_GET_ARGS) {
	int i, valset = 0;
	char buf[200];

	if (dpd->DataType != PTP_DTC_INT32)
		return (GP_ERROR);
	if (!(dpd->FormFlag & PTP_DPFF_Enumeration))
		return (GP_ERROR);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i = 0; i<dpd->FORM.Enum.NumberOfValues; i++) {
		sprintf (buf, "%d", dpd->FORM.Enum.SupportedValue[i].i32);
		gp_widget_add_choice (*widget,buf);
		if (dpd->CurrentValue.i32 == dpd->FORM.Enum.SupportedValue[i].i32) {
			gp_widget_set_value (*widget, buf);
			valset = 1;
		}
	}
	if (!valset) {
		sprintf (buf, "%d",dpd->CurrentValue.i32);
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
}

static int
_put_Canon_EOS_WBAdjust(CONFIG_PUT_ARGS) {
	int x;
	const char *value_str;

	gp_widget_get_value (widget, &value_str);
	if (!sscanf (value_str, "%d", &x))
		return GP_ERROR;
	propval->i32 = x;
	return GP_OK;
}

static struct deviceproptableu8 nikon_liveviewaf[] = {
	{ N_("Face-priority AF"),	0, 0 },
	{ N_("Wide-area AF"),		1, 0 },
	{ N_("Normal-area AF"),		2, 0 },
	{ N_("Subject-tracking AF"),	3, 0 },
	{ N_("Spot-area AF"),		4, 0 },
};
GENERIC8TABLE(Nikon_LiveViewAFU,nikon_liveviewaf)

/* varies between nikons */
static struct deviceproptableu8 nikon_liveviewimagezoomratio[] = {
	{ N_("Entire Display"),	0, 0 },
	{ N_("25%"),		2, 0 },
	{ N_("50%"),		4, 0 },
	{ N_("100%"),		6, 0 },
	{ N_("200%"),		7, 0 },
};
GENERIC8TABLE(Nikon_LiveViewImageZoomRatio,nikon_liveviewimagezoomratio)

/* varies between nikons */
static struct deviceproptableu8 nikon_liveviewimagezoomratio_d5000[] = {
	{ N_("Entire Display"),	0, 0 },
	{ N_("25%"),		1, 0 },
	{ N_("33%"),		2, 0 },
	{ N_("50%"),		3, 0 },
	{ N_("66%"),		4, 0 },
	{ N_("100%"),		5, 0 },
};
GENERIC8TABLE(Nikon_LiveViewImageZoomRatio_D5000,nikon_liveviewimagezoomratio_d5000)

static struct deviceproptablei8 nikon_liveviewafi[] = {
	{ N_("Face-priority AF"),	0, 0 },
	{ N_("Wide-area AF"),		1, 0 },
	{ N_("Normal-area AF"),		2, 0 },
	{ N_("Subject-tracking AF"),	3, 0 },
	{ N_("Spot-area AF"),		4, 0 },
};
GENERICI8TABLE(Nikon_LiveViewAFI,nikon_liveviewafi)

static struct deviceproptableu8 nikon_liveviewaffocus[] = {
	{ N_("Single-servo AF"),		0, 0 },
	{ N_("Continuous-servo AF"),		1, 0 },
	{ N_("Full-time-servo AF"),		2, 0 },
	{ N_("Manual Focus (fixed)"),		3, 0 },
	{ N_("Manual Focus (selection)"),	4, 0 },
};
GENERIC8TABLE(Nikon_LiveViewAFFocus,nikon_liveviewaffocus)

static struct deviceproptableu8 nikon_afareaillum[] = {
	{ N_("Auto"),		0, 0 },
	{ N_("Off"),		1, 0 },
	{ N_("On"),		2, 0 },
};
GENERIC8TABLE(Nikon_AFAreaIllum,nikon_afareaillum)


static struct deviceproptableu8 nikon_aelaflmode[] = {
	{ N_("AE/AF Lock"),	0x00, 0 },
	{ N_("AE Lock only"),	0x01, 0 },
	{ N_("AF Lock Only"),	0x02, 0 },
	{ N_("AF Lock Hold"),	0x03, 0 },
	{ N_("AF On"),		0x04, 0 },
	{ N_("Flash Level Lock"),0x05, 0 },
};
GENERIC8TABLE(Nikon_AELAFLMode,nikon_aelaflmode)

static struct deviceproptableu8 nikon_lcdofftime[] = {
	{ N_("10 seconds"),	0x00, 0 },
	{ N_("20 seconds"),	0x01, 0 },
	{ N_("1 minute"),	0x02, 0 },
	{ N_("5 minutes"),	0x03, 0 },
	{ N_("10 minutes"),	0x04, 0 },
	{ N_("5 seconds"),	0x05, 0 },	/* d80 observed */
};
GENERIC8TABLE(Nikon_LCDOffTime,nikon_lcdofftime)

static struct deviceproptableu8 nikon_recordingmedia[] = {
	{ N_("Card"),		0x00, 0 },
	{ N_("SDRAM"),		0x01, 0 },
};
GENERIC8TABLE(Nikon_RecordingMedia,nikon_recordingmedia)

static struct deviceproptableu8 nikon_selftimerdelay[] = {
	{ N_("2 seconds"),	0x00, 0 },
	{ N_("5 seconds"),	0x01, 0 },
	{ N_("10 seconds"),	0x02, 0 },
	{ N_("20 seconds"),	0x03, 0 },
};
GENERIC8TABLE(Nikon_SelfTimerDelay,nikon_selftimerdelay)

static struct deviceproptableu8 nikon_centerweight[] = {
	{ N_("6 mm"),	0x00, 0 },
	{ N_("8 mm"),	0x01, 0 },
	{ N_("10 mm"),	0x02, 0 },
	{ N_("12 mm"),	0x03, 0 },
	{ N_("Average"),0x04, 0 },	/* ? */
};
GENERIC8TABLE(Nikon_CenterWeight,nikon_centerweight)

static struct deviceproptableu8 nikon_d850_centerweight[] = {
	{ N_("8 mm"),	0x00, 0 },
	{ N_("12 mm"),	0x01, 0 },
	{ N_("15 mm"),	0x02, 0 },
	{ N_("20 mm"),	0x03, 0 },
	{ N_("Average"),0x04, 0 },
};
GENERIC8TABLE(Nikon_D850_CenterWeight,nikon_d850_centerweight)

static struct deviceproptableu8 nikon_flashshutterspeed[] = {
	{ N_("1/60"),	0x00, 0 },
	{ N_("1/30"),	0x01, 0 },
	{ N_("1/15"),	0x02, 0 },
	{ N_("1/8"),	0x03, 0 },
	{ N_("1/4"),	0x04, 0 },
	{ N_("1/2"),	0x05, 0 },
	{ N_("1"),	0x06, 0 },
	{ N_("2"),	0x07, 0 },
	{ N_("4"),	0x08, 0 },
	{ N_("8"),	0x09, 0 },
	{ N_("15"),	0x0a, 0 },
	{ N_("30"),	0x0b, 0 },
};
GENERIC8TABLE(Nikon_FlashShutterSpeed,nikon_flashshutterspeed)

static struct deviceproptablei16 fuji_shutterspeed[] = {
	{ N_("bulb"),	-31, 0 },
	{ N_("30s"),	-30, 0 },
	{ N_("25s"),	-28, 0 },
	{ N_("20s"),	-26, 0 },
	{ N_("15s"),	-24, 0 },
	{ N_("13s"),	-22, 0 },
	{ N_("10s"),	-20, 0 },
	{ N_("8s"),	-18, 0 },
	{ N_("6s"),	-16, 0 },
	{ N_("5s"),	-14, 0 },
	{ N_("4s"),	-12, 0 },
	{ N_("3s"),	-10, 0 },
	{ N_("2.5s"),	-8, 0 },
	{ N_("2s"),	-6, 0 },
	{ N_("1.6s"),	-4, 0 },
	{ N_("1.3s"),	-2, 0 },
	{ N_("1s"),	0, 0 },
	{ N_("1/1.3s"),	2, 0 },
	{ N_("1/1.6s"),	4, 0 },
	{ N_("1/2s"),	6, 0 },
	{ N_("1/2.5s"),	8, 0 },
	{ N_("1/3s"),	10, 0 },
	{ N_("1/4s"),	12, 0 },
	{ N_("1/5s"),	14, 0 },
	{ N_("1/6s"),	16, 0 },
	{ N_("1/8s"),	18, 0 },
	{ N_("1/10s"),	20, 0 },
	{ N_("1/13s"),	22, 0 },
	{ N_("1/15s"),	24, 0 },
	{ N_("1/20s"),	26, 0 },
	{ N_("1/25s"),	28, 0 },
	{ N_("1/30s"),	30, 0 },
	{ N_("1/40s"),	32, 0 },
	{ N_("1/50s"),	34, 0 },
	{ N_("1/60s"),	36, 0 },
	{ N_("1/80s"),	38, 0 },
	{ N_("1/100s"),	40, 0 },
	{ N_("1/125s"),	42, 0 },
	{ N_("1/160s"),	44, 0 },
	{ N_("1/200s"),	46, 0 },
	{ N_("1/250s"),	48, 0 },
	{ N_("1/320s"),	50, 0 },
	{ N_("1/400s"),	52, 0 },
	{ N_("1/500s"),	54, 0 },
	{ N_("1/640s"),	56, 0 },
	{ N_("1/800s"),	58, 0 },
	{ N_("1/1000s"),60, 0 },
	{ N_("1/1250s"),62, 0 },
	{ N_("1/1250s"),62, 0 },
	{ N_("1/1600s"),64, 0 },
	{ N_("1/2000s"),66, 0 },
	{ N_("1/2500s"),68, 0 },
	{ N_("1/3200s"),70, 0 },
	{ N_("1/4000s"),72, 0 },
	{ N_("1/5000s"),74, 0 },
	{ N_("1/6400s"),76, 0 },
	{ N_("1/8000s"),78, 0 },
};
GENERICI16TABLE(Fuji_ShutterSpeed,fuji_shutterspeed)

static struct deviceproptableu32 fuji_new_shutterspeed[] = {
	{ N_("bulb"),	0xffffffff, 0 },
	{ "60m",	64000180, 0 },
	{ "30m",	64000150, 0 },
	{ "15m",	64000120, 0 },
	{ "8m",		64000090, 0 },
	{ "4m",		64000060, 0 },
	{ "2m",		64000030, 0 },
	{ "60s",	64000000, 0 },
	{ "50s",	50796833, 0 },
	{ "40s",	40317473, 0 },
	{ "30s",	32000000, 0 },
	{ "25s",	25398416, 0 },
	{ "20s",	20158736, 0 },
	{ "15s",	16000000, 0 },
	{ "13s",	12699208, 0 },
	{ "10s",	10079368, 0 },
	{ "8s",		8000000, 0 },
	{ "6s",		6349604, 0 },
	{ "5s",		5039684, 0 },
	{ "4s",		4000000, 0 },
	{ "3s",		3174802, 0 },
	{ "2.5s",	2519842, 0 },
	{ "2s",		2000000, 0 },
	{ "1.6s",	1587401, 0 },
	{ "1.3s",	1259921, 0 },
	{ "1s",		1000000, 0 },
	{ "0.8s",	793700, 0 },
	{ "0.6s",	629960, 0 },
	{ "1/2",	500000, 0 },
	{ "0.4s",	396850, 0 },
	{ "1/3",	314980, 0 },
	{ "1/4",	250000, 0 },
	{ "1/5",	198425, 0 },
	{ "1/6",	157490, 0 },
	{ "1/8",	125000, 0 },
	{ "1/10",	99212, 0 },
	{ "1/13",	78745, 0 },
	{ "1/15",	62500, 0 },
	{ "1/20",	49606, 0 },
	{ "1/25",	39372, 0 },
	{ "1/30",	31250, 0 },
	{ "1/40",	24803, 0 },
	{ "1/50",	19686, 0 },
	{ "1/60",	15625, 0 },
	{ "1/80",	12401, 0 },
	{ "1/100",	9843, 0 },
	{ "1/125",	7812, 0 },
	{ "1/160",	6200, 0 },
	{ "1/200",	4921, 0 },
	{ "1/250",	3906, 0 },
	{ "1/320",	3100, 0 },
	{ "1/400",	2460, 0 },
	{ "1/500",	1953, 0 },
	{ "1/640",	1550, 0 },
	{ "1/800",	1230, 0 },
	{ "1/1000",	976, 0 },
	{ "1/1250",	775, 0 },
	{ "1/1600",	615, 0 },
	{ "1/2000",	488, 0 },
	{ "1/2500",	387, 0 },
	{ "1/3200",	307, 0 },
	{ "1/4000",	244, 0 },
	{ "1/5000",	193, 0 },
	{ "1/6400",	153, 0 },
	{ "1/8000",	122, 0 },
	{ "1/10000",	96, 0 },
	{ "1/13000",	76, 0 },
	{ "1/16000",	61, 0 },
	{ "1/20000",	48, 0 },
	{ "1/25000",	38, 0 },
	{ "1/32000",	30, 0 },
};
GENERIC32TABLE(Fuji_New_ShutterSpeed,fuji_new_shutterspeed)

static struct deviceproptableu8 nikon_remotetimeout[] = {
	{ N_("1 minute"),	0x00,	0 },
	{ N_("5 minutes"),	0x01,	0 },
	{ N_("10 minutes"),	0x02,	0 },
	{ N_("15 minutes"),	0x03,	0 },
};
GENERIC8TABLE(Nikon_RemoteTimeout,nikon_remotetimeout)

static struct deviceproptableu8 nikon_optimizeimage[] = {
	{ N_("Normal"),		0x00,	0 },
	{ N_("Vivid"),		0x01,	0 },
	{ N_("Sharper"),	0x02, 0 },
	{ N_("Softer"),		0x03, 0 },
	{ N_("Direct Print"),	0x04, 0 },
	{ N_("Portrait"),	0x05, 0 },
	{ N_("Landscape"),	0x06, 0 },
	{ N_("Custom"),		0x07, 0 },
};
GENERIC8TABLE(Nikon_OptimizeImage,nikon_optimizeimage)

static struct deviceproptableu8 nikon_sharpening[] = {
	{ N_("Auto"),		0x00, 0 },
	{ N_("Normal"),		0x01, 0 },
	{ N_("Low"),		0x02, 0 },
	{ N_("Medium Low"),	0x03, 0 },
	{ N_("Medium high"),	0x04, 0 },
	{ N_("High"),		0x05, 0 },
	{ N_("None"),		0x06, 0 },
};
GENERIC8TABLE(Nikon_Sharpening,nikon_sharpening)

static struct deviceproptableu8 nikon_tonecompensation[] = {
	{ N_("Auto"),		0x00, 0 },
	{ N_("Normal"),		0x01, 0 },
	{ N_("Low contrast"),	0x02, 0 },
	{ N_("Medium Low"),	0x03, 0 },
	{ N_("Medium High"),	0x04, 0 },
	{ N_("High control"),	0x05, 0 },
	{ N_("Custom"),		0x06, 0 },
};
GENERIC8TABLE(Nikon_ToneCompensation,nikon_tonecompensation)

static struct deviceproptableu8 canon_afdistance[] = {
	{ N_("Manual"),			0x00, 0 },
	{ N_("Auto"),			0x01, 0 },
	{ N_("Unknown"),		0x02, 0 },
	{ N_("Zone Focus (Close-up)"),	0x03, 0 },
	{ N_("Zone Focus (Very Close)"),0x04, 0 },
	{ N_("Zone Focus (Close)"),	0x05, 0 },
	{ N_("Zone Focus (Medium)"),	0x06, 0 },
	{ N_("Zone Focus (Far)"),	0x07, 0 },
	{ N_("Zone Focus (Reserved 1)"),0x08, 0 },
	{ N_("Zone Focus (Reserved 2)"),0x09, 0 },
	{ N_("Zone Focus (Reserved 3)"),0x0a, 0 },
	{ N_("Zone Focus (Reserved 4)"),0x0b, 0 },
};
GENERIC8TABLE(Canon_AFDistance,canon_afdistance)


/* Focus Modes as per PTP standard. |0x8000 means vendor specific. */
static struct deviceproptableu16 focusmodes[] = {
	{ N_("Undefined"),	0x0000, 0 },
	{ N_("Manual"),		0x0001, 0 },
	{ N_("Automatic"),	0x0002, 0 },
	{ N_("Automatic Macro"),0x0003, 0 },
	{ N_("AF-S"),		0x8010, PTP_VENDOR_NIKON },
	{ N_("AF-C"),		0x8011, PTP_VENDOR_NIKON },
	{ N_("AF-A"),		0x8012, PTP_VENDOR_NIKON },
	{ N_("AF-F"),		0x8013, PTP_VENDOR_NIKON },
	{ N_("Single-Servo AF"),0x8001, PTP_VENDOR_FUJI },
	{ N_("Continuous-Servo AF"),0x8002, PTP_VENDOR_FUJI },

	{ N_("Preset MF"),	0x8004, PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("C-AF"),		0x8002, PTP_VENDOR_GP_OLYMPUS_OMD },
	{ N_("S-AF+MF"),	0x8001, PTP_VENDOR_GP_OLYMPUS_OMD },

	{ N_("AF-C"),		0x8004, PTP_VENDOR_SONY },
	{ N_("AF-A"),		0x8005, PTP_VENDOR_SONY },
	{ N_("DMF"),		0x8006, PTP_VENDOR_SONY },
	{ N_("Manual Reverse"),	0x8007, PTP_VENDOR_SONY },
	{ N_("AF-D"),		0x8008, PTP_VENDOR_SONY },
	{ N_("Preset Focus"),	0x8009, PTP_VENDOR_SONY },
};
GENERIC16TABLE(FocusMode,focusmodes)

/* Sony specific, we need to wait for it settle (around 1 second), otherwise we get trouble later on */
static int
_put_Sony_FocusMode(CONFIG_PUT_ARGS) {
	PTPParams		*params = &(camera->pl->params);
	GPContext 		*context = ptp_context_get (params->data);
	int 			ret;
	PTPDevicePropDesc	dpd2;
	time_t			start,end;

	ret = _put_FocusMode(CONFIG_PUT_NAMES);
	if (ret != GP_OK) return ret;
	start = time(NULL);
	C_PTP_REP (ptp_generic_setdevicepropvalue (params, PTP_DPC_FocusMode, propval, PTP_DTC_UINT16));
	while (1) {
		C_PTP_REP (ptp_sony_getalldevicepropdesc (params));
		C_PTP_REP (ptp_generic_getdevicepropdesc (params, PTP_DPC_FocusMode, &dpd2));
		if (dpd2.CurrentValue.u16 == propval->u16)
			break;
		end = time(NULL);
		if (end-start >= 3) {
			GP_LOG_E("failed to change variable to %d (current %d)\n", propval->u16, dpd2.CurrentValue.u16);
			break;
		}
	}
	*alreadyset = 1;
	return GP_OK;
}


static struct deviceproptableu32 eos_focusmodes[] = {
	{ N_("One Shot"),	0x0000, 0 },
	{ N_("AI Servo"),	0x0001, 0 },
	{ N_("AI Focus"),	0x0002, 0 },
	{ N_("Manual"),		0x0003, 0 },
};
GENERIC32TABLE(Canon_EOS_FocusMode,eos_focusmodes)

static struct deviceproptableu16 eos_quickreviewtime[] = {
	{ N_("None"),		0x0000, 0 },
	{ N_("2 seconds"),	0x0002, 0 },
	{ N_("4 seconds"),	0x0004, 0 },
	{ N_("8 seconds"),	0x0008, 0 },
	{ N_("Hold"),		0x00ff, 0 },
};
GENERIC16TABLE(Canon_EOS_QuickReviewTime,eos_quickreviewtime)


static struct deviceproptableu8 canon_whitebalance[] = {
	{ N_("Auto"),			0, 0 },
	{ N_("Daylight"),		1, 0 },
	{ N_("Cloudy"),			2, 0 },
	{ N_("Tungsten"),		3, 0 },
	{ N_("Fluorescent"),		4, 0 },
	{ N_("Custom"),			6, 0 },
	{ N_("Fluorescent H"),		7, 0 },
	{ N_("Color Temperature"),	9, 0 },
	{ N_("Custom Whitebalance PC-1"),	10, 0 },
	{ N_("Custom Whitebalance PC-2"),	11, 0 },
	{ N_("Custom Whitebalance PC-3"),	12, 0 },
	{ N_("Missing Number"),		13, 0 },
	/*{ N_("Fluorescent H"),		14, 0 }, ... dup? */
};
GENERIC8TABLE(Canon_WhiteBalance,canon_whitebalance)

/* check against SDK */
static struct deviceproptableu8 canon_eos_whitebalance[] = {
	{ N_("Auto"),		0, 0 },
	{ N_("Daylight"),	1, 0 },
	{ N_("Cloudy"),		2, 0 },
	{ N_("Tungsten"),	3, 0 },
	{ N_("Fluorescent"),	4, 0 },
	{ N_("Flash"),		5, 0 },
	{ N_("Manual"),		6, 0 },
	{"Unknown 7",		7, 0 },
	{ N_("Shadow"),		8, 0 },
	{ N_("Color Temperature"),9, 0 },
	{ N_("Custom Whitebalance: PC-1"),		10, 0 },
	{ N_("Custom Whitebalance: PC-2"),		11, 0 },
	{ N_("Custom Whitebalance: PC-3"),		12, 0 },
	{ N_("Manual 2"),	15, 0 },
	{ N_("Manual 3"),	16, 0 },
	{ N_("Manual 4"),	18, 0 },
	{ N_("Manual 5"),	19, 0 },
	{ N_("Custom Whitebalance: PC-4"),		20, 0 },
	{ N_("Custom Whitebalance: PC-5"),		21, 0 },
	{ N_("AWB White"),	23, 0 },
};
GENERIC8TABLE(Canon_EOS_WhiteBalance,canon_eos_whitebalance)


static struct deviceproptableu8 canon_expcompensation[] = {
	{ N_("Factory Default"),0xff, 0 },
	{ "+3",			0x00, 0 },
	{ "+2 2/3",		0x03, 0 },
	{ "+2 1/2",		0x04, 0 },
	{ "+2 1/3",		0x05, 0 },
	{ "+2",			0x08, 0 },
	{ "+1 2/3",		0x0b, 0 },
	{ "+1 1/2",		0x0c, 0 },
	{ "+1 1/3",		0x0d, 0 },
	{ "+1",			0x10, 0 },
	{ "+2/3",		0x13, 0 },
	{ "+1/2",		0x14, 0 },
	{ "+1/3",		0x15, 0 },
	{ "0",			0x18, 0 },
	{ "-1/3",		0x1b, 0 },
	{ "-1/2",		0x1c, 0 },
	{ "-2/3",		0x1d, 0 },
	{ "-1",			0x20, 0 },
	{ "-1 1/3",		0x23, 0 },
	{ "-1 1/2",		0x24, 0 },
	{ "-1 2/3",		0x25, 0 },
	{ "-2",			0x28, 0 },
	{ "-2 1/3",		0x2b, 0 },
	{ "-2 1/2",		0x2c, 0 },
	{ "-2 2/3",		0x2d, 0 },
	{ "-3",			0x30, 0 },
};
GENERIC8TABLE(Canon_ExpCompensation,canon_expcompensation)

static struct deviceproptableu8 canon_expcompensation2[] = {
	{ "5",		0x28, 0 },
	{ "4.6",	0x25, 0 },
	{ "4.5",	0x24, 0 },
	{ "4.3",	0x23, 0 },
	{ "4",		0x20, 0 },
	{ "3.6",	0x1d, 0 },
	{ "3.5",	0x1c, 0 },
	{ "3.3",	0x1b, 0 },
	{ "3",		0x18, 0 },
	{ "2.6",	0x15, 0 },
	{ "2.5",	0x14, 0 },
	{ "2.3",	0x13, 0 },
	{ "2",		0x10, 0 },
	{ "1.6",	0x0d, 0 },
	{ "1.5",	0x0c, 0 },
	{ "1.3",	0x0b, 0 },
	{ "1",		0x08, 0 },
	{ "1.0",	0x08, 0 },
	{ "0.6",	0x05, 0 },
	{ "0.5",	0x04, 0 },
	{ "0.3",	0x03, 0 },
	{ "0",		0x00, 0 },
	{ "-0.3",	0xfd, 0 },
	{ "-0.5",	0xfc, 0 },
	{ "-0.6",	0xfb, 0 },
	{ "-1",		0xf8, 0 },
	{ "-1.0",	0xf8, 0 },
	{ "-1.3",	0xf5, 0 },
	{ "-1.5",	0xf4, 0 },
	{ "-1.6",	0xf3, 0 },
	{ "-2",		0xf0, 0 },
	{ "-2.3",	0xed, 0 },
	{ "-2.5",	0xec, 0 },
	{ "-2.6",	0xeb, 0 },
	{ "-3",		0xe8, 0 },
	{ "-3.3",	0xe5, 0 },
	{ "-3.5",	0xe4, 0 },
	{ "-3.6",	0xe3, 0 },
	{ "-4",		0xe0, 0 },
	{ "-4.3",	0xdd, 0 }, /*Canon EOS 5D Mark III*/
	{ "-4.5",	0xdc, 0 },
	{ "-4.6",	0xdb, 0 },
	{ "-5",		0xd8, 0 },
};
GENERIC8TABLE(Canon_ExpCompensation2,canon_expcompensation2)


static struct deviceproptableu16 canon_photoeffect[] = {
	{ N_("Off"),		0, 0 },
	{ N_("Vivid"),		1, 0 },
	{ N_("Neutral"),	2, 0 },
	{ N_("Low sharpening"),	3, 0 },
	{ N_("Sepia"),		4, 0 },
	{ N_("Black & white"),	5, 0 },
};
GENERIC16TABLE(Canon_PhotoEffect,canon_photoeffect)


/* FIXME: actually uint32 in SDK doc? also non-standard type in debuglogs */
static struct deviceproptableu16 canon_bracketmode[] = {
	{ N_("AE bracket"),	1, 0 },
	{ N_("ISO bracket"),	2, 0 },
	{ N_("WB bracket"),	4, 0 },
	{ N_("FE bracket"),	8, 0 },
	{ N_("Bracket off"),	0xffff, 0 },
};
GENERIC16TABLE(Canon_BracketMode,canon_bracketmode)

static struct deviceproptableu16 canon_aperture[] = {
	{ N_("implicit auto"),	0x0, 0 },
	{ N_("auto"),	0xffff, 0 },
	{ N_("auto"),	0x00b0, 0 },
	{ "1",		0x0008, 0 },
	{ "1.1",	0x000b, 0 },
	{ "1.2",	0x000c, 0 },
	{ "1.2",	0x000d, 0 }, /* (1/3)? */
	{ "1.4",	0x0010, 0 },
	{ "1.6",	0x0013, 0 },
	{ "1.8",	0x0014, 0 },
	{ "1.8",	0x0015, 0 }, /* (1/3)? */
	{ "2",		0x0018, 0 },
	{ "2.2",	0x001b, 0 },
	{ "2.5",	0x001c, 0 },
	{ "2.5",	0x001d, 0 }, /* (1/3)? */
	{ "2.8",	0x0020, 0 },
	{ "3.2",	0x0023, 0 },
	{ "3.5",	0x0024, 0 },
	{ "3.5",	0x0025, 0 }, /* (1/3)? */
	{ "4",		0x0028, 0 },
	{ "4.5",	0x002c, 0 },
	{ "4.5",	0x002b, 0 }, /* (1/3)? */
	{ "5",		0x002d, 0 }, /* 5.6 (1/3)??? */
	{ "5.6",	0x0030, 0 },
	{ "6.3",	0x0033, 0 },
	{ "6.7",	0x0034, 0 },
	{ "7.1",	0x0035, 0 },
	{ "8",		0x0038, 0 },
	{ "9",		0x003b, 0 },
	{ "9.5",	0x003c, 0 },
	{ "10",		0x003d, 0 },
	{ "11",		0x0040, 0 },
	{ "13",		0x0043, 0 }, /* (1/3)? */
	{ "13",		0x0044, 0 },
	{ "14",		0x0045, 0 },
	{ "16",		0x0048, 0 },
	{ "18",		0x004b, 0 },
	{ "19",		0x004c, 0 },
	{ "20",		0x004d, 0 },
	{ "22",		0x0050, 0 },
	{ "25",		0x0053, 0 },
	{ "27",		0x0054, 0 },
	{ "29",		0x0055, 0 },
	{ "32",		0x0058, 0 },
	{ "36",		0x005b, 0 },
	{ "38",		0x005c, 0 },
	{ "40",		0x005d, 0 },
	{ "45",		0x0060, 0 },
	{ "51",		0x0063, 0 },
	{ "54",		0x0064, 0 },
	{ "57",		0x0065, 0 },
	{ "64",		0x0068, 0 },
	{ "72",		0x006b, 0 },
	{ "76",		0x006c, 0 },
	{ "81",		0x006d, 0 },
	{ "91",		0x0070, 0 },
};
GENERIC16TABLE(Canon_Aperture,canon_aperture)

static struct deviceproptableu16 fuji_aperture[] = {
	{ "1.8",	10, 0 },
	{ "2",		12, 0 },
	{ "2.2",	14, 0 },
	{ "2.5",	16, 0 },
	{ "2.8",	18, 0 },
	{ "3.2",	20, 0 },
	{ "3.5",	22, 0 },
	{ "4",		24, 0 },
	{ "4.5",	26, 0 },
	{ "5",		28, 0 },
	{ "5.6",	30, 0 },
	{ "6.3",	32, 0 },
	{ "7.1",	34, 0 },
	{ "8",		36, 0 },
	{ "9",		38, 0 },
	{ "10",		40, 0 },
	{ "11",		42, 0 },
	{ "13",		44, 0 },
	{ "14",		46, 0 },
	{ "16",		48, 0 },
	{ "18",		50, 0 },
	{ "20",		52, 0 },
	{ "22",		54, 0 },
	{ "25",		56, 0 },
	{ "29",		58, 0 },
	{ "32",		60, 0 },
	{ "36",		62, 0 },
};
GENERIC16TABLE(Fuji_Aperture,fuji_aperture)

/* The j5 only reports some of those, there is no clear pattern... fill in with more 1 series */
static struct deviceproptableu8 nikon_1_aperture[] = {
	/* 1 */
	/* 1.1 */
	/* 1.2 */
	/* 1.3 */
	/* 1.4 */
	/* 1.5 */
	/* 1.6 */
	/* 1.7 */
	{ "1.8",	10, 0 },
	/* 1.9 */
	{ "2",		12, 0 },
	{ "2.2",	14, 0 },
	/* 2.4 */
	{ "2.5",	16, 0 },
	/* 2.7 */
	{ "2.8",	18, 0 },
	/* 3 */
	{ "3.2",	20, 0 },
	{ "3.5",	22, 0 },
	/* 3.8 */
	{ "4",		24, 0 },
	/* 4.2 */
	{ "4.5",	26, 0 },
	/* 4.8 */
	{ "5",		28, 0 },
	/* 5.3 */
	{ "5.6",	30, 0 },
	/* 6 */
	{ "6.3",	32, 0 },
	/* 6.7 */
	{ "7.1",	34, 0 },
	/* 7.6 */
	{ "8",		36, 0 },
	/* 8.5 */
	{ "9", 		38, 0 },
	/* 9.5 */
	{ "10", 	40, 0 },
	{ "11", 	42, 0 },
	/* 12 */
	{ "13",		44, 0 },
	{ "14", 	46, 0 },
	/* 15 */
	{ "16",		48, 0 },
	/* 17 */
	/* 18 */
	/* 19 */
	/* 20 */
	/* 21 */
	/* 22 */
	/* 24 */
	/* 25 */
	/* 27.6 */
	/* 29 */
	/* 30 */
	/* 32 */
	/* 0 */
};
GENERIC8TABLE(Nikon_1_Aperture,nikon_1_aperture)

/* The j5 only reports some of those, there is no clear pattern... fill in with more 1 series */
static struct deviceproptablei8 nikon_1_shutterspeedi[] = {
	{ "Bulb",	-31, 0 },
	{ "30",		-30, 0 },
	{ "25",		-28, 0 },
	{ "20",		-26, 0 },
	{ "15",		-24, 0 },
	{ "13",		-22, 0 },
	{ "10",		-20, 0 },
	{ "8",		-18, 0 },
	{ "6",		-16, 0 },
	{ "5",		-14, 0 },
	{ "4",		-12, 0 },
	{ "3",		-10, 0 },
	{ "25/10",	-8, 0 },
	{ "2",		-6, 0 },
	{ "16/10",	-4, 0 },
	/* { "15/10",	xx, 0 }, not in j5 */
	{ "13/10",	-2, 0 },
	{ "1",		 0, 0 },
	{ "10/13",	 2, 0 }, /* 1 1/3 */
	/* { "10/15", 	xx, 0 }, not in j5 */
	{ "10/16",	 4, 0 },
	{ "1/2",	 6, 0 },
	{ "10/25",	 8, 0 },
	{ "1/3",	10, 0 },
	{ "1/4",	12, 0 },
	{ "1/5",	14, 0 },
	{ "1/6",	16, 0 },
	{ "1/8",	18, 0 },
	{ "1/10",	20, 0 },
	{ "1/13",	22, 0 },
	{ "1/15",	24, 0 },
	{ "1/20",	26, 0 },
	{ "1/25",	28, 0 },
	{ "1/30",	30, 0 },
	{ "1/40",	32, 0 },
	/* { "1/45", xx, 0 }, not in j5 */
	{ "1/50",	34, 0 },
	{ "1/60",	36, 0 },
	{ "1/80",	38, 0 },
	/* { "1/90", xx, 0 } not in j5 */
	{ "1/100",	40, 0 },
	{ "1/125",	42, 0 },
	{ "1/160",	44, 0 },
	/* { "1/180", xx, 0 }, not in j5 */
	{ "1/200",	46, 0 },
	{ "1/250",	48, 0 },
	{ "1/320",	50, 0 },
	/* { "1/350", xx, 0 }, not in j5 */
	{ "1/400",	52, 0 },
	{ "1/500",	54, 0 },
	{ "1/640",	56, 0 },
	/* { "1/750",	xx, 0 }, not in j5 */
	{ "1/800", 	58, 0 },
	{ "1/1000",	60, 0 },
	{ "1/1250",	62, 0 },
	/* { "1/1500", xx, 0}, not in j5 */
	{ "1/1600",	64, 0 },
	{ "1/2000",	66, 0 },
	{ "1/2500",	68, 0 },
	/* { "1/3000",	xx, 0 }, not in j5 */
	{ "1/3200",	70, 0 },
	{ "1/4000",	72, 0 },
	{ "1/5000",	74, 0 },
	/*{ "1/6000",	xx, 0 }, not in j5 */
	{ "1/6400",	76, 0 },
	{ "1/8000",	78, 0 },
	/* { "1/9000", xx , 0}, not in j5 */
	{ "1/10000",	80, 0 },
	/* { "1/12500", xx, 0 }, not in j5 */
	{ "1/13000",	82, 0 },
	/* { "1/15000", xx, 0 }, not in j5 */
	{ "1/16000",	84, 0 },
};
GENERICI8TABLE(Nikon_1_ShutterSpeedI,nikon_1_shutterspeedi)

static int
_get_Nikon_1_ShutterSpeedU(CONFIG_GET_ARGS) {
	dpd->DataType = PTP_DTC_INT8;
	return _get_Nikon_1_ShutterSpeedI(CONFIG_GET_NAMES);
}

static int
_put_Nikon_1_ShutterSpeedU(CONFIG_PUT_ARGS) {
	dpd->DataType = PTP_DTC_INT8;
	return _put_Nikon_1_ShutterSpeedI(CONFIG_PUT_NAMES);
}

static struct deviceproptableu8 nikon_bracketset[] = {
	{ N_("AE & Flash"),	0, 0 },
	{ N_("AE only"),	1, 0 },
	{ N_("Flash only"),	2, 0 },
	{ N_("WB bracketing"),	3, 0 },
	{ N_("ADL bracketing"),	4, 0 },
};
GENERIC8TABLE(Nikon_BracketSet,nikon_bracketset)

static struct deviceproptableu8 nikon_cleansensor[] = {
	{ N_("Off"),			0, 0 },
	{ N_("Startup"),		1, 0 },
	{ N_("Shutdown"),		2, 0 },
	{ N_("Startup and Shutdown"),	3, 0 },
};
GENERIC8TABLE(Nikon_CleanSensor,nikon_cleansensor)

static struct deviceproptableu8 nikon_flickerreduction[] = {
	{ N_("50 Hz"),			0, 0 },
	{ N_("60 Hz"),			1, 0 },
	{ N_("Auto"),			2, 0 },
};
GENERIC8TABLE(Nikon_FlickerReduction,nikon_flickerreduction)

static struct deviceproptableu8 nikon_remotemode[] = {
	{ N_("Delayed Remote"),			0, 0 },
	{ N_("Quick Response"),			1, 0 },
	{ N_("Remote Mirror Up"),		2, 0 },
};
GENERIC8TABLE(Nikon_RemoteMode,nikon_remotemode)

static struct deviceproptableu8 nikon_applicationmode[] = {
	{ N_("Application Mode 0"),			0, 0 },
	{ N_("Application Mode 1"),			1, 0 },
};
GENERIC8TABLE(Nikon_ApplicationMode,nikon_applicationmode)

static struct deviceproptableu8 nikon_saturation[] = {
	{ N_("Normal"),		0, 0 },
	{ N_("Moderate"),	1, 0 },
	{ N_("Enhanced"),	2, 0 },
};
GENERIC8TABLE(Nikon_Saturation,nikon_saturation)


static struct deviceproptableu8 nikon_bracketorder[] = {
	{ N_("MTR > Under"),	0, 0 },
	{ N_("Under > MTR"),	1, 0 },
};
GENERIC8TABLE(Nikon_BracketOrder,nikon_bracketorder)

/* There is a table for it in the internet */
static struct deviceproptableu8 nikon_lensid[] = {
	{N_("Unknown"),	0, 0},
	{"Sigma 70-300mm 1:4-5.6 D APO Macro",		38, 0},
	{"AF Nikkor 80-200mm 1:2.8 D ED",		83, 0},
	{"AF Nikkor 50mm 1:1.8 D",			118, 0},
	{"AF-S Nikkor 18-70mm 1:3.5-4.5G ED DX",	127, 0},
	{"AF-S Nikkor 18-200mm 1:3.5-5.6 GED DX VR",	139, 0},
	{"AF-S Nikkor 24-70mm 1:2.8G ED DX",		147, 0},
	{"AF-S Nikkor 18-55mm 1:3.5-F5.6G DX VR",	154, 0},
	{"AF-S Nikkor 35mm 1:1.8G DX", 			159, 0},
	{"Sigma EX 30mm 1:1.4 DC HSM",			248, 0}, /* from mge */
};
GENERIC8TABLE(Nikon_LensID,nikon_lensid) /* FIXME: seen UINT8 and UINT16 types now */

static struct deviceproptableu8 nikon_microphone[] = {
	{N_("Auto sensitivity"),	0, 0},
	{N_("High sensitivity"),	1, 0},
	{N_("Medium sensitivity"),	2, 0},
	{N_("Low sensitivity"),		3, 0},
	{N_("Microphone off"),		4, 0},
};
GENERIC8TABLE(Nikon_Microphone, nikon_microphone)

static struct deviceproptableu8 nikon_moviequality[] = {
	{"320x216",	0, 0},
	{"640x424",	1, 0},
	{"1280x720",	2, 0},
};
GENERIC8TABLE(Nikon_MovieQuality, nikon_moviequality)

static struct deviceproptableu8 nikon_d850_moviequality[] = {
	{"3840x2160; 30p",	0, 0},
	{"3840x2160; 25p",	1, 0},
	{"3840x2160; 24p",	2, 0},

	{"1920x1080; 60p",	3, 0},
	{"1920x1080; 50p",	4, 0},
	{"1920x1080; 30p",	5, 0},
	{"1920x1080; 25p",	6, 0},
	{"1920x1080; 24p",	7, 0},

	{"1280x720; 60p",	8, 0},
	{"1280x720; 50p",	9, 0},

	{"1920x1080; 30p x4 (slow-mo)", 10, 0},
	{"1920x1080; 25p x4 (slow-mo)",	11, 0},
	{"1920x1080; 24p x5 (slow-mo)",	12, 0},
};
GENERIC8TABLE(Nikon_D850_MovieQuality, nikon_d850_moviequality)

static struct deviceproptableu8 nikon_d5100_moviequality[] = {
	{"640x424; 25fps; normal",		0, 0},
	{"640x424; 25fps; high quality",	1, 0},
	{"1280x720; 24fps; normal",		2, 0},
	{"1280x720; 24fps; high quality",	3, 0},
	{"1280x720; 25fps; normal",		4, 0},
	{"1280x720; 25fps; high quality",	5, 0},
	{"1920x1080; 24fps; normal",		6, 0},
	{"1920x1080; 24fps; high quality",	7, 0},
	{"1920x1080; 25fps; normal",		8, 0},
	{"1920x1080; 25fps; high quality",	9, 0},
};
GENERIC8TABLE(Nikon_D5100_MovieQuality, nikon_d5100_moviequality)

static struct deviceproptableu8 nikon_d7100_moviequality[] = {
	{"1920x1080; 60i",	0, 0},
	{"1920x1080; 50i",	1, 0},
	{"1920x1080; 30p",	2, 0},
	{"1920x1080; 25p",	3, 0},
	{"1920x1080; 24p",	4, 0},
	{"1280x720; 60p",	5, 0},
	{"1280x720; 50p",	6, 0},
};
GENERIC8TABLE(Nikon_D7100_MovieQuality, nikon_d7100_moviequality)

static struct deviceproptableu8 nikon_d7100_moviequality2[] = {
	{"Norm",	0, 0},
	{"High",	1, 0},
};
GENERIC8TABLE(Nikon_D7100_MovieQuality2, nikon_d7100_moviequality2)

static struct deviceproptableu8 nikon_1_moviequality[] = {
	{"1080/60i",	0, 0},
	{"1080/30p",	1, 0},
	{"720/60p",	3, 0},
	{"720/30p",	4, 0},
};
GENERIC8TABLE(Nikon_1_MovieQuality, nikon_1_moviequality)

static struct deviceproptableu8 nikon_d90_isoautohilimit[] = {
	{"400",		0, 0},
	{"800",		1, 0},
	{"1600",	2, 0},
	{"3200",	3, 0},
	{N_("Hi 1"),	4, 0},
	{N_("Hi 2"),	5, 0},
};
GENERIC8TABLE(Nikon_D90_ISOAutoHiLimit, nikon_d90_isoautohilimit)

static struct deviceproptableu8 nikon_d7100_isoautohilimit[] = {
	{ "200",    0,  0 },
	{ "250",    1,  0 },
	{ "280",    2,  0 },
	{ "320",    3,  0 },
	{ "400",    4,  0 },
	{ "500",    5,  0 },
	{ "560",    6,  0 },
	{ "640",    7,  0 },
	{ "800",    8,  0 },
	{ "1000",   9,  0 },
	{ "1100",   10, 0 },
	{ "1250",   11, 0 },
	{ "1600",   12, 0 },
	{ "2000",   13, 0 },
	{ "2200",   14, 0 },
	{ "2500",   15, 0 },
	{ "3200",   16, 0 },
	{ "4000",   17, 0 },
	{ "4500",   18, 0 },
	{ "5000",   19, 0 },
	{ "6400",   20, 0 },
	{ "Hi 0.3", 21, 0 },
	{ "Hi 0.5", 22, 0 },
	{ "Hi 0.7", 23, 0 },
	{ "Hi 1",   24, 0 },
	{ "Hi 2",   25, 0 },
};
GENERIC8TABLE(Nikon_D7100_ISOAutoHiLimit, nikon_d7100_isoautohilimit)

static struct deviceproptableu8 nikon_manualbracketmode[] = {
	{N_("Flash/speed"),	0, 0},
	{N_("Flash/speed/aperture"),	1, 0},
	{N_("Flash/aperture"),	2, 0},
	{N_("Flash only"),	3, 0},
};
GENERIC8TABLE(Nikon_ManualBracketMode, nikon_manualbracketmode)

static struct deviceproptableu8 nikon_d3s_isoautohilimit[] = {
	{"400",	   0, 0},
	{"500",	   1, 0},
	{"640",	   3, 0},
	{"800",    4, 0},
	{"1000",   5, 0},
	{"1250",   7, 0},
	{"1600",   8, 0},
	{"2000",   9, 0},
	{"2500",  11, 0},
	{"3200",  12, 0},
	{"4000",  13, 0},
	{"5000",  15, 0},
	{"6400",  16, 0},
	{"8000",  17, 0},
	{"10000", 19, 0},
	{"12800", 20, 0},
	{"14400", 21, 0},
	{"20000", 23, 0},
	{"25600", 24, 0},
	{"51200", 25, 0},
	{"102400",26, 0},
};
GENERIC8TABLE(Nikon_D3s_ISOAutoHiLimit, nikon_d3s_isoautohilimit)

#if 0
static struct deviceproptableu8 nikon_d70s_padvpvalue[] = {
	{ "1/125",	0x00, 0 },
	{ "1/60",	0x01, 0 },
	{ "1/30",	0x02, 0 },
	{ "1/15",	0x03, 0 },
	{ "1/8",	0x04, 0 },
	{ "1/4",	0x05, 0 },
	{ "1/2",	0x06, 0 },
	{ "1",		0x07, 0 },
	{ "2",		0x08, 0 },
	{ "4",		0x09, 0 },
	{ "8",		0x0a, 0 },
	{ "15",		0x0b, 0 },
	{ "30",		0x0c, 0 },
};
GENERIC8TABLE(Nikon_D70s_PADVPValue,nikon_d70s_padvpvalue)
#endif

static struct deviceproptableu8 nikon_d90_padvpvalue[] = {
	{ "1/2000",	0x00, 0 },
	{ "1/1600",	0x01, 0 },
	{ "1/1250",	0x02, 0 },
	{ "1/1000",	0x03, 0 },
	{ "1/800",	0x04, 0 },
	{ "1/640",	0x05, 0 },
	{ "1/500",	0x06, 0 },
	{ "1/400",	0x07, 0 },
	{ "1/320",	0x08, 0 },
	{ "1/250",	0x09, 0 },
	{ "1/200",	0x0a, 0 },
	{ "1/160",	0x0b, 0 },
	{ "1/125",	0x0c, 0 },
	{ "1/100",	0x0d, 0 },
	{ "1/80",	0x0e, 0 },
	{ "1/60",	0x0f, 0 },
	{ "1/50",	0x10, 0 },
	{ "1/40",	0x11, 0 },
	{ "1/30",	0x12, 0 },
	{ "1/15",	0x13, 0 },
	{ "1/8",	0x14, 0 },
	{ "1/4",	0x15, 0 },
	{ "1/2",	0x16, 0 },
	{ "1",		0x17, 0 },
};
GENERIC8TABLE(Nikon_D90_PADVPValue,nikon_d90_padvpvalue)

static struct deviceproptableu8 nikon_d7100_padvpvalue[] = {
	{ "1/4000",	0x00, 0 },
	{ "1/3200",	0x01, 0 },
	{ "1/2500",	0x02, 0 },
	{ "1/2000",	0x03, 0 },
	{ "1/1600",	0x04, 0 },
	{ "1/1250",	0x05, 0 },
	{ "1/1000",	0x06, 0 },
	{ "1/800",	0x07, 0 },
	{ "1/640",	0x08, 0 },
	{ "1/500",	0x09, 0 },
	{ "1/400",	0x0a, 0 },
	{ "1/320",	0x0b, 0 },
	{ "1/250",	0x0c, 0 },
	{ "1/200",	0x0d, 0 },
	{ "1/160",	0x0e, 0 },
	{ "1/125",	0x0f, 0 },
	{ "1/100",	0x10, 0 },
	{ "1/80",	0x11, 0 },
	{ "1/60",	0x12, 0 },
	{ "1/50",	0x13, 0 },
	{ "1/40",	0x14, 0 },
	{ "1/30",	0x15, 0 },
	{ "1/15",	0x16, 0 },
	{ "1/8",	0x17, 0 },
	{ "1/4",	0x18, 0 },
	{ "1/2",	0x19, 0 },
	{ "1",		0x1a, 0 },
	{ "Auto",	0x1b, 0 },
};
GENERIC8TABLE(Nikon_D7100_PADVPValue,nikon_d7100_padvpvalue)

static struct deviceproptableu8 nikon_d3s_padvpvalue[] = {
	{ "1/4000",	0x00, 0 },
	{ "1/3200",	0x01, 0 },
	{ "1/2500",	0x02, 0 },
	{ "1/2000",	0x03, 0 },
	{ "1/1600",	0x04, 0 },
	{ "1/1250",	0x05, 0 },
	{ "1/1000",	0x06, 0 },
	{ "1/800",	0x07, 0 },
	{ "1/640",	0x08, 0 },
	{ "1/500",	0x09, 0 },
	{ "1/400",	0x0a, 0 },
	{ "1/320",	0x0b, 0 },
	{ "1/250",	0x0c, 0 },
	{ "1/200",	0x0d, 0 },
	{ "1/160",	0x0e, 0 },
	{ "1/125",	0x0f, 0 },
	{ "1/100",	0x10, 0 },
	{ "1/80",	0x11, 0 },
	{ "1/60",	0x12, 0 },
	{ "1/50",	0x13, 0 },
	{ "1/40",	0x14, 0 },
	{ "1/30",	0x15, 0 },
	{ "1/15",	0x16, 0 },
	{ "1/8",	0x17, 0 },
	{ "1/4",	0x18, 0 },
	{ "1/2",	0x19, 0 },
	{ "1",		0x1a, 0 },
};
GENERIC8TABLE(Nikon_D3s_PADVPValue,nikon_d3s_padvpvalue)

static struct deviceproptableu8 nikon_z6_padvpvalue[] = {
	{ "1/4000",	0x00, 0 },
	{ "1/3200",	0x01, 0 },
	{ "1/2500",	0x02, 0 },
	{ "1/2000",	0x03, 0 },
	{ "1/1600",	0x04, 0 },
	{ "1/1250",	0x05, 0 },
	{ "1/1000",	0x06, 0 },
	{ "1/800",	0x07, 0 },
	{ "1/640",	0x08, 0 },
	{ "1/500",	0x09, 0 },
	{ "1/400",	0x0a, 0 },
	{ "1/320",	0x0b, 0 },
	{ "1/250",	0x0c, 0 },
	{ "1/200",	0x0d, 0 },
	{ "1/160",	0x0e, 0 },
	{ "1/125",	0x0f, 0 },
	{ "1/100",	0x10, 0 },
	{ "1/80",	0x11, 0 },
	{ "1/60",	0x12, 0 },
	{ "1/50",	0x13, 0 },
	{ "1/40",	0x14, 0 },
	{ "1/30",	0x15, 0 },
	{ "1/25",	0x16, 0 },
	{ "1/20",	0x17, 0 },
	{ "1/15",	0x18, 0 },
	{ "1/13",	0x19, 0 },
	{ "1/10",	0x1a, 0 },
	{ "1/8",	0x1b, 0 },
	{ "1/6",	0x1c, 0 },
	{ "1/5",	0x1d, 0 },
	{ "1/4",	0x1e, 0 },
	{ "1/3",	0x1f, 0 },
	{ "1/2.5",	0x20, 0 },
	{ "1/2",	0x21, 0 },
	{ "1/1.6",	0x22, 0 },
	{ "1/1.3",	0x23, 0 },
	{ "1",		0x24, 0 },
	{ "1.3",	0x25, 0 },
	{ "1.6",	0x26, 0 },
	{ "2",		0x27, 0 },
	{ "2.5",	0x28, 0 },
	{ "3",		0x29, 0 },
	{ "4",		0x2a, 0 },
	{ "5",		0x2b, 0 },
	{ "6",		0x2c, 0 },
	{ "8",		0x2d, 0 },
	{ "10",		0x2e, 0 },
	{ "13",		0x2f, 0 },
	{ "15",		0x30, 0 },
	{ "20",		0x31, 0 },
	{ "25",		0x32, 0 },
	{ "30",		0x33, 0 },
	{ N_("auto"),	0x34, 0 },
};
GENERIC8TABLE(Nikon_Z6_PADVPValue,nikon_z6_padvpvalue)

static struct deviceproptableu8 nikon_d90_activedlighting[] = {
	{ N_("Extra high"), 0x00,   0 },
	{ N_("High"),       0x01,   0 },
	{ N_("Normal"),     0x02,   0 },
	{ N_("Low"),        0x03,   0 },
	{ N_("Off"),        0x04,   0 },
	{ N_("Auto"),       0x05,   0 },
};
GENERIC8TABLE(Nikon_D90_ActiveDLighting,nikon_d90_activedlighting)

static struct deviceproptablei8 nikon_d850_activedlighting[] = {
	{ N_("Auto"),		0x00,   0 },
	{ N_("Off"),		0x01,   0 },
	{ N_("Low"),		0x02,   0 },
	{ N_("Normal"),		0x03,   0 },
	{ N_("High"),		0x04,   0 },
	{ N_("Extra high"),	0x05,   0 },
};
GENERICI8TABLE(Nikon_D850_ActiveDLighting,nikon_d850_activedlighting)

static struct deviceproptableu8 nikon_1_compression[] = {
	{ N_("JPEG Normal"),	0x00, PTP_VENDOR_NIKON },
	{ N_("JPEG Fine"),	0x01, PTP_VENDOR_NIKON },
	{ N_("JPEG Basic"),	0x02, PTP_VENDOR_NIKON },
	{ N_("NEF+Fine"),	0x03, PTP_VENDOR_NIKON },
	{ N_("NEF (Raw)"),	0x04, PTP_VENDOR_NIKON }, /* for j5 */
	{ N_("NEF (Raw)"),	0x06, PTP_VENDOR_NIKON }, /* for j3 */
};
GENERIC8TABLE(Nikon_1_Compression,nikon_1_compression)

static struct deviceproptableu8 nikon_d90_compression[] = {
	{ N_("JPEG Basic"),	0x00, PTP_VENDOR_NIKON },
	{ N_("JPEG Normal"),	0x01, PTP_VENDOR_NIKON },
	{ N_("JPEG Fine"),	0x02, PTP_VENDOR_NIKON },
	{ N_("NEF (Raw)"),	0x04, PTP_VENDOR_NIKON },
	{ N_("NEF+Basic"),	0x05, PTP_VENDOR_NIKON },
	{ N_("NEF+Normal"),	0x06, PTP_VENDOR_NIKON },
	{ N_("NEF+Fine"),	0x07, PTP_VENDOR_NIKON },
};
GENERIC8TABLE(Nikon_D90_Compression,nikon_d90_compression)

static struct deviceproptableu8 nikon_d3s_compression[] = {
	{ N_("JPEG Basic"),	0x00, PTP_VENDOR_NIKON },
	{ N_("JPEG Normal"),	0x01, PTP_VENDOR_NIKON },
	{ N_("JPEG Fine"),	0x02, PTP_VENDOR_NIKON },
	{ N_("TIFF (RGB)"),	0x03, PTP_VENDOR_NIKON },
	{ N_("NEF (Raw)"),	0x04, PTP_VENDOR_NIKON },
	{ N_("NEF+Basic"),	0x05, PTP_VENDOR_NIKON },
	{ N_("NEF+Normal"),	0x06, PTP_VENDOR_NIKON },
	{ N_("NEF+Fine"),	0x07, PTP_VENDOR_NIKON },
};
GENERIC8TABLE(Nikon_D3s_Compression,nikon_d3s_compression)

static struct deviceproptableu8 nikon_d40_compression[] = {
	{ N_("JPEG Basic"),  0x00, PTP_VENDOR_NIKON },
	{ N_("JPEG Normal"), 0x01, PTP_VENDOR_NIKON },
	{ N_("JPEG Fine"),   0x02, PTP_VENDOR_NIKON },
	{ N_("NEF (Raw)"),   0x03, PTP_VENDOR_NIKON },
	{ N_("NEF+Basic"),   0x04, PTP_VENDOR_NIKON },
};
GENERIC8TABLE(Nikon_D40_Compression,nikon_d40_compression)

static struct deviceproptableu8 nikon_d850_compression[] = {
	{ N_("JPEG Basic"),  0x00, PTP_VENDOR_NIKON },
	{ N_("JPEG Basic*"), 0x01, PTP_VENDOR_NIKON },
	{ N_("JPEG Normal"), 0x02, PTP_VENDOR_NIKON },
	{ N_("JPEG Normal*"),   0x03, PTP_VENDOR_NIKON },
	{ N_("JPEG Fine"),   0x04, PTP_VENDOR_NIKON },
	{ N_("JPEG Fine*"),   0x05, PTP_VENDOR_NIKON },
	{ N_("TIFF"),   0x06, PTP_VENDOR_NIKON },
	{ N_("NEF (Raw)"),   0x07, PTP_VENDOR_NIKON },
	{ N_("NEF+Basic"),   0x08, PTP_VENDOR_NIKON },
	{ N_("NEF+Basic*"),   0x09, PTP_VENDOR_NIKON },
	{ N_("NEF+Normal"),   0x0A, PTP_VENDOR_NIKON },
	{ N_("NEF+Normal*"),   0x0B, PTP_VENDOR_NIKON },
	{ N_("NEF+Fine"),   0x0C, PTP_VENDOR_NIKON },
	{ N_("NEF+Fine*"),   0x0D, PTP_VENDOR_NIKON },
};
GENERIC8TABLE(Nikon_D850_Compression,nikon_d850_compression)

static struct deviceproptableu8 nikon_d7500_compression[] = {
	{ N_("JPEG Basic"),  0x00, PTP_VENDOR_NIKON },
	{ N_("JPEG Basic*"), 0x01, PTP_VENDOR_NIKON },
	{ N_("JPEG Normal"), 0x02, PTP_VENDOR_NIKON },
	{ N_("JPEG Normal*"),   0x03, PTP_VENDOR_NIKON },
	{ N_("JPEG Fine"),   0x04, PTP_VENDOR_NIKON },
	{ N_("JPEG Fine*"),   0x05, PTP_VENDOR_NIKON },
	{ N_("NEF (Raw)"),   0x07, PTP_VENDOR_NIKON },
	{ N_("NEF+Basic"),   0x08, PTP_VENDOR_NIKON },
	{ N_("NEF+Basic*"),   0x09, PTP_VENDOR_NIKON },
	{ N_("NEF+Normal"),   0x0A, PTP_VENDOR_NIKON },
	{ N_("NEF+Normal*"),   0x0B, PTP_VENDOR_NIKON },
	{ N_("NEF+Fine"),   0x0C, PTP_VENDOR_NIKON },
	{ N_("NEF+Fine*"),   0x0D, PTP_VENDOR_NIKON },
};
GENERIC8TABLE(Nikon_D7500_Compression,nikon_d7500_compression)

static struct deviceproptableu8 compressionsetting[] = {
	{ N_("JPEG Basic"),	0x00, PTP_VENDOR_NIKON },
	{ N_("JPEG Normal"),	0x01, PTP_VENDOR_NIKON },
	{ N_("JPEG Fine"),	0x02, PTP_VENDOR_NIKON },
	{ N_("NEF (Raw)"),	0x04, PTP_VENDOR_NIKON },
	{ N_("NEF+Basic"),	0x05, PTP_VENDOR_NIKON },
	{ N_("NEF+Normal"),	0x06, PTP_VENDOR_NIKON },
	{ N_("NEF+Fine"),	0x07, PTP_VENDOR_NIKON },

	{ N_("Light"),			0x01, PTP_VENDOR_SONY },
	{ N_("Standard"),		0x02, PTP_VENDOR_SONY },
	{ N_("Fine"),			0x03, PTP_VENDOR_SONY },
	{ N_("Extra Fine"),		0x04, PTP_VENDOR_SONY },
	{ N_("RAW"),			0x10, PTP_VENDOR_SONY },
	{ N_("RAW+JPEG (Light)"),	0x11, PTP_VENDOR_SONY },
	{ N_("RAW+JPEG (Std)"),		0x12, PTP_VENDOR_SONY },
	{ N_("RAW+JPEG (Fine)"),	0x13, PTP_VENDOR_SONY },
	{ N_("RAW+JPEG (X.Fine)"),	0x14, PTP_VENDOR_SONY },
	/* HEIF 4:2:0 4:2:2 is not exposed here */
	{ N_("HEIF (Light)"),		0x31, PTP_VENDOR_SONY },
	{ N_("HEIF (Std)"),		0x32, PTP_VENDOR_SONY },
	{ N_("HEIF (Fine)"),		0x33, PTP_VENDOR_SONY },
	{ N_("HEIF (X.Fine)"),		0x34, PTP_VENDOR_SONY },
	{ N_("RAW+HEIF (Light)"),	0x41, PTP_VENDOR_SONY },
	{ N_("RAW+HEIF (Std)"),		0x42, PTP_VENDOR_SONY },
	{ N_("RAW+HEIF (Fine)"),	0x43, PTP_VENDOR_SONY },
	{ N_("RAW+HEIF (X.Fine)"),	0x44, PTP_VENDOR_SONY },
};
GENERIC8TABLE(CompressionSetting,compressionsetting)

static struct deviceproptableu8 sony_300_compression[] = {
	{ N_("RAW"),         0x01, PTP_VENDOR_SONY },
	{ N_("RAW+JPEG"),    0x02, PTP_VENDOR_SONY },
	{ N_("JPEG"),        0x03, PTP_VENDOR_SONY },
};
GENERIC8TABLE(Sony_300_CompressionSetting,sony_300_compression)

static struct deviceproptableu8 sony_300_jpegcompression[] = {
	{ N_("n/a"),         0x00, PTP_VENDOR_SONY },
	{ N_("X.Fine"),      0x01, PTP_VENDOR_SONY },
	{ N_("Fine"),        0x02, PTP_VENDOR_SONY },
	{ N_("Std"),         0x03, PTP_VENDOR_SONY },
	{ N_("Light"),       0x04, PTP_VENDOR_SONY },
};
GENERIC8TABLE(Sony_300_JpegCompressionSetting,sony_300_jpegcompression)

static struct deviceproptableu8 sony_qx_compression[] = {
	{ N_("Standard"),	0x02, 0 },
	{ N_("Fine"),		0x03, 0 },
	{ N_("Extra Fine"),	0x04, 0 },
	{ N_("RAW"),		0x10, 0 },
	{ N_("RAW+JPEG"),	0x13, 0 },
};
GENERIC8TABLE(Sony_QX_Compression,sony_qx_compression)

static struct deviceproptableu8 sony_pc_save_image_size[] = {
	{ N_("Original"), 0x01, 0 },
	{ N_("2M"),       0x02, 0 },
};
GENERIC8TABLE(Sony_PcSaveImageSize, sony_pc_save_image_size)

static struct deviceproptableu8 sony_pc_save_image_format[] = {
	{ N_("Disabled"),     0x00, 0 },
	{ N_("RAW & JPEG"),   0x01, 0 },
	{ N_("JPEG Only"),    0x02, 0 },
	{ N_("RAW Only"),     0x03, 0 },
	{ N_("RAW & HEIF"),   0x04, 0 },
	{ N_("HEIF Only"),    0x05, 0 }
};
GENERIC8TABLE(Sony_PcSaveImageFormat, sony_pc_save_image_format)

static struct deviceproptableu8 sony_sensorcrop[] = {
	{ N_("Off"),	0x01, 0 },
	{ N_("On"),	0x02, 0 },
};
GENERIC8TABLE(Sony_SensorCrop,sony_sensorcrop)

static struct deviceproptableu8 sony_liveviewsettingeffect[] = {
	{ N_("On"),	0x01, 0 },
	{ N_("Off"),	0x02, 0 },
};
GENERIC8TABLE(Sony_LiveViewSettingEffect,sony_liveviewsettingeffect)

static struct deviceproptableu8 sony_image_stabilization[] = {
	{ N_("Off"),	0x01, 0 },
	{ N_("On"),	0x02, 0 },
};
GENERIC8TABLE(Sony_ImageStabilization,sony_image_stabilization)

static struct deviceproptableu8 sony_shutter_lag_timing[] = {
	{ N_("Off"),		0x01, 0 },
	{ N_("Stable")	,	0x02, 0 },
	{ N_("Fastest"),	0x03, 0 },
};
GENERIC8TABLE(Sony_ShutterLagTiming,sony_shutter_lag_timing)

static struct deviceproptableu8 sony_focus_indication[] = {
	{ N_("Unlock"),					0x01, 0 },
	{ N_("Focus Locked"),				0x02, 0 },
	{ N_("No Focus - Low Contrast"),		0x03, 0 },
	{ N_("Tracking Acquire"),			0x05, 0 },
	{ N_("Tracking Focused"),			0x06, 0 },
	{ N_("Tracking No Focus - Low Contrast"),	0x07, 0 },
	{ N_("Unpause"),				0x08, 0 },
	{ N_("Pause"),					0x09, 0 },
};
GENERIC8TABLE(Sony_FocusIndication,sony_focus_indication)

static struct deviceproptableu8 sony_shutter_type[] = {
	{ N_("Auto"),		0x01, 0 },
	{ N_("Mechanical"),	0x02, 0 },
	{ N_("Electronic"),	0x03, 0 },
};
GENERIC8TABLE(Sony_ShutterType,sony_shutter_type)

static struct deviceproptableu8 sony_silent_mode[] = {
	{ N_("Off"),	0x01, 0 },
	{ N_("On"),	0x02, 0 },
};
GENERIC8TABLE(Sony_SilentMode,sony_silent_mode)

static struct deviceproptableu8 sony_drange_optimizer[] = {
	{ N_("Off"),		0x01, 0 },
	{ N_("DRO"),		0x02, 0 },
	{ N_("DRO+"),		0x10, 0 },
	{ N_("DRO Lv1"),	0x11, 0 },
	{ N_("DRO Lv2"),	0x12, 0 },
	{ N_("DRO Lv3"),	0x13, 0 },
	{ N_("DRO Lv4"),	0x14, 0 },
	{ N_("DRO Lv5"),	0x15, 0 },
	{ N_("DRO Auto"),	0x1F, 0 },
	{ N_("HDR Auto"),	0x20, 0 },
	{ N_("HDR 1.0Ev"),	0x21, 0 },
	{ N_("HDR 2.0Ev"),	0x22, 0 },
	{ N_("HDR 3.0Ev"),	0x23, 0 },
	{ N_("HDR 4.0Ev"),	0x24, 0 },
	{ N_("HDR 5.0Ev"),	0x25, 0 },
	{ N_("HDR 6.0Ev"),	0x26, 0 }
};
GENERIC8TABLE(Sony_DRangeOptimizer,sony_drange_optimizer)

/* Sony specific, we need to wait for it settle (around 1 second), otherwise we get trouble later on */
static int
_put_Sony_CompressionSetting(CONFIG_PUT_ARGS) {
	PTPParams		*params = &(camera->pl->params);
	GPContext 		*context = ptp_context_get (params->data);
	int 			ret;
	PTPDevicePropDesc	dpd2;
	time_t			start,end;

	ret = _put_CompressionSetting(CONFIG_PUT_NAMES);
	if (ret != GP_OK) return ret;
	start = time(NULL);
	C_PTP_REP (ptp_generic_setdevicepropvalue (params, PTP_DPC_CompressionSetting, propval, PTP_DTC_UINT8));
	while (1) {
		C_PTP_REP (ptp_sony_getalldevicepropdesc (params));
		C_PTP_REP (ptp_generic_getdevicepropdesc (params, PTP_DPC_CompressionSetting, &dpd2));
		if (dpd2.CurrentValue.u8 == propval->u8)
			break;
		end = time(NULL);
		if (end-start >= 2) {
			GP_LOG_E("failed to change variable to %d (current %d)\n", propval->u8, dpd2.CurrentValue.u8);
			break;
		}
	}
	*alreadyset = 1;
	return GP_OK;
}

static struct deviceproptableu16 canon_eos_highisonr[] = {
	/* 6d values */
	{ N_("Off"),		0, 0 },
	{ N_("Low"),		1, 0 },
	{ N_("Normal"),		2, 0 },
	{ N_("High"),		3, 0 },
	{ N_("Multi-Shot"),	4, 0 },
};

GENERIC16TABLE(Canon_EOS_HighIsoNr,canon_eos_highisonr)

static struct deviceproptableu8 nikon_d90_highisonr[] = {
	{ N_("Off"),	0, 0 },
	{ N_("Low"),	1, 0 },
	{ N_("Normal"),	2, 0 },
	{ N_("High"),	3, 0 },
};
GENERIC8TABLE(Nikon_D90_HighISONR,nikon_d90_highisonr)

static struct deviceproptableu8 nikon_1_highisonr[] = {
	{ N_("On"),	0, 0 },
	{ N_("Off"),	3, 0 },
};
GENERIC8TABLE(Nikon_1_HighISONR,nikon_1_highisonr)

static struct deviceproptableu8 nikon_d90_meterofftime[] = {
	{ N_("4 seconds"),	0x00, 0 },
	{ N_("6 seconds"),	0x01, 0 },
	{ N_("8 seconds"),	0x02, 0 },
	{ N_("16 seconds"),	0x03, 0 },
	{ N_("30 seconds"),	0x04, 0 },
	{ N_("1 minute"),	0x05, 0 },
	{ N_("5 minutes"),	0x06, 0 },
	{ N_("10 minutes"),	0x07, 0 },
	{ N_("30 minutes"),	0x08, 0 },
};
GENERIC8TABLE(Nikon_D90_MeterOffTime,nikon_d90_meterofftime)


static struct deviceproptableu8 nikon_rawcompression[] = {
	{ N_("Lossless"),	0x00, 0 },
	{ N_("Lossy"),		0x01, 0 },
	{ N_("High Efficiency*"),0x03, 0 },
	{ N_("High Efficiency"),0x04, 0 },
};
GENERIC8TABLE(Nikon_RawCompression,nikon_rawcompression)

static struct deviceproptableu16 fuji_rawcompression[] = {
	{ N_("Uncompressed"),		0x0001, 0 },
	{ N_("Lossless compressed"),	0x0002, 0 },
	{ N_("Compressed"),		0x0003, 0 },
};
GENERIC16TABLE(Fuji_RawCompression,fuji_rawcompression)

static struct deviceproptableu8 nikon_d3s_jpegcompressionpolicy[] = {
	{ N_("Size Priority"),	0x00, 0 },
	{ N_("Optimal quality"),0x01, 0 },
};
GENERIC8TABLE(Nikon_D3s_JPEGCompressionPolicy,nikon_d3s_jpegcompressionpolicy)

static struct deviceproptableu8 nikon_d3s_flashsyncspeed[] = {
	{ N_("1/250s (Auto FP)"),	0x00, 0 },
	{ N_("1/250s"),			0x01, 0 },
	{ N_("1/200s"),			0x02, 0 },
	{ N_("1/160s"),			0x03, 0 },
	{ N_("1/125s"),			0x04, 0 },
	{ N_("1/100s"),			0x05, 0 },
	{ N_("1/80s"),			0x06, 0 },
	{ N_("1/60s"),			0x07, 0 },
};
GENERIC8TABLE(Nikon_D3s_FlashSyncSpeed,nikon_d3s_flashsyncspeed)

static struct deviceproptableu8 nikon_d7100_flashsyncspeed[] = {
	{ N_("1/320s (Auto FP)"),	0x00, 0 },
	{ N_("1/250s (Auto FP)"),	0x01, 0 },
	{ N_("1/250s"),			0x02, 0 },
	{ N_("1/200s"),			0x03, 0 },
	{ N_("1/160s"),			0x04, 0 },
	{ N_("1/125s"),			0x05, 0 },
	{ N_("1/100s"),			0x06, 0 },
	{ N_("1/80s"),			0x07, 0 },
	{ N_("1/60s"),			0x08, 0 },
};
GENERIC8TABLE(Nikon_D7100_FlashSyncSpeed,nikon_d7100_flashsyncspeed)

static struct deviceproptableu8 nikon_d3s_afcmodepriority[] = {
	{ N_("Release"),	0x00, 0 },
	{ N_("Release + Focus"),0x01, 0 },
	{ N_("Focus"),		0x02, 0 },
};
GENERIC8TABLE(Nikon_D3s_AFCModePriority,nikon_d3s_afcmodepriority)

static struct deviceproptableu8 nikon_d3s_afsmodepriority[] = {
	{ N_("Release"),	0x00, 0 },
	{ N_("Focus"),		0x01, 0 },
};
GENERIC8TABLE(Nikon_D3s_AFSModePriority,nikon_d3s_afsmodepriority)

static struct deviceproptableu8 nikon_d3s_dynamicafarea[] = {
	{ N_("9 points"),	0x00, 0 },
	{ N_("21 points"),	0x01, 0 },
	{ N_("51 points"),	0x02, 0 },
	{ N_("51 points (3D)"),	0x03, 0 },
};
GENERIC8TABLE(Nikon_D3s_DynamicAFArea,nikon_d3s_dynamicafarea)

static struct deviceproptableu8 nikon_d3s_aflockon[] = {
	{ N_("5 (Long)"),	0x00, 0 },
	{ N_("4"),		0x01, 0 },
	{ N_("3 (Normal)"),	0x02, 0 },
	{ N_("2"),		0x03, 0 },
	{ N_("1 (Short)"),	0x04, 0 },
	{ N_("Off"),		0x05, 0 },
};
GENERIC8TABLE(Nikon_D3s_AFLockOn,nikon_d3s_aflockon)

static struct deviceproptableu8 nikon_d3s_afactivation[] = {
	{ N_("Shutter/AF-ON"),	0x00, 0 },
	{ N_("AF-ON"),		0x01, 0 },
};
GENERIC8TABLE(Nikon_D3s_AFActivation,nikon_d3s_afactivation)

static struct deviceproptableu8 nikon_d3s_afareapoint[] = {
	{ N_("AF51"),	0x00, 0 },
	{ N_("AF11"),	0x01, 0 },
};
GENERIC8TABLE(Nikon_D3s_AFAreaPoint,nikon_d3s_afareapoint)

static struct deviceproptableu8 nikon_d3s_normalafon[] = {
	{ N_("AF-ON"),		0x00, 0 },
	{ N_("AE/AF lock"),	0x01, 0 },
	{ N_("AE lock only"),	0x02, 0 },
	{ N_("AE lock (Reset on release)"),	0x03, 0 },
	{ N_("AE lock (Hold)"),	0x04, 0 },
	{ N_("AF lock only"),	0x05, 0 },
};
GENERIC8TABLE(Nikon_D3s_NormalAFOn,nikon_d3s_normalafon)

static struct deviceproptableu8 nikon_d3s_flashshutterspeed[] = {
	{ N_("1/60s"),  0x00,   0 },
	{ N_("1/30s"),  0x01,   0 },
	{ N_("1/15s"),  0x02,   0 },
	{ N_("1/8s"),   0x03,   0 },
	{ N_("1/4s"),   0x04,   0 },
	{ N_("1/2s"),   0x05,   0 },
	{ N_("1s"),     0x06,   0 },
	{ N_("2s"),     0x07,   0 },
	{ N_("4s"),     0x08,   0 },
	{ N_("8s"),     0x09,   0 },
	{ N_("15s"),    0x0a,   0 },
	{ N_("30s"),    0x0b,   0 },
};
GENERIC8TABLE(Nikon_D3s_FlashShutterSpeed,nikon_d3s_flashshutterspeed)

static struct deviceproptableu8 nikon_d90_shootingspeed[] = {
	{ N_("4 fps"),	0x00, 0 },
	{ N_("3 fps"),	0x01, 0 },
	{ N_("2 fps"),	0x02, 0 },
	{ N_("1 fps"),	0x03, 0 },
};
GENERIC8TABLE(Nikon_D90_ShootingSpeed,nikon_d90_shootingspeed)

static struct deviceproptableu8 nikon_d7100_shootingspeed[] = {
	{ N_("6 fps"),	0x00, 0 },
	{ N_("5 fps"),	0x01, 0 },
	{ N_("4 fps"),	0x02, 0 },
	{ N_("3 fps"),	0x03, 0 },
	{ N_("2 fps"),	0x04, 0 },
	{ N_("1 fps"),	0x05, 0 },
};
GENERIC8TABLE(Nikon_D7100_ShootingSpeed,nikon_d7100_shootingspeed)

static struct deviceproptableu8 nikon_d3s_shootingspeed[] = {
	{ N_("9 fps"),	0x00, 0 },
	{ N_("8 fps"),	0x01, 0 },
	{ N_("7 fps"),	0x02, 0 },
	{ N_("6 fps"),	0x03, 0 },
	{ N_("5 fps"),	0x04, 0 },
	{ N_("4 fps"),	0x05, 0 },
	{ N_("3 fps"),	0x06, 0 },
	{ N_("2 fps"),	0x07, 0 },
	{ N_("1 fps"),	0x08, 0 },
};
GENERIC8TABLE(Nikon_D3s_ShootingSpeed,nikon_d3s_shootingspeed)

static struct deviceproptableu8 nikon_d850_shootingspeed[] = {
	{ N_("8 fps"),	0x01, 0 },
	{ N_("7 fps"),	0x02, 0 },
	{ N_("6 fps"),	0x03, 0 },
	{ N_("5 fps"),	0x04, 0 },
	{ N_("4 fps"),	0x05, 0 },
	{ N_("3 fps"),	0x06, 0 },
	{ N_("2 fps"),	0x07, 0 },
	{ N_("1 fps"),	0x08, 0 },
};
GENERIC8TABLE(Nikon_D850_ShootingSpeed,nikon_d850_shootingspeed)

static struct deviceproptableu8 nikon_d3s_shootingspeedhigh[] = {
	{ N_("11 fps"),	0x00, 0 },
	{ N_("10 fps"),	0x01, 0 },
	{ N_("9 fps"),	0x02, 0 },
};
GENERIC8TABLE(Nikon_D3s_ShootingSpeedHigh,nikon_d3s_shootingspeedhigh)

static struct deviceproptableu8 nikon_d7000_funcbutton[] = {
	{ N_("Unassigned"),			0x00, 0 },/* unselectable */
	{ N_("Preview"),			0x01, 0 },
	{ N_("FV lock"),			0x02, 0 },
	{ N_("AE/AF lock"),			0x03, 0 },
	{ N_("AE lock only"),			0x04, 0 },
	{ N_("Invalid"),			0x05, 0 },/* unselectable */
	{ N_("AE lock (hold)"),			0x06, 0 },
	{ N_("AF lock only"),			0x07, 0 },
	{ N_("Flash off"),			0x08, 0 },
	{ N_("Bracketing burst"),		0x09, 0 },
	{ N_("Matrix metering"),		0x0a, 0 },
	{ N_("Center-weighted metering"),	0x0b, 0 },
	{ N_("Spot metering"),			0x0c, 0 },
	{ N_("Playback"),			0x0d, 0 },
	{ N_("Access top item in MY MENU"),	0x0e, 0 },
	{ N_("+NEF (RAW)"),			0x0f, 0 },
	{ N_("Framing grid"),			0x10, 0 },
	{ N_("Active D-Lighting"),		0x11, 0 },
	{ N_("1 step spd/aperture"),		0x12, 0 },
	{ N_("Choose non-CPU lens number"),	0x13, 0 },
	{ N_("Viewfinder virtual horizont"),	0x14, 0 },
	{ N_("Start movie recording"),		0x15, 0 },
};
GENERIC8TABLE(Nikon_D7000_FuncButton,nikon_d7000_funcbutton)

static struct deviceproptableu8 nikon_menus_and_playback[] = {
	{ N_("Off"),				0x0, 0 },
	{ N_("On"),				0x1, 0 },
	{ N_("On (image review excluded)"),	0x2, 0 },
};
GENERIC8TABLE(Nikon_MenusAndPlayback,nikon_menus_and_playback)

static struct deviceproptableu8 nikon_vignettecorrection[] = {
	{ N_("High"),		0x0, 0 },
	{ N_("Normal"),		0x1, 0 },
	{ N_("Moderate"),	0x2, 0 },
	{ N_("Off"),		0x3, 0 },
};
GENERIC8TABLE(Nikon_VignetteCorrection,nikon_vignettecorrection)

static struct deviceproptableu8 nikon_hdmidatadepth[] = {
	{ "8",		0x0, 0 },
	{ "10",		0x1, 0 },
};
GENERIC8TABLE(Nikon_HDMIDataDepth,nikon_hdmidatadepth)

static struct deviceproptableu8 nikon_facedetection[] = {
	{ N_("Off"),				0x0, 0 },
	{ N_("Face detection"),			0x1, 0 },
	{ N_("Face and pupil detection"),	0x2, 0 },
	{ N_("Animal detection"),		0x3, 0 },
};
GENERIC8TABLE(Nikon_FaceDetection,nikon_facedetection)

static struct deviceproptableu32 canon_eos_movieservoaf[] = {
	{ N_("Off"),	0x0, 0 },
	{ N_("On"),	0x1, 0 },
};
GENERIC32TABLE(Canon_EOS_MovieServoAF,canon_eos_movieservoaf)

static struct deviceproptableu16 olympus_whitebalanceadjust[] = {
	{"-7",	65529, 0},
	{"-6",	65530, 0},
	{"-5",	65531, 0},
	{"-4",	65532, 0},
	{"-3",	65533, 0},
	{"-2",	65534, 0},
	{"-1",	65535, 0},
	{"0",	0, 0},
	{"1",	1, 0},
	{"2",	2, 0},
	{"3",	3, 0},
	{"4",	4, 0},
	{"5",	5, 0},
	{"6",	6, 0},
	{"7",	7, 0},
};
GENERIC16TABLE(Olympus_WhiteBalanceAdjust, olympus_whitebalanceadjust)

static int
_get_BatteryLevel(CONFIG_GET_ARGS) {
	unsigned char value_float , start, end;
	char	buffer[20];

	if (dpd->DataType != PTP_DTC_UINT8)
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);

	if (dpd->FormFlag == PTP_DPFF_Enumeration) {
		unsigned int i, highest = 0, factor = 1;

		gp_widget_set_name (*widget, menu->name);

		/* This is for Canon ... they have enums  [0,1,2,3] and [0,25,50,75,100] .. For the 0-3 enum, multiply by 33 */
		for (i=0;i<dpd->FORM.Enum.NumberOfValues;i++) {
			if (dpd->FORM.Enum.SupportedValue[i].u8 > highest)
				highest = dpd->FORM.Enum.SupportedValue[i].u8;
		}
		if (highest == 3) factor = 33;

		sprintf (buffer, "%d%%", dpd->CurrentValue.u8 * factor);
		return gp_widget_set_value(*widget, buffer);
	}
	if (dpd->FormFlag == PTP_DPFF_Range) {
		gp_widget_set_name (*widget, menu->name);
		start = dpd->FORM.Range.MinValue.u8;
		end = dpd->FORM.Range.MaxValue.u8;
		value_float = dpd->CurrentValue.u8;
		if (0 == end - start + 1) {
			/* avoid division by 0 */
			sprintf (buffer, "broken");
		} else {
			sprintf (buffer, "%d%%", (int)((value_float-start+1)*100/(end-start+1)));
		}
		return gp_widget_set_value(*widget, buffer);
	}
	/* Enumeration is also valid on EOS, but this will be just be the % value */
	sprintf (buffer, "%d%%", dpd->CurrentValue.u8);
	return gp_widget_set_value(*widget, buffer);
}

static int
_get_SONY_BatteryLevel(CONFIG_GET_ARGS) {
	unsigned char value_float , start, end;
	char	buffer[20];

	if (dpd->DataType != PTP_DTC_INT8)
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);

	if (dpd->FormFlag == PTP_DPFF_Range) {
		gp_widget_set_name (*widget, menu->name);
		start = dpd->FORM.Range.MinValue.i8;
		if (dpd->FORM.Range.MinValue.i8 == -1)
			start = 0; /* -1 might be special for unknown? */
		else
			start = dpd->FORM.Range.MinValue.i8;
		end = dpd->FORM.Range.MaxValue.i8;
		value_float = dpd->CurrentValue.i8;
		if (0 == end - start + 1) {
			/* avoid division by 0 */
			sprintf (buffer, "broken");
		} else {
			sprintf (buffer, "%d%%", (int)((value_float-start+1)*100/(end-start+1)));
		}
		return gp_widget_set_value(*widget, buffer);
	}
	/* Enumeration is also valid on EOS, but this will be just be the % value */
	if (dpd->CurrentValue.i8 == -1)
		sprintf (buffer, _("Unknown"));
	else
		sprintf (buffer, "%d%%", dpd->CurrentValue.i8);
	return gp_widget_set_value(*widget, buffer);
}

static int
_get_Canon_EOS_BatteryLevel(CONFIG_GET_ARGS) {
	if (dpd->DataType != PTP_DTC_UINT16)
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	switch (dpd->CurrentValue.u16) {
	case 0: gp_widget_set_value(*widget, _("Low")); break;
	case 1: gp_widget_set_value(*widget, _("50%")); break;
	case 2: gp_widget_set_value(*widget, _("100%")); break;
	case 4: gp_widget_set_value(*widget, _("75%")); break;
	case 5: gp_widget_set_value(*widget, _("25%")); break;
	default: gp_widget_set_value(*widget, _("Unknown value")); break;
	}
	return (GP_OK);
}

static int
_get_Canon_EOS_StorageID(CONFIG_GET_ARGS) {
	char buf[16];

	if (dpd->DataType != PTP_DTC_UINT32)
		return GP_ERROR;
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	sprintf(buf,"%08x",dpd->CurrentValue.u32);
	gp_widget_set_value(*widget, buf);
	return GP_OK;
}

static int
_put_Canon_EOS_StorageID(CONFIG_PUT_ARGS) {
	char		*val = NULL;
	unsigned int	x = 0;

	CR (gp_widget_get_value(widget, &val));
	if (!sscanf(val,"%x",&x))
		return GP_ERROR_BAD_PARAMETERS;
	propval->u32 = x;
	return GP_OK;
}


static int
_get_UINT32_as_time(CONFIG_GET_ARGS) {
	time_t	camtime;

	gp_widget_new (GP_WIDGET_DATE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	camtime = dpd->CurrentValue.u32;
	gp_widget_set_value (*widget,&camtime);
	return (GP_OK);
}

static int
_put_UINT32_as_time(CONFIG_PUT_ARGS) {
	time_t	camtime;

	camtime = 0;
	CR (gp_widget_get_value (widget,&camtime));
	propval->u32 = camtime;
	return (GP_OK);
}

static int
_get_UINT32_as_localtime(CONFIG_GET_ARGS) {
	time_t	camtime;
	struct	tm *ptm;

	gp_widget_new (GP_WIDGET_DATE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	camtime = dpd->CurrentValue.u32;
	/* hack to convert from local time on camera to utc */
	ptm = gmtime(&camtime);
	ptm->tm_isdst = -1;
	camtime = mktime (ptm);
	gp_widget_set_value (*widget,&camtime);
	return (GP_OK);
}

static int
_put_UINT32_as_localtime(CONFIG_PUT_ARGS) {
	time_t	camtime,newcamtime;
	struct	tm *ptm;
#if HAVE_SETENV
	char	*tz;
#endif

	camtime = 0;
	CR (gp_widget_get_value (widget, &camtime));
	ptm = localtime(&camtime);

#if HAVE_SETENV
	tz = getenv("TZ");
	if (tz)
		C_MEM (tz = strdup(tz));
	setenv("TZ", "", 1);
	tzset();
#endif
	newcamtime = mktime(ptm);
#if HAVE_SETENV
	if (tz) {
		setenv("TZ", tz, 1);
		free(tz);
	} else
		unsetenv("TZ");
	tzset();
#endif

	propval->u32 = newcamtime;
	return (GP_OK);
}

static int
_get_Canon_SyncTime(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	return (GP_OK);
}

static int
_put_Canon_SyncTime(CONFIG_PUT_ARGS) {
	/* Just set the time if the entry changes. */
	propval->u32 = time(NULL);
	return (GP_OK);
}

static int
_get_Nikon_AFDrive(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	return (GP_OK);
}

static int
_put_Nikon_AFDrive(CONFIG_PUT_ARGS) {
	PTPParams	*params = &(camera->pl->params);
	GPContext 	*context = ptp_context_get (params->data);

	if (!ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_AfDrive))
		return (GP_ERROR_NOT_SUPPORTED);

	C_PTP (ptp_nikon_afdrive (&camera->pl->params));
	/* wait at most 5 seconds for focusing currently */
	C_PTP_REP (nikon_wait_busy (params, 10, 5000));
	/* this can return PTP_RC_OK or PTP_RC_NIKON_OutOfFocus */
	return GP_OK;
}

static int
_get_Nikon_ChangeAfArea(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);

	gp_widget_set_value (*widget,"0x0");
	return (GP_OK);
}

static int
_put_Nikon_ChangeAfArea(CONFIG_PUT_ARGS) {
	uint16_t	ret;
	char		*val;
	int		x,y;
	PTPParams	*params = &(camera->pl->params);
	GPContext 	*context = ptp_context_get (params->data);

	CR (gp_widget_get_value(widget, &val));

	C_PARAMS (2 == sscanf(val, "%dx%d", &x, &y));

	ret = ptp_nikon_changeafarea (&camera->pl->params, x, y);
	if (ret == PTP_RC_NIKON_NotLiveView) {
		gp_context_error (context, _("Nikon changeafarea works only in LiveView mode."));
		return GP_ERROR;
	}

	C_PTP_MSG (ret, "Nikon changeafarea failed");
#if 0
	int		tries = 0;
	/* wait at most 5 seconds for focusing currently */
	while (PTP_RC_DeviceBusy == (ret = ptp_nikon_device_ready(&camera->pl->params))) {
		tries++;
		if (tries == 500)
			return GP_ERROR_CAMERA_BUSY;
		usleep(10*1000);
	}
	/* this can return PTP_RC_OK or PTP_RC_NIKON_OutOfFocus */
	if (ret == PTP_RC_NIKON_OutOfFocus)
		gp_context_error (context, _("Nikon autofocus drive did not focus."));
#endif
	return translate_ptp_result (ret);
}

static int
_get_Canon_EOS_AFDrive(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	return (GP_OK);
}

static int
_put_Canon_EOS_AFDrive(CONFIG_PUT_ARGS) {
	int		val;
	PTPParams	*params = &(camera->pl->params);

	if (!ptp_operation_issupported(params, PTP_OC_CANON_EOS_DoAf))
		return (GP_ERROR_NOT_SUPPORTED);

	CR (gp_widget_get_value(widget, &val));
	if (val)
		C_PTP (ptp_canon_eos_afdrive (params));
	else
		C_PTP (ptp_canon_eos_afcancel (params));
	/* Get the next set of event data */
	C_PTP (ptp_check_eos_events (params));
	return GP_OK;
}

static int
_get_Canon_EOS_AFCancel(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	return (GP_OK);
}

static int
_put_Canon_EOS_AFCancel(CONFIG_PUT_ARGS) {
	PTPParams *params = &(camera->pl->params);

	if (!ptp_operation_issupported(params, PTP_OC_CANON_EOS_AfCancel))
		return (GP_ERROR_NOT_SUPPORTED);

	C_PTP (ptp_canon_eos_afcancel (params));
	/* Get the next set of event data */
	C_PTP (ptp_check_eos_events (params));
	return GP_OK;
}

static int
_get_Nikon_MFDrive(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);

	gp_widget_set_range(*widget, -32767.0, 32767.0, 1.0);
	return (GP_OK);
}

static int
_put_Nikon_MFDrive(CONFIG_PUT_ARGS) {
	uint16_t	ret;
	float		val;
	unsigned int	xval, flag;
	PTPParams	*params = &(camera->pl->params);
	GPContext 	*context = ptp_context_get (params->data);

	if (!ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_MfDrive))
		return (GP_ERROR_NOT_SUPPORTED);
	gp_widget_get_value(widget, &val);

	if (val<0) {
		xval = -val;
		flag = 0x1;
	} else {
		xval = val;
		flag = 0x2;
	}
	if (!xval) xval = 1;
	ret = LOG_ON_PTP_E (ptp_nikon_mfdrive (&camera->pl->params, flag, xval));
	if (ret == PTP_RC_NIKON_NotLiveView) {
		gp_context_error (context, _("Nikon manual focus works only in LiveView mode."));
		return GP_ERROR;
	}
	if (ret != PTP_RC_OK)
		return translate_ptp_result(ret);

	/* The mf drive operation has started ... wait for it to
	 * finish. */
	ret = LOG_ON_PTP_E (nikon_wait_busy (&camera->pl->params, 20, 1000));
	if (ret == PTP_RC_NIKON_MfDriveStepEnd) {
		gp_context_error (context, _("Nikon manual focus at limit."));
		return GP_ERROR_CAMERA_ERROR;
	}
	if (ret == PTP_RC_NIKON_MfDriveStepInsufficiency) {
		gp_context_error (context, _("Nikon manual focus stepping too small."));
		return GP_ERROR_CAMERA_ERROR;
	}
	return translate_ptp_result(ret);
}

static int
_get_Nikon_ControlMode(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	gp_widget_set_value(*widget, "0");
	return (GP_OK);
}

static int
_put_Nikon_ControlMode(CONFIG_PUT_ARGS) {
	PTPParams *params = &(camera->pl->params);
	char*		val;
	unsigned int	xval = 0;

	if (!ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_ChangeCameraMode))
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_get_value(widget, &val);

	if (!sscanf(val,"%d",&xval))
		return GP_ERROR;

	C_PTP (ptp_nikon_changecameramode (&camera->pl->params, xval));
	params->controlmode = xval;
	return GP_OK;
}

static int
_get_Nikon_ApplicationMode2(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	gp_widget_set_value(*widget, "0");
	return (GP_OK);
}

static int
_put_Nikon_ApplicationMode2(CONFIG_PUT_ARGS) {
	PTPParams *params = &(camera->pl->params);
	char*		val;
	unsigned int	xval = 0;

	if (!ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_ChangeApplicationMode))
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_get_value(widget, &val);

	if (!sscanf(val,"%d",&xval))
		return GP_ERROR;

	C_PTP (ptp_nikon_changeapplicationmode (&camera->pl->params, xval));
	return GP_OK;
}

static int
_get_Canon_EOS_RemoteRelease(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);

	gp_widget_add_choice (*widget, _("None"));
	gp_widget_add_choice (*widget, _("Press Half AF"));
	gp_widget_add_choice (*widget, _("Press Full AF"));
	gp_widget_add_choice (*widget, _("Press Half MF"));
	gp_widget_add_choice (*widget, _("Press Full MF"));
	gp_widget_add_choice (*widget, _("Release Half"));
	gp_widget_add_choice (*widget, _("Release Full"));
	gp_widget_add_choice (*widget, _("Release"));
	gp_widget_set_value (*widget, _("None"));
	return (GP_OK);
}

/* ptp_canon_eos_remotereleaseon:
 *   first parameter: 1 == half press, 2 == full press, 3 == half+full press in one go
 *   second parameter: 0 == AF, 1 == MF
 *
 * Typical use cases:
 *  - take picture with AF: "Press Full AF" -> "Release"
 *  - take picture without AF: "Press Full MF" -> "Release"
 *  - only perform a AF cycle: "Press Half AF" -> "Release"
 * */

static int
_put_Canon_EOS_RemoteRelease(CONFIG_PUT_ARGS) {
	const char*	val;
	PTPParams	*params = &(camera->pl->params);
	GPContext 	*context = ptp_context_get (params->data);

	if (!ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn))
		return (GP_ERROR_NOT_SUPPORTED);

	/* If someone has set the capture target between */
	CR (camera_canon_eos_update_capture_target( camera, context, -1 ));

	gp_widget_get_value(widget, &val);

	if (!strcmp (val, _("None"))) {
		return GP_OK;
	} else if (!strcmp (val, _("Press Half AF"))) {
		C_PTP (ptp_canon_eos_remotereleaseon (params, 1, 0));
	} else if (!strcmp (val, _("Press Full AF"))) {
		C_PTP (ptp_canon_eos_remotereleaseon (params, 3, 0));
	} else if (!strcmp (val, _("Press Half MF"))) {
		C_PTP (ptp_canon_eos_remotereleaseon (params, 1, 1));
	} else if (!strcmp (val, _("Press Full MF"))) {
		C_PTP (ptp_canon_eos_remotereleaseon (params, 3, 1));
	} else if (!strcmp (val, _("Release Half"))) {
		C_PTP (ptp_canon_eos_remotereleaseoff (params, 1));
	} else if (!strcmp (val, _("Release Full"))) {
		C_PTP (ptp_canon_eos_remotereleaseoff (params, 2));
	} else if (!strcmp (val, _("Release"))) {
		C_PTP (ptp_canon_eos_remotereleaseoff (params, 3));
	} else {
		GP_LOG_D ("Unknown value %s", val);
		return GP_ERROR_NOT_SUPPORTED;
	}

	/* Get the next set of event data */
	C_PTP (ptp_check_eos_events (params));
	return GP_OK;
}

static int
_get_Canon_EOS_ContinousAF(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);

	gp_widget_add_choice (*widget, _("Off"));
	gp_widget_add_choice (*widget, _("On"));
	switch (dpd->CurrentValue.u32) {
	case 0: gp_widget_set_value (*widget, _("Off")); break;
	case 1: gp_widget_set_value (*widget, _("On")); break;
	default: {
		char buf[200];
		sprintf(buf,"Unknown value 0x%08x", dpd->CurrentValue.u32);
		gp_widget_set_value (*widget, buf);
		break;
	}
	}
	return GP_OK;
}

static int
_put_Canon_EOS_ContinousAF(CONFIG_PUT_ARGS) {
	char *val;
	unsigned int ival;

	CR(gp_widget_get_value (widget, &val));
	if (!strcmp(val,_("Off"))) { propval->u32 = 0; return GP_OK; }
	if (!strcmp(val,_("On"))) { propval->u32 = 1; return GP_OK; }
	if (!sscanf(val,"Unknown value 0x%08x",&ival))
		return GP_ERROR_BAD_PARAMETERS;
	propval->u32 = ival;
	return GP_OK;
}

static int
_get_Canon_EOS_MFDrive(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);

	gp_widget_add_choice (*widget, _("Near 1"));
	gp_widget_add_choice (*widget, _("Near 2"));
	gp_widget_add_choice (*widget, _("Near 3"));
	gp_widget_add_choice (*widget, _("None"));
	gp_widget_add_choice (*widget, _("Far 1"));
	gp_widget_add_choice (*widget, _("Far 2"));
	gp_widget_add_choice (*widget, _("Far 3"));

	gp_widget_set_value (*widget, _("None"));
	return (GP_OK);
}

static int
_put_Canon_EOS_MFDrive(CONFIG_PUT_ARGS) {
	const char*	val;
	unsigned int	xval;
	PTPParams *params = &(camera->pl->params);

	if (!ptp_operation_issupported(params, PTP_OC_CANON_EOS_DriveLens))
		return (GP_ERROR_NOT_SUPPORTED);
	gp_widget_get_value(widget, &val);

	if (!strcmp (val, _("None"))) return GP_OK;

	if (!sscanf (val, _("Near %d"), &xval)) {
		if (!sscanf (val, _("Far %d"), &xval)) {
			GP_LOG_D ("Could not parse %s", val);
			return GP_ERROR;
		} else {
			xval |= 0x8000;
		}
	}
	C_PTP_MSG (ptp_canon_eos_drivelens (params, xval),
		   "Canon manual focus drive 0x%x failed", xval);
	/* Get the next set of event data */
	C_PTP (ptp_check_eos_events (params));
	return GP_OK;
}

static int
_get_Panasonic_MFDrive(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);

	gp_widget_add_choice (*widget, _("Near 1"));
	gp_widget_add_choice (*widget, _("Near 2"));
	gp_widget_add_choice (*widget, _("None"));
	gp_widget_add_choice (*widget, _("Far 1"));
	gp_widget_add_choice (*widget, _("Far 2"));

	gp_widget_set_value (*widget, _("None"));
	return GP_OK;
}

static int
_put_Panasonic_MFDrive(CONFIG_PUT_ARGS) {
	const char*     val;
	unsigned int    xval;
	uint16_t	direction = 0; // 0=near
	uint16_t	mode = 0x02;
	PTPParams	*params = &(camera->pl->params);

	gp_widget_get_value(widget, &val);

	if (!strcmp (val, _("None"))) return GP_OK;

	if (!sscanf (val, _("Near %d"), &xval)) {
		if (!sscanf (val, _("Far %d"), &xval)) {
			GP_LOG_D ("Could not parse %s", val);
			return GP_ERROR;
		} else {
			direction = 1; // far
		}
	}
	if(direction) { // far
		if(xval == 1) mode = 0x03;
		if(xval == 2) mode = 0x04;
	} else { // near
		if(xval == 1) mode = 0x02;
		if(xval == 2) mode = 0x01;
	}
	gp_widget_set_value (widget, _("None")); /* Marcus: not right here */
	C_PTP_MSG (ptp_panasonic_manualfocusdrive (params, mode), "Panasonic manual focus drive 0x%x failed", xval);
	return GP_OK;
}


static int
_get_Olympus_OMD_MFDrive(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);

	gp_widget_add_choice (*widget, _("Near 1"));
	gp_widget_add_choice (*widget, _("Near 2"));
	gp_widget_add_choice (*widget, _("Near 3"));
	gp_widget_add_choice (*widget, _("None"));
	gp_widget_add_choice (*widget, _("Far 1"));
	gp_widget_add_choice (*widget, _("Far 2"));
	gp_widget_add_choice (*widget, _("Far 3"));

	gp_widget_set_value (*widget, _("None"));
	return (GP_OK);
}

static int
_put_Olympus_OMD_MFDrive(CONFIG_PUT_ARGS) {
	const char*	val;
	unsigned int	xval;
	uint32_t direction = 0x01;
	uint32_t step_size = 0x0e;
	PTPParams *params = &(camera->pl->params);

	if (!ptp_operation_issupported(params, PTP_OC_OLYMPUS_OMD_MFDrive))
		return (GP_ERROR_NOT_SUPPORTED);
	gp_widget_get_value(widget, &val);

	if (!strcmp (val, _("None"))) return GP_OK;

	if (!sscanf (val, _("Near %d"), &xval)) {
		if (!sscanf (val, _("Far %d"), &xval)) {
			GP_LOG_D ("Could not parse %s", val);
			return GP_ERROR;
		} else {
			direction = 0x02;
		}
	}
	if(xval == 1) step_size = 0x03;
	if(xval == 2) step_size = 0x0e;
	if(xval == 3) step_size = 0x3c;

	C_PTP_MSG (ptp_olympus_omd_move_focus (params, direction, step_size),
		   "Olympus manual focus drive 0x%x failed", xval);
	return GP_OK;
}


static int
_get_Canon_EOS_Zoom(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	gp_widget_set_value (*widget, "0");
	return (GP_OK);
}

/* Only 1 and 5 seem to work on the EOS 1000D */
static int
_put_Canon_EOS_Zoom(CONFIG_PUT_ARGS) {
	const char*	val;
	unsigned int	xval;
	PTPParams *params = &(camera->pl->params);

	if (!ptp_operation_issupported(params, PTP_OC_CANON_EOS_Zoom))
		return (GP_ERROR_NOT_SUPPORTED);

	gp_widget_get_value(widget, &val);
	if (!sscanf (val, "%d", &xval)) {
		GP_LOG_D ("Could not parse %s", val);
		return GP_ERROR;
	}
	C_PTP_MSG (ptp_canon_eos_zoom (params, xval),
		   "Canon zoom 0x%x failed", xval);

	/* Get the next set of event data */
	C_PTP (ptp_check_eos_events (params));
	return GP_OK;
}

/* EOS Zoom. Works in approx 64 pixel steps on the EOS 1000D, but just accept
 * all kind of pairs */
static int
_get_Canon_EOS_ZoomPosition(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	gp_widget_set_value (*widget, "0,0");
	return (GP_OK);
}

static int
_put_Canon_EOS_ZoomPosition(CONFIG_PUT_ARGS) {
	const char*	val;
	unsigned int	x,y;
	PTPParams *params = &(camera->pl->params);

	if (!ptp_operation_issupported(params, PTP_OC_CANON_EOS_ZoomPosition))
		return (GP_ERROR_NOT_SUPPORTED);

	gp_widget_get_value(widget, &val);
	if (2!=sscanf (val, "%d,%d", &x,&y)) {
		GP_LOG_D ("Could not parse %s (expected 'x,y')", val);
		return GP_ERROR;
	}
	C_PTP_MSG (ptp_canon_eos_zoomposition (params, x,y),
		   "Canon zoom position %d,%d failed", x, y);
	/* Get the next set of event data */
	C_PTP (ptp_check_eos_events (params));
	return GP_OK;
}

static int
_get_Canon_CHDK_Script(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	gp_widget_add_choice  (*widget, "cls();exit_alt();");
	gp_widget_add_choice  (*widget, "shoot();cls();exit_alt();");
	gp_widget_set_value  (*widget, "cls();exit_alt();");
	return (GP_OK);
}

static int
_put_Canon_CHDK_Script(CONFIG_PUT_ARGS) {
	char		*script;
	PTPParams	*params = &(camera->pl->params);
	int		script_id;
	unsigned int	status;
	int		luastatus;

	CR (gp_widget_get_value(widget, &script));

//  Nafraf: Working on this!!!
//
//  gphoto: config.c
//  ret = ptp_chdk_exec_lua (params, val, &output);
//
//  chdkptp: chdkptp.c
//    ret = ptp_chdk_exec_lua (params,
//                (char *)luaL_optstring(L,2,""),
//                luaL_optnumber(L,3,0),
//                &ptp_cs->script_id,
//                &status)
//
// Unfinished, I'm not sure of last 3 parameters
	GP_LOG_D ("calling script: %s", script);
	C_PTP (ptp_chdk_exec_lua (params, script, 0, &script_id, &luastatus));
	GP_LOG_D ("called script, id %d, status %d", script_id, luastatus);

	while (1) {
		C_PTP (ptp_chdk_get_script_status(params, &status));
		GP_LOG_D ("script status %x", status);

		if (status & PTP_CHDK_SCRIPT_STATUS_MSG) {
			ptp_chdk_script_msg	*msg = NULL;

			C_PTP (ptp_chdk_read_script_msg(params, &msg));
			GP_LOG_D ("message script id %d, type %d, subtype %d", msg->script_id, msg->type, msg->subtype);
			GP_LOG_D ("message script %s", msg->data);
			free (msg);
		}

		if (!(status & PTP_CHDK_SCRIPT_STATUS_RUN))
			break;
		usleep(100000);
	}

	return GP_OK;
}


static int
_get_STR_as_time(CONFIG_GET_ARGS) {
	time_t		camtime;
	struct tm	tm;
	char		capture_date[65],tmp[5];

	/* strptime() is not widely accepted enough to use yet */
	memset(&tm,0,sizeof(tm));
	if (!dpd->CurrentValue.str)
		return (GP_ERROR);
	gp_widget_new (GP_WIDGET_DATE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	strncpy(capture_date,dpd->CurrentValue.str,sizeof(capture_date) - 1);
	capture_date[64] = 0;
	strncpy (tmp, capture_date, 4);
	tmp[4] = 0;
	tm.tm_year=atoi (tmp) - 1900;
	strncpy (tmp, capture_date + 4, 2);
	tmp[2] = 0;
	tm.tm_mon = atoi (tmp) - 1;
	strncpy (tmp, capture_date + 6, 2);
	tmp[2] = 0;
	tm.tm_mday = atoi (tmp);
	strncpy (tmp, capture_date + 9, 2);
	tmp[2] = 0;
	tm.tm_hour = atoi (tmp);
	strncpy (tmp, capture_date + 11, 2);
	tmp[2] = 0;
	tm.tm_min = atoi (tmp);
	strncpy (tmp, capture_date + 13, 2);
	tmp[2] = 0;
	tm.tm_sec = atoi (tmp);
	tm.tm_isdst = -1; /* autodetect */
	camtime = mktime(&tm);
	gp_widget_set_value (*widget,&camtime);
	return (GP_OK);
}

static int
_put_STR_as_time(CONFIG_PUT_ARGS) {
	time_t		camtime;
#ifdef HAVE_GMTIME_R
	struct tm	xtm;
#endif
	struct tm	*pxtm;

	camtime = 0;
	CR (gp_widget_get_value (widget,&camtime));
#ifdef HAVE_GMTIME_R
	memset(&xtm,0,sizeof(xtm));
	pxtm = localtime_r (&camtime, &xtm);
#else
	pxtm = localtime (&camtime);
#endif
	/* 20020101T123400.0 is returned by the HP Photosmart */
	/* if the camera reported fractional seconds, also add it */
	propval->str = aprintf("%04d%02d%02dT%02d%02d%02d%s",
			       pxtm->tm_year + 1900, pxtm->tm_mon + 1, pxtm->tm_mday, pxtm->tm_hour, pxtm->tm_min, pxtm->tm_sec,
			       strchr(dpd->CurrentValue.str,'.') ? ".0" : "");
	return (GP_OK);
}

static int
_put_None(CONFIG_PUT_ARGS) {
	return (GP_ERROR_NOT_SUPPORTED);
}

static int
_get_Canon_CaptureMode(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	/* we use presence of FlashMode as indication of capture enablement or not */
	val = have_prop (camera, PTP_VENDOR_CANON, PTP_DPC_CANON_FlashMode);
	return gp_widget_set_value  (*widget, &val);
}

static int
_put_Canon_CaptureMode(CONFIG_PUT_ARGS) {
	int val;

	CR (gp_widget_get_value(widget, &val));
	if (val)
		return camera_prepare_capture (camera, NULL);
	else
		return camera_unprepare_capture (camera, NULL);
}

static int
_get_Canon_RemoteMode(CONFIG_GET_ARGS) {
	char		buf[200];
	PTPParams	*params = &(camera->pl->params);
	uint32_t	mode;

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (ptp_operation_issupported (params, PTP_OC_CANON_EOS_GetRemoteMode)) {
		C_PTP (ptp_canon_eos_getremotemode (params, &mode));
		sprintf (buf, "%d", mode);
	} else {
		strcpy (buf, "0");
	}
	return gp_widget_set_value  (*widget, buf);
}

static int
_put_Canon_RemoteMode(CONFIG_PUT_ARGS) {
	uint32_t	mode;
	char		*val;
	PTPParams	*params = &(camera->pl->params);

	CR (gp_widget_get_value(widget, &val));
	if (!sscanf (val, "%d", &mode))
		return GP_ERROR;
	C_PTP (ptp_canon_eos_setremotemode (params, mode));
	return GP_OK;
}


static int
_get_Canon_EventMode(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	return gp_widget_set_value  (*widget, "0");
}

static int
_put_Canon_EventMode(CONFIG_PUT_ARGS) {
	uint32_t	mode;
	char		*val;
	PTPParams	*params = &(camera->pl->params);

	CR (gp_widget_get_value(widget, &val));
	if (!sscanf (val, "%d", &mode))
		return GP_ERROR;
	C_PTP (ptp_canon_eos_seteventmode (params, mode));
	return GP_OK;
}


static int
_get_Canon_EOS_ViewFinder(CONFIG_GET_ARGS) {
	int val;
	PTPParams		*params = &(camera->pl->params);

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	val = params->inliveview;	/* try returning live view mode */
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Canon_EOS_ViewFinder(CONFIG_PUT_ARGS) {
	int		val;
	uint16_t	res;
	PTPParams	*params = &(camera->pl->params);
	PTPPropValue	xval;

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_InitiateViewfinder)) {
			res = ptp_canon_eos_start_viewfinder (params);
			params->inliveview = 1;
			return translate_ptp_result (res);
		}
	} else {
		if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_TerminateViewfinder)) {
			res = ptp_canon_eos_end_viewfinder (params);
			params->inliveview = 0;
			return translate_ptp_result (res);
		}
	}
	if (val)
		xval.u32 = 2;
	else
		xval.u32 = 0;
	C_PTP_MSG (ptp_canon_eos_setdevicepropvalue (params, PTP_DPC_CANON_EOS_EVFOutputDevice, &xval, PTP_DTC_UINT32),
		   "ptp2_eos_viewfinder enable: failed to set evf outputmode to %d", xval.u32);
	return GP_OK;
}

static int
_get_Canon_EOS_TestOLC(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	val = 2;
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Canon_EOS_TestOLC(CONFIG_PUT_ARGS) {
	int			val;
	PTPParams		*params = &(camera->pl->params);
	unsigned int		i;

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		/* idea is to request all OLCs separately to see the sizes in the logfile */
		for (i=0;i<13;i++) {	/* 0x1 -> 0x1000 */
			C_PTP (ptp_canon_eos_setrequestolcinfogroup(params, (1<<i)));
			ptp_check_eos_events (params);
		}
		C_PTP (ptp_canon_eos_setrequestolcinfogroup(params, 0x1fff));
	}
	return GP_OK;
}

static int
_get_Panasonic_ViewFinder(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	val = 2;	/* always changed, unless we can find out the state ... */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Panasonic_ViewFinder(CONFIG_PUT_ARGS) {
	int			val;
	uint16_t		res;
	PTPParams		*params = &(camera->pl->params);

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		res = ptp_panasonic_liveview (params, 1);
		params->inliveview = 1;
	} else {
		res = ptp_panasonic_liveview (params, 0);
		params->inliveview = 0;
	}
	return translate_ptp_result (res);
}

static int
_get_Nikon_ViewFinder(CONFIG_GET_ARGS) {
	int		val;
	PTPPropValue	value;
	PTPParams	*params = &(camera->pl->params);

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (LOG_ON_PTP_E (ptp_getdevicepropvalue (params, PTP_DPC_NIKON_LiveViewStatus, &value, PTP_DTC_UINT8)) != PTP_RC_OK )
		value.u8 = 0;
	val = value.u8 ? 1 : 0;
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Nikon_ViewFinder(CONFIG_PUT_ARGS) {
	int			val;
	PTPParams		*params = &(camera->pl->params);
	GPContext 		*context = ptp_context_get (params->data);

	if (!ptp_operation_issupported(params, PTP_OC_NIKON_StartLiveView))
		return GP_ERROR_NOT_SUPPORTED;

	C_PTP_REP (ptp_nikon_device_ready(params));

	CR (gp_widget_get_value (widget, &val));
	if (val) {
		PTPPropValue	value;

		if (LOG_ON_PTP_E (ptp_getdevicepropvalue (params, PTP_DPC_NIKON_LiveViewStatus, &value, PTP_DTC_UINT8)) != PTP_RC_OK)
			value.u8 = 0;

		if (have_prop(camera, params->deviceinfo.VendorExtensionID, PTP_DPC_NIKON_LiveViewProhibitCondition)) {
			C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_NIKON_LiveViewProhibitCondition, &value, PTP_DTC_UINT32));

			if (value.u32) {
				/* we could have multiple reasons, but just report the first one. by decreasing order of possibility */
				if (value.u32 & (1<<8)) { gp_context_error (context, _("Liveview cannot start: Battery exhausted")); return GP_ERROR; }
				if (value.u32 & (1<<17)){ gp_context_error (context, _("Liveview cannot start: Temperature too high")); return GP_ERROR; }
				if (value.u32 & (1<<9)) { gp_context_error (context, _("Liveview cannot start: TTL error")); return GP_ERROR; }
				if (value.u32 & (1<<22)){ gp_context_error (context, _("Liveview cannot start: In Mirror-up operation")); return GP_ERROR; }
				if (value.u32 & (1<<24)){ gp_context_error (context, _("Liveview cannot start: Lens is retracting")); return GP_ERROR; }
				if (value.u32 & (1<<5)) { gp_context_error (context, _("Liveview cannot start: Minimum aperture warning")); return GP_ERROR; }
				if (value.u32 & (1<<15)){ gp_context_error (context, _("Liveview cannot start: Processing of shooting operation")); return GP_ERROR; }
				if (value.u32 & (1<<2)) { gp_context_error (context, _("Liveview cannot start: Sequence error")); return GP_ERROR; }
				if (value.u32 & (1<<31)){ gp_context_error (context, _("Liveview cannot start: Exposure Program Mode is not P/A/S/M")); return GP_ERROR; }
				if (value.u32 & (1<<21)){ gp_context_error (context, _("Liveview cannot start: Bulb warning")); return GP_ERROR; }
				if (value.u32 & (1<<20)){ gp_context_error (context, _("Liveview cannot start: Card unformatted")); return GP_ERROR; }
				if (value.u32 & (1<<19)){ gp_context_error (context, _("Liveview cannot start: Card error")); return GP_ERROR; }
				if (value.u32 & (1<<18)){ gp_context_error (context, _("Liveview cannot start: Card protected")); return GP_ERROR; }
				if (value.u32 & (1<<14)){ gp_context_error (context, _("Liveview cannot start: Recording destination card, but no card or card protected")); return GP_ERROR; }
				if (value.u32 & (1<<12)){ gp_context_error (context, _("Liveview cannot start: Pending unretrieved SDRAM image")); return GP_ERROR; }
				if (value.u32 & (1<<12)){ gp_context_error (context, _("Liveview cannot start: Pending unretrieved SDRAM image")); return GP_ERROR; }
				if (value.u32 & (1<<4)) { gp_context_error (context, _("Liveview cannot start: Fully pressed button")); return GP_ERROR; }

				gp_context_error (context, _("Liveview cannot start: code 0x%08x"), value.u32);
				return GP_ERROR;
			}
		}

		if (!value.u8) {
			value.u8 = 1;
			LOG_ON_PTP_E (ptp_setdevicepropvalue (params, PTP_DPC_NIKON_RecordingMedia, &value, PTP_DTC_UINT8));
			C_PTP_REP_MSG (ptp_nikon_start_liveview (params),
				       _("Nikon enable liveview failed"));
			/* Has to put the mirror up, so takes a bit. */
			C_PTP (nikon_wait_busy(params, 50, 1000));
			params->inliveview = 1;
		}
	} else {
		if (ptp_operation_issupported(params, PTP_OC_NIKON_EndLiveView)) {
			// busy check here needed for some nikons to
			// prevent bad camera state
			C_PTP_REP (ptp_nikon_device_ready(params));

			uint16_t res = ptp_nikon_end_liveview (params);
			// printf("Live view end code: %d\n", res);
			if (res == 0xa004) {
				// PTP_C(ptp_nikon_device_ready(params));
				return GP_ERROR_CAMERA_BUSY;
			}
			C_PTP(res);
		}
		params->inliveview = 0;
	}
	return GP_OK;
}

static int
_get_Canon_FocusLock(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Canon_FocusLock(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;

	CR (gp_widget_get_value(widget, &val));
	if (val)
		C_PTP (ptp_canon_focuslock (params));
	else
		C_PTP (ptp_canon_focusunlock (params));
	return GP_OK;
}

static int
_get_PowerDown(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_PowerDown(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;

	CR (gp_widget_get_value(widget, &val));
	if (val)
		C_PTP (ptp_powerdown (params));
	return GP_OK;
}

static int
_get_Generic_OPCode(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	gp_widget_set_value  (*widget, "0x1001,0xparam1,0xparam2");
	return GP_OK;
}

static int
_put_Generic_OPCode(CONFIG_PUT_ARGS)
{
	PTPParams		*params = &(camera->pl->params);
	char			*val, *x;
	int			opcode;
	int			nparams;
	uint32_t		xparams[5];
	uint16_t		ret;
	PTPContainer		ptp;
	unsigned char		*data = NULL;
	unsigned int		size = 0;

	CR (gp_widget_get_value(widget, &val));

	if (!sscanf(val,"0x%x", &opcode))
		return GP_ERROR_BAD_PARAMETERS;
	GP_LOG_D ("opcode 0x%x", opcode);
	nparams = 0; x = val;
	while ((x = strchr(x,',')) && (nparams<5)) {
		x++;
		if (!sscanf(x,"0x%x", &xparams[nparams]))
			return GP_ERROR_BAD_PARAMETERS;
		GP_LOG_D ("param %d 0x%x", nparams, xparams[nparams]);
		nparams++;
	}
	ptp.Code = opcode;
	ptp.Nparam = nparams;
	ptp.Param1 = xparams[0];
	ptp.Param2 = xparams[1];
	ptp.Param3 = xparams[2];
	ptp.Param4 = xparams[3];
	ptp.Param5 = xparams[4];

	/* FIXME: handle in data */

	ret = ptp_transaction (params, &ptp, PTP_DP_GETDATA, 0, &data, &size);

	/* FIXME: handle out data (store locally?) */

	return translate_ptp_result (ret);
}

static int
_get_Canon_EOS_MovieModeSw(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Canon_EOS_MovieModeSw(CONFIG_PUT_ARGS) {
	int		val;
	PTPParams	*params = &(camera->pl->params);
	CR (gp_widget_get_value(widget, &val));

	if(val)
		C_PTP_MSG (ptp_generic_no_data(params, PTP_OC_CANON_EOS_MovieSelectSWOn, 0), "Failed to set MovieSetSelectSWOn");
	else
		C_PTP_MSG (ptp_generic_no_data(params, PTP_OC_CANON_EOS_MovieSelectSWOff, 0), "Failed to set MovieSetSelectSWOff");
	return GP_OK;
}

static int
_get_Sony_Movie(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Sony_Movie(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;
	PTPPropValue value;
	GPContext *context = ptp_context_get (params->data);

	CR (gp_widget_get_value(widget, &val));
	if (val)
		value.u16 = 2;
	else
		value.u16 = 1;
	C_PTP_REP (ptp_sony_setdevicecontrolvalueb (params, 0xD2C8, &value, PTP_DTC_UINT16 ));
	return GP_OK;
}

static int
_get_Sony_QX_Movie(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Sony_QX_Movie(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;
	PTPPropValue value;
	GPContext *context = ptp_context_get (params->data);

	CR (gp_widget_get_value(widget, &val));
	if (val)
		value.u16 = 2;
	else
		value.u16 = 1;
	C_PTP_REP (ptp_sony_qx_setdevicecontrolvalueb (params, PTP_DPC_SONY_QX_Movie_Rec, &value, PTP_DTC_UINT16 ));
	*alreadyset = 1;
	return GP_OK;
}

static int
_get_Nikon_MovieProhibitCondition(CONFIG_GET_ARGS) {
	char 		buf[2000];
	PTPPropValue	value;
	PTPParams 	*params = &(camera->pl->params);

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);

	value.u32 = 0;
	LOG_ON_PTP_E (ptp_getdevicepropvalue (params, PTP_DPC_NIKON_MovRecProhibitCondition, &value, PTP_DTC_UINT32));
	if (value.u32) {
		strcpy(buf,N_("Movie prohibit conditions: "));
#define X(bit,str)					\
		if (value.u32 & (1<<bit)) {		\
			value.u32 &= ~(1<<bit);		\
			strcat(buf, _(str));		\
			if (value.u32) strcat(buf, ",");\
		}

		X(14,N_("Not in application mode"));
		X(13,N_("Set liveview selector is enabled"));
		X(12,N_("In enlarged liveview"));
		X(12,N_("In enlarged liveview"));
		X(11,N_("Card protected"));
		X(10,N_("Already in movie recording"));
		X( 9,N_("Images / movies not yet record in buffer"));
		X( 3,N_("Card full"));
		X( 2,N_("Card not formatted"));
		X( 1,N_("Card error"));
		X( 0,N_("No card"));
#undef X
		if (value.u32) { sprintf(buf+strlen(buf),"unhandled bitmask %x", value.u32); }
	} else {
		strcpy(buf,N_("No movie prohibit conditions"));
	}
	gp_widget_set_value  (*widget, buf);
	return GP_OK;
}

static int
_get_Nikon_LiveViewProhibitCondition(CONFIG_GET_ARGS) {
	char 		buf[2000];
	PTPPropValue	value;
	PTPParams 	*params = &(camera->pl->params);

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);

	value.u32 = 0;
	LOG_ON_PTP_E (ptp_getdevicepropvalue (params, PTP_DPC_NIKON_LiveViewProhibitCondition, &value, PTP_DTC_UINT32));
	if (value.u32) {
		strcpy(buf,N_("Live View prohibit conditions: "));
#define X(bit,str)					\
		if (value.u32 & (1<<bit)) {		\
			value.u32 &= ~(1<<bit);		\
			strcat(buf, _(str));		\
			if (value.u32) strcat(buf, ",");\
		}
		X( 2,N_("Sequence error"));
		X( 4,N_("Fully pressed button"));
		X( 5,N_("Minimum aperture warning"));
		X( 8,N_("Battery exhausted"));
		X( 9,N_("TTL error"));
		X(12,N_("Pending unretrieved SDRAM image"));
		X(14,N_("Recording destination card, but no card or card protected"));
		X(15,N_("Processing of shooting operation"));
		X(17,N_("Temperature too high"));
		X(18,N_("Card protected"));
		X(19,N_("Card error"));
		X(20,N_("Card unformatted"));
		X(21,N_("Bulb warning"));
		X(22,N_("In Mirror-up operation"));
		X(24,N_("Lens is retracting"));
		X(31,N_("Exposure Program Mode is not P/A/S/M"));
#undef X
		if (value.u32) { sprintf(buf+strlen(buf),"unhandled bitmask %x", value.u32); }
	} else {
		strcpy(buf,N_("Liveview should not be prohibited"));
	}
	gp_widget_set_value  (*widget, buf);
	return GP_OK;
}


static int
_get_Nikon_Movie(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Nikon_Movie(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val, ret;
	GPContext *context = ptp_context_get (params->data);
	PTPPropValue value;

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		if (have_prop(camera,PTP_VENDOR_NIKON,PTP_DPC_NIKON_ApplicationMode)) {
			value.u8 = 0;
			C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_NIKON_ApplicationMode, &value, PTP_DTC_UINT8));
			if (value.u8 != 1) {
				value.u8 = 1;
				C_PTP (ptp_setdevicepropvalue (params, PTP_DPC_NIKON_ApplicationMode, &value, PTP_DTC_UINT8));
			}
		}
		if (ptp_operation_issupported(params, PTP_OC_NIKON_ChangeApplicationMode)) {
			C_PTP (ptp_nikon_changeapplicationmode (params, 1));
		}

		ret = ptp_getdevicepropvalue (params, PTP_DPC_NIKON_LiveViewStatus, &value, PTP_DTC_UINT8);
		if (ret != PTP_RC_OK)
			value.u8 = 0;

		if (!value.u8) {
			value.u8 = 1;
			LOG_ON_PTP_E (ptp_setdevicepropvalue (params, PTP_DPC_NIKON_RecordingMedia, &value, PTP_DTC_UINT8));
			C_PTP_REP_MSG (ptp_nikon_start_liveview (params),
				       _("Nikon enable liveview failed"));
			C_PTP_REP_MSG (nikon_wait_busy(params, 50, 1000),
				       _("Nikon enable liveview failed"));
		}

		if (have_prop(camera,PTP_VENDOR_NIKON,PTP_DPC_NIKON_MovRecProhibitCondition)) {
			value.u32 = 0;
			LOG_ON_PTP_E (ptp_getdevicepropvalue (params, PTP_DPC_NIKON_MovRecProhibitCondition, &value, PTP_DTC_UINT32));
			if (value.u32) {
				if (value.u32 & (1<<14)) { gp_context_error (context, _("Movie recording cannot start: %s."),_("Camera is not in application mode")); return GP_ERROR; }
				if (value.u32 & (1<<13)) { gp_context_error (context, _("Movie recording cannot start: %s."),_("Set liveview selector is enabled")); return GP_ERROR; }
				if (value.u32 & (1<<12)) { gp_context_error (context, _("Movie recording cannot start: %s."),_("In enlarged liveview")); return GP_ERROR; }
				if (value.u32 & (1<<11)) { gp_context_error (context, _("Movie recording cannot start: %s."),_("Card protected")); return GP_ERROR; }
				if (value.u32 & (1<<10)) { gp_context_error (context, _("Movie recording cannot start: %s."),_("Already in movie recording")); return GP_ERROR; }
				if (value.u32 & (1<< 9)) { gp_context_error (context, _("Movie recording cannot start: %s."),_("Images / movies not yet record in buffer")); return GP_ERROR; }
				if (value.u32 & (1<< 3)) { gp_context_error (context, _("Movie recording cannot start: %s."),_("Card full")); return GP_ERROR; }
				if (value.u32 & (1<< 2)) { gp_context_error (context, _("Movie recording cannot start: %s."),_("Card not formatted")); return GP_ERROR; }
				if (value.u32 & (1<< 1)) { gp_context_error (context, _("Movie recording cannot start: %s."),_("Card error")); return GP_ERROR; }
				if (value.u32 & (1<< 0)) { gp_context_error (context, _("Movie recording cannot start: %s."),_("No card")); return GP_ERROR; }
				gp_context_error (context, _("Movie recording cannot start: code 0x%08x."), value.u32);
				return GP_ERROR;
			}
		}

		C_PTP_REP (ptp_nikon_startmovie (params));
	} else {
		unsigned int i, havec108 = 0;

		C_PTP_REP (ptp_nikon_stopmovie (params));

		for (i=0;i<params->deviceinfo.Events_len;i++)
			if (params->deviceinfo.Events[i] == PTP_EC_Nikon_MovieRecordComplete) {
				havec108 = 1;
				break;
			}

		/* takes 3 seconds for a 10 second movie on Z6 */
		if (havec108) {
			int tries = 100, found = 0;
			do {
				PTPContainer	event;

				ret = ptp_check_event (params);
				if (ret != PTP_RC_OK)
					break;

				while (ptp_get_one_event_by_type (params, PTP_EC_Nikon_MovieRecordComplete, &event)) {
					GP_LOG_D ("Event: movie rec completed.");
					found = 1;
					break;
				}
				usleep(100*1000);
			} while (!found && tries--);
		}
		/* switch Application Mode off again, otherwise we cannot get to the filesystem */
		if (have_prop(camera,PTP_VENDOR_NIKON,PTP_DPC_NIKON_ApplicationMode)) {
			value.u8 = 1;
			C_PTP (ptp_getdevicepropvalue (params, PTP_DPC_NIKON_ApplicationMode, &value, PTP_DTC_UINT8));
			if (value.u8 != 0) {
				value.u8 = 0;
				C_PTP (ptp_setdevicepropvalue (params, PTP_DPC_NIKON_ApplicationMode, &value, PTP_DTC_UINT8));
			}
		}
		if (ptp_operation_issupported(params, PTP_OC_NIKON_ChangeApplicationMode)) {
			C_PTP (ptp_nikon_changeapplicationmode (params, 0));
		}
	}
	return GP_OK;
}

static int
_get_Nikon_Bulb(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Nikon_Bulb(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		PTPPropValue propval2;
		char buf[20];

		C_PTP (ptp_nikon_changecameramode (params, 1));
		propval2.u16 = 1; /* Exposure Mode to Full Manual */
		C_PTP (ptp_setdevicepropvalue (params, PTP_DPC_ExposureProgramMode, &propval2, PTP_DTC_UINT16));
		propval2.u32 = 0xffffffff; /* Exposure Time to bulb */
		C_PTP_MSG (ptp_setdevicepropvalue (params, PTP_DPC_ExposureTime, &propval2, PTP_DTC_UINT32),
			   "failed to set exposuretime to bulb");
		/* If there is no capturetarget set yet, the default is "sdram" */
		if (GP_OK != gp_setting_get("ptp2","capturetarget",buf))
			strcpy (buf, "sdram");

		C_PTP_MSG (ptp_nikon_capture2 (params, 0/*No AF*/, !strcmp(buf,"sdram")),
			   "failed to initiate bulb capture");
		return GP_OK;
	} else {
		C_PTP (ptp_nikon_terminatecapture (params, 0, 0));
		C_PTP (nikon_wait_busy(params, 100, 5000));
		return GP_OK;
	}
}

/* Pentax's standard action is research-build only.  The action is a real
 * two-edge operation: bulb=1 sends the IT2-compatible held-shutter initiate
 * (0x9011/release mode 2), while bulb=0 sends exactly one 0x9012 and then
 * runs the normal candidate transfer/reconciliation/publication lifecycle.
 * Camera-timed Bulb is deliberately rejected by the library helper so its
 * natural completion path is never replaced by an early stop. */
static int
_get_Pentax_Bulb(CONFIG_GET_ARGS)
{
#ifndef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
	return GP_ERROR_NOT_SUPPORTED;
#else
	PTPParams *params = &camera->pl->params;
	CameraAbilities abilities;
	int val = 2; /* action widgets are edge-triggered and always changed */

	if (!params->pentax.supported_model ||
	    !params->pentax.vendor_mode_enabled ||
	    (gp_camera_get_abilities (camera, &abilities) < GP_OK) ||
	    !pentax_bulb_action_model_supported (params->pentax.model_no,
		abilities.usb_product))
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget, &val);
	return GP_OK;
#endif
}

static int
_put_Pentax_Bulb(CONFIG_PUT_ARGS)
{
#ifndef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
	(void) camera;
	(void) widget;
	(void) propval;
	(void) dpd;
	(void) alreadyset;
	return GP_ERROR_NOT_SUPPORTED;
#else
	int val;
	GPContext *context = ptp_context_get (camera->pl->params.data);

	(void) propval;
	(void) dpd;
	(void) alreadyset;
	CR (gp_widget_get_value (widget, &val));
	return ptp2_pentax_bulb_action (camera, val != 0, context);
#endif
}

static int
_get_OpenCapture(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_OpenCapture(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;
	int ret;
	GPContext *context = ptp_context_get (params->data);

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		ret = ptp_initiateopencapture (params, 0x0, 0x0); /* so far use only defaults for storage and ofc */
		if (ret == PTP_RC_OK) {
			params->opencapture_transid = params->transaction_id-1; /* transid will be incremented already */
			params->inliveview = 1;
		} else if (ret != PTP_RC_DeviceBusy) {
			C_PTP_REP_MSG ((ret), _("failed to initiate opencapture"));
		}

	} else {
		C_PTP_REP (ptp_terminateopencapture (params, params->opencapture_transid));
		params->inliveview = 0;
	}
	return GP_OK;
}

static int
_get_Sony_Autofocus(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_get_Pentax_MinimumFocusDrive (CONFIG_GET_ARGS)
{
	int val = 0;
	PTPParams *params = &camera->pl->params;

	if (!pentax_model_uses_new_focus (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget, &val);
	return GP_OK;
}

static int
_get_Pentax_Conditions (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PentaxConditions conditions;
	unsigned char *data = NULL;
	unsigned int size = 0;
	const char *phase;
	char value[1024];
	int parse_ret;
	uint16_t ret;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	ret = ptp_pentax_get_all_conditions (params, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	GP_LOG_D ("Pentax conditions response: %u bytes", size);
	parse_ret = pentax_parse_conditions (data, size, &conditions);
	free (data);
	if (parse_ret < GP_OK)
		return parse_ret;
	if (conditions.operation_state == 49)
		phase = "pre-exposure";
	else if (conditions.operation_state == 50)
		phase = "main-exposure";
	else
		phase = "inactive/other";
	snprintf (value, sizeof (value),
		"state=%u; astro-phase=%s; exposure-mode-raw=%u; exposure-mode=%s; "
		"astro-mode=%s; "
		"user-mode-raw=%u; "
		"drive-mode-raw=%u; ISO=%u; exposure-step=%u; open-av-num=%u; "
		"shooting=%s; processing=%s; task-changing=%s; Tv-changeable=%s; "
		"bulb-timer=%s; bulb-seconds=%u/%u; software-bulb=%s; aperture=%u/%u; "
		"exposure-comp=%d/%u; astrotracer3-capable=%s; "
		"astro-shift=%s; astro-movement-failed=%s; astro-time-too-long=%s; "
		"astro-limit=%s%u; gps-state=%u; af-mode=%u",
		conditions.operation_state, phase, conditions.exposure_mode,
		pentax_exposure_mode_name (conditions.exposure_mode) ?
			pentax_exposure_mode_name (conditions.exposure_mode) :
			"unmeasured",
		pentax_conditions_in_astro_mode (&conditions) ? "yes" : "no",
		conditions.user_mode, conditions.drive_mode, conditions.iso,
		conditions.exposure_step, conditions.open_av_num,
		(conditions.activity_flags & PENTAX_CONDITION_ACTIVITY_SHOOTING) ? "yes" : "no",
		(conditions.activity_flags & PENTAX_CONDITION_ACTIVITY_PROCESSING) ? "yes" : "no",
		(conditions.capability_flags & PENTAX_CONDITION_TASK_CHANGING) ? "yes" : "no",
		(conditions.capability_flags & PENTAX_CONDITION_CAN_CHANGE_TV) ? "yes" : "no",
		(conditions.capability_flags & PENTAX_CONDITION_BULB_TIMER) ? "yes" : "no",
		conditions.bulb_timer_seconds, conditions.bulb_timer_denominator,
		pentax_software_bulb (params->pentax.model_no, params->pentax.usb_product, &conditions) ? "yes" : "no",
		conditions.aperture_numerator, conditions.aperture_denominator,
		conditions.exposure_comp_numerator,
		conditions.exposure_comp_denominator,
		(conditions.capability_flags & PENTAX_CONDITION_ASTROTRACER3) ? "yes" : "no",
		(conditions.astro_status_flags & PENTAX_CONDITION_ASTRO_SHIFT_MODE) ? "yes" : "no",
		(conditions.astro_status_flags & PENTAX_CONDITION_ASTRO_MOVEMENT_FAILED) ? "yes" : "no",
		(conditions.astro_status_flags & PENTAX_CONDITION_ASTRO_TIME_TOO_LONG) ? "yes" : "no",
		conditions.has_astro_limit ? "" : "unavailable/", conditions.astro_limit_seconds,
		(conditions.capability_flags & PENTAX_CONDITION_GPS_STATE_MASK) >> 7,
		conditions.af_mode);
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget, value);
	return GP_OK;
}

static int
_get_Pentax_LiveViewControls (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PentaxLiveViewGeometry geometry;
	unsigned char *data = NULL;
	unsigned int size, position_size;
	uint16_t x, y, ret;
	char value[256];
	uint8_t zoom;
	int parse_ret;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewAreaInfo, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	parse_ret = pentax_parse_live_view_geometry (data, size, &geometry);
	free (data);
	data = NULL;
	if (parse_ret < GP_OK)
		return parse_ret;

	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewAFPosition, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	position_size = size;
	parse_ret = pentax_parse_live_view_af_position (data, size, &geometry,
		&x, &y);
	free (data);
	data = NULL;
	if (parse_ret < GP_OK)
		return parse_ret;

	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewZoom, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	if (size < 9) {
		free (data);
		return GP_ERROR_CORRUPTED_DATA;
	}
	zoom = data[8];
	free (data);

	snprintf (value, sizeof (value),
		"area=%ux%u; active=%ux%u; caf-active=%ux%u; caf-spot=%ux%u; "
		"af-position=%u,%u; af-response-bytes=%u; zoom-raw=%u",
		geometry.area_width, geometry.area_height,
		geometry.active_width, geometry.active_height,
		geometry.contrast_af_active_width,
		geometry.contrast_af_active_height,
		geometry.contrast_af_spot_width,
		geometry.contrast_af_spot_height, x, y, position_size, zoom);
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget, value);
	return GP_OK;
}

static int
_get_Pentax_DirectProperty (CONFIG_GET_ARGS)
{
	static const struct { const char *name; uint16_t code; } properties[] = {
		{ "pentaxpropd00f", 0xd00f }, { "pentaxprop5007", 0x5007 },
		{ "pentaxpropd01e", 0xd01e }, { "pentaxprop5010", 0x5010 },
		{ "pentaxprop5008", 0x5008 }, { "pentaxprop5005", 0x5005 },
		{ "pentaxpropd013", 0xd013 }, { "pentaxpropd02b", 0xd02b },
		{ "pentaxpropd02d", 0xd02d }, { "pentaxpropd035", 0xd035 }
	};
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	unsigned char *data = NULL, *raw_desc = NULL;
	unsigned int size = 0, raw_desc_size = 0, i, used;
	const char *name;
	char value[512];
	uint16_t code = 0, ret;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	name = menu->name;
	for (i = 0; i < ARRAYSIZE (properties); i++)
		if (!strcmp (name, properties[i].name)) {
			code = properties[i].code;
			break;
		}
	if (!code)
		return GP_ERROR_BAD_PARAMETERS;
	memset (&desc, 0, sizeof (desc));
	ret = ptp_generic_getdevicepropdesc (params, code, &desc);
	if (ret != PTP_RC_OK) {
		ret = ptp_pentax_get_device_prop_desc_raw (params, code, &raw_desc,
			&raw_desc_size);
		if (ret != PTP_RC_OK) {
			free (raw_desc);
			return translate_ptp_result (ret);
		}
	}
	ret = ptp_pentax_get_device_prop_raw (params, code, &data, &size);
	if (ret != PTP_RC_OK) {
		if (!raw_desc)
			ptp_free_devicepropdesc (&desc);
		free (raw_desc);
		free (data);
		return translate_ptp_result (ret);
	}
	if (raw_desc) {
		/* Issue #322: the generic unpacker rejects these vendor payloads, but
		 * the fixed PTP header is decodable.  Report what the body actually
		 * advertises instead of only "descriptor-parse=failed", and keep the
		 * raw hex so the unmeasured vendor bytes remain visible. */
		PentaxDirectPropertyDescriptor hparsed;
		int hok = (pentax_parse_direct_property_descriptor (code, raw_desc,
				raw_desc_size, &hparsed) == GP_OK);

		if (hok)
			used = (unsigned int)snprintf (value, sizeof (value),
				"code=0x%04x; descriptor-parse=header; "
				"descriptor-bytes=%u; datatype=0x%04x; "
				"array=%s; element-type=0x%04x; getset=%u; form=%u; "
				"extension-bytes=%u; verdict=%s; descriptor-hex=",
				code, raw_desc_size, hparsed.data_type,
				hparsed.is_array ? "yes" : "no", hparsed.element_type,
				hparsed.getset, hparsed.form_flag,
				hparsed.extension_bytes,
				pentax_direct_property_descriptor_verdict (&hparsed));
		else
			used = (unsigned int)snprintf (value, sizeof (value),
				"code=0x%04x; descriptor-parse=failed; descriptor-bytes=%u; "
				"descriptor-hex=", code, raw_desc_size);
		for (i = 0; i < raw_desc_size && i < 64 && used + 2 < sizeof (value); i++)
			used += (unsigned int)snprintf (value + used,
				sizeof (value) - used, "%02x", raw_desc[i]);
		used += (unsigned int)snprintf (value + used, sizeof (value) - used,
			"; value-bytes=%u; value-hex=", size);
	} else {
		used = (unsigned int)snprintf (value, sizeof (value),
			"code=0x%04x; datatype=0x%04x; getset=%u; form=%u; "
			"enum-count=%u; value-bytes=%u; value-hex=",
			code, desc.DataType, desc.GetSet, desc.FormFlag,
			desc.FormFlag == PTP_DPFF_Enumeration ?
				desc.FORM.Enum.NumberOfValues : 0, size);
	}
	for (i = 0; i < size && i < 64 && used + 2 < sizeof (value); i++)
		used += (unsigned int)snprintf (value + used, sizeof (value) - used,
			"%02x", data[i]);
	free (data);
	free (raw_desc);
	if (!raw_desc)
		ptp_free_devicepropdesc (&desc);
	gp_widget_set_value (*widget, value);
	return GP_OK;
}

static int
_get_Pentax_DirectShutter (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	uint16_t ret;
	int result;
	unsigned int i;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	/* IT2 MainWindow IsTvChangeable gate. K-1 II can return a complete
	 * Manual 0xd00f descriptor in B (1/800 observed with timer 20 s).
	 * Keep pentaxdirectshutter available for raw descriptor diagnostics. */
	if (params->pentax.model_no == PENTAX_MODEL_K1_MARK_II &&
	    params->pentax.usb_product == 0x0183 && !strcmp (menu->name, "shutterspeed")) {
		unsigned char *data = NULL;
		unsigned int size = 0;
		PentaxConditions conditions;
		ret = ptp_pentax_get_all_conditions (params, &data, &size);
		result = ret == PTP_RC_OK ? pentax_parse_conditions (data, size, &conditions)
			: translate_ptp_result (ret);
		free (data);
		if (result < GP_OK)
			return result;
		if (conditions.capability_flags & PENTAX_CONDITION_TASK_CHANGING)
			return GP_ERROR_CAMERA_BUSY;
		if (pentax_software_bulb (params->pentax.model_no, params->pentax.usb_product, &conditions)) {
			char label[24], selected[24] = "00:01";
			CR (gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget));
			CR (gp_widget_set_name (*widget, menu->name));
			for (i = 0; i < PENTAX_SOFTWARE_BULB_CHOICES; i++) {
				unsigned int secs = pentax_software_seconds (i);
				snprintf (label, sizeof (label), "%02u:%02u", secs / 60, secs % 60);
				CR (gp_widget_add_choice (*widget, label));
				if (secs == params->pentax.software_bulb_seconds)
					strcpy (selected, label);
			}
			return gp_widget_set_value (*widget, selected);
		}
		params->pentax.software_bulb_seconds = 0;
		if (pentax_locked_bulb (params->pentax.model_no, params->pentax.usb_product, &conditions)) {
			char current[24] = "Bulb";
			unsigned int secs = conditions.bulb_timer_seconds;
			if ((conditions.capability_flags & PENTAX_CONDITION_BULB_TIMER) &&
			    conditions.bulb_timer_denominator == 1 && secs && secs <= 5999)
				snprintf (current, sizeof (current), "%02u:%02u", secs / 60, secs % 60);
			result = gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
			if (result < GP_OK)
				return result;
			gp_widget_set_name (*widget, menu->name);
			gp_widget_add_choice (*widget, current);
			gp_widget_set_value (*widget, current);
			return gp_widget_set_readonly (*widget, 1);
		}
	}
	memset (&desc, 0, sizeof (desc));
	ret = ptp_generic_getdevicepropdesc (params, PTP_DPC_PENTAX_ShutterSpeed,
		&desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	/* Issue #241: the body omits its Bulb/seconds entries from the shutter
	 * list when it is in B mode and offering no JPEG, so the list comes back
	 * empty (enum-count=0).  The device then forwards that to the app as
	 * RD:0;V:0;R:00:00,; -- a one-entry list whose only entry is the bogus
	 * "00:00" -- and Benro Connect crashes, both in Bulb non-timed and on a
	 * mode-dial change.  Re-add the entries the body itself publishes in a
	 * populated list, so the list is never empty and never carries a bogus
	 * value.  These are the body's own values, not invented ones. */
	if (desc.FormFlag == PTP_DPFF_Enumeration &&
	    desc.FORM.Enum.NumberOfValues == 0 &&
	    pentax_shutter_list_may_synthesise_bulb (params->pentax.model_no,
		params->pentax.usb_product)) {
		unsigned int added = 0;
		/* The descriptor's value array is calloc'd to the number of values the
		 * camera reported, so with zero values it may be NULL.  Allocate it
		 * before writing, and free whatever the camera did allocate. */
		if (desc.FORM.Enum.SupportedValue)
			free (desc.FORM.Enum.SupportedValue);
		desc.FORM.Enum.SupportedValue = calloc (PENTAX_BULB_LIST_SECONDS_COUNT,
				sizeof (PTPPropValue));
		if (!desc.FORM.Enum.SupportedValue)
			return GP_ERROR_NO_MEMORY;
		for (i = 0; i < PENTAX_BULB_LIST_SECONDS_COUNT; i++) {
			PTPPropValue v;
			v.u64 = pentax_whole_second_shutter_value (
					pentax_bulb_list_seconds[i]);
			desc.FORM.Enum.SupportedValue[added] = v;
			added++;
		}
		desc.FORM.Enum.NumberOfValues = added;
		/* The camera's current value is not necessarily one of the entries we
		 * just added (the captured B-mode value is 0, which formats as
		 * "Auto").  _get_Ricoh_ShutterSpeed ignores the return of
		 * gp_widget_set_value, so a current value outside the choice list would
		 * leave the radio with no selected entry.  Point the current value at the
		 * first synthesised entry so the widget is coherent. */
		if (!pentax_shutter_value_is_bulb_seconds (desc.CurrentValue.u64))
			desc.CurrentValue.u64 = desc.FORM.Enum.SupportedValue[0].u64;
		GP_LOG_D ("pentax-shutter: camera returned an empty shutter list (B mode, "
			"no JPEG); added %u Bulb/seconds entries", added);
	}
	result = _get_Ricoh_ShutterSpeed (camera, widget, menu, &desc);
	ptp_free_devicepropdesc (&desc);
	return result;
}

/* Shared IT2-faithful readiness preflight for vendor-property writes:
 * two conditions samples 100 ms apart must both report an idle,
 * non-task-changing camera.  No capability bit is required; callers that
 * write exposure properties add their own changeability gate on top. */
static int
_pentax_readiness_preflight (PTPParams *params, PentaxConditions *conditions)
{
	unsigned char *condition_data = NULL;
	unsigned int condition_size = 0;
	uint16_t ret;
	int result;
	int sample;

	for (sample = 1; sample <= 2; sample++) {
		ret = ptp_pentax_get_all_conditions (params, &condition_data,
			&condition_size);
		if (ret != PTP_RC_OK) {
			free (condition_data);
			return translate_ptp_result (ret);
		}
		result = pentax_parse_conditions (condition_data, condition_size,
			conditions);
		if (result < GP_OK) {
			free (condition_data);
			condition_data = NULL;
			return result;
		}
		/* This preflight is also used by autofocusdrive, which issues its own
		 * Pentax InitiateCapture. Keep that path behind the same candidate and
		 * in-flight-capture barrier as an ordinary shutter: a candidate can be
		 * an image left by an earlier, incomplete operation and must never be
		 * discarded or bypassed here. */
		if (!pentax_admission_probe_ok (condition_data, condition_size,
				PENTAX_ADMISSION_STRICT)) {
			GP_LOG_E ("readiness preflight sample %d rejected by capture admission "
				"predicate (candidate 0x%08x, activity 0x%08x)", sample,
				pentax_get_u32le (condition_data + 36),
				pentax_get_u32le (condition_data + 104));
			free (condition_data);
			condition_data = NULL;
			return GP_ERROR_CAMERA_BUSY;
		}
		free (condition_data);
		condition_data = NULL;
		if (!pentax_conditions_are_idle (conditions)) {
			GP_LOG_E ("readiness preflight sample %d rejected: "
				"task-changing 0x%08x, activity 0x%08x", sample,
				conditions->capability_flags, conditions->activity_flags);
			return GP_ERROR_CAMERA_BUSY;
		}
		if (sample == 1) {
			/* IT2 starts its serialized conditions timer at 100 ms after
			 * the initial Connect-time conditions load.  Reproduce that
			 * second readiness sample before a setting write instead of
			 * treating one snapshot as sufficient.  Sleep in short
			 * cancellable slices so a user cancel is honored promptly
			 * (issue #25). */
			int slice;
			for (slice = 0; slice < 10; slice++) {
				usleep (10000);
				if (gp_context_cancel (ptp_context_get (params->data)) ==
					GP_CONTEXT_FEEDBACK_CANCEL)
					return GP_ERROR_CANCEL;
			}
		}
	}
	return GP_OK;
}

/* After an acknowledged write, K-1 II can report task-changing while the
 * requested value is still being applied.  Do not use a stale descriptor or
 * an early conditions frame as proof of success; wait for the bounded idle
 * state before reading the target back. */
static int
_pentax_wait_for_idle (PTPParams *params, PentaxConditions *conditions)
{
	unsigned char *condition_data = NULL;
	unsigned int condition_size = 0;
	unsigned int attempt;
	uint16_t ret;
	int result;

	for (attempt = 1; attempt <= 10; attempt++) {
		if (gp_context_cancel (ptp_context_get (params->data)) ==
			GP_CONTEXT_FEEDBACK_CANCEL)
			return GP_ERROR_CANCEL;
		ret = ptp_pentax_get_all_conditions (params, &condition_data,
			&condition_size);
		if (ret == PTP_RC_DeviceBusy) {
			/* Transient class (issue #119): the body rejects conditions
			 * polling while task-changing. Retry within the same bounded
			 * budget instead of failing the write; every other non-OK
			 * code still returns immediately (no arbitrary transport
			 * retries). Cancellation is re-checked per attempt above. */
			free (condition_data);
			condition_data = NULL;
			GP_LOG_D ("Pentax post-write wait attempt %u: conditions "
				"poll transiently busy (0x2019); retrying", attempt);
			if (attempt < 10)
				usleep (100000);
			continue;
		}
		if (ret != PTP_RC_OK) {
			free (condition_data);
			return translate_ptp_result (ret);
		}
		result = pentax_parse_conditions (condition_data, condition_size,
			conditions);
		free (condition_data);
		condition_data = NULL;
		if (result < GP_OK)
			return result;
		if (pentax_conditions_are_idle (conditions))
			return GP_OK;
		GP_LOG_D ("Pentax post-write wait attempt %u: task-changing=0x%08x, "
			"activity=0x%08x", attempt, conditions->capability_flags,
			conditions->activity_flags);
		if (attempt < 10)
			usleep (100000);
	}
	return GP_ERROR_TIMEOUT;
}

#ifdef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
/* Explicit research action only. IT2 GreenBtn_Click sends one interrupt.
 * A successful response alone has never proved the timer changed. */
static int
_get_Pentax_BulbTimerProbe (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	int off = 0;

	if (params->pentax.model_no != PENTAX_MODEL_K1_MARK_II ||
	    params->pentax.usb_product != 0x0183 || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget));
	CR (gp_widget_set_name (*widget, menu->name));
	return gp_widget_set_value (*widget, &off);
}

static int
_put_Pentax_BulbTimerProbe (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PentaxConditions before, after;
	int requested = 0;
	uint16_t response;
	int recheck;

	CR (gp_widget_get_value (widget, &requested));
	if (requested != 1 || params->pentax.model_no != PENTAX_MODEL_K1_MARK_II ||
	    params->pentax.usb_product != 0x0183 || !params->pentax.vendor_mode_enabled ||
	    !ptp_operation_issupported (params, PTP_OC_PENTAX_InterruptFunction))
		return GP_ERROR_NOT_SUPPORTED;
	/* One explicit action only. The existing strict two-sample check below
	 * must succeed after vendor enable, even if a prior status read passed.
	 * Do not grant recovery to capture, focus or other settings. */
	recheck = params->pentax.green_pre_enable_unknown &&
		params->pentax.recovery_conditions_unreadable;
	params->pentax.green_pre_enable_unknown = 0;
	if (params->inliveview || params->pentax.bulb_action_active ||
	    params->pentax.bulb_action_timed_fallback || params->pentax.vendor_mode_unknown ||
	    (params->pentax.recovery_required && !recheck) ||
	    params->pentax.capture_output_pending ||
	    params->pentax.transfer_state != PTP_PENTAX_TRANSFER_IDLE)
		return GP_ERROR_CAMERA_BUSY;
	CR (_pentax_readiness_preflight (params, &before));
	if (before.exposure_mode != PENTAX_EXP_MODE_BULB ||
	    !(before.capability_flags & PENTAX_CONDITION_BULB_TIMER))
		return GP_ERROR_NOT_SUPPORTED;
	if (alreadyset) *alreadyset = 1;
	response = ptp_pentax_interrupt (params);
	GP_LOG_D ("K-1 II Green probe: timer on, response 0x%04x", response);
	if (response != PTP_RC_OK)
		return translate_ptp_result (response);
	usleep (100000);
	CR (_pentax_readiness_preflight (params, &after));
	if (after.exposure_mode != before.exposure_mode ||
	    !pentax_software_bulb (params->pentax.model_no, params->pentax.usb_product, &after))
		return GP_ERROR_NOT_SUPPORTED;
	params->pentax.software_bulb_seconds = 0;
	return GP_OK;
}
#endif

/* Name the capability bit a write was refused on.  Without this, every refusal
 * below reports the same bare GP_ERROR_NOT_SUPPORTED (-6), which is
 * indistinguishable from the camera's own PTP_RC_NotSupported -- so "other value
 * settings failed" cannot be attributed per property even with mlog/clog in hand.
 * Measured on a K-1 II: exposurecompensation returned -6 and nothing recorded
 * whether that was our gate refusing or the body refusing.  19 of 28
 * _put_Pentax_* paths return -6 with no log line at all. */
static const char *
pentax_change_bit_name (uint32_t change_bit)
{
	switch (change_bit) {
	case PENTAX_CONDITION_CAN_CHANGE_AV: return "AV-changeable";
	case PENTAX_CONDITION_CAN_CHANGE_TV: return "Tv-changeable";
	case PENTAX_CONDITION_CAN_CHANGE_SV: return "Sv-changeable";
	case PENTAX_CONDITION_CAN_CHANGE_XV: return "Xv-changeable";
	default: return "unknown-bit";
	}
}

static int
_pentax_exposure_write_preflight (PTPParams *params, uint32_t change_bit,
	PentaxConditions *conditions)
{
	int result = _pentax_readiness_preflight (params, conditions);

	if (result < GP_OK)
		return result;
	if (!(conditions->capability_flags & change_bit)) {
		const char *mode_name = pentax_exposure_mode_name (
			conditions->exposure_mode);

		GP_LOG_E ("pentax-write: refusing write; body reports %s=no "
			"(exposure mode %u/%s, capability flags 0x%08x)",
			pentax_change_bit_name (change_bit),
			conditions->exposure_mode,
			mode_name ? mode_name : "unmeasured code",
			conditions->capability_flags);
		return GP_ERROR_NOT_SUPPORTED;
	}
	return GP_OK;
}

/* Bounded live-conditions verification after an exposure-property write.
 * Compares the parsed conditions against the expected numerator/denominator
 * pair for up to ten 100 ms attempts, mirroring IT2's asynchronous polling.
 *
 * required_capability is a capability bit that must still be set on every fresh
 * sample for that field to mean what the caller thinks it means; pass 0 when
 * the field is mode-independent.  It is re-checked per sample rather than once
 * from the caller's pre-write snapshot: the dial can move between the preflight
 * and a verification attempt, and in Bulb offsets 272/276 hold the bulb timer
 * instead of the applied shutter speed -- exactly the field that produced the
 * #143 false pass. */
static int
_pentax_verify_rational_in_conditions (PTPParams *params,
	uint32_t expect_num, uint32_t expect_den,
	uint32_t (*get_num)(const PentaxConditions *),
	uint32_t (*get_den)(const PentaxConditions *),
	uint32_t required_capability)
{
	PentaxConditions conditions;
	unsigned char *condition_data = NULL;
	unsigned int condition_size = 0;
	unsigned int attempt;
	uint16_t ret;
	int result;
	int capability_lost = 0;

	result = GP_ERROR;
	/* Increased from 5 to 10 attempts (500ms -> 1s) to accommodate
	 * slower condition updates on some camera models (issue #49).
	 * The PTP write succeeds but conditions may take longer to reflect
	 * the new value, especially for WB and aperture. */
	for (attempt = 1; attempt <= 10; attempt++) {
		if (gp_context_cancel (ptp_context_get (params->data)) ==
			GP_CONTEXT_FEEDBACK_CANCEL) {
			return GP_ERROR_CANCEL;
		}
		usleep (100000);
		condition_data = NULL;
		condition_size = 0;
		ret = ptp_pentax_get_all_conditions (params, &condition_data,
			&condition_size);
		if (ret != PTP_RC_OK) {
			free (condition_data);
			return translate_ptp_result (ret);
		}
		result = pentax_parse_conditions (condition_data,
			condition_size, &conditions);
		free (condition_data);
		if (result < GP_OK)
			break;
		if (!pentax_conditions_are_idle (&conditions)) {
			GP_LOG_D ("Pentax rational verification attempt %u deferred while "
				"camera is task-changing or active", attempt);
			result = GP_ERROR;
			continue;
		}
		if (required_capability &&
			!(conditions.capability_flags & required_capability)) {
			/* The mode changed underneath the write.  This field no longer
			 * carries the value that was written, so nothing in it can
			 * confirm the write -- and a stale match here is the false pass
			 * this path exists to avoid.  Never accept; report unconfirmed. */
			GP_LOG_D ("Pentax rational verification attempt %u: required "
				"capability 0x%08x cleared, conditions no longer hold "
				"the written value", attempt, required_capability);
			capability_lost = 1;
			result = GP_ERROR;
			continue;
		}
		GP_LOG_D ("Pentax rational verification attempt %u: "
			"expected=%u/%u, conditions=%u/%u", attempt,
			expect_num, expect_den,
			get_num (&conditions), get_den (&conditions));
		if ((get_num (&conditions) == expect_num) &&
			(get_den (&conditions) == expect_den)) {
			return GP_OK;
		}
		result = GP_ERROR;
	}
	if (capability_lost)
		/* The write may or may not have taken effect; what is certain is that
		 * the driver cannot tell, which must not be reported as success. */
		gp_context_error (ptp_context_get (params->data),
			_("Pentax write of %u/%u could not be confirmed: the camera "
			"left the mode in which that setting is readable while the "
			"write was being verified."),
			expect_num, expect_den);
	else if (result == GP_ERROR)
		gp_context_error (ptp_context_get (params->data),
			_("Pentax write was acknowledged but conditions retained "
			"%u/%u after 1000 ms (requested %u/%u)."),
			get_num (&conditions), get_den (&conditions),
			expect_num, expect_den);
	return result;
}

static uint32_t _pentax_cond_aperture_num (const PentaxConditions *c)
	{ return c->aperture_numerator; }
static uint32_t _pentax_cond_aperture_den (const PentaxConditions *c)
	{ return c->aperture_denominator; }
static uint32_t _pentax_cond_ev_num (const PentaxConditions *c)
	{ return (uint32_t)c->exposure_comp_numerator; }
static uint32_t _pentax_cond_ev_den (const PentaxConditions *c)
	{ return c->exposure_comp_denominator; }

/* True when two readings of the same property type hold the same value. */
static int
_pentax_propvalue_equal (uint16_t datatype, const PTPPropValue *a,
	const PTPPropValue *b)
{
	switch (datatype) {
	case PTP_DTC_UINT8:  return a->u8  == b->u8;
	case PTP_DTC_UINT16: return a->u16 == b->u16;
	case PTP_DTC_UINT32: return a->u32 == b->u32;
	case PTP_DTC_UINT64: return a->u64 == b->u64;
	default:             return 0;
	}
}

/* Render a property value for a diagnostic.  format is an optional body-specific
 * formatter (e.g. the shutter-speed label) so a mismatch can be reported in the
 * units the caller used rather than as a bare integer. */
static void
_pentax_propvalue_text (uint16_t datatype, const PTPPropValue *v,
	int (*format)(uint64_t, char *, size_t), char *buf, size_t buflen)
{
	uint64_t raw;

	switch (datatype) {
	case PTP_DTC_UINT8:  raw = v->u8;  break;
	case PTP_DTC_UINT16: raw = v->u16; break;
	case PTP_DTC_UINT32: raw = v->u32; break;
	case PTP_DTC_UINT64: raw = v->u64; break;
	default:
		snprintf (buf, buflen, "<unsupported type 0x%04x>", datatype);
		return;
	}
	if (format && format (raw, buf, buflen) == 0)
		return;
	snprintf (buf, buflen, "%llu", (unsigned long long) raw);
}

/* Shared verification for vendor-property writes: read the property back over
 * GetDevicePropValue for up to ten 100 ms attempts, waiting for an idle frame.
 *
 * This is the single mechanism every Pentax exposure/WB write verifies through
 * (issue #27 requires that consistency).  Two properties cannot be verified
 * from conditions at all: white balance's conditions field is a UI enum in a
 * different domain than the wire value, and the shutter field (offsets 272/276)
 * is the bulb timer in Bulb but the applied shutter speed in Manual.  Comparing
 * a requested shutter against that field let a write the body refused return
 * GP_OK whenever the request happened to equal the pre-existing bulb timer --
 * a false pass, which is worse than an error because the caller believes the
 * shutter is set.  GetDevicePropValue is also never served from the descriptor
 * cache (params->cachetime), so it reports what the body holds now rather than
 * a descriptor read earlier in the session.
 *
 * Properties whose conditions field is live and in the same domain as the wire
 * value (drive mode, aperture, exposure compensation) stay on
 * _pentax_verify_rational_in_conditions; both mechanisms report the requested
 * and the actual value on failure.
 *
 * Returns GP_OK when the body reports the requested value, GP_ERROR when it
 * holds something else after the window or never produced a readable value,
 * GP_ERROR_CANCEL, or GP_ERROR_NOT_SUPPORTED when the body refuses
 * GetDevicePropValue for that property altogether -- which callers must not
 * report as a failed write, because nothing was learned about the value. */
static int
_pentax_verify_property_value (PTPParams *params, uint32_t property,
	uint16_t datatype, const PTPPropValue *expected,
	int (*format)(uint64_t, char *, size_t))
{
	PTPPropValue actual;
	PentaxConditions conditions;
	unsigned char *condition_data = NULL;
	unsigned int condition_size = 0;
	unsigned int attempt;
	uint16_t ret;
	int result;
	int got_value = 0;
	char expected_text[32];
	char actual_text[32];

	memset (&actual, 0, sizeof (actual));
	_pentax_propvalue_text (datatype, expected, format, expected_text,
		sizeof (expected_text));

	for (attempt = 1; attempt <= 10; attempt++) {
		if (gp_context_cancel (ptp_context_get (params->data)) ==
			GP_CONTEXT_FEEDBACK_CANCEL)
			return GP_ERROR_CANCEL;
		usleep (100000);
		condition_data = NULL;
		condition_size = 0;
		ret = ptp_pentax_get_all_conditions (params, &condition_data,
			&condition_size);
		if (ret == PTP_RC_DeviceBusy) {
			/* Transient class (issue #119): retry within the same bounded
			 * budget; other non-OK codes still return immediately. */
			free (condition_data);
			GP_LOG_D ("Pentax property 0x%04x verification attempt %u "
				"deferred: conditions poll transiently busy (0x2019)",
				property, attempt);
			continue;
		}
		if (ret != PTP_RC_OK) {
			free (condition_data);
			return translate_ptp_result (ret);
		}
		result = pentax_parse_conditions (condition_data, condition_size,
			&conditions);
		free (condition_data);
		if (result < GP_OK)
			return result;
		if (!pentax_conditions_are_idle (&conditions)) {
			GP_LOG_D ("Pentax property 0x%04x verification attempt %u deferred "
				"while camera is task-changing or active", property, attempt);
			continue;
		}
		memset (&actual, 0, sizeof (actual));
		ret = ptp_getdevicepropvalue (params, property, &actual, datatype);
		if (ret == PTP_RC_OperationNotSupported)
			/* The body will not answer GetDevicePropValue for this property at
			 * all.  That is not evidence the write failed, so report it as a
			 * capability limit rather than a generic error the caller would read
			 * as "the camera rejected the value".  Only this code is singled out:
			 * every other failure keeps going through translate_ptp_result
			 * unchanged, so white balance -- which already verified this way and
			 * is confirmed to answer for 0x5005 -- returns exactly what it
			 * returned before. */
			return GP_ERROR_NOT_SUPPORTED;
		if (ret == PTP_RC_DeviceBusy) {
			/* Transient class (issue #119): the read-back itself was
			 * rejected while task-changing; retry next attempt. */
			GP_LOG_D ("Pentax property 0x%04x verification attempt %u "
				"deferred: read-back transiently busy (0x2019)",
				property, attempt);
			continue;
		}
		if (ret != PTP_RC_OK)
			return translate_ptp_result (ret);
		_pentax_propvalue_text (datatype, &actual, format, actual_text,
			sizeof (actual_text));
		got_value = 1;
		GP_LOG_D ("Pentax property 0x%04x verification attempt %u: "
			"requested=%s, actual=%s", property, attempt,
			expected_text, actual_text);
		if (_pentax_propvalue_equal (datatype, &actual, expected))
			return GP_OK;
	}
	if (!got_value) {
		/* Every idle frame deferred the read or the read failed without a
		 * usable value: there is no actual state to report. */
		gp_context_error (ptp_context_get (params->data),
			_("Pentax write to property 0x%04x could not be read back "
			"after 1000 ms (requested %s)."), property, expected_text);
		return GP_ERROR;
	}
	_pentax_propvalue_text (datatype, &actual, format, actual_text,
		sizeof (actual_text));
	/* Issue #27: a verification failure must reach the caller with the
	 * camera's actual state.  GP_LOG_E only reaches the logging API, so a
	 * caller that installed an error callback but no log callback received a
	 * bare GP_ERROR and could not tell what the body holds.  gp_context_error
	 * reports through the context and logs at GP_LOG_ERROR as well, so both
	 * audiences get requested and actual from one call. */
	gp_context_error (ptp_context_get (params->data),
		_("Pentax write to property 0x%04x was acknowledged but the body "
		"still reports %s after 1000 ms (requested %s)."),
		property, actual_text, expected_text);
	return GP_ERROR;
}

static int
_pentax_verify_u16_property (PTPParams *params, uint32_t property,
	uint16_t expected)
{
	PTPPropValue value;
	int result;

	memset (&value, 0, sizeof (value));
	value.u16 = expected;
	result = _pentax_verify_property_value (params, property, PTP_DTC_UINT16,
		&value, NULL);
	/* White balance already verified this way and is confirmed to answer
	 * GetDevicePropValue for 0x5005, so its return codes are unchanged. */
	return result;
}

static int
_get_Pentax_DirectAperture (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	memset (&desc, 0, sizeof (desc));
	ret = ptp_generic_getdevicepropdesc (params, PTP_DPC_FNumber, &desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	result = _get_FNumber (camera, widget, menu, &desc);
	ptp_free_devicepropdesc (&desc);
	return result;
}

static int
_put_Pentax_DirectAperture (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	PTPPropValue value;
	PentaxConditions conditions;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	result = _pentax_exposure_write_preflight (params,
		PENTAX_CONDITION_CAN_CHANGE_AV, &conditions);
	if (result < GP_OK)
		return result;
	memset (&desc, 0, sizeof (desc));
	memset (&value, 0, sizeof (value));
	ret = ptp_generic_getdevicepropdesc (params, PTP_DPC_FNumber, &desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	result = _put_FNumber (camera, widget, &value, &desc, alreadyset);
	if (result == GP_OK) {
		ret = ptp_generic_setdevicepropvalue (params, PTP_DPC_FNumber,
			&value, PTP_DTC_UINT16);
		result = translate_ptp_result (ret);
		if (result == GP_OK)
			result = _pentax_verify_rational_in_conditions (params,
				/* PTP FNumber is hundredths (400 == f/4), while
				 * Pentax conditions store a tenths numerator over 10. */
				value.u16 / 10, 10,
				_pentax_cond_aperture_num,
				_pentax_cond_aperture_den,
				PENTAX_CONDITION_CAN_CHANGE_AV);
		if (alreadyset)
			*alreadyset = 1;
	}
	ptp_free_devicepropdesc (&desc);
	return result;
}

static int
_get_Pentax_DirectEV (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	memset (&desc, 0, sizeof (desc));
	ret = ptp_generic_getdevicepropdesc (params,
		PTP_DPC_ExposureBiasCompensation, &desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	if (desc.DataType != PTP_DTC_INT16) {
		ptp_free_devicepropdesc (&desc);
		return GP_ERROR_NOT_SUPPORTED;
	}
	if ((desc.FormFlag == PTP_DPFF_Enumeration) &&
	    (desc.FORM.Enum.NumberOfValues > 0)) {
		result = _get_ExpCompensation (camera, widget, menu, &desc);
	} else {
		/* The K-3 III returns no enumeration for 0x5010.  Expose a
		 * text widget with the raw thousandths value rather than
		 * inventing a step size; writes remain enum-gated so none
		 * can occur until the camera advertises choices. */
		char buf[32];
		gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
		gp_widget_set_name (*widget, menu->name);
		snprintf (buf, sizeof (buf), "%d", desc.CurrentValue.i16);
		gp_widget_set_value (*widget, buf);
		gp_widget_set_readonly (*widget, 1);
		result = GP_OK;
	}
	if (result == GP_OK && desc.GetSet != PTP_DPGS_GetSet)
		gp_widget_set_readonly (*widget, 1);
	ptp_free_devicepropdesc (&desc);
	return result;
}

/* Live-view AF position write (0xd036).  IT2 payload is 8 bytes:
 * {2,0,0,0, Xlo,Xhi, Ylo,Yhi}.  A 4-byte response means the geometry
 * centre.  Coordinates are bounded by the live-view area read fresh in
 * the same session; the write is verified by reading the position back. */
static int
_get_Pentax_LiveViewAFPosition (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PentaxLiveViewGeometry geometry;
	unsigned char *data = NULL;
	unsigned int size;
	uint16_t x, y, ret;
	char buf[64];
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewAreaInfo, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	result = pentax_parse_live_view_geometry (data, size, &geometry);
	free (data);
	if (result < GP_OK)
		return result;
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewAFPosition, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	result = pentax_parse_live_view_af_position (data, size, &geometry,
		&x, &y);
	free (data);
	if (result < GP_OK)
		return result;
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	snprintf (buf, sizeof (buf), "%u,%u", x, y);
	gp_widget_set_value (*widget, buf);
	return GP_OK;
}

static int
_put_Pentax_LiveViewAFPosition (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PentaxLiveViewGeometry geometry;
	unsigned char *data = NULL, out[8];
	unsigned int size, xr, yr;
	const char *value;
	uint16_t x, y, rx, ry, ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	if ((sscanf (value, "%u,%u", &xr, &yr) != 2))
		return GP_ERROR_BAD_PARAMETERS;
	if ((xr > 0xffff) || (yr > 0xffff))
		return GP_ERROR_BAD_PARAMETERS;
	x = (uint16_t)xr;
	y = (uint16_t)yr;
	/* Bound the requested point by the current live-view area. */
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewAreaInfo, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	result = pentax_parse_live_view_geometry (data, size, &geometry);
	free (data);
	if (result < GP_OK)
		return result;
	if ((x >= geometry.area_width) || (y >= geometry.area_height)) {
		GP_LOG_E ("Pentax LV AF position %u,%u outside area %ux%u.",
			x, y, geometry.area_width, geometry.area_height);
		return GP_ERROR_BAD_PARAMETERS;
	}
	CR (pentax_encode_live_view_af_position (x, y, out));
	ret = ptp_pentax_set_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewAFPosition, out, sizeof (out));
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	/* Verify transport with a GET.  Semantics differ per model: the
	 * K-3 III snaps the point to the nearest sensor and echoes it back,
	 * so an exact match is required.  The K-1 II accepts the payload
	 * but always reports the geometry centre, so a structurally valid
	 * 8-byte response is sufficient proof the property is honoured;
	 * requiring echoed coordinates would fail-closed on every
	 * legitimate write.  IT2 tracks the requested spot client-side. */
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewAFPosition, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	result = pentax_parse_live_view_af_position (data, size, &geometry,
		&rx, &ry);
	free (data);
	if (result < GP_OK)
		return result;
	if (params->pentax.model_no == PENTAX_MODEL_K1_MARK_II) {
		GP_LOG_D ("Pentax K-1 II LV AF spot stored (%u,%u); camera does "
			"not echo the selection.", x, y);
	} else if ((rx != x) || (ry != y)) {
		GP_LOG_E ("Pentax LV AF position acknowledged but read-back "
			"reports %u,%u (requested %u,%u).", rx, ry, x, y);
		return GP_ERROR;
	}
	if (alreadyset)
		*alreadyset = 1;
	return GP_OK;
}

/* Focus peaking (0xd02b).  IT2 FocusPeakingMode uses a plain 1-byte
 * SetDevicePropValue payload; values observed: 0=off, 1=on, 2=on+highlight.
 * Read-back is used to verify the write. */
static int
_get_Pentax_FocusPeaking (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char *data = NULL;
	unsigned int size;
	uint8_t mode;
	uint16_t ret;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	/* d02b is a Live View-session control. Outside PC-LV the K-1 II
	 * accepts the SET but returns an empty/stale value; expose it only
	 * when this libgphoto2 session owns an active Live View session. */
	if ((params->pentax.model_no == PENTAX_MODEL_K1_MARK_II) && !params->inliveview)
		return GP_ERROR_NOT_SUPPORTED;
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_FocusPeaking, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	if (size < 1) {
		free (data);
		return GP_ERROR_CORRUPTED_DATA;
	}
	mode = data[0];
	free (data);
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, "off");
	gp_widget_add_choice (*widget, "on");
	gp_widget_add_choice (*widget, "on+outline");
	gp_widget_set_value (*widget,
		mode == 2 ? "on+outline" : mode == 1 ? "on" : "off");
	return GP_OK;
}

static int
_put_Pentax_FocusPeaking (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char out[1], *data = NULL;
	unsigned int size;
	const char *value;
	uint8_t mode;
	uint16_t ret;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	/* Do not issue a silent no-op outside the active LV session. */
	if ((params->pentax.model_no == PENTAX_MODEL_K1_MARK_II) && !params->inliveview)
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	if (!strcmp (value, "on")) {
		mode = 1;
	} else if (!strcmp (value, "on+outline")) {
		mode = 2;
	} else if (!strcmp (value, "off")) {
		mode = 0;
	} else {
		return GP_ERROR_BAD_PARAMETERS;
	}
	out[0] = mode;
	ret = ptp_pentax_set_device_prop_raw (params,
		PTP_DPC_PENTAX_FocusPeaking, out, sizeof (out));
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	/* Verify by read-back. */
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_FocusPeaking, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	if (size < 1 || data[0] != mode) {
		GP_LOG_E ("Pentax focus peaking write not echoed (got %u, "
			"wanted %u).", size >= 1 ? data[0] : 0xff, mode);
		free (data);
		return GP_ERROR_NOT_SUPPORTED;
	}
	free (data);
	return GP_OK;
}

/* PC live-view output mode (0xd035).  IT2 writes a plain 1-byte value:
 * 0=normal LV, 1=PC-LV output. */
static int
_get_Pentax_UsbLiveViewMode (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char *data = NULL;
	unsigned int size;
	uint8_t mode;
	uint16_t ret;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	/* IT2 only drives high-resolution PC live view when
	 * _isPcLvHighResolutionSupported is set (K-3 III family).  The K-1
	 * family uses the separate direct-start preview path instead; the
	 * K-1 II answers with an empty data phase if this property is read
	 * as though it were a high-resolution PC-LV body (HW finding). */
	if (!pentax_model_supports_pc_live_view (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_UsbLiveViewMode, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	if (size < 1) {
		free (data);
		return GP_ERROR_CORRUPTED_DATA;
	}
	mode = data[0];
	free (data);
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, "off");
	gp_widget_add_choice (*widget, "on");
	gp_widget_set_value (*widget, mode == 1 ? "on" : "off");
	return GP_OK;
}

static int
_put_Pentax_UsbLiveViewMode (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char out[1];
	const char *value;
	uint8_t mode;
	uint16_t ret;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_pc_live_view (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	if (!strcmp (value, "on")) {
		mode = 1;
	} else if (!strcmp (value, "off")) {
		mode = 0;
	} else {
		return GP_ERROR_BAD_PARAMETERS;
	}
	/* No read-back verify here: the K-3 III keeps reporting the previous
	 * value until a live-view session restarts, and the K-1 II does not
	 * return a usable value at all. */
	out[0] = mode;
	ret = ptp_pentax_set_device_prop_raw (params,
		PTP_DPC_PENTAX_UsbLiveViewMode, out, sizeof (out));
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	return GP_OK;
}

/* Generic IT2-faithful UINT8 device-prop widget helper.  All of the
 * properties below are written by IT2 as a plain 1-byte SetDevicePropValue
 * payload; choices come from the camera's own descriptor enumeration where
 * one exists, otherwise from the IT2 nominal tables. */
static int
_pentax_u8_prop_get (PTPParams *params, uint16_t propcode, uint8_t *value)
{
	unsigned char *data = NULL;
	unsigned int size;
	uint16_t ret;

	ret = ptp_pentax_get_device_prop_raw (params, propcode, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	if (size < 1) {
		free (data);
		return GP_ERROR_CORRUPTED_DATA;
	}
	*value = data[0];
	free (data);
	return GP_OK;
}

static int
_pentax_u8_prop_put (PTPParams *params, uint16_t propcode, uint8_t value)
{
	unsigned char out[1];

	out[0] = value;
	return translate_ptp_result (ptp_pentax_set_device_prop_raw (params,
		propcode, out, sizeof (out)));
}

/* Exposure bracketing mode (0xd014).  IT2 EvBracketMode: nominal index
 * 0=OFF, 1="3", 2="5", 3="+2", 4="-2"; wire value is the nominal index. */
static const struct { const char *name; uint8_t wire; } _pentax_bracket_modes[] = {
	{ "off", 0 }, { "3", 1 }, { "5", 2 }, { "+2", 3 }, { "-2", 4 }
};

static int
_get_Pentax_BracketMode (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	uint8_t mode;
	unsigned int i;
	char buf[16];
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	/* IT2 only exposes bracket controls when _isExpBracketSupport is set
	 * (K-3 III family, 645Z); other bodies answer with an empty data
	 * phase (K-1 II HW finding). */
	if (!pentax_model_supports_exp_bracket (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	result = _pentax_u8_prop_get (params,
		PTP_DPC_PENTAX_ExposureBracketingMode, &mode);
	if (result < GP_OK)
		return result;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (i = 0; i < ARRAYSIZE (_pentax_bracket_modes); i++)
		gp_widget_add_choice (*widget, _(_pentax_bracket_modes[i].name));
	for (i = 0; i < ARRAYSIZE (_pentax_bracket_modes); i++)
		if (_pentax_bracket_modes[i].wire == mode) {
			gp_widget_set_value (*widget,
				_(_pentax_bracket_modes[i].name));
			return GP_OK;
		}
	snprintf (buf, sizeof (buf), "%u", mode);
	gp_widget_add_choice (*widget, buf);
	gp_widget_set_value (*widget, buf);
	return GP_OK;
}

static int
_put_Pentax_BracketMode (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	const char *value;
	unsigned int i;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_exp_bracket (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	for (i = 0; i < ARRAYSIZE (_pentax_bracket_modes); i++)
		if (!strcmp (value, _(_pentax_bracket_modes[i].name)))
			return _pentax_u8_prop_put (params,
				PTP_DPC_PENTAX_ExposureBracketingMode,
				_pentax_bracket_modes[i].wire);
	return GP_ERROR_BAD_PARAMETERS;
}

/* Exposure bracketing step (0xd015).  IT2 RefreshExpBracketStepList reads
 * the descriptor enum and displays value/10 ("0.3","0.5",...,"2.0");
 * writes are a plain 1-byte raw step value. */
static int
_get_Pentax_BracketStep (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	uint8_t cur;
	unsigned int i;
	char buf[16];
	uint16_t ret;
	int have_enum = 0;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_exp_bracket (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	memset (&desc, 0, sizeof (desc));
	ret = ptp_generic_getdevicepropdesc (params,
		PTP_DPC_PENTAX_ExposureBracketingStep, &desc);
	if (ret == PTP_RC_OK &&
	    desc.DataType == PTP_DTC_UINT8 &&
	    desc.FormFlag == PTP_DPFF_Enumeration &&
	    desc.FORM.Enum.NumberOfValues > 0)
		have_enum = 1;
	result = _pentax_u8_prop_get (params,
		PTP_DPC_PENTAX_ExposureBracketingStep, &cur);
	if (result < GP_OK) {
		ptp_free_devicepropdesc (&desc);
		return result;
	}
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (have_enum) {
		for (i = 0; i < desc.FORM.Enum.NumberOfValues; i++) {
			uint8_t step = desc.FORM.Enum.SupportedValue[i].u8;
			if (!step) /* IT2 RefreshExpBracketStepList skips zero. */
				continue;
			snprintf (buf, sizeof (buf), "%.1f", step / 10.0);
			gp_widget_add_choice (*widget, buf);
		}
	} else {
		/* Full set observed on K-3 III when no enumeration given. */
		static const uint8_t steps[] = { 50,47,43,40,37,33,30,27,23,
			20,17,13,10,7,3 };
		for (i = 0; i < ARRAYSIZE (steps); i++) {
			snprintf (buf, sizeof (buf), "%.1f", steps[i] / 10.0);
			gp_widget_add_choice (*widget, buf);
		}
	}
	/* SupportedValue belongs to desc until the labels have been copied. */
	ptp_free_devicepropdesc (&desc);
	snprintf (buf, sizeof (buf), "%.1f", cur / 10.0);
	if (cur)
		gp_widget_add_choice (*widget, buf);
	return gp_widget_set_value (*widget, buf);
}

static int
_put_Pentax_BracketStep (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	const char *value;
	long whole, tenth;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_exp_bracket (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	/* Locale-safe parse of "W.D" (one decimal digit): avoid atof(),
	 * which breaks under comma-decimal locales. */
	{
		char *end;
		whole = strtol (value, &end, 10);
		if (end == value || (*end != '.' && *end != ',') ||
			end[1] < '0' || end[1] > '9')
			return GP_ERROR_BAD_PARAMETERS;
		tenth = end[1] - '0';
	}
	if (whole < 0 || whole > 5 || (whole == 5 && tenth != 0))
		return GP_ERROR_BAD_PARAMETERS;
	return _pentax_u8_prop_put (params,
		PTP_DPC_PENTAX_ExposureBracketingStep,
		(uint8_t)(whole * 10 + tenth));
}

/* Custom Image mode (0xd020).  IT2 CIMode writes a 1-byte internal code.
 * Nominal order per CIModeLUT + MainWindow.xaml combobox; internal codes
 * from NominalToInternal: 255,1,0,2,3,4,12,9,6,11,8,7,5,10. */
static const struct { const char *name; uint8_t wire; } _pentax_ci_modes[] = {
	{ "autoselect", 255 }, { "vivid", 1 }, { "natural", 0 },
	{ "portrait", 2 }, { "landscape", 3 }, { "miyabi", 4 },
	{ "satobi", 12 }, { "poptune", 9 }, { "honoka", 6 },
	{ "flat", 11 }, { "bleach bypass", 8 }, { "reversal film", 7 },
	{ "monotone", 5 }, { "cross process", 10 }
};

static int
_get_Pentax_CIMode (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	uint8_t mode;
	unsigned int i;
	char buf[16];
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	result = _pentax_u8_prop_get (params,
		PTP_DPC_PENTAX_CustomImageMode, &mode);
	if (result < GP_OK)
		return result;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (i = 0; i < ARRAYSIZE (_pentax_ci_modes); i++)
		gp_widget_add_choice (*widget, _(_pentax_ci_modes[i].name));
	for (i = 0; i < ARRAYSIZE (_pentax_ci_modes); i++)
		if (_pentax_ci_modes[i].wire == mode) {
			gp_widget_set_value (*widget,
				_(_pentax_ci_modes[i].name));
			return GP_OK;
		}
	snprintf (buf, sizeof (buf), "%u", mode);
	gp_widget_add_choice (*widget, buf);
	gp_widget_set_value (*widget, buf);
	return GP_OK;
}

static int
_put_Pentax_CIMode (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	const char *value;
	unsigned int i;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	for (i = 0; i < ARRAYSIZE (_pentax_ci_modes); i++)
		if (!strcmp (value, _(_pentax_ci_modes[i].name)))
			return _pentax_u8_prop_put (params,
				PTP_DPC_PENTAX_CustomImageMode,
				_pentax_ci_modes[i].wire);
	return GP_ERROR_BAD_PARAMETERS;
}

/* Composition adjustment switch (0xd02a).  IT2 CompositionAdjustmentSw:
 * plain boolean, 1-byte payload. */
static int
_get_Pentax_CompositionAdjust (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	uint8_t mode;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	/* IT2 gates the composition UI on _isCompositionAdjSupported
	 * (K-3 III family, KP); other bodies answer with an empty data
	 * phase (K-1 II HW finding). */
	if (!pentax_model_supports_composition_adjust (
	    params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	result = _pentax_u8_prop_get (params, 0xd02a, &mode);
	if (result < GP_OK)
		return result;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, _("off"));
	gp_widget_add_choice (*widget, _("on"));
	gp_widget_set_value (*widget, mode == 1 ? _("on") : _("off"));
	return GP_OK;
}

static int
_put_Pentax_CompositionAdjust (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	const char *value;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_composition_adjust (
	    params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	if (!strcmp (value, _("on")))
		return _pentax_u8_prop_put (params, 0xd02a, 1);
	if (!strcmp (value, _("off")))
		return _pentax_u8_prop_put (params, 0xd02a, 0);
	return GP_ERROR_BAD_PARAMETERS;
}

/* Cross process type (0xd02c).  IT2 CICrossProcessType maps user values
 * 0..3 to wire 1..4 and presets >3 to wire+32-3 (offset encoding).
 * HW finding (session 20, K-3 III family): the camera rejects writes
 * (error -1) unless CI mode (0xd020) is set to "cross process" first;
 * with that mode active both user values and presets write and read
 * back cleanly.  On a K-1 II (2026-09-02 probe, evidence:
 * docs/pentax/evidence/2026-09-02/k1ii-d02c-probe.log) the property GET
 * returns PTP_RC_DevicePropNotSupported and SET returns
 * PTP_RC_AccessDenied even with d020=10, so gate on the k3iii family. */
static int
_get_Pentax_CrossProcess (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	uint8_t mode, display;
	char buf[16];
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_cross_process (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	result = _pentax_u8_prop_get (params,
		PTP_DPC_PENTAX_CustomImageCrossProcess, &mode);
	if (result < GP_OK)
		return result;
	display = (mode > 32) ? mode - 32 + 3 : mode - 1;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, "0");
	gp_widget_add_choice (*widget, "1");
	gp_widget_add_choice (*widget, "2");
	gp_widget_add_choice (*widget, "3");
	snprintf (buf, sizeof (buf), "%u", display);
	if (display > 3)
		gp_widget_add_choice (*widget, buf);
	gp_widget_set_value (*widget, buf);
	return GP_OK;
}

static int
_put_Pentax_CrossProcess (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	const char *value;
	long v;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_cross_process (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	v = strtol (value, NULL, 10);
	if (v < 0 || v > 35)
		return GP_ERROR_BAD_PARAMETERS;
	return _pentax_u8_prop_put (params,
		PTP_DPC_PENTAX_CustomImageCrossProcess,
		(uint8_t)((v > 3) ? v - 3 + 32 : v + 1));
}

/* Detailed Custom Image parameters (0xd021-0xd029) and the color-temperature
 * white-balance value (0xd018) are plain single-value device properties that
 * the IT2 protocol reads and writes directly.  Their ranges and signedness are
 * camera-defined and differ per parameter (saturation/hue/key are signed,
 * filter/monotone/toning/fine-sharpness unsigned, color temperature a UINT16),
 * so - exactly as for ExtendedISO above - the widget is built from the
 * camera's own descriptor via _get_INT/_put_INT rather than a hard-coded
 * table.  The descriptor is the only authoritative source of the supported
 * values; a body that does not implement the property fails closed here.
 *
 * A descriptor that advertises no concrete values is not a usable control:
 * the recorded K-3 III returns empty enumerations for 0xd024-0xd026
 * (docs/pentax/evidence/2026-08-21/H1.4/README.md), which would otherwise
 * render a zero-choice radio widget whose manually-supplied values bypass any
 * source-defined value list.  Such properties are withheld (fail closed) until
 * a source-derived value list exists, per AGENTS.md ("do not infer support
 * from ... a GetSet descriptor alone"). */
static int
_pentax_prop_get (Camera *camera, CameraWidget **widget,
	struct submenu *menu, uint16_t code)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	memset (&desc, 0, sizeof (desc));
	ret = ptp_generic_getdevicepropdesc (params, code, &desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	if (desc.FormFlag == PTP_DPFF_Enumeration &&
			desc.FORM.Enum.NumberOfValues == 0) {
		ptp_free_devicepropdesc (&desc);
		return GP_ERROR_NOT_SUPPORTED;
	}
	/* A form-less descriptor is only admitted for the one source-authorised
	 * scalar whose domain is known.  IT2's 0xd018 color-temperature control is
	 * a GetSet UINT16; all other form-less scalars remain withheld because a
	 * descriptor alone does not establish a safe value domain. */
	if (desc.FormFlag == PTP_DPFF_None) {
		if (code != PTP_DPC_PENTAX_ColorTemperature ||
		    desc.GetSet != PTP_DPGS_GetSet ||
		    desc.DataType != PTP_DTC_UINT16) {
			ptp_free_devicepropdesc (&desc);
			return GP_ERROR_NOT_SUPPORTED;
		}
	}
	result = _get_INT (camera, widget, menu, &desc);
	ptp_free_devicepropdesc (&desc);
	return result;
}

static int
_pentax_prop_put (Camera *camera, CameraWidget *widget,
	int *alreadyset, uint16_t code)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	PTPPropValue value;
	PTPPropValue readback;
	unsigned int attempt;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	memset (&desc, 0, sizeof (desc));
	memset (&value, 0, sizeof (value));
	ret = ptp_generic_getdevicepropdesc (params, code, &desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	if (desc.GetSet != PTP_DPGS_GetSet) {
		ptp_free_devicepropdesc (&desc);
		return GP_ERROR_NOT_SUPPORTED;
	}
	result = _put_INT (camera, widget, &value, &desc, alreadyset);
	if (result == GP_OK && desc.FormFlag == PTP_DPFF_None) {
		if (code != PTP_DPC_PENTAX_ColorTemperature ||
		    desc.DataType != PTP_DTC_UINT16) {
			GP_LOG_E ("Pentax property 0x%04x rejected: a form-less "
				"scalar has no source-derived IT2 value domain.", code);
			result = GP_ERROR_NOT_SUPPORTED;
		} else if (!pentax_color_temperature_value_is_source_valid (
				value.u16)) {
			GP_LOG_E ("Pentax color temperature %u K rejected: IT2 "
				"domain is 2500..10000 K in 10 K steps.", value.u16);
			result = GP_ERROR_BAD_PARAMETERS;
		}
	}
	if (result == GP_OK) {
		/* These are Custom-Image / white-balance settings, not exposure
		 * settings mirrored in the conditions block, so (like the other
		 * non-exposure vendor writes) they need only the shared
		 * readiness barrier, not a conditions capability bit. */
		PentaxConditions conditions;
		result = _pentax_readiness_preflight (params, &conditions);
	}
	if (result == GP_OK) {
		ret = ptp_setdevicepropvalue (params, code, &value, desc.DataType);
		result = translate_ptp_result (ret);
		if (result == GP_OK) {
			/* A PTP 0x2001 acknowledges the write but does not prove the
			 * camera applied it (AGENTS.md "hardware truth rules"): the
			 * current white-balance or Custom Image mode can silently
			 * reject the parameter.  Read the raw value back through
			 * GetDevicePropValue (uncached) and require it to match,
			 * mirroring the bounded verification used for ExtendedISO. */
			result = GP_ERROR;
			for (attempt = 1; attempt <= 10; attempt++) {
				if (gp_context_cancel (ptp_context_get (params->data)) ==
				    GP_CONTEXT_FEEDBACK_CANCEL) {
					result = GP_ERROR_CANCEL;
					break;
				}
				usleep (100000);
				{
					PentaxConditions post_conditions;
					int post_result = _pentax_wait_for_idle (params,
						&post_conditions);
					if (post_result < GP_OK) {
						result = post_result;
						break;
					}
				}
				memset (&readback, 0, sizeof (readback));
				ret = ptp_getdevicepropvalue (params, code, &readback,
					desc.DataType);
				if (ret != PTP_RC_OK) {
					result = translate_ptp_result (ret);
					break;
				}
				switch (desc.DataType) {
				case PTP_DTC_UINT8:
					result = readback.u8  == value.u8  ? GP_OK : GP_ERROR; break;
				case PTP_DTC_INT8:
					result = readback.i8  == value.i8  ? GP_OK : GP_ERROR; break;
				case PTP_DTC_UINT16:
					result = readback.u16 == value.u16 ? GP_OK : GP_ERROR; break;
				case PTP_DTC_INT16:
					result = readback.i16 == value.i16 ? GP_OK : GP_ERROR; break;
				case PTP_DTC_UINT32:
					result = readback.u32 == value.u32 ? GP_OK : GP_ERROR; break;
				case PTP_DTC_INT32:
					result = readback.i32 == value.i32 ? GP_OK : GP_ERROR; break;
				default:
					/* Non-scalar wire type: there is no scalar to
					 * compare, so accept the acknowledged write
					 * rather than guess at a compound encoding. */
					result = GP_OK;
					break;
				}
				if (result == GP_OK)
					break;
			}
			if (result == GP_ERROR)
				GP_LOG_E ("Pentax property 0x%04x write was acknowledged "
					"but the read-back value did not match after "
					"1000 ms.", code);
		}
	}
	ptp_free_devicepropdesc (&desc);
	return result;
}

#define PENTAX_DEFINE_PROP_ACCESSORS(fn, code, supports)			\
static int								\
_get_Pentax_##fn (CONFIG_GET_ARGS)					\
{									\
	if (!pentax_##supports (camera->pl->params.pentax.model_no))	\
		return GP_ERROR_NOT_SUPPORTED;				\
	return _pentax_prop_get (camera, widget, menu, (code));		\
}									\
static int								\
_put_Pentax_##fn (CONFIG_PUT_ARGS)					\
{									\
	if (!pentax_##supports (camera->pl->params.pentax.model_no))	\
		return GP_ERROR_NOT_SUPPORTED;				\
	return _pentax_prop_put (camera, widget, alreadyset, (code));	\
}

PENTAX_DEFINE_PROP_ACCESSORS (ColorTemperature,
	PTP_DPC_PENTAX_ColorTemperature, model_supports_color_temperature)
PENTAX_DEFINE_PROP_ACCESSORS (CISaturation,
	PTP_DPC_PENTAX_CustomImageSaturation, model_supports_ci_detail)
PENTAX_DEFINE_PROP_ACCESSORS (CIHue,
	PTP_DPC_PENTAX_CustomImageHue, model_supports_ci_detail)
PENTAX_DEFINE_PROP_ACCESSORS (CIKey,
	PTP_DPC_PENTAX_CustomImageKey, model_supports_ci_detail)
PENTAX_DEFINE_PROP_ACCESSORS (CIFilterEffect,
	PTP_DPC_PENTAX_CustomImageFilterEffect, model_supports_ci_detail)
PENTAX_DEFINE_PROP_ACCESSORS (CIMonotoneToning,
	PTP_DPC_PENTAX_CustomImageMonotoneToning, model_supports_ci_detail)
PENTAX_DEFINE_PROP_ACCESSORS (CIToning,
	PTP_DPC_PENTAX_CustomImageToning, model_supports_ci_detail)
PENTAX_DEFINE_PROP_ACCESSORS (CIFineSharpness,
	PTP_DPC_PENTAX_CustomImageFineSharpness, model_supports_ci_detail)
PENTAX_DEFINE_PROP_ACCESSORS (CIHighlightContrast,
	PTP_DPC_PENTAX_CustomImageHighlightContrast, model_supports_ci_detail)
PENTAX_DEFINE_PROP_ACCESSORS (CIShadowContrast,
	PTP_DPC_PENTAX_CustomImageShadowContrast, model_supports_ci_detail)



/* Movie mode flag (0xd039).  IT2 SetMovieMode: 1-byte boolean. */
static int
_get_Pentax_MovieMode (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	uint8_t mode;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	/* IT2 gates remote movie settings on _isMovieSettingSupported
	 * (K-3 III family only); other bodies answer with an empty data
	 * phase (K-1 II HW finding). */
	if (!pentax_model_supports_movie_setting (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	result = _pentax_u8_prop_get (params, PTP_DPC_PENTAX_MovieMode, &mode);
	if (result < GP_OK)
		return result;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, _("off"));
	gp_widget_add_choice (*widget, _("on"));
	gp_widget_set_value (*widget, mode == 1 ? _("on") : _("off"));
	return GP_OK;
}

/* Keep live view across capture-preview calls (research harness).
 * When set, camera_capture_preview skips the d035 restore and
 * pentax_restore_live_view leaves the session in PC-LV. */
static int
_get_Pentax_KeepLiveView (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	{
		int on = params->pentax.keep_live_view ? 1 : 0;
		gp_widget_set_value (*widget, &on);
	}
	return GP_OK;
}

static int
_put_Pentax_KeepLiveView (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	int value;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	params->pentax.keep_live_view = (value != 0);
	return GP_OK;
}

static int
_put_Pentax_MovieMode (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	const char *value;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_movie_setting (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	if (!strcmp (value, _("on")))
		return _pentax_u8_prop_put (params, PTP_DPC_PENTAX_MovieMode, 1);
	if (!strcmp (value, _("off")))
		return _pentax_u8_prop_put (params, PTP_DPC_PENTAX_MovieMode, 0);
	return GP_ERROR_BAD_PARAMETERS;
}

/* SD card writing mode (0x9004).  IT2 MtpSetCardWritingMode sends a single
 * uint bitmask at connect-time settings apply: bit 0 = SD1, bit 1 = SD2.
 * There is no GET opcode, so the get handler reports the session-local cache
 * (zeroed on identify; updated only after a successful set).  On failure the
 * cache keeps its last values, mirroring the source-defined fail-closed
 * restore semantics.  Gated to dual-slot models per the IT2 model matrix. */
static int
_get_Pentax_CardWritingMode (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_card_writing_mode (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, _("off"));
	gp_widget_add_choice (*widget, _("SD1"));
	gp_widget_add_choice (*widget, _("SD2"));
	gp_widget_add_choice (*widget, _("both"));
	{
		uint8_t mode = params->pentax.sd1_writing_mode |
			params->pentax.sd2_writing_mode;
		const char *label;
		switch (mode) {
		case 3: label = _("both"); break;
		case 2: label = _("SD2"); break;
		case 1: label = _("SD1"); break;
		default: label = _("off"); break;
		}
		gp_widget_set_value (*widget, label);
	}
	return GP_OK;
}

static int
_put_Pentax_CardWritingMode (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	const char *value;
	uint32_t mode;
	uint16_t rc;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_card_writing_mode (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	if (!strcmp (value, _("off")))
		mode = 0;
	else if (!strcmp (value, _("SD1")))
		mode = 1;
	else if (!strcmp (value, _("SD2")))
		mode = 2;
	else if (!strcmp (value, _("both")))
		mode = 3;
	else
		return GP_ERROR_BAD_PARAMETERS;
	rc = ptp_pentax_set_card_writing_mode (params, mode);
	if (rc == PTP_RC_OK) {
		params->pentax.sd1_writing_mode = mode & 1;
		params->pentax.sd2_writing_mode = mode & 2;
		return GP_OK;
	}
	/* Fail-closed: on error the cache keeps its last values, mirroring IT2. */
	return translate_ptp_result (rc);
}

/* Generic "capturetarget" compatibility alias for Pentax (issue #59).
 *
 * The Polaris app polls get_single_config("capturetarget") every ~5 s and
 * maps a GP_ERROR_NOT_SUPPORTED (-2) to a dead control.  Canon/Nikon/
 * Panasonic/Sony all register a "capturetarget" entry, but Pentax had none,
 * so on a K-1 II / K-3 III the poll failed forever.  Pentax has no PTP
 * property for the capture destination; the closest control is the SD-card
 * writing mode (0x9004): "Memory card" enables writing to the first slot,
 * "Internal RAM" disables it (the camera always writes to its internal
 * buffer when tethered).  The get handler reports the session-local cache
 * exactly like pentaxcardwritingmode.  The put handler FAILS CLOSED
 * (issue #60): generic capturetarget must never rewrite the 0x9004
 * bitmask -- slot selection belongs to pentaxcardwritingmode, which
 * preserves the full mask.  Gated to the same dual-slot models as
 * the card-writing-mode control, so single-slot bodies stay fail-closed. */
static int
_get_Pentax_CaptureTarget (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_card_writing_mode (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, N_("Internal RAM"));
	gp_widget_add_choice (*widget, N_("Memory card"));
	{
		uint8_t mode = params->pentax.sd1_writing_mode |
			params->pentax.sd2_writing_mode;
		const char *label;
		if (mode)
			label = N_("Memory card");
		else
			label = N_("Internal RAM");
		gp_widget_set_value (*widget, label);
	}
	return GP_OK;
}

static int
_put_Pentax_CaptureTarget (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;

	/* Issue #60 safety gate: generic capturetarget is NOT the SD-card
	 * writing mode. IT2 exposes SD1/SD2 writing as explicit checkboxes
	 * (MainWindow SD1WritingModeChk/SD2WritingModeChk) -- a distinct user
	 * setting. Mapping a generic client's capturetarget=1 onto 0x9004
	 * mode=1 would silently clear an SD2-only or both-slots configuration,
	 * and mode=0 would disable both slots. Fail closed: the honest control
	 * is pentaxcardwritingmode, which preserves the full bitmask. The
	 * getter above remains read-only reporting. */
	GP_LOG_E ("pentax capturetarget: refusing to map generic capture "
		"destination onto SD card-writing mode (0x9004); use "
		"pentaxcardwritingmode for slot selection (issue #60)");
	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	return GP_ERROR_NOT_SUPPORTED;
}

/* Writing file format (0xd01b) — generic imageformat / imagequality widgets
 * for modern Pentax ptp2 bodies (issues #54 and #55).
 *
 * The IT2 writing-file-format contract uses a 10- or 11-byte payload
 * on the K-1 / K-1 II / K-3 III family:
 *   byte 0  = 6 (payload length marker)
 *   bytes 4,5 = IT2 WritingFormatSetting (JPEG=0, RAW=1, RAW+JPEG=2,
 *               TIFF=3; IT2 writes the same value to both bytes).  PEF/DNG
 *               selection is separate RawKind state in byte 8.
 *   byte 6  = image size code
 *   byte 7  = JPEG quality (IT2: 2 - stars, so 0=fine/3-star, 1=normal,
 *               2=basic/1-star)
 *   byte 8  = RAW kind (PEF/DNG selection; IT2 RawKind)
 *   byte 9  = card slot setting (1-based; 0 on single-slot bodies)
 * The SET path must preserve every unrelated byte, so the current property
 * value is read first and only the target bytes are modified.  The GET path
 * reads the live camera state from GetAllConditions instead: offset 524
 * carries the writing-format setting (IT2 _camWritingFormatSetting) and
 * offset 140 the JPEG quality (IT2 _jpegQuality), which is what the camera
 * UI actually shows.  Gated to the source-authorised K-1/K-1 II/K-3 III
 * family (fail-closed elsewhere);
 * card-writing mode (0x9004, pentaxcardwritingmode) remains a separate
 * widget and is never aliased to file format. */
#define PENTAX_WFF_MIN_PAYLOAD_SIZE 10
#define PENTAX_WFF_MAX_PAYLOAD_SIZE 11
#define PENTAX_WFF_FORMAT_OFFSET 4
#define PENTAX_WFF_QUALITY_OFFSET 7
#define PENTAX_WFF_RAW_KIND_OFFSET 8

static int
_pentax_wff_read_payload (PTPParams *params,
	unsigned char payload[PENTAX_WFF_MAX_PAYLOAD_SIZE], size_t *payload_size)
{
	unsigned char *data = NULL;
	unsigned int size = 0;
	uint16_t ret;

	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_WritingFileFormat, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	/* Fail closed: the 0xd01b payload is a compound property whose unrelated
	 * bytes (image size, RAW kind, card slot, length marker) must be preserved.
	 * Preserve the exact 10- or 11-byte form.  A short, long, or malformed
	 * payload cannot be safely rewritten (issue #54 / #55). */
	if (size < PENTAX_WFF_MIN_PAYLOAD_SIZE ||
		size > PENTAX_WFF_MAX_PAYLOAD_SIZE ||
		!pentax_wff_payload_is_valid (data, size)) {
		free (data);
		return GP_ERROR_CORRUPTED_DATA;
	}
	memcpy (payload, data, size);
	*payload_size = size;
	free (data);
	return GP_OK;
}

static int
_pentax_wff_verify_payload (PTPParams *params,
	const unsigned char *expected, size_t expected_size)
{
	PentaxConditions conditions;
	unsigned char *data = NULL;
	unsigned int size = 0;
	uint16_t ret;
	int result;
	size_t i;

	result = _pentax_wait_for_idle (params, &conditions);
	if (result < GP_OK)
		return result;
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_WritingFileFormat, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	if (size != expected_size ||
		!pentax_wff_payload_is_valid (data, size)) {
		free (data);
		return GP_ERROR_CORRUPTED_DATA;
	}
	for (i = 0; i < expected_size; i++) {
		if (data[i] != expected[i]) {
			GP_LOG_E ("Pentax 0xd01b read-back changed byte %lu "
				"(expected 0x%02x, got 0x%02x).",
				(unsigned long)i, expected[i], data[i]);
			free (data);
			return GP_ERROR;
		}
	}
	free (data);
	return GP_OK;
}

static int
_get_Pentax_ImageFormat (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char *cdata = NULL;
	unsigned int csize = 0;
	uint32_t format;
	const char *label;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_writing_file_format (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	/* Live camera state from GetAllConditions offset 524 (IT2
	 * _camWritingFormatSetting); the property itself has no reliable GET. */
	if (PTP_RC_OK != ptp_pentax_get_all_conditions (params, &cdata, &csize) ||
	    csize < PENTAX_CONDITIONS_MIN_SIZE + 20) {
		free (cdata);
		return GP_ERROR_CORRUPTED_DATA;
	}
	format = pentax_get_u32le (cdata + 524);
	free (cdata);
	switch (format) {
	case PTP_PENTAX_WRITING_FORMAT_JPEG: label = "JPEG"; break;
	case PTP_PENTAX_WRITING_FORMAT_RAW: label = "RAW"; break;
	case PTP_PENTAX_WRITING_FORMAT_RAW_JPEG: label = "RAW+JPEG"; break;
	case PTP_PENTAX_WRITING_FORMAT_TIFF:
		/* TIFF is a source-defined 645Z setting, not a choice exposed by
		 * the currently enabled K-1/K-1 II/K-3 III family gate. */
		GP_LOG_E ("Pentax image format: unsupported TIFF writing setting %u",
			format);
		return GP_ERROR_NOT_SUPPORTED;
	default:
		GP_LOG_E ("Pentax image format: unknown WritingFormatSetting %u",
			format);
		return GP_ERROR_CORRUPTED_DATA;
	}
	GP_LOG_D ("Pentax image format: IT2 WritingFormatSetting=%u, generic=%s",
		format, label);
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, "JPEG");
	gp_widget_add_choice (*widget, "RAW");
	gp_widget_add_choice (*widget, "RAW+JPEG");
	gp_widget_set_value (*widget, label);
	return GP_OK;
}

static int
_put_Pentax_ImageFormat (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char payload[PENTAX_WFF_MAX_PAYLOAD_SIZE];
	size_t payload_size = 0;
	const char *value;
	int format;
	PentaxConditions conditions;
	int result;
	uint16_t ret;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_writing_file_format (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	format = pentax_wff_format_byte (value);
	if (format < 0)
		return GP_ERROR_BAD_PARAMETERS;
	/* The current model gate exposes the three generic choices only.  Do not
	 * accept the source-defined 645Z TIFF value until that model has its own
	 * compound-payload qualification. */
	if (!pentax_wff_format_supported (params->pentax.model_no, value))
		return format == PTP_PENTAX_WRITING_FORMAT_TIFF ?
			GP_ERROR_NOT_SUPPORTED : GP_ERROR_BAD_PARAMETERS;
	result = _pentax_readiness_preflight (params, &conditions);
	if (result < GP_OK)
		return result;
	CR (_pentax_wff_read_payload (params, payload, &payload_size));
	/* IT2 writes the format to both bytes 4 and 5.  The helper deliberately
	 * leaves byte 8 (PEF/DNG) and all other compound fields unchanged. */
	if (pentax_wff_set_format (payload, payload_size, value) < 0)
		return GP_ERROR_CORRUPTED_DATA;
	ret = ptp_pentax_set_device_prop_raw (params,
		PTP_DPC_PENTAX_WritingFileFormat, payload, payload_size);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	{
		int result = _pentax_wff_verify_payload (params, payload, payload_size);
		if (result < GP_OK)
			return result;
	}
	if (alreadyset)
		*alreadyset = 1;
	return GP_OK;
}

/* IT2 exposes the PEF/DNG choice as RawKind in the Options window rather than
 * as a different generic imageformat label.  Keep that split in libgphoto2 so
 * a client can read or deliberately change the raw container without a
 * generic RAW round-trip converting PEF to DNG. */
static int
_get_Pentax_RawFileFormat (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char payload[PENTAX_WFF_MAX_PAYLOAD_SIZE];
	const char *label;
	size_t payload_size = 0;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_writing_file_format (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (_pentax_wff_read_payload (params, payload, &payload_size));
	(void)payload_size;
	label = pentax_wff_raw_kind_label (payload[PENTAX_WFF_RAW_KIND_OFFSET]);
	if (!label) {
		GP_LOG_E ("Pentax 0xd01b: unknown RawKind %u",
			payload[PENTAX_WFF_RAW_KIND_OFFSET]);
		return GP_ERROR_CORRUPTED_DATA;
	}
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, "PEF");
	gp_widget_add_choice (*widget, "DNG");
	gp_widget_set_value (*widget, label);
	return GP_OK;
}

static int
_put_Pentax_RawFileFormat (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char payload[PENTAX_WFF_MAX_PAYLOAD_SIZE];
	const char *value;
	size_t payload_size = 0;
	PentaxConditions conditions;
	int result;
	uint16_t ret;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_writing_file_format (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	if (pentax_wff_raw_kind_byte (value) < 0)
		return GP_ERROR_BAD_PARAMETERS;
	result = _pentax_readiness_preflight (params, &conditions);
	if (result < GP_OK)
		return result;
	CR (_pentax_wff_read_payload (params, payload, &payload_size));
	if (pentax_wff_set_raw_kind (payload, payload_size, value) < 0)
		return GP_ERROR_CORRUPTED_DATA;
	ret = ptp_pentax_set_device_prop_raw (params,
		PTP_DPC_PENTAX_WritingFileFormat, payload, payload_size);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	result = _pentax_wff_verify_payload (params, payload, payload_size);
	if (result < GP_OK)
		return result;
	if (alreadyset)
		*alreadyset = 1;
	return GP_OK;
}

static int
_get_Pentax_ImageQuality (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char *cdata = NULL;
	unsigned int csize = 0;
	uint32_t quality;
	const char *label;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_writing_file_format (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	/* Live JPEG quality from GetAllConditions offset 140 (IT2
	 * _jpegQuality, star count: 3=fine, 2=normal, 1=basic). */
	if (PTP_RC_OK != ptp_pentax_get_all_conditions (params, &cdata, &csize) ||
	    csize < PENTAX_CONDITIONS_MIN_SIZE) {
		free (cdata);
		return GP_ERROR_CORRUPTED_DATA;
	}
	quality = pentax_get_u32le (cdata + 140);
	free (cdata);
	switch (quality) {
	case 2: label = "fine"; break;
	case 1: label = "normal"; break;
	default: label = "basic"; break;
	}
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, "fine");
	gp_widget_add_choice (*widget, "normal");
	gp_widget_add_choice (*widget, "basic");
	gp_widget_set_value (*widget, label);
	return GP_OK;
}

static int
_put_Pentax_ImageQuality (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char payload[PENTAX_WFF_MAX_PAYLOAD_SIZE];
	size_t payload_size = 0;
	const char *value;
	int quality_byte;
	PentaxConditions conditions;
	int result;
	uint16_t ret;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_supports_writing_file_format (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	/* IT2 0xd01b byte-7 encoding: 0=fine, 1=normal, 2=basic.  Unknown labels
	 * fail closed rather than writing a bogus quality byte (issue #71). */
	quality_byte = pentax_wff_quality_byte (value);
	if (quality_byte < 0)
		return GP_ERROR_BAD_PARAMETERS;
	result = _pentax_readiness_preflight (params, &conditions);
	if (result < GP_OK)
		return result;
	CR (_pentax_wff_read_payload (params, payload, &payload_size));
	payload[PENTAX_WFF_QUALITY_OFFSET] = (uint8_t)quality_byte;
	ret = ptp_pentax_set_device_prop_raw (params,
		PTP_DPC_PENTAX_WritingFileFormat, payload, payload_size);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	{
		int result = _pentax_wff_verify_payload (params, payload, payload_size);
		if (result < GP_OK)
			return result;
	}
	if (alreadyset)
		*alreadyset = 1;
	return GP_OK;
}

/* Live-view zoom write (0xd037).  IT2 payload is a 12-byte structure:
 * {4,0,0,0, Xlo,Xhi, Ylo,Yhi, mag,0,0,0}.  Zoom-off is magnification 1 with
 * centred coordinates.  The write is verified by reading the property back;
 * the documented 16x->10x fallback on response 0x201c is applied at most
 * once and only for a requested 16x. */
static int
_get_Pentax_LiveViewZoom (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char *data = NULL;
	unsigned int size;
	uint8_t zoom;
	uint16_t ret;
	char buf[32];

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewZoom, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	if (size < 9) {
		free (data);
		return GP_ERROR_CORRUPTED_DATA;
	}
	zoom = data[8];
	free (data);
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_add_choice (*widget, "off");
	gp_widget_add_choice (*widget, "2x");
	gp_widget_add_choice (*widget, "4x");
	gp_widget_add_choice (*widget, "8x");
	gp_widget_add_choice (*widget, "10x");
	gp_widget_add_choice (*widget, "16x");
	snprintf (buf, sizeof (buf), "%ux", zoom);
	gp_widget_set_value (*widget, zoom == 1 ? "off" : buf);
	return GP_OK;
}

static int
_put_Pentax_LiveViewZoom (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PentaxLiveViewGeometry geometry;
	unsigned char *data = NULL, out[12];
	unsigned int size;
	const char *value;
	uint8_t zoom = 1, applied, requested;
	uint16_t x, y, ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value));
	if (!strcmp (value, "off")) {
		zoom = 1;
	} else {
		unsigned int mag;
		if ((sscanf (value, "%ux", &mag) != 1) ||
			(mag < 2) || (mag > 16))
			return GP_ERROR_BAD_PARAMETERS;
		zoom = (uint8_t)mag;
	}
	/* Read current geometry to centre the zoom point. */
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewAreaInfo, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	result = pentax_parse_live_view_geometry (data, size, &geometry);
	free (data);
	if (result < GP_OK)
		return result;
	x = geometry.area_width / 2;
	y = geometry.area_height / 2;
	requested = zoom;
	CR (pentax_encode_live_view_zoom (x, y, zoom, out));
	ret = ptp_pentax_set_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewZoom, out, sizeof (out));
	if (ret != PTP_RC_OK) {
		uint8_t fallback;
		/* Source-defined single fallback: 16x may be rejected with
		 * 0x201c; retry once at 10x.  No other escalation exists. */
		if (pentax_live_view_zoom_fallback (requested, ret, &fallback)) {
			CR (pentax_encode_live_view_zoom (x, y, fallback, out));
			ret = ptp_pentax_set_device_prop_raw (params,
				PTP_DPC_PENTAX_LiveViewZoom, out, sizeof (out));
			if (ret != PTP_RC_OK)
				return translate_ptp_result (ret);
			zoom = fallback;
		} else {
			return translate_ptp_result (ret);
		}
	}
	/* Verify by reading back the applied magnification. */
	ret = ptp_pentax_get_device_prop_raw (params,
		PTP_DPC_PENTAX_LiveViewZoom, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		return translate_ptp_result (ret);
	}
	if (size < 9) {
		free (data);
		return GP_ERROR_CORRUPTED_DATA;
	}
	applied = data[8];
	free (data);
	if (applied != zoom) {
		GP_LOG_E ("Pentax LV zoom acknowledged but read-back reports %u "
			"(requested %u).", applied, zoom);
		return GP_ERROR;
	}
	if (alreadyset)
		*alreadyset = 1;
	return GP_OK;
}

/* Drive mode write (0xd013, UINT32 on K bodies).  The nominal->internal
 * mapping is Image Transmitter 2's DriveModeLUT.NominalToInternal; its UI
 * order is: single, continuous-H/M/L, self-timer, self-timer-2s,
 * remote, remote-3s, mirror-up, and the multi-exposure/interval family.
 * Writes are verified through the live conditions drive-mode field. */
static const struct { unsigned int internal; const char *label; } pentax_drive_modes[] = {
	{ 0U,	"single" },
	{ 4U,	"continuous-hi" },
	{ 5U,	"continuous-mid" },
	{ 6U,	"continuous-lo" },
	{ 7U,	"self-timer-12s" },
	{ 8U,	"self-timer-2s" },
	{ 22U,	"self-timer-cont" },
	{ 9U,	"remote" },
	{ 10U,	"remote-3s" },
	{ 11U,	"remote-cont" },
	{ 12U,	"mirror-up" },
	{ 13U,	"mirror-up-remote" },
	{ 15U,	"multi-exposure" },
	{ 1U,	"interval" },
	{ 2U,	"interval-movie" },
	{ 29U,	"star-stream" },
};
#define PENTAX_DRIVE_MODE_COUNT ARRAYSIZE (pentax_drive_modes)

/* In a Tv-changeable mode offsets 272/276 carry the applied shutter speed; in
 * Bulb they carry the bulb timer.  Usable as a verification fallback only while
 * PENTAX_CONDITION_CAN_CHANGE_TV is set. */
static uint32_t _pentax_cond_shutter_num (const PentaxConditions *c)
	{ return c->bulb_timer_seconds; }
static uint32_t _pentax_cond_shutter_den (const PentaxConditions *c)
	{ return c->bulb_timer_denominator; }

static uint32_t _pentax_cond_drive_mode (const PentaxConditions *c)
	{ return c->drive_mode; }
static uint32_t _pentax_cond_drive_mode_none (const PentaxConditions *c)
	{ return 0; }

static int
_get_Pentax_DirectDriveMode (CONFIG_GET_ARGS)
{
	/* Image Transmitter 2 builds its drive list from the 0xd013 descriptor
	 * enumeration (RefreshDriveModeList parses BYTE values), then shows or
	 * hides items per model capability flags and exposure mode.  Mirror
	 * that: offer only values the camera itself advertises, labelled from
	 * the IT2 DriveModeLUT where known. */
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	PentaxConditions conditions;
	unsigned char *condition_data = NULL;
	unsigned int condition_size = 0;
	uint32_t current;
	unsigned int i, j, offered = 0;
	char buf[64];
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	ret = ptp_pentax_get_all_conditions (params, &condition_data,
		&condition_size);
	if (ret != PTP_RC_OK) {
		free (condition_data);
		return translate_ptp_result (ret);
	}
	result = pentax_parse_conditions (condition_data, condition_size,
		&conditions);
	free (condition_data);
	if (result < GP_OK)
		return result;
	current = conditions.drive_mode;
	memset (&desc, 0, sizeof (desc));
	ret = ptp_generic_getdevicepropdesc (params, PTP_DPC_PENTAX_DriveMode,
		&desc);
	if (ret != PTP_RC_OK) {
		ptp_free_devicepropdesc (&desc);
		return translate_ptp_result (ret);
	}
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if ((desc.FormFlag == PTP_DPFF_Enumeration) &&
	    (desc.FORM.Enum.NumberOfValues > 0)) {
		for (j = 0; j < desc.FORM.Enum.NumberOfValues; j++) {
			uint32_t advertised = desc.FORM.Enum.SupportedValue[j].u32;
			const char *label = NULL;
			for (i = 0; i < PENTAX_DRIVE_MODE_COUNT; i++)
				if (pentax_drive_modes[i].internal == advertised) {
					label = _(pentax_drive_modes[i].label);
					break;
				}
			if (label) {
				gp_widget_add_choice (*widget, label);
				offered++;
			} else {
				/* Advertised but uncorrelated: keep it numeric. */
				snprintf (buf, sizeof (buf), "unknown-%u",
					(unsigned)advertised);
				gp_widget_add_choice (*widget, buf);
				offered++;
			}
			if (advertised == current) {
				if (label)
					gp_widget_set_value (*widget, label);
				else
					gp_widget_set_value (*widget, buf);
			}
		}
	} else {
		/* No usable descriptor enumeration: fall back to the live
		 * conditions value as a single read-only-ish choice so the
		 * current state is at least visible and restorable. */
		for (i = 0; i < PENTAX_DRIVE_MODE_COUNT; i++)
			if (pentax_drive_modes[i].internal == current) {
				gp_widget_add_choice (*widget,
					_(pentax_drive_modes[i].label));
				gp_widget_set_value (*widget,
					_(pentax_drive_modes[i].label));
				offered++;
				break;
			}
		if (!offered) {
			snprintf (buf, sizeof (buf), "unknown-%u",
				(unsigned)current);
			gp_widget_add_choice (*widget, buf);
			gp_widget_set_value (*widget, buf);
			offered++;
		}
	}
	ptp_free_devicepropdesc (&desc);
	if (!offered)
		return GP_ERROR_CORRUPTED_DATA;
	return GP_OK;
}

static int
_put_Pentax_DirectDriveMode (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PentaxConditions conditions;
	PTPPropValue value;
	const char *value_text;
	unsigned int i, target = 0;
	int found = 0;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value_text));
	for (i = 0; i < PENTAX_DRIVE_MODE_COUNT; i++)
		if (!strcmp (value_text, pentax_drive_modes[i].label)) {
			target = pentax_drive_modes[i].internal;
			found = 1;
			break;
		}
	if (!found)
		return GP_ERROR_BAD_PARAMETERS;
	memset (&conditions, 0, sizeof (conditions));
	/* Drive mode is not Tv-gated in IT2; the readiness preflight here only
	 * enforces idle/not-task-changing.  Every genuine preflight failure
	 * (busy, transport, cancellation, parse) is propagated fail-closed. */
	result = _pentax_readiness_preflight (params, &conditions);
	if (result < GP_OK)
		return result;
	memset (&value, 0, sizeof (value));
	value.u32 = target;
	ret = ptp_setdevicepropvalue (params, PTP_DPC_PENTAX_DriveMode,
		&value, PTP_DTC_UINT32);
	result = translate_ptp_result (ret);
	if (result == GP_OK) {
		/* Same verification mechanism as the shutter and white-balance writes
		 * (issue #27 requires one mechanism across vendor exposure/WB writes).
		 * GetDevicePropValue is uncached, so it reports current state. */
		result = _pentax_verify_property_value (params,
			PTP_DPC_PENTAX_DriveMode, PTP_DTC_UINT32, &value, NULL);
		if (result == GP_ERROR_NOT_SUPPORTED) {
			/* This body will not answer GetDevicePropValue for 0xd013.  The
			 * conditions drive-mode field is live and in the same domain as the
			 * wire value, so it is a sound substitute -- unlike the shutter
			 * bulb-timer field, it never changes meaning between modes. */
			GP_LOG_D ("pentax-drive: body refused GetDevicePropValue for "
				"0xd013; verifying through conditions");
			result = _pentax_verify_rational_in_conditions (params,
				target, 0, _pentax_cond_drive_mode,
				_pentax_cond_drive_mode_none, 0);
		}
	}
	if (result == GP_OK && alreadyset)
		*alreadyset = 1;
	return result;
}

/* White balance read/write (0x5005, UINT16).  This is Image Transmitter 2's
 * _camToMtpWBTable in the same order as its WB combo box.  Polaris sends the
 * selected list index, so this order is part of the public contract; it is
 * not safe to expose only the modes currently seen on one body. */
static const struct { unsigned int wire; const char *label; } pentax_wb_modes[] = {
	{ 2U,	"auto" },
	{ 32783U, "multi-auto" },
	{ 4U,	"daylight" },
	{ 32770U, "shade" },
	{ 32771U, "cloudy" },
	{ 32772U, "fluorescent-d" },
	{ 32773U, "fluorescent-n" },
	{ 32774U, "fluorescent-w" },
	{ 32781U, "fluorescent-l" },
	{ 6U,	"tungsten" },
	{ 7U,	"flash" },
	{ 32782U, "cte" },
	{ 32775U, "manual-1" },
	{ 32776U, "manual-2" },
	{ 32777U, "manual-3" },
	{ 32778U, "color-temp-1" },
	{ 32779U, "color-temp-2" },
	{ 32780U, "color-temp-3" },
};
#define PENTAX_WB_MODE_COUNT ARRAYSIZE (pentax_wb_modes)

static int
_get_Pentax_DirectWB (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	unsigned int i;
	uint16_t current, ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	memset (&desc, 0, sizeof (desc));
	ret = ptp_generic_getdevicepropdesc (params, PTP_DPC_WhiteBalance,
		&desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	if (desc.DataType != PTP_DTC_UINT16) {
		ptp_free_devicepropdesc (&desc);
		return GP_ERROR_BAD_PARAMETERS;
	}
	current = desc.CurrentValue.u16;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	for (i = 0; i < PENTAX_WB_MODE_COUNT; i++)
		gp_widget_add_choice (*widget, _(pentax_wb_modes[i].label));
	for (i = 0; i < PENTAX_WB_MODE_COUNT; i++) {
		if (pentax_wb_modes[i].wire == current) {
			gp_widget_set_value (*widget,
				_(pentax_wb_modes[i].label));
			ptp_free_devicepropdesc (&desc);
			return GP_OK;
		}
	}
	ptp_free_devicepropdesc (&desc);
	return GP_ERROR_NOT_SUPPORTED;
}

static int
_put_Pentax_DirectWB (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PentaxConditions conditions;
	PTPDevicePropDesc desc;
	PTPPropValue value;
	const char *value_text;
	unsigned int i, target = 0;
	int found = 0;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_value (widget, &value_text));
	for (i = 0; i < PENTAX_WB_MODE_COUNT; i++)
		if (!strcmp (value_text, pentax_wb_modes[i].label)) {
			target = pentax_wb_modes[i].wire;
			found = 1;
			break;		}
	if (!found)
		return GP_ERROR_BAD_PARAMETERS;
	memset (&conditions, 0, sizeof (conditions));
	/* White balance is not Tv-gated; use the readiness-only preflight and
	 * propagate every failure fail-closed so no write follows an
	 * unverified readiness check. */
	result = _pentax_readiness_preflight (params, &conditions);
	if (result < GP_OK)
		return result;
	memset (&desc, 0, sizeof (desc));
	ret = ptp_generic_getdevicepropdesc (params, PTP_DPC_WhiteBalance,
		&desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	if ((desc.FormFlag != PTP_DPFF_Enumeration) ||
		(desc.DataType != PTP_DTC_UINT16)) {
		ptp_free_devicepropdesc (&desc);
		return GP_ERROR_NOT_SUPPORTED;
	}
	found = 0;
	for (i = 0; i < desc.FORM.Enum.NumberOfValues; i++)
		if (desc.FORM.Enum.SupportedValue[i].u16 == target) {
			found = 1;
			break;
		}
	if (!found) {
		ptp_free_devicepropdesc (&desc);
		return GP_ERROR_NOT_SUPPORTED;
	}
	memset (&value, 0, sizeof (value));
	value.u16 = (uint16_t)target;
	ret = ptp_generic_setdevicepropvalue (params, PTP_DPC_WhiteBalance,
		&value, PTP_DTC_UINT16);
	result = translate_ptp_result (ret);
	if (result == GP_OK)
		/* Conditions offset 120 is a UI enum domain (for example wire
		 * 0x800f is conditions value 17), so verify against the actual
		 * 0x5005 wire property rather than comparing unlike values. */
		result = _pentax_verify_u16_property (params,
			PTP_DPC_WhiteBalance, (uint16_t)target);
	ptp_free_devicepropdesc (&desc);
	if (result == GP_OK && alreadyset)
		*alreadyset = 1;
	return result;
}

static int
_put_Pentax_DirectEV (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	PTPPropValue value;
	PentaxConditions conditions;
	const char *requested;
	unsigned int i;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	memset (&desc, 0, sizeof (desc));
	memset (&value, 0, sizeof (value));
	ret = ptp_generic_getdevicepropdesc (params,
		PTP_DPC_ExposureBiasCompensation, &desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	result = GP_ERROR_NOT_SUPPORTED;
	if (desc.DataType != PTP_DTC_INT16 || desc.GetSet != PTP_DPGS_GetSet ||
	    desc.FormFlag != PTP_DPFF_Enumeration || !desc.FORM.Enum.NumberOfValues)
		goto out;
	result = gp_widget_get_value (widget, &requested);
	if (result < GP_OK)
		goto out;
	result = GP_ERROR_BAD_PARAMETERS;
	for (i = 0; i < desc.FORM.Enum.NumberOfValues; i++) {
		char label[16];
		value.i16 = desc.FORM.Enum.SupportedValue[i].i16;
		snprintf (label, sizeof (label), "%g", value.i16 / 1000.0);
		if (requested && !strcmp (requested, label))
			break;
	}
	if (i == desc.FORM.Enum.NumberOfValues)
		goto out;
	result = _pentax_exposure_write_preflight (params,
		PENTAX_CONDITION_CAN_CHANGE_XV, &conditions);
	if (result == GP_OK) {
		ret = ptp_generic_setdevicepropvalue (params,
			PTP_DPC_ExposureBiasCompensation,
			&value, PTP_DTC_INT16);
		result = translate_ptp_result (ret);
		if (result == GP_OK)
			/* Conditions report EV in tenths; the wire property is
			 * thousandths. Verify at tenth granularity. */
			result = _pentax_verify_rational_in_conditions (params,
				(uint32_t)(value.i16 / 100), 10,
				_pentax_cond_ev_num, _pentax_cond_ev_den,
				PENTAX_CONDITION_CAN_CHANGE_XV);
		if (alreadyset)
			*alreadyset = 1;
	}
out:
	ptp_free_devicepropdesc (&desc);
	return result;
}

/* Collect the whole-second Bulb timer values the body itself advertises for
 * 0xd00f, in seconds, into buf (capacity buf_capacity) and return how many were
 * written.  Handles both descriptor forms: a Range form whose min/max are timer
 * values is treated as its endpoints, and an enumeration is scanned for
 * whole-second entries (denominator 1).  Returns 0 when the descriptor
 * advertises no timer domain at all -- which is the B-mode, no-JPEG case where
 * the enumeration comes back empty (#241) and the caller should fall back to the
 * published subset.
 *
 * The advertised second-counts are sparse (measured: 6 is followed by 8), so the
 * exact set is kept rather than a min/max bound -- a bound would admit values
 * the camera never offered.  Duplicates are dropped and the list is bounded to
 * buf_capacity; the timer subset of a shutter enumeration is small.
 *
 * The descriptor may be one cached for up to params->cachetime seconds, so a
 * dial change immediately before the write can leave it briefly stale.  That is
 * safe in both directions: a stale set either admits a request the body then
 * refuses -- which the uncached read-back below reports honestly -- or refuses
 * one the camera would have taken, which is an error rather than a false pass. */
#define PENTAX_ADVERTISED_TIMER_MAX 64
static unsigned int
_pentax_advertised_bulb_timer_seconds (const PTPDevicePropDesc *desc,
	uint32_t *buf, unsigned int buf_capacity)
{
	unsigned int i;
	unsigned int count = 0;

	if (desc->DataType != PTP_DTC_UINT64)
		return 0;

	if (desc->FormFlag == PTP_DPFF_Range) {
		uint32_t lo_den = (uint32_t)(desc->FORM.Range.MinValue.u64 >> 32);
		uint32_t hi_den = (uint32_t)(desc->FORM.Range.MaxValue.u64 >> 32);

		/* Both bounds must be timer values to describe a timer domain. */
		if (lo_den != 1 || hi_den != 1)
			return 0;
		buf[count++] = (uint32_t)desc->FORM.Range.MinValue.u64;
		if (count < buf_capacity &&
			(uint32_t)desc->FORM.Range.MaxValue.u64 != buf[0])
			buf[count++] = (uint32_t)desc->FORM.Range.MaxValue.u64;
		return count;
	}
	if (desc->FormFlag != PTP_DPFF_Enumeration ||
		desc->FORM.Enum.NumberOfValues == 0 ||
		!desc->FORM.Enum.SupportedValue)
		return 0;
	for (i = 0; i < desc->FORM.Enum.NumberOfValues && count < buf_capacity; i++) {
		uint64_t raw = desc->FORM.Enum.SupportedValue[i].u64;
		uint32_t den = (uint32_t)(raw >> 32);
		uint32_t num = (uint32_t)raw;
		unsigned int j;
		int dup = 0;

		if (den != 1 || num == 0)
			continue;
		for (j = 0; j < count; j++)
			if (buf[j] == num) {
				dup = 1;
				break;
			}
		if (!dup)
			buf[count++] = num;
	}
	return count;
}

static int
_put_Pentax_DirectShutter (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	PTPPropValue value;
	PentaxConditions conditions;
	uint32_t advertised_timer[PENTAX_ADVERTISED_TIMER_MAX];
	unsigned int advertised_count;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	memset (&conditions, 0, sizeof (conditions));
	/* Readiness only: two idle, non-task-changing conditions samples.  The
	 * capability decision is made separately below so a refusal says which of
	 * the two reasons it refused. */
	result = _pentax_readiness_preflight (params, &conditions);
	if (result < GP_OK)
		return result;
	if (pentax_software_bulb (params->pentax.model_no, params->pentax.usb_product, &conditions)) {
		const char *name = NULL, *selected = NULL;
		unsigned int i;
		CR (gp_widget_get_name (widget, &name));
		if (name && !strcmp (name, "shutterspeed")) {
			CR (gp_widget_get_value (widget, &selected));
			for (i = 0; i < PENTAX_SOFTWARE_BULB_CHOICES; i++) {
				char label[24];
				unsigned int secs = pentax_software_seconds (i);
				snprintf (label, sizeof (label), "%02u:%02u", secs / 60, secs % 60);
				if (selected && !strcmp (selected, label)) {
					params->pentax.software_bulb_seconds = secs;
					if (alreadyset) *alreadyset = 1;
					return GP_OK;
				}
			}
			return GP_ERROR_BAD_PARAMETERS;
		}
	}
	if (pentax_locked_bulb (params->pentax.model_no, params->pentax.usb_product, &conditions)) {
		const char *name = NULL;
		if (gp_widget_get_name (widget, &name) < GP_OK || !name || strcmp (name, "pentaxdirectshutter"))
			return GP_ERROR_NOT_SUPPORTED;
	}
	memset (&desc, 0, sizeof (desc));
	memset (&value, 0, sizeof (value));
	ret = ptp_generic_getdevicepropdesc (params, PTP_DPC_PENTAX_ShutterSpeed,
		&desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	result = _put_Ricoh_ShutterSpeed (camera, widget, &value, &desc, alreadyset);
	if (result != GP_OK) {
		ptp_free_devicepropdesc (&desc);
		return result;
	}
	/* Shutter speed is a Tv property.  In Bulb the K-1 II clears CAN_CHANGE_TV
	 * and sets BULB_TIMER, so admitting any request that merely has a bulb
	 * timer let the body refuse the write while the driver polled ten times
	 * (~720 ms) before failing.  Refuse non-Bulb/seconds values up front
	 * instead; Bulb/seconds entries still go through, because #101 warns the
	 * camera-owned timer must not be assumed to work on our direct B path and
	 * only the read-back below can tell whether one took effect.
	 *
	 * Timer requests are judged against the exact set of whole-second values the
	 * body advertises for 0xd00f, not the 13-entry list synthesised for an empty
	 * enumeration: measured in B the descriptor is an enumeration spanning up to
	 * 600 seconds and a 300->600->300 write round trip passed on hardware, so 300
	 * and 600 are values the camera accepts even though they are absent from that
	 * subset.  The advertised counts are sparse (6 then 8), hence exact membership
	 * rather than a min/max bound. */
	advertised_count = _pentax_advertised_bulb_timer_seconds (&desc,
		advertised_timer, PENTAX_ADVERTISED_TIMER_MAX);
	if (!pentax_shutter_write_permitted (conditions.capability_flags,
		value.u64, advertised_timer, advertised_count)) {
		char refused[32];
		const char *mode_name = pentax_exposure_mode_name (
			conditions.exposure_mode);

		pentax_format_shutter_speed (value.u64, refused, sizeof (refused));
		GP_LOG_E ("pentax-shutter: refusing %s; body reports Tv-changeable=%s, "
			"bulb-timer=%s (exposure mode %u/%s, %u advertised timer "
			"values)", refused,
			(conditions.capability_flags & PENTAX_CONDITION_CAN_CHANGE_TV) ?
			"yes" : "no",
			(conditions.capability_flags & PENTAX_CONDITION_BULB_TIMER) ?
			"yes" : "no",
			conditions.exposure_mode,
			mode_name ? mode_name : "unmeasured code",
			advertised_count);
		ptp_free_devicepropdesc (&desc);
		return GP_ERROR_NOT_SUPPORTED;
	}
	ret = ptp_generic_setdevicepropvalue (params, PTP_DPC_PENTAX_ShutterSpeed,
		&value, PTP_DTC_UINT64);
	result = translate_ptp_result (ret);
	if (result == GP_OK) {
		/* Verify against the shutter property itself, not the conditions
		 * bulb-timer field.  That field is the bulb timer in Bulb but the
		 * applied shutter speed in Manual, so a request equal to the existing
		 * bulb timer matched it with nothing written -- the live run returned
		 * GP_OK for 00:30 in B on exactly that false pass. */
		result = _pentax_verify_property_value (params,
			PTP_DPC_PENTAX_ShutterSpeed, PTP_DTC_UINT64, &value,
			pentax_format_shutter_speed);
		if (result == GP_ERROR_NOT_SUPPORTED) {
			if (conditions.capability_flags & PENTAX_CONDITION_CAN_CHANGE_TV) {
				/* This body will not answer GetDevicePropValue for 0xd00f.  Reading
				 * a vendor property back is unproven -- the K-1 II advertises five
				 * properties and only 0x5005 has been read successfully here -- so fall
				 * back to conditions, which in a Tv-changeable mode carries the applied
				 * shutter speed rather than a bulb timer. */
				GP_LOG_D ("pentax-shutter: body refused GetDevicePropValue for "
					"0xd00f; verifying through conditions (Tv-changeable)");
				/* CAN_CHANGE_TV is re-checked on every fresh sample inside the
				 * verifier, not just in this pre-write snapshot: if the dial moves
				 * to Bulb mid-window, offsets 272/276 become the bulb timer again
				 * and a stale match there would recreate the false pass. */
				result = _pentax_verify_rational_in_conditions (params,
					(uint32_t)(value.u64 & 0xffffffffU),
					(uint32_t)(value.u64 >> 32),
					_pentax_cond_shutter_num, _pentax_cond_shutter_den,
					PENTAX_CONDITION_CAN_CHANGE_TV);
			} else {
				/* No read-back and no sound substitute: outside a Tv-changeable
				 * mode offsets 272/276 are the bulb timer, not the value written.
				 * Report the write as unconfirmed rather than claiming success --
				 * that claim is the false pass this change exists to remove -- and
				 * not as GP_ERROR_NOT_SUPPORTED either, which would be read as a
				 * gate refusal when the gate in fact admitted the request. */
				GP_LOG_E ("pentax-shutter: cannot confirm the write; body refused "
					"GetDevicePropValue for 0xd00f and conditions carry the bulb "
					"timer, not the shutter value, in this mode");
				result = GP_ERROR;
			}
		}
	}
	if (alreadyset)
		*alreadyset = 1;
	ptp_free_devicepropdesc (&desc);
	return result;
}

static int
_get_Pentax_DirectISO (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	memset (&desc, 0, sizeof (desc));
	ret = ptp_generic_getdevicepropdesc (params, PTP_DPC_PENTAX_ExtendedISO,
		&desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	result = _get_INT (camera, widget, menu, &desc);
	ptp_free_devicepropdesc (&desc);
	return result;
}

static int
_put_Pentax_DirectISO (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PTPDevicePropDesc desc;
	PTPPropValue value;
	PentaxConditions conditions;
	unsigned char *condition_data = NULL;
	unsigned int condition_size = 0;
	unsigned int attempt;
	uint16_t ret;
	int result;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	ret = ptp_pentax_get_all_conditions (params, &condition_data,
		&condition_size);
	if (ret != PTP_RC_OK) {
		free (condition_data);
		return translate_ptp_result (ret);
	}
	result = pentax_parse_conditions (condition_data, condition_size,
		&conditions);
	free (condition_data);
	if (result < GP_OK)
		return result;
	if (!(conditions.capability_flags & PENTAX_CONDITION_CAN_CHANGE_SV))
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_conditions_are_idle (&conditions))
		return GP_ERROR_CAMERA_BUSY;
	/* IT2 starts its serialized conditions timer at 100 ms after the initial
	 * Connect-time conditions load.  Reproduce that second readiness sample
	 * before a setting write instead of treating one snapshot as sufficient. */
	usleep (100000);
	condition_data = NULL;
	condition_size = 0;
	ret = ptp_pentax_get_all_conditions (params, &condition_data,
		&condition_size);
	if (ret != PTP_RC_OK) {
		free (condition_data);
		return translate_ptp_result (ret);
	}
	result = pentax_parse_conditions (condition_data, condition_size,
		&conditions);
	free (condition_data);
	if (result < GP_OK)
		return result;
	if (!(conditions.capability_flags & PENTAX_CONDITION_CAN_CHANGE_SV))
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_conditions_are_idle (&conditions))
		return GP_ERROR_CAMERA_BUSY;
	memset (&desc, 0, sizeof (desc));
	memset (&value, 0, sizeof (value));
	ret = ptp_generic_getdevicepropdesc (params, PTP_DPC_PENTAX_ExtendedISO,
		&desc);
	if (ret != PTP_RC_OK)
		return translate_ptp_result (ret);
	result = _put_INT (camera, widget, &value, &desc, alreadyset);
	if (result == GP_OK) {
		ret = ptp_generic_setdevicepropvalue (params, PTP_DPC_PENTAX_ExtendedISO,
			&value, PTP_DTC_UINT32);
		result = translate_ptp_result (ret);
		if (result == GP_OK) {
			result = GP_ERROR;
			for (attempt = 1; attempt <= 10; attempt++) {
				if (gp_context_cancel (ptp_context_get (params->data)) ==
				    GP_CONTEXT_FEEDBACK_CANCEL) {
					result = GP_ERROR_CANCEL;
					break;
				}
				usleep (100000);
				condition_data = NULL;
				condition_size = 0;
				ret = ptp_pentax_get_all_conditions (params,
					&condition_data, &condition_size);
				if (ret != PTP_RC_OK) {
					free (condition_data);
					result = translate_ptp_result (ret);
					break;
				}
				result = pentax_parse_conditions (condition_data,
					condition_size, &conditions);
				free (condition_data);
				if (result < GP_OK)
					break;
				if (!pentax_conditions_are_idle (&conditions)) {
					GP_LOG_D ("Pentax ISO verification attempt %u deferred while "
						"camera is task-changing or active", attempt);
					result = GP_ERROR;
					continue;
				}
				GP_LOG_D ("Pentax ISO verification attempt %u: requested=%u, "
					"conditions=%u", attempt, value.u32, conditions.iso);
				if (conditions.iso == value.u32) {
					result = GP_OK;
					break;
				}
				result = GP_ERROR;
			}
			if (result == GP_ERROR)
				GP_LOG_E ("Pentax ISO write was acknowledged but conditions "
					"retained %u after 1000 ms (requested %u).",
					conditions.iso, value.u32);
		}
		if (alreadyset)
			*alreadyset = 1;
	}
	ptp_free_devicepropdesc (&desc);
	return result;
}

static int
_put_Pentax_MinimumFocusDrive (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	unsigned char *data = NULL;
	unsigned int size = 0;
	uint32_t open_av_num;
	int32_t displacement;
	int direction, val;
	const char *name;
	uint16_t ret;

	CR (gp_widget_get_value (widget, &val));
	if (!val) {
		return GP_OK;
	}
	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (!pentax_model_uses_new_focus (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_name (widget, &name));
	if (!strcmp (name, "manualfocusdrivenear"))
		direction = 1;
	else if (!strcmp (name, "manualfocusdrivefar"))
		direction = -1;
	else
		return GP_ERROR_BAD_PARAMETERS;
	ret = ptp_pentax_get_all_conditions (params, &data, &size);
	if (ret != PTP_RC_OK) {
		free (data);
		gp_context_error (ptp_context_get (params->data),
			_("Pentax GetAllConditions failed with response 0x%04x."), ret);
		return translate_ptp_result (ret);
	}
	if (size < 332) {
		free (data);
		gp_context_error (ptp_context_get (params->data),
			_("Pentax GetAllConditions returned only %u bytes; at least 332 are required."),
			size);
		return GP_ERROR_CORRUPTED_DATA;
	}
	open_av_num = pentax_get_u32le (data + 328);
	free (data);
	CR (pentax_minimum_focus_displacement (open_av_num, direction,
		&displacement));
	GP_LOG_D ("Pentax minimum focus drive openAvNum=%u displacement=%d",
		open_av_num, displacement);
	gp_context_status (ptp_context_get (params->data),
		_("Pentax minimum focus drive: openAvNum=%u, displacement=%d, opcode=0x9017, retries=0."),
		open_av_num, displacement);
	ret = ptp_pentax_focus_control_new (params, (uint32_t)displacement);
	if (ret != PTP_RC_OK)
		gp_context_error (ptp_context_get (params->data),
			_("Pentax minimum focus drive (%d) failed with response 0x%04x."),
			displacement, ret);
	else
		gp_context_status (ptp_context_get (params->data),
			_("Pentax minimum focus drive returned response 0x%04x."), ret);
	return translate_ptp_result (ret);
}

static int
_put_Sony_Autofocus(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;
	PTPPropValue xpropval;

	CR (gp_widget_get_value(widget, &val));
	xpropval.u16 = val ? 2 : 1;

	C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterHalfRelease, &xpropval, PTP_DTC_UINT16));
	*alreadyset = 1;
	return GP_OK;
}

/* K-1 Mark II (old-focus) manual focus drive via 0x9016.  Image Transmitter
 * 2's FocusFineTune for old-focus models multiplies the UI step by 5 and
 * splits the sign: amount is absolute, direction is parameter 2 with
 * 0 = Near, 1 = Far (re-verified on real hardware 2026-09-14; the 5e5585002
 * mapping had these reversed).  One command per activation, no retries. */
static int
_get_Pentax_OldFocusDrive (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	int val = 0;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (pentax_model_uses_new_focus (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget, &val);
	return GP_OK;
}

static int
_put_Pentax_OldFocusDrive (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	const char *name;
	int val, semantic_direction;
	uint32_t amount, protocol_direction;
	uint16_t ret;

	CR (gp_widget_get_value (widget, &val));
	if (!val)
		return GP_OK;
	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (pentax_model_uses_new_focus (params->pentax.model_no))
		return GP_ERROR_NOT_SUPPORTED;
	CR (gp_widget_get_name (widget, &name));
	/* IT2 precondition: the body must be in an AF mode (conditions
	 * offset 196 > 0).  0x9016 with MF selected returned 0x02ff on
	 * hardware and left the camera refusing sessions. */
	{
		PentaxConditions conditions;
		unsigned char *condition_data = NULL;
		unsigned int condition_size = 0;
		uint16_t cret;
		int cresult;

		cret = ptp_pentax_get_all_conditions (params, &condition_data,
			&condition_size);
		if (cret != PTP_RC_OK) {
			free (condition_data);
			return translate_ptp_result (cret);
		}
		cresult = pentax_parse_conditions (condition_data,
			condition_size, &conditions);
		free (condition_data);
		if (cresult < GP_OK)
			return cresult;
		if (conditions.af_mode == 0) {
			gp_context_error (ptp_context_get (params->data),
				_("Pentax old focus drive requires the body to be "
				"in an AF mode (AF/MF switch set to AF)."));
			return GP_ERROR_NOT_SUPPORTED;
		}
	}
	if (!strcmp (name, "oldfocusdrivenear") ||
	    !strcmp (name, "manualfocusdrivenear"))
		semantic_direction = 1;
	else if (!strcmp (name, "oldfocusdrivefar") ||
		 !strcmp (name, "manualfocusdrivefar"))
		semantic_direction = -1;
	else
		return GP_ERROR_BAD_PARAMETERS;
	CR (pentax_old_focus_protocol_direction (semantic_direction,
		&protocol_direction));
	/* IT2 FocusFineTune: old-path amount = |UI value| * 5; the buttons
	 * use a single step, so the minimum command is 5. */
	amount = 5U;
	gp_context_status (ptp_context_get (params->data),
		_("Pentax old focus drive: amount=%u, direction=%u (%s), opcode=0x9016, retries=0."),
		amount, (unsigned)protocol_direction,
		semantic_direction > 0 ? "Near" : "Far");
	ret = ptp_pentax_focus_control (params, amount,
		protocol_direction);
	if (ret != PTP_RC_OK)
		gp_context_error (ptp_context_get (params->data),
			_("Pentax old focus drive failed with response 0x%04x."), ret);
	else
		gp_context_status (ptp_context_get (params->data),
			_("Pentax old focus drive returned response 0x%04x."), ret);
	return translate_ptp_result (ret);
}

/* The public near/far action names are shared by both Pentax focus families.
 * Keep one menu registration for each name and select the already-bounded
 * implementation only after exact model identification.  Duplicate menu keys
 * previously made the first (0x9017) entry win even on old-focus bodies. */
static int
_get_Pentax_ModelAwareFocusDrive (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	if (pentax_model_uses_new_focus (params->pentax.model_no))
		return _get_Pentax_MinimumFocusDrive (camera, widget, menu, dpd);
	return _get_Pentax_OldFocusDrive (camera, widget, menu, dpd);
}

static int
_put_Pentax_ModelAwareFocusDrive (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	gp_context_status (ptp_context_get (params->data),
		_("Pentax model-aware focus dispatch: model=%u, family=%s."),
		params->pentax.model_no,
		pentax_model_uses_new_focus (params->pentax.model_no) ? "new" : "old");
	if (pentax_model_uses_new_focus (params->pentax.model_no))
		return _put_Pentax_MinimumFocusDrive (camera, widget, propval, dpd,
			alreadyset);
	return _put_Pentax_OldFocusDrive (camera, widget, propval, dpd,
		alreadyset);
}

/* Generic `manualfocusdrive` wrapper for Pentax (issue #59).
 * Dispatches to the correct focus-control opcode by model family:
 *   - new-focus models (K-3 III, etc.) -> 0x9017 via ptp_pentax_focus_control_new
 *   - old-focus models (K-1/K-1 II, etc.) -> 0x9016 via ptp_pentax_focus_control
 * The widget value is a signed step: positive = near, negative = far.
 * A single bounded movement per invocation; no retry escalation. */
static int
_get_Pentax_GenericManualFocusDrive (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	int val = 0;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_range (*widget, -7.0, 7.0, 1.0);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget, &val);
	return GP_OK;
}

static int
_put_Pentax_GenericManualFocusDrive (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	float val;
	int direction;
	uint16_t ret;

	CR (gp_widget_get_value (widget, &val));
	if (val == 0.0)
		return GP_OK;
	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;

	/* Direction: positive = near, negative = far (matches Nikon/Canon convention). */
	direction = (val > 0.0) ? 1 : -1;

	if (pentax_model_uses_new_focus (params->pentax.model_no)) {
		/* New-focus family: 0x9017 with displacement computed from openAvNum. */
		unsigned char *data = NULL;
		unsigned int size = 0;
		uint32_t open_av_num;
		int32_t displacement;

		ret = ptp_pentax_get_all_conditions (params, &data, &size);
		if (ret != PTP_RC_OK) {
			free (data);
			return translate_ptp_result (ret);
		}
		if (size < 332) {
			free (data);
			gp_context_error (ptp_context_get (params->data),
				_("Pentax GetAllConditions returned only %u bytes; at least 332 are required."),
				size);
			return GP_ERROR_CORRUPTED_DATA;
		}
		open_av_num = pentax_get_u32le (data + 328);
		free (data);
		CR (pentax_minimum_focus_displacement (open_av_num, direction,
			&displacement));
		GP_LOG_D ("Pentax generic manual focus drive (new): openAvNum=%u displacement=%d",
			open_av_num, displacement);
		ret = ptp_pentax_focus_control_new (params, (uint32_t)displacement);
		if (ret != PTP_RC_OK)
			gp_context_error (ptp_context_get (params->data),
				_("Pentax manual focus drive (new) failed with response 0x%04x."), ret);
		else
			gp_context_status (ptp_context_get (params->data),
				_("Pentax manual focus drive (new) returned response 0x%04x."), ret);
	} else {
		/* Old-focus family (K-1/K-1 II): 0x9016 with the magnitude taken from
		 * the RANGE widget and the source-backed protocol direction mapping.
		 *
		 * #303: this branch used to hardcode amount=5 and use only the sign of
		 * val, so -7 and -1 sent an identical command and every slider position
		 * moved the lens by the same minimum step. The TOGGLE buttons
		 * (oldfocusdrivenear/far) keep amount=5 -- a button really is one step.
		 *
		 * Whether 5 is itself the correct minimum unit for 0x9016 on this body
		 * has not been measured; no focus-distance reading exists, only that the
		 * lens moves. Scaling preserves that behaviour at |val| == 1 and makes
		 * larger values do more, which is what the widget advertises. */
		uint32_t amount;
		uint32_t old_direction;

		CR (pentax_old_focus_drive_amount (val, &amount));
		CR (pentax_old_focus_protocol_direction (direction, &old_direction));

		gp_context_status (ptp_context_get (params->data),
			_("Pentax manual focus drive (old): value=%g amount=%u, direction=%u (%s), opcode=0x9016."),
			val, amount, old_direction, direction > 0 ? "Near" : "Far");
		ret = ptp_pentax_focus_control (params, amount, old_direction);
		if (ret != PTP_RC_OK)
			gp_context_error (ptp_context_get (params->data),
				_("Pentax manual focus drive (old) failed with response 0x%04x."), ret);
		else
			gp_context_status (ptp_context_get (params->data),
				_("Pentax manual focus drive (old) returned response 0x%04x."), ret);
	}
	return translate_ptp_result (ret);
}

/* IMAGE Transmitter 2 CamAutoFocus: one Pentax InitiateCapture (0x9011)
 * with focus_mode=1. This is an AF-only action, not still capture and not a
 * zero-distance manual-focus command. The source passes the live release-mode
 * selection from GetAllConditions; mwbMode and apertureReset remain zero in
 * the checked IT2 source because it contains no setters for either field. */
static int
_get_Pentax_AutofocusDrive (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;
	int val = 0;

	/* pgphoto's updateCameraAutoFocus() resolves the widget literally named
	 * "autofocusdrive" for every non-Sony body (verified in pgphoto.stock:
	 * .rodata 0x29c7ec holds "autofocusdrive" on the branch taken when
	 * checkCameraVerdor(CAM_VENDOR_SONY) returns 0, which it does for Pentax).
	 * Returning NOT_SUPPORTED here removes the widget from the tree entirely,
	 * so pgphoto's _find_widget_by_name fails and AF reports -1 on every body
	 * this gate excludes -- which included the K-1 II and K-1.  The widget must
	 * exist wherever IT2 authorises an AF drive; reject at set time instead. */
	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget, &val);
	return GP_OK;
}

static int
_put_Pentax_AutofocusDrive (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;
	PentaxConditions conditions;
	unsigned char *data = NULL;
	unsigned int size = 0, attempt;
	uint32_t release_mode;
	uint16_t ptpres;
	int val, result;

	CR (gp_widget_get_value (widget, &val));
	if (!val)
		return GP_OK;
	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	result = _pentax_readiness_preflight (params, &conditions);
	if (result < GP_OK)
		return result;
	CR (pentax_it2_release_mode (params->pentax.vendor_ext_version,
		&conditions, &release_mode));
	/* IT2's CamAutoFocus() precondition is _AFMode != 0, and for non-LS bodies
	 * _AFMode is read from conditions offset 196 -- the same field we parse as
	 * conditions.af_mode.  It does not require PC live view: AFBtn_Click calls
	 * CamAutoFocus() unconditionally once connected, and only the touch-AF
	 * mouse handler checks PcLiveViewMode.  The earlier live-view requirement
	 * here was ours, not IT2's, and it made AF fail on every old-focus body
	 * (K-1, K-1 II) whose model is not in the PC-live-view table. */
	if (conditions.af_mode == 0) {
		/* pgphoto wires gp_context_status into Clog and never installs a
		 * gp_context_error callback, so an error-only diagnostic is invisible on
		 * device. Measured: across 180 AF attempts in three bundles on a live K-1 II
		 * every one returned ret:-1 and Clog carried no line naming any Pentax AF
		 * reason. The MF path is visible in historical logs for exactly this reason
		 * -- it reports through gp_context_status: "Pentax manual focus drive"
		 * appears 170 times in k1ii-overnight-20261126/sanitized/Clog_000034.log,
		 * 262 in Clog_000035.log and 28 in benro-connect-crash-20261010/raw/
		 * Clog_000276.txt, while "Pentax autofocus drive" appears zero times in all
		 * three. So this gate may or may not be the cause; the logs cannot say.
		 * Mirror into status so the next run attributes it instead of inferring it
		 * from timing. */
		gp_context_status (ptp_context_get (params->data),
			_("Pentax autofocus drive refused: body reports af-mode=%u "
			"(AF/MF switch must be in AF)."), conditions.af_mode);
		gp_context_error (ptp_context_get (params->data),
			_("Pentax autofocus drive requires the body to be in an AF mode "
			"(AF/MF switch set to AF)."));
		return GP_ERROR_NOT_SUPPORTED;
	}
	GP_LOG_D ("Pentax autofocus drive: release_mode=%u, focus_mode=1, "
		"mwb_mode=0, sync_mode=0, aperture_reset=0", release_mode);
	gp_context_status (ptp_context_get (params->data),
		_("Pentax autofocus drive: af-mode=%u release_mode=%u focus_mode=1."),
		conditions.af_mode, release_mode);
	ptpres = ptp_pentax_initiate_capture (params, release_mode, 1, 0, 0, 0);
	if (ptpres != PTP_RC_OK) {
		/* StoreFull is the one refusal an operator can act on, and it is invisible
		 * without the card's free space: translate_ptp_result turns 0x200c into GP -8
		 * and pgphoto discards that. Query storage here so the Clog says whether the
		 * body is actually out of room. (#405) */
		if (ptpres == PTP_RC_StoreFull)
			pentax_report_storage_info (params, "af-drive-storefull");
		gp_context_status (ptp_context_get (params->data),
			_("Pentax autofocus drive InitiateCapture failed with response "
			"0x%04x."), ptpres);
		return translate_ptp_result (ptpres);
	}
	/* Bounded proof that AF settles without creating a still-transfer
	 * candidate. Never delete a candidate here: that would risk user data. */
	for (attempt = 1; attempt <= 20; attempt++) {
		if (gp_context_cancel (ptp_context_get (params->data)) ==
		    GP_CONTEXT_FEEDBACK_CANCEL)
			return GP_ERROR_CANCEL;
		usleep (100000);
		free (data); data = NULL; size = 0;
		ptpres = ptp_pentax_get_all_conditions (params, &data, &size);
		if (ptpres != PTP_RC_OK)
			continue;
		result = pentax_parse_conditions (data, size, &conditions);
		if (result < GP_OK)
			continue;
		if (pentax_get_u32le (data + 36) != 0) {
			free (data);
			gp_context_status (ptp_context_get (params->data),
				_("Pentax autofocus created a transfer candidate at "
				"attempt %u; refusing to discard it."), attempt);
			gp_context_error (ptp_context_get (params->data),
				_("Pentax autofocus unexpectedly created a transfer candidate; refusing to discard it."));
			return GP_ERROR_CAMERA_BUSY;
		}
		if (!(conditions.activity_flags &
		    (PENTAX_CONDITION_ACTIVITY_SHOOTING |
		     PENTAX_CONDITION_ACTIVITY_PROCESSING))) {
			free (data);
			if (alreadyset) *alreadyset = 1;
			return GP_OK;
		}
	}
	free (data);
	/* The loop exits with attempt == 21, so report the bound it actually ran
	 * rather than the post-increment value. */
	gp_context_status (ptp_context_get (params->data),
		_("Pentax autofocus drive still busy after %u attempts (%u ms); "
		"reporting timeout."), attempt - 1, (attempt - 1) * 100);
	return GP_ERROR_TIMEOUT;
}

static int
_get_Sony_ManualFocus(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_range(*widget, -7.0, 7.0, 1.0);
	gp_widget_set_name (*widget,menu->name);
	val = 0.0; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Sony_ManualFocus(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	float val;
	PTPPropValue xpropval;

	CR (gp_widget_get_value(widget, &val));

	if(val != 0.0) {
		/* value 2 seems to set it to autofocusmode. see issue https://github.com/gphoto/libgphoto2/issues/434
		xpropval.u16 = 2;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, 0xd2d2, &xpropval, PTP_DTC_UINT16));
		*/
		if(val <= -7) xpropval.i16 = - 7;
		else if(val <= -6.0) xpropval.i16 = -6;
		else if(val <= -5.0) xpropval.i16 = -5;
		else if(val <= -4.0) xpropval.i16 = -4;
		else if(val <= -3.0) xpropval.i16 = -3;
		else if(val <= -2.0) xpropval.i16 = -2;
		else if(val <= -1.0) xpropval.i16 = -1;
		else if(val <= 1.0) xpropval.i16 = 1;
		else if(val <= 2.0) xpropval.i16 = 2;
		else if(val <= 3.0) xpropval.i16 = 3;
		else if(val <= 4.0) xpropval.i16 = 4;
		else if(val <= 5.0) xpropval.i16 = 5;
		else if(val <= 6.0) xpropval.i16 = 6;
		else if(val <= 7.0) xpropval.i16 = 7;
		else xpropval.i16 = 0;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ManualFocusAdjust, &xpropval, PTP_DTC_INT16));
	} else {
		xpropval.i16 = 1;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_AFMFHold, &xpropval, PTP_DTC_INT16));
	}
	*alreadyset = 1;
	return GP_OK;
}

static int
_get_Sony_Capture(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Sony_Capture(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;
	PTPPropValue xpropval;

	CR (gp_widget_get_value(widget, &val));
	xpropval.u16 = val ? 2 : 1;

	C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterRelease, &xpropval, PTP_DTC_UINT16));
	*alreadyset = 1;
	return GP_OK;
}

static int
_get_Sony_Bulb(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Sony_Bulb(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;
	PTPPropValue xpropval;

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		xpropval.u16 = 1;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterHalfRelease, &xpropval, PTP_DTC_UINT16));

		xpropval.u16 = 2;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_RequestOneShooting, &xpropval, PTP_DTC_UINT16));
	} else {
		xpropval.u16 = 1;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterRelease, &xpropval, PTP_DTC_UINT16));

		xpropval.u16 = 1;
		C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_ShutterHalfRelease, &xpropval, PTP_DTC_UINT16));
	}
	*alreadyset = 1;
	return GP_OK;
}

static int
_get_Sony_FocusMagnifyProp(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Sony_FocusMagnifyProp(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;
	PTPPropValue xpropval;

	CR (gp_widget_get_value(widget, &val));
	xpropval.u16 = val ? 2 : 1;

	C_PTP (ptp_sony_setdevicecontrolvalueb (params, dpd->DevicePropCode, &xpropval, PTP_DTC_UINT16));
	*alreadyset = 1;
	return GP_OK;
}

static int
_get_Sony_FocusMagnifySetting(CONFIG_GET_ARGS) {
	char buffer[1024];
	int i,x,y;
	uint32_t mag,magInteger,magDecimal;
	uint32_t currentMag;
	uint64_t currentVal;

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	currentVal = dpd->CurrentValue.u64;
	x = (int)((currentVal >> 16) & 0xffff);
	y = (int)(currentVal & 0xffff);

	// Current magnification level
	currentMag = (int)(currentVal >> 32);

	// Enum the focus magnifications
	for (i = 0; i < dpd->FORM.Enum.NumberOfValues; i++) {
		PTPPropValue *value = dpd->FORM.Enum.SupportedValue + i;
		// Magnification value e.g. Off, 1.0, 4.0, 8.0
		mag = (uint32_t) (value->u64 >> 32);
		magInteger = mag / 10;
		magDecimal = mag % 10;
		int len = 0;
		if (magInteger == 0 && magDecimal == 0) {
			strcpy(buffer, "Off");
			len = 3;
		} else if (magDecimal) {
			len = sprintf (buffer, "%d.%d", magInteger, magDecimal);
		} else {
			len = sprintf (buffer, "%d", magInteger);
		}
		gp_widget_add_choice (*widget, buffer);
		if (mag==currentMag) {
			if (len < 0) {
				len = 0;
			}
			// Append the current x and y position to the focus magnified string
			sprintf (buffer + len, ",%d,%d", x, y);
			gp_widget_set_value(*widget, buffer);
		}
	}

	return GP_OK;
}

#define SONY_TOUCH_MAX_X (640-1)
#define SONY_TOUCH_MAX_Y (480-1)

static int
_put_Sony_FocusMagnifySetting(CONFIG_PUT_ARGS)
{
	PTPParams* params = &(camera->pl->params);
	PTPPropValue xpropval;
	char* xval;
	uint32_t magInteger=0,magDecimal=0, x=0,y=0;
	uint64_t currentVal;

	currentVal = dpd->CurrentValue.u64;
	x = (int)((currentVal >> 16) & 0xffff);
	y = (int)(currentVal & 0xffff);

	CR (gp_widget_get_value(widget, &xval));

	// Magnification string sets the magnification level and current magnification position

	if (sscanf (xval, "%d.%1d,%d,%d", &magInteger, &magDecimal, &x, &y) == 4) {
		GP_LOG_D ("mag: %d.%d x: %d y: %d", magInteger, magDecimal, x, y);
	} else if (sscanf (xval, "%d,%d,%d", &magInteger, &x, &y) == 3) {
		GP_LOG_D ("mag: %d x: %d y: %d", magInteger, x, y);
	} else if (sscanf (xval, "%d.%d", &magInteger, &magDecimal) == 2) {
		GP_LOG_D ("mag: %d.%d", magInteger, magDecimal);
	} else if (sscanf (xval, "%d", &magInteger) == 1) {
		GP_LOG_D ("mag: %d", magInteger);
	}
	if (x > SONY_TOUCH_MAX_X) {
		x = SONY_TOUCH_MAX_X;
	}
	if (y > SONY_TOUCH_MAX_Y) {
		y = SONY_TOUCH_MAX_Y;
	}

	xpropval.u64 = ((uint64_t)(magInteger*10 + magDecimal) << 32) + (x << 16) + y;

	C_PTP (ptp_sony_setdevicecontrolvaluea (params, dpd->DevicePropCode, &xpropval, PTP_DTC_UINT64));
	*alreadyset = 1;
	return GP_OK;
}

static int
_get_Sony_SpotFocusArea(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	// Current value not available via Sony API
	uint32_t value = 0;
	gp_widget_set_value  (*widget, &value);

	return GP_OK;
}

static int
_put_Sony_SpotFocusArea(CONFIG_PUT_ARGS) {
	PTPParams* params = &(camera->pl->params);
	PTPPropValue xpropval;
	char* xval;
	uint32_t x=0,y=0;
	uint64_t currentVal;

	// Camera must be set to an autofocus mode and focusarea has to be set to one of the Spot Focus modes

	currentVal = dpd->CurrentValue.u32;
	x = (int)((currentVal >> 16) & 0xffff);
	y = (int)(currentVal & 0xffff);

	CR (gp_widget_get_value(widget, &xval));

	if (sscanf (xval, "%d,%d", &x, &y) == 2) {
		GP_LOG_D ("spotfocusarea: x: %d y: %d", x, y);
	}
	if (x > SONY_TOUCH_MAX_X) {
		x = SONY_TOUCH_MAX_X;
	}
	if (y > SONY_TOUCH_MAX_Y) {
		y = SONY_TOUCH_MAX_Y;
	}

	xpropval.u32 = (x << 16) + y;

	C_PTP (ptp_sony_setdevicecontrolvalueb (params, PTP_DPC_SONY_AFAreaPosition, &xpropval, PTP_DTC_UINT32));

	*alreadyset = 1;
	return GP_OK;
}

#undef SONY_TOUCH_MAX_X
#undef SONY_TOUCH_MAX_Y

static int
_get_Panasonic_Movie(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Panasonic_Movie(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		C_PTP_MSG (ptp_panasonic_movierec (params, 1), "failed to start movie capture");
		return GP_OK;
	} else {
		C_PTP_MSG (ptp_panasonic_movierec (params, 0), "failed to stop movie capture");
		return GP_OK;
	}
}


static int
_put_Panasonic_Shutter(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	uint32_t val;
	float f;

	CR (gp_widget_get_value(widget, &xval));
	if(xval[0] == 'b' || xval[0] == 'B') {
		val = 0xFFFFFFFF;
	} else if(xval[1] == '/') {
		sscanf (xval, "1/%f", &f);
		f *= 1000;
		val = (uint32_t) f;
	} else {
		sscanf (xval, "%f", &f);
		f *= 1000;
		val = (uint32_t) f;
		val |= 0x80000000;
	}
	return translate_ptp_result (ptp_panasonic_setdeviceproperty(params, PTP_DPC_PANASONIC_ShutterSpeed_Param, (unsigned char*)&val, 4));
}

static int
_get_Panasonic_Shutter(CONFIG_GET_ARGS) {
	uint32_t currentVal;
	uint32_t listCount;
	uint32_t *list;
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	C_PTP_REP (ptp_panasonic_getdevicepropertydesc(params, PTP_DPC_PANASONIC_ShutterSpeed, 4, &currentVal, &list, &listCount));

	//printf("retrieved %lu property values\n", listCount);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	uint32_t i;
	float f;
	char buf[16];
	for (i = 0; i < listCount; i++) {
		if(currentVal == 0xFFFFFFFF) {
			sprintf (buf, "bulb");
		} else if(list[i] & 0x80000000) {
			list[i] &= ~0x80000000;
			f = (float) list[i];
			f /= 1000;
			if(list[i] % 1000 == 0) {
				sprintf (buf, "%.0f", f);
			} else {
				sprintf (buf, "%.1f", f);
			}
		} else {
			f = (float) list[i];
			f /= 1000;
			if(list[i] % 1000 == 0) {
				sprintf (buf, "1/%.0f", f);
			} else {
				sprintf (buf, "1/%.1f", f);
			}
		}
		gp_widget_add_choice (*widget, buf);
	}

	if(currentVal == 0) {
		uint16_t valuesize;
		ptp_panasonic_getdeviceproperty(params, 0x2000030, &valuesize, &currentVal);
	}

	if(currentVal == 0xFFFFFFFF) {
		sprintf (buf, "bulb");
	} else if(currentVal & 0x80000000) {
		currentVal &= ~0x80000000;
		f = (float) currentVal;
		f /= 1000;
		if(currentVal % 1000 == 0) {
			sprintf (buf, "%.0f", f);
		} else {
			sprintf (buf, "%.1f", f);
		}
	} else {
		f = (float) currentVal;
		f /= 1000;
		if(currentVal % 1000 == 0) {
			sprintf (buf, "1/%.0f", f);
		} else {
			sprintf (buf, "1/%.1f", f);
		}
	}

	gp_widget_set_value (*widget, &buf);

	free(list);

	return GP_OK;
}

static int
_put_Panasonic_ISO(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	unsigned int ival;
	uint32_t val;

	CR (gp_widget_get_value(widget, &xval));
	sscanf (xval, "%d", &ival);
	val = ival;

	//printf("setting ISO to %lu (%s)\n", val, xval);

	return translate_ptp_result (ptp_panasonic_setdeviceproperty(params, PTP_DPC_PANASONIC_ISO_Param, (unsigned char*)&val, 4));
}

static int
_get_Panasonic_ISO(CONFIG_GET_ARGS) {
	uint32_t currentVal;
	uint32_t listCount;
	uint32_t *list;
	uint16_t valsize;
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	C_PTP_REP (ptp_panasonic_getdevicepropertydesc(params, PTP_DPC_PANASONIC_ISO, 4, &currentVal, &list, &listCount));

	//printf("retrieved %lu property values\n", listCount);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	uint32_t i;
	char buf[16];
	for (i = 0; i < listCount; i++) {
		sprintf (buf, "%d", (unsigned int)list[i]);
		gp_widget_add_choice (*widget, buf);
	}
	ptp_panasonic_getdeviceproperty(params, PTP_DPC_PANASONIC_ISO_Param, &valsize, &currentVal);

	sprintf (buf, "%d", (unsigned int)currentVal);
	gp_widget_set_value (*widget, buf);

	free(list);

	return GP_OK;
}

static
struct {
	char*	str;
	uint16_t val;
} panasonic_wbtable[] = {
	{ N_("Automatic"),	0x0002	},
	{ N_("Daylight"),	0x0004	},
	{ N_("Tungsten"),	0x0006	},
	{ N_("Flourescent"),	0x0005	},
	{ N_("Flash"),		0x0007	},
	{ N_("Cloudy"),		0x8008	},
	{ N_("White set"),	0x8009	},
	{ N_("Black White"),	0x800A	},
	{ N_("Preset 1"),	0x800B	},
	{ N_("Preset 2"),	0x800C	},
	{ N_("Preset 3"),	0x800D	},
	{ N_("Preset 4"),	0x800E	},
	{ N_("Shadow"),		0x800F	},
	{ N_("Temperature 1"),	0x8010	},
	{ N_("Temperature 2"),	0x8011	},
	{ N_("Temperature 3"),	0x8012	},
	{ N_("Temperature 4"),	0x8013	},
	{ N_("Automatic Cool"),	0x8014	},
	{ N_("Automatic Warm"),	0x8015	},
};

static int
_put_Panasonic_AdjustGM(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	uint32_t val;

	CR (gp_widget_get_value(widget, &xval));
	int16_t adj;
	sscanf (xval, "%hd", &adj);
	if (adj < 0) {
		adj = abs(adj) + 0x8000;
	}
	val = adj;

	return translate_ptp_result (ptp_panasonic_setdeviceproperty(params, PTP_DPC_PANASONIC_WhiteBalance_ADJ_GM, (unsigned char*)&val, 2));
}

static int
_get_Panasonic_AdjustGM(CONFIG_GET_ARGS) {
	uint32_t currentVal = 0;
	char buf[32];
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	uint16_t valsize;
	C_PTP_REP (ptp_panasonic_getdeviceproperty(params, PTP_DPC_PANASONIC_WhiteBalance_ADJ_GM, &valsize, &currentVal));

	//printf("retrieved %x with size %x\n", currentVal, valsize);
	if (currentVal & 0x8000) {
		currentVal = (currentVal & 0x7FFF) * -1;
	}
	sprintf(buf, "%d\n", currentVal);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	gp_widget_set_value(*widget, &buf);
	return GP_OK;
}

static int
_put_Panasonic_AdjustAB(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	uint32_t val;

	CR (gp_widget_get_value(widget, &xval));
	int16_t adj;
	sscanf (xval, "%hd", &adj);
	if (adj < 0) {
		adj = abs(adj) + 0x8000;
	}
	val = adj;

	return translate_ptp_result (ptp_panasonic_setdeviceproperty(params, PTP_DPC_PANASONIC_WhiteBalance_ADJ_AB, (unsigned char*)&val, 2));
}

static int
_get_Panasonic_AdjustAB(CONFIG_GET_ARGS) {
	uint32_t currentVal = 0;
	char buf[32];
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	uint16_t valsize;
	C_PTP_REP (ptp_panasonic_getdeviceproperty(params, PTP_DPC_PANASONIC_WhiteBalance_ADJ_AB, &valsize, &currentVal));

	//printf("retrieved %x with size %x\n", currentVal, valsize);
	if (currentVal & 0x8000) {
		currentVal = (currentVal & 0x7FFF) * -1;
	}
	sprintf(buf, "%d\n", currentVal);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	gp_widget_set_value(*widget, &buf);
	return GP_OK;
}

static int
_put_Panasonic_ColorTemp(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	uint32_t val;

	CR (gp_widget_get_value(widget, &xval));
	uint16_t KSet;
	sscanf (xval, "%hd", &KSet);
	val = KSet;

	return translate_ptp_result (ptp_panasonic_setdeviceproperty(params, PTP_DPC_PANASONIC_WhiteBalance_KSet, (unsigned char*)&val, 2));
}

static int
_get_Panasonic_ColorTemp(CONFIG_GET_ARGS) {
	uint32_t currentVal;
	uint32_t listCount;
	uint32_t *list;
	uint32_t i;
	int	valset = 0;
	char	buf[32];
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	C_PTP_REP (ptp_panasonic_getdevicepropertydesc(params, PTP_DPC_PANASONIC_WhiteBalance_KSet, 2, &currentVal, &list, &listCount));

	//printf("retrieved %lu property values\n", listCount);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i = 0; i < listCount; i++) {
		sprintf(buf,"%d", list[i]);
		if (list[i] == currentVal) {
		gp_widget_set_value (*widget, buf);
		valset = 1;
		}

		gp_widget_add_choice (*widget, buf);
	}
	free(list);
	if (!valset) {
		sprintf(buf,_("Unknown 0x%04x"), currentVal);
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
}

static
struct {
	char*	str;
	uint16_t val;
} panasonic_aftable[] = {
	{ N_("AF"),             0x0000	},
	{ N_("AF macro"),       0x0001	},
	{ N_("AF macro (D)"),   0x0002	},
	{ N_("MF"),             0x0003	},
	{ N_("AF_S"),           0x0004	},
	{ N_("AF_C"),           0x0005	},
	{ N_("AF_F"),           0x0006	},
};

static int
_put_Panasonic_AFMode(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	uint32_t val = 0;
	uint32_t i, found;

	CR (gp_widget_get_value(widget, &xval));

	for (i=0;i<ARRAYSIZE(panasonic_aftable);i++) {
		if (!strcmp(panasonic_aftable[i].str, xval)) {
			val = panasonic_aftable[i].val;
			found = 1;
			break;
		}
	}
	if (!found) return GP_ERROR;

	return translate_ptp_result (ptp_panasonic_setdeviceproperty(params, PTP_DPC_PANASONIC_AFArea_AFModeParam, (unsigned char*)&val, 2));
}

static int
_get_Panasonic_AFMode(CONFIG_GET_ARGS) {
	uint32_t currentVal;
	uint32_t listCount;
	uint32_t *list;
	uint32_t i, j;
	int	valset = 0;
	char	buf[32];
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	C_PTP_REP (ptp_panasonic_getdevicepropertydesc(params, PTP_DPC_PANASONIC_AFArea_AFModeParam, 2, &currentVal, &list, &listCount));

	//printf("retrieved %lu property values\n", listCount);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i = 0; i < listCount; i++) {
		for (j=0;j<ARRAYSIZE(panasonic_aftable);j++) {
		sprintf(buf,"%d", list[i]);
		if ((list[i] == currentVal) && (j == currentVal)) {
			gp_widget_set_value (*widget, panasonic_aftable[j].str);
			valset = 1;
			break;
		}
		}
	}
	for (j=0;j<ARRAYSIZE(panasonic_aftable);j++) {
		gp_widget_add_choice (*widget, panasonic_aftable[j].str);
	}
	free(list);
	if (!valset) {
		sprintf(buf,_("Unknown 0x%04x"), currentVal);
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
	}

static
struct {
	char*	str;
	uint16_t val;
} panasonic_mftable[] = {
	{ N_("Stop"),        0x0000	},
	{ N_("Far fast"),    0x0001	},
	{ N_("Far slow"),    0x0002	},
	{ N_("Near slow"),   0x0003	},
	{ N_("Near fast"),   0x0004	},
};

static int
_put_Panasonic_MFAdjust(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	uint32_t val = 0;
	uint32_t i;

	CR (gp_widget_get_value(widget, &xval));
	for (i=0;i<ARRAYSIZE(panasonic_mftable);i++) {
		if(!strcmp(panasonic_mftable[i].str, xval)) {
		val = panasonic_mftable[i].val;
		break;
		}
	}

	return translate_ptp_result (ptp_panasonic_manualfocusdrive (params, (uint16_t)val));
}

static int
_get_Panasonic_MFAdjust(CONFIG_GET_ARGS) {
	uint32_t i;
	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);

	for (i=0;i<ARRAYSIZE(panasonic_mftable);i++) {
		gp_widget_add_choice (*widget, panasonic_mftable[i].str);
	}
	gp_widget_set_value (*widget, _("None"));
	return GP_OK;
}

static
struct {
	char*	str;
	uint16_t val;
} panasonic_rmodetable[] = {
	{ N_("P"),   0x0000	},
	{ N_("A"),   0x0001	},
	{ N_("S"),   0x0002	},
	{ N_("M"),   0x0003	},
};

static int
_get_Panasonic_ExpMode(CONFIG_GET_ARGS) {

	uint32_t currentVal;
	uint32_t listCount;
	uint32_t *list;
	uint32_t i,j;
	int	valset = 0;
	char	buf[32];
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	C_PTP_REP (ptp_panasonic_getdevicepropertydesc(params, 0x06000011, 2, &currentVal, &list, &listCount));

	//printf("retrieved %lu property values\n", listCount);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (j=0;j<ARRAYSIZE(panasonic_rmodetable);j++) {
		gp_widget_add_choice (*widget, panasonic_rmodetable[j].str);
	}

	for (i = 0; i < listCount; i++) {
		for (j=0;j<ARRAYSIZE(panasonic_rmodetable);j++) {
			sprintf(buf,"%d", list[i]);
			if ((list[i] == currentVal) && (j == currentVal)) {
				gp_widget_set_value (*widget, panasonic_rmodetable[j].str);
				valset = 1;
				break;
			}
		}
	}
	free(list);
	if (!valset) {
		sprintf(buf,_("Unknown 0x%04x"), currentVal);
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
}

static int
_put_Panasonic_ExpMode(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	uint32_t val = 0;
	uint32_t i;

	CR (gp_widget_get_value(widget, &xval));
	for (i=0;i<ARRAYSIZE(panasonic_rmodetable);i++) {
		if(!strcmp(panasonic_rmodetable[i].str, xval)) {
			val = panasonic_rmodetable[i].val;
			break;
		}
	}

	//printf("val : %d\n", val);
	return translate_ptp_result (ptp_panasonic_recordmode(params, (uint16_t)val));
}
static
struct {
	char*	str;
	uint16_t val;
} panasonic_recordtable[] = {
	{ N_("Standby"),        0x0000	},
	{ N_("Recording"),      0x0001	},
	{ N_("Playing"),        0x0002	},
	{ N_("Other process."), 0x0003	},
	{ N_("Other playing"),  0x0004	},
	{ N_("Noise reduction"),0x0005	},
	{ N_("Displaying menu"),0x0006	},
	{ N_("Streaming"),      0x0007	},
};

static int
_get_Panasonic_Recording(CONFIG_GET_ARGS) {
	uint32_t currentVal = 0;
	char buf[32];
	uint32_t i;
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	uint16_t valsize;
	C_PTP_REP (ptp_panasonic_getrecordingstatus(params, 0x12000013, &valsize, &currentVal));

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for(i = 0; i < ARRAYSIZE(panasonic_recordtable); i++) {
		if (currentVal == panasonic_recordtable[i].val) {
			strcpy(buf, panasonic_recordtable[i].str);
		}
	}

	gp_widget_set_value(*widget, &buf);
	return GP_OK;
}

static int
_put_Panasonic_Recording(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;

	CR (gp_widget_get_value(widget, &xval));
	if (!strcmp(xval, "start")) {
		return translate_ptp_result (ptp_panasonic_startrecording(params));
	} else if (!strcmp(xval, "stop")) {
		return translate_ptp_result (ptp_panasonic_stoprecording(params));
	} else {
		return GP_ERROR;
	}
}

static int
_put_Panasonic_Whitebalance(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char	*xval;
	uint32_t val = 0;
/*
	uint32_t currentVal;
	uint32_t listCount;
	uint32_t *list;
*/
	int	ival;
	unsigned int j;

	CR (gp_widget_get_value(widget, &xval));

	/* C_PTP_REP (ptp_panasonic_getdevicepropertydesc(params, PTP_DPC_PANASONIC_WhiteBalance, 2, &currentVal, &list, &listCount)); */

	if (sscanf(xval,_("Unknown 0x%04x"), &ival))
		val = ival;
	for (j=0;j<ARRAYSIZE(panasonic_wbtable);j++) {
		if (!strcmp(xval,_(panasonic_wbtable[j].str))) {
			val = panasonic_wbtable[j].val;
			break;
		}
	}
	/* free(list); */
	GP_LOG_D("setting whitebalance to 0x%04x", val);
	return translate_ptp_result (ptp_panasonic_setdeviceproperty(params, PTP_DPC_PANASONIC_WhiteBalance_Param, (unsigned char*)&val, 2));
}

static int
_get_Panasonic_Whitebalance(CONFIG_GET_ARGS) {
	uint32_t currentVal;
	uint32_t listCount;
	uint32_t *list;
	uint32_t i,j;
	int	valset = 0;
	char	buf[32];
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	C_PTP_REP (ptp_panasonic_getdevicepropertydesc(params, PTP_DPC_PANASONIC_WhiteBalance_Param, 2, &currentVal, &list, &listCount));

	//printf("retrieved %lu property values\n", listCount);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i = 0; i < listCount; i++) {
		sprintf(buf,_("Unknown 0x%04x"), list[i]);
		for (j=0;j<ARRAYSIZE(panasonic_wbtable);j++) {
			if (panasonic_wbtable[j].val == list[i]) {
				strcpy(buf,_(panasonic_wbtable[j].str));
				break;
			}
		}
		if (list[i] == currentVal) {
			gp_widget_set_value (*widget, buf);
			valset = 1;
		}

		gp_widget_add_choice (*widget, buf);
	}
	free(list);
	if (!valset) {
		sprintf(buf,_("Unknown 0x%04x"), currentVal);
		gp_widget_set_value (*widget, buf);
	}
	return GP_OK;
}
static int
_put_Panasonic_Exposure(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	uint32_t val;
	float f;

	CR (gp_widget_get_value(widget, &xval));

	sscanf (xval, "%f", &f);

	if (f < 0)
		val = (uint32_t)(0x8000 | (int)(((-f)*3)));
	else
		val = (uint32_t) (f*3);
	return translate_ptp_result (ptp_panasonic_setdeviceproperty(params, PTP_DPC_PANASONIC_Exposure_Param, (unsigned char*)&val, 2));
}

static int
_get_Panasonic_Exposure(CONFIG_GET_ARGS) {
	uint32_t currentVal;
	uint32_t listCount;
	uint32_t *list;
	uint32_t i;
	char	buf[16];
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	C_PTP_REP (ptp_panasonic_getdevicepropertydesc(params, PTP_DPC_PANASONIC_Exposure, 2, &currentVal, &list, &listCount));

	//printf("retrieved %lu property values\n", listCount);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i = 0; i < listCount; i++) {
		int val = (int)list[i];

		if (val & 0x8000)
			val = -(val & 0x7fff);
		sprintf (buf, "%f", val/3.0);
		gp_widget_add_choice (*widget, buf);
		if ((int)list[i] == (int)currentVal) {
			sprintf (buf, "%f", val/3.0);
			gp_widget_set_value (*widget, &buf);
		}
	}
	free(list);

	return GP_OK;
}

static int
_get_Panasonic_Bulb(CONFIG_GET_ARGS) {
    int val;

    gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
    gp_widget_set_name (*widget, menu->name);
    val = 0; /* Default: Bulb OFF (0) */
    gp_widget_set_value (*widget, &val);
    
    return (GP_OK);
}

static int
_put_Panasonic_Bulb(CONFIG_PUT_ARGS)
{
    PTPParams *params = &(camera->pl->params);
    int val;
    int ret;
    GPContext *context = ptp_context_get (params->data);

    /* Read toggle switch value (1 = start, 0 = stop) */
    CR (gp_widget_get_value(widget, &val));

    if (val) {
        /* Bulb Start: Opcode 0x9404, Parameter 0x03000012 */
        ret = ptp_generic_no_data(params, PTP_OC_PANASONIC_InitiateCapture, 1, 0x03000012);
        if (ret != PTP_RC_OK) {
            gp_context_error (context, _("Failed to start Panasonic bulb capture. Make sure the dial is set to M or B."));
            return translate_ptp_result (ret);
        }
        C_PTP_REP (ret);
    } else {
        /* Bulb Stop: Opcode 0x9404, Parameter 0x03000013 */
        ret = ptp_generic_no_data(params, PTP_OC_PANASONIC_InitiateCapture, 1, 0x03000013);
        
        /* Opcode 0x9404, Parameter 0x03000019 */
        /* Lumix Thether software sends this right after Bulb stop is sent. */
        ptp_generic_no_data(params, PTP_OC_PANASONIC_InitiateCapture, 1, 0x03000019);
        
        C_PTP_REP (ret);
    }
    
    return GP_OK;
}

static int
_put_Panasonic_LiveViewSize(CONFIG_PUT_ARGS)
{
	PTPParams		*params = &(camera->pl->params);
	char			*xval;
	unsigned int		height, width, freq, x;
	PanasonicLiveViewSize	liveviewsize;

	CR (gp_widget_get_value(widget, &xval));
	if (!sscanf(xval, "%dx%d %d %dHZ", &width, &height, &x, &freq))
		return GP_ERROR;
	liveviewsize.width	= width;
	liveviewsize.height	= height;
	liveviewsize.freq	= freq;
	liveviewsize.x		= x;
	return translate_ptp_result (ptp_panasonic_9415(params, &liveviewsize));
}

static int
_get_Panasonic_LiveViewSize(CONFIG_GET_ARGS) {
	unsigned int		i;
	char			buf[100];
	PTPParams		*params = &(camera->pl->params);
	GPContext		*context = ptp_context_get (params->data);
	PanasonicLiveViewSize	liveviewsize, *liveviewsizes = NULL;
	unsigned int		nrofliveviewsizes = 0;

	C_PTP_REP (ptp_panasonic_9414_0d800012(params, &liveviewsizes, &nrofliveviewsizes));

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (i = 0;i < nrofliveviewsizes; i++) {
		sprintf(buf,"%dx%d %d %dHZ", liveviewsizes[i].width, liveviewsizes[i].height, liveviewsizes[i].x, liveviewsizes[i].freq);
		gp_widget_add_choice (*widget, buf);
	}
	free (liveviewsizes);

	C_PTP_REP (ptp_panasonic_9414_0d800011(params, &liveviewsize));
	sprintf(buf,"%dx%d %d %dHZ", liveviewsize.width, liveviewsize.height, liveviewsize.x, liveviewsize.freq);
	gp_widget_set_value (*widget, buf);
	return GP_OK;
}

static int
_put_Panasonic_FNumber(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	uint32_t val;

	CR (gp_widget_get_value(widget, &xval));
	float f;
	sscanf (xval, "%f", &f);
	val = (uint32_t) (f*10);

	//printf("setting ISO to %lu (%s)\n", val, xval);

	return translate_ptp_result (ptp_panasonic_setdeviceproperty(params, 0x2000041, (unsigned char*)&val, 2));
}

static int
_get_Panasonic_FNumber(CONFIG_GET_ARGS) {
	uint32_t currentVal;
	uint32_t listCount;
	uint16_t valsize;
	uint32_t *list;
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	C_PTP_REP (ptp_panasonic_getdevicepropertydesc(params, 0x2000040, 2, &currentVal, &list, &listCount));

	//printf("retrieved %lu property values\n", listCount);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	uint32_t i;
	float f;
	char buf[16];
	for (i = 0; i < listCount; i++) {
		f = (float) list[i];
		f /= 10.0;
		if(list[i] % 10 == 0) {
			sprintf (buf, "%.0f", f);
		} else {
			sprintf (buf, "%.1f", f);
		}
		gp_widget_add_choice (*widget, buf);
	}
	ptp_panasonic_getdeviceproperty(params, 0x2000041, &valsize, &currentVal);

	f = (float) currentVal;
	f /= 10.0;
	if(currentVal % 10 == 0) {
		sprintf (buf, "%.0f", f);
	} else {
		sprintf (buf, "%.1f", f);
	}

	gp_widget_set_value (*widget, &buf);

	free(list);

	return GP_OK;
}

static int
_put_Panasonic_ImageFormat(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	char *xval;
	uint32_t val;
	unsigned int uval;

	CR (gp_widget_get_value(widget, &xval));

	sscanf (xval, "%u", &uval);
	val = uval;
	//printf("setting ImageFormat to %lu (%s)\n", val, xval);

	return translate_ptp_result (ptp_panasonic_setdeviceproperty(params, 0x20000A2, (unsigned char*)&val, 2));
}

static int
_get_Panasonic_ImageFormat(CONFIG_GET_ARGS) {
	uint32_t currentVal;
	uint32_t listCount;
	uint32_t *list;
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	C_PTP_REP (ptp_panasonic_getdevicepropertydesc(params, 0x20000A2, 2, &currentVal, &list, &listCount));

	//printf("retrieved %lu property values\n", listCount);

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	uint32_t i;
	char buf[16];
	for (i = 0; i < listCount; i++) {
		sprintf (buf, "%u", (unsigned int)list[i]);
		gp_widget_add_choice (*widget, buf);
	}

	sprintf (buf, "%u", (unsigned int)currentVal);
	gp_widget_set_value (*widget, buf);

	free(list);

	return GP_OK;
}

static int
_get_Canon_EOS_Bulb(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Canon_EOS_Bulb(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;
	GPContext *context = ptp_context_get (params->data);

	CR (gp_widget_get_value(widget, &val));
	if (val) {
		int ret = ptp_canon_eos_bulbstart (params);
		if (ret == PTP_RC_GeneralError) {
			gp_context_error (ptp_context_get (camera->pl->params.data),
			_("For bulb capture to work, make sure the mode dial is switched to 'M' and set 'shutterspeed' to 'bulb'."));
			return translate_ptp_result (ret);
		}
		C_PTP_REP (ret);
	} else {
		C_PTP_REP (ptp_canon_eos_bulbend (params));
	}
	return GP_OK;
}

static int
_get_Canon_EOS_UILock(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Canon_EOS_UILock(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	int val;
	GPContext *context = ptp_context_get (params->data);

	CR (gp_widget_get_value(widget, &val));

	if (val) {
		if (!params->eos_uilocked)
			C_PTP_REP (ptp_canon_eos_setuilock (params));
		params->eos_uilocked = 1;
	} else {
		if (params->eos_uilocked)
			C_PTP_REP (ptp_canon_eos_resetuilock (params));
		params->eos_uilocked = 0;
	}
	return GP_OK;
}

static int
_get_Canon_EOS_PopupFlash(CONFIG_GET_ARGS) {
	int val;

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	val = 2; /* always changed */
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Canon_EOS_PopupFlash(CONFIG_PUT_ARGS)
{
	PTPParams *params = &(camera->pl->params);
	GPContext *context = ptp_context_get (params->data);

	C_PTP_REP (ptp_canon_eos_popupflash (params));
	return GP_OK;
}

static int
_get_Nikon_FastFS(CONFIG_GET_ARGS) {
	int val;
	char buf[1024];

	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	val = 1; /* default is fast fs */
	if (GP_OK == gp_setting_get("ptp2","nikon.fastfilesystem", buf))
		val = atoi(buf);
	gp_widget_set_value  (*widget, &val);
	return (GP_OK);
}

static int
_put_Nikon_FastFS(CONFIG_PUT_ARGS) {
	int val;
	char buf[20];

	CR (gp_widget_get_value(widget, &val));
	sprintf(buf,"%d",val);
	gp_setting_set("ptp2","nikon.fastfilesystem",buf);
	return GP_OK;
}

static int
_get_Nikon_Thumbsize(CONFIG_GET_ARGS) {
	char buf[1024];

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_add_choice (*widget, _("normal"));
	gp_widget_add_choice (*widget, _("large"));
	gp_widget_set_name (*widget, menu->name);
	strcpy(buf,"normal");
	gp_setting_get("ptp2","thumbsize", buf);
	gp_widget_set_value  (*widget, N_(buf));
	return GP_OK;
}

static int
_put_Nikon_Thumbsize(CONFIG_PUT_ARGS) {
	char *buf;
	PTPParams	*params = &(camera->pl->params);
	GPContext	*context = ptp_context_get (params->data);

	CR (gp_widget_get_value  (widget, &buf));
	if (!strcmp(buf,_("normal"))) {
		gp_setting_set("ptp2","thumbsize","normal");
		return GP_OK;
	}
	if (!strcmp(buf,_("large"))) {
		gp_setting_set("ptp2","thumbsize","large");
		return GP_OK;
	}
	gp_context_error (context, _("Unknown thumb size value '%s'."), buf);
	return GP_ERROR;
}

static struct {
	char	*name;
	char	*label;
} capturetargets[] = {
	{"sdram", N_("Internal RAM") },
	{"card", N_("Memory card") },
};

static int
_get_CaptureTarget(CONFIG_GET_ARGS) {
	unsigned int i;
	char buf[1024];

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (GP_OK != gp_setting_get("ptp2","capturetarget", buf))
		strcpy(buf,"sdram");

	for (i=0;i<ARRAYSIZE(capturetargets);i++) {
		gp_widget_add_choice (*widget, _(capturetargets[i].label));
		if (!strcmp (buf,capturetargets[i].name))
			gp_widget_set_value (*widget, _(capturetargets[i].label));
	}
	return GP_OK;
}

static int
_put_CaptureTarget(CONFIG_PUT_ARGS) {
	unsigned int	i;
	char		*val;
	PTPParams	*params = &(camera->pl->params);
	GPContext	*context = ptp_context_get (params->data);
	char		buf[1024];

	CR (gp_widget_get_value(widget, &val));
	for (i=0;i<ARRAYSIZE(capturetargets);i++) {
		if (!strcmp( val, _(capturetargets[i].label))) {
			gp_setting_set("ptp2","capturetarget",capturetargets[i].name);
			break;
		}
	}
	/* Also update it in the live Canon EOS camera. (Nikon and Canon Powershot just use different opcodes.) */
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
		(ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteRelease) ||
		 ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn)
		)
	)
		CR (camera_canon_eos_update_capture_target( camera, context, -1 ));

	if (params->deviceinfo.VendorExtensionID == PTP_VENDOR_PANASONIC) {
		uint16_t	target;

		C_PTP (ptp_panasonic_getcapturetarget(params, &target));
		if ((GP_OK != gp_setting_get("ptp2","capturetarget",buf)) || !strcmp(buf,"sdram"))
			C_PTP (ptp_panasonic_setcapturetarget(params, 1));
		else
			C_PTP (ptp_panasonic_setcapturetarget(params, 0));
	}
	return GP_OK;
}

static struct deviceproptableu16 sony_capturetarget[] = {
	{ "sdram",		0x0001, 0 },
	{ "card",		0x0010, 0 },
	{ "card+sdram",		0x0011, 0 },
};
GENERIC16TABLE(Sony_CaptureTarget,sony_capturetarget)

static struct deviceproptableu32 audio_format[] = {
	{ "PCM",		0x0001, 0 },
	{ "ADPCM",		0x0002, 0 },
	{ "IEEE float",		0x0003, 0 },
	{ "VSELP",		0x0004, 0 },
	{ "IBM CVSD",		0x0005, 0 },
	{ "a-Law",		0x0006, 0 },
	{ "u-Law",		0x0007, 0 },
	{ "DTS",		0x0008, 0 },
	{ "DRM",		0x0009, 0 },
	{ "OKI-ADPCM",		0x0010, 0 },
	{ "IMA-ADPCM",		0x0011, 0 },
	{ "Mediaspace ADPCM",	0x0012, 0 },
	{ "Sierra ADPCM",	0x0013, 0 },
	{ "G723 ADPCM",		0x0014, 0 },
	{ "DIGISTD",		0x0015, 0 },
	{ "DIGIFIX",		0x0016, 0 },
	{ "Dolby AC2",		0x0030, 0 },
	{ "GSM 610",		0x0031, 0 },
	{ "Rockwell ADPCM",	0x003b, 0 },
	{ "Rockwell DIGITALK",	0x003c, 0 },
	{ "G721 ADPCM",		0x0040, 0 },
	{ "G728 CELP",		0x0041, 0 },
	{ "MPEG",		0x0050, 0 },
	{ "RT24",		0x0052, 0 },
	{ "PAC",		0x0053, 0 },
	{ "MP3",		0x0055, 0 },
	{ "G726 ADPCM",		0x0064, 0 },
	{ "G722 ADPCM",		0x0065, 0 },
	{ "IBM u-Law",		0x0101, 0 },
	{ "IBM a-Law",		0x0102, 0 },
	{ "IBM ADPCM",		0x0103, 0 },
	{ "Ogg Vorbis 1",	0x674f, 0 },
	{ "Ogg Vorbis 1 PLUS",	0x676f, 0 },
	{ "Ogg Vorbis 2",	0x6750, 0 },
	{ "Ogg Vorbis 2 PLUS",	0x6770, 0 },
	{ "Ogg Vorbis 3",	0x6751, 0 },
	{ "Ogg Vorbis 3 PLUS",	0x6771, 0 },
	{ "Ogg Vorbis 3 PLUS",	0x6771, 0 },
	/* Development 0xffff */
	/* Reserved 0xffff...  */
};
GENERIC32TABLE(Audio_Format,audio_format)

static struct {
	char	*name;
	char	*label;
} chdkonoff[] = {
	{"on", N_("On") },
	{"off", N_("Off") },
};

static int
_get_CHDK(CONFIG_GET_ARGS) {
	unsigned int i;
	char buf[1024];

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (GP_OK != gp_setting_get("ptp2","chdk", buf))
		strcpy(buf,"off");
	for (i=0;i<ARRAYSIZE(chdkonoff);i++) {
		gp_widget_add_choice (*widget, _(chdkonoff[i].label));
		if (!strcmp (buf,chdkonoff[i].name))
			gp_widget_set_value (*widget, _(chdkonoff[i].label));
	}
	return GP_OK;
}

static int
_put_CHDK(CONFIG_PUT_ARGS) {
	unsigned int i;
	char *val;

	CR (gp_widget_get_value(widget, &val));
	for (i=0;i<ARRAYSIZE(chdkonoff);i++) {
		if (!strcmp( val, _(chdkonoff[i].label))) {
			gp_setting_set("ptp2","chdk",chdkonoff[i].name);
			break;
		}
	}
	return GP_OK;
}

static int
_get_Canon_SetModeDialDisable(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget,menu->name);
	int val = 0;
	gp_widget_set_value  (*widget, &val);
	return GP_OK;
}

static int
_put_Canon_SetModeDialDisable(CONFIG_PUT_ARGS) {
	PTPParams *params = &(camera->pl->params);
	int val;
	if (!ptp_operation_issupported(params, PTP_OC_CANON_SetModeDialDisable))
		return (GP_ERROR_NOT_SUPPORTED);
	CR (gp_widget_get_value(widget, &val));
	C_PTP (ptp_canon_setmodedialdisable(params, val));
	return GP_OK;
}

static struct {
	char	*name;
	char	*label;
} afonoff[] = {
	{"on", N_("On") },
	{"off", N_("Off") },
};

static int
_get_Autofocus(CONFIG_GET_ARGS) {
	unsigned int i;
	char buf[1024];

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	if (GP_OK != gp_setting_get("ptp2","autofocus", buf))
		strcpy(buf,"on");
	for (i=0;i<ARRAYSIZE(afonoff);i++) {
		gp_widget_add_choice (*widget, _(afonoff[i].label));
		if (!strcmp (buf,afonoff[i].name))
			gp_widget_set_value (*widget, _(afonoff[i].label));
	}
	return GP_OK;
}

static int
_put_Autofocus(CONFIG_PUT_ARGS) {
	unsigned int i;
	char *val;

	CR (gp_widget_get_value(widget, &val));
	for (i=0;i<ARRAYSIZE(afonoff);i++) {
		if (!strcmp( val, _(afonoff[i].label))) {
			gp_setting_set("ptp2","autofocus",afonoff[i].name);
			break;
		}
	}
	return GP_OK;
}

/* Pentax uses the same virtual capture-policy setting as the other PTP2
 * vendors, but it must be bounded by the Pentax vendor-mode/model gate.  This
 * setting controls whether the later capture path requests AF; it is not an
 * immediate autofocus action and must not be conflated with autofocusdrive. */
static int
_get_Pentax_AutofocusPolicy (CONFIG_GET_ARGS)
{
	PTPParams *params = &camera->pl->params;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	return _get_Autofocus (camera, widget, menu, dpd);
}

static int
_put_Pentax_AutofocusPolicy (CONFIG_PUT_ARGS)
{
	PTPParams *params = &camera->pl->params;

	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled)
		return GP_ERROR_NOT_SUPPORTED;
	return _put_Autofocus (camera, widget, propval, dpd, alreadyset);
}

/* Wifi profiles functions */

static int
_put_nikon_list_wifi_profiles (CONFIG_PUT_ARGS)
{
	int i;
	CameraWidget *child, *child2;
	const char *name;
	int value;
	char* endptr;
	long val;
	PTPParams *params = &(camera->pl->params);

	if (camera->pl->params.deviceinfo.VendorExtensionID != PTP_VENDOR_NIKON)
		return (GP_ERROR_NOT_SUPPORTED);

	for (i = 0; i < gp_widget_count_children(widget); i++) {
		gp_widget_get_child(widget, i, &child);
		gp_widget_get_child_by_name(child, "delete", &child2);

		gp_widget_get_value(child2, &value);
		if (value) {
			gp_widget_get_name(child, &name);
			/* FIXME: far from elegant way to get ID back... */
			val = strtol(name, &endptr, 0);
			if (!*endptr) {
				C_PTP (ptp_nikon_deletewifiprofile(&(camera->pl->params), val));
				gp_widget_set_value(child2, 0);
			}
		}
	}

	/* FIXME: deleted entry still exists, rebuild tree if deleted = 1 ? */

	return GP_OK;
}

static int
_get_nikon_list_wifi_profiles (CONFIG_GET_ARGS)
{
	CameraWidget *child;
	int ret;
	char buffer[4096];
	int i;
	PTPParams *params = &(camera->pl->params);

	if (params->deviceinfo.VendorExtensionID != PTP_VENDOR_NIKON)
		return (GP_ERROR_NOT_SUPPORTED);

	/* check for more codes, on non-wireless nikons getwifiprofilelist might hang */
	if (!ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_GetProfileAllData)	||
	    !ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_SendProfileData)	||
	    !ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_DeleteProfile)		||
	    !ptp_operation_issupported(&camera->pl->params, PTP_OC_NIKON_SetProfileData))
		return (GP_ERROR_NOT_SUPPORTED);

	ret = ptp_nikon_getwifiprofilelist(params);
	if (ret != PTP_RC_OK)
		return (GP_ERROR_NOT_SUPPORTED);

	gp_widget_new (GP_WIDGET_SECTION, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_new (GP_WIDGET_TEXT, "Version", &child);
	snprintf(buffer, 4096, "%d", params->wifi_profiles_version);
	gp_widget_set_value(child, buffer);
	gp_widget_append(*widget, child);

	for (i = 0; i < params->wifi_profiles_number; i++) {
		CameraWidget *child2;
		if (params->wifi_profiles[i].valid) {
			gp_widget_new (GP_WIDGET_SECTION, params->wifi_profiles[i].profile_name, &child);
			snprintf(buffer, 4096, "%d", params->wifi_profiles[i].id);
			gp_widget_set_name(child, buffer);
			gp_widget_append(*widget, child);

			gp_widget_new (GP_WIDGET_TEXT, _("ID"), &child2);
			snprintf (buffer, 4096, "%d", params->wifi_profiles[i].id);
			gp_widget_set_value(child2, buffer);
			gp_widget_append(child, child2);

			gp_widget_new (GP_WIDGET_TEXT, _("ESSID"), &child2);
			snprintf (buffer, 4096, "%s", params->wifi_profiles[i].essid);
			gp_widget_set_value(child2, buffer);
			gp_widget_append(child, child2);

			gp_widget_new (GP_WIDGET_TEXT, _("Display"), &child2);
			snprintf (buffer, 4096, "Order: %d, Icon: %d, Device type: %d",
			          params->wifi_profiles[i].display_order,
			          params->wifi_profiles[i].icon_type,
			          params->wifi_profiles[i].device_type);
			gp_widget_set_value(child2, buffer);
			gp_widget_append(child, child2);

			gp_widget_new (GP_WIDGET_TEXT, "Dates", &child2);
			snprintf (buffer, 4096,
				_("Creation date: %s, Last usage date: %s"),
				params->wifi_profiles[i].creation_date,
				params->wifi_profiles[i].lastusage_date);
			gp_widget_set_value(child2, buffer);
			gp_widget_append(child, child2);

			gp_widget_new (GP_WIDGET_TOGGLE, _("Delete"), &child2);
			gp_widget_set_value(child2, 0);
			gp_widget_set_name(child2, "delete");
			gp_widget_append(child, child2);
		}
	}

	return GP_OK;
}

static int
_get_nikon_wifi_profile_prop(CONFIG_GET_ARGS) {
	char buffer[1024];

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_setting_get("ptp2_wifi",menu->name,buffer);
	gp_widget_set_value(*widget,buffer);
	return (GP_OK);
}

static int
_put_nikon_wifi_profile_prop(CONFIG_PUT_ARGS) {
	char *string, *name;
	CR (gp_widget_get_value(widget, &string));
	gp_widget_get_name(widget,(const char**)&name);
	gp_setting_set("ptp2_wifi",name,string);
	return (GP_OK);
}

static int
_get_nikon_wifi_profile_channel(CONFIG_GET_ARGS) {
	char buffer[1024];
	float val;

	gp_widget_new (GP_WIDGET_RANGE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_setting_get("ptp2_wifi", menu->name, buffer);
	val = (float)atoi(buffer);
	gp_widget_set_range(*widget, 1.0, 11.0, 1.0);
	if (!val)
		val = 1.0;
	gp_widget_set_value(*widget, &val);

	return (GP_OK);
}

static int
_put_nikon_wifi_profile_channel(CONFIG_PUT_ARGS) {
	char *name;
	float val;
	char buffer[16];
	CR (gp_widget_get_value(widget, &val));
	gp_widget_get_name(widget,(const char**)&name);

	snprintf(buffer, 16, "%d", (int)val);
	gp_setting_set("ptp2_wifi",name,buffer);
	return GP_OK;
}

static char* encryption_values[] = {
N_("None"),
N_("WEP 64-bit"),
N_("WEP 128-bit"),
NULL
};

static int
_get_nikon_wifi_profile_encryption(CONFIG_GET_ARGS) {
	char buffer[1024];
	int i;
	int val;

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_setting_get("ptp2_wifi", menu->name, buffer);
	val = atoi(buffer);

	for (i = 0; encryption_values[i]; i++) {
		gp_widget_add_choice(*widget, _(encryption_values[i]));
		if (i == val)
			gp_widget_set_value(*widget, _(encryption_values[i]));
	}

	return (GP_OK);
}

static int
_put_nikon_wifi_profile_encryption(CONFIG_PUT_ARGS) {
	char *string, *name;
	int i;
	char buffer[16];
	CR (gp_widget_get_value(widget, &string));
	gp_widget_get_name(widget,(const char**)&name);

	for (i = 0; encryption_values[i]; i++) {
		if (!strcmp(_(encryption_values[i]), string)) {
			snprintf(buffer, 16, "%d", i);
			gp_setting_set("ptp2_wifi",name,buffer);
			return GP_OK;
		}
	}

	return GP_ERROR_BAD_PARAMETERS;
}

static char* accessmode_values[] = {
N_("Managed"),
N_("Ad-hoc"),
NULL
};

static int
_get_nikon_wifi_profile_accessmode(CONFIG_GET_ARGS) {
	char buffer[1024];
	int i;
	int val;

	gp_widget_new (GP_WIDGET_RADIO, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_setting_get("ptp2_wifi", menu->name, buffer);
	val = atoi(buffer);

	for (i = 0; accessmode_values[i]; i++) {
		gp_widget_add_choice(*widget, _(accessmode_values[i]));
		if (i == val)
			gp_widget_set_value(*widget, _(accessmode_values[i]));
	}

	return (GP_OK);
}

static int
_put_nikon_wifi_profile_accessmode(CONFIG_PUT_ARGS) {
	char *string, *name;
	int i;
	char buffer[16];
	CR (gp_widget_get_value(widget, &string));
	gp_widget_get_name(widget,(const char**)&name);

	for (i = 0; accessmode_values[i]; i++) {
		if (!strcmp(_(accessmode_values[i]), string)) {
			snprintf(buffer, 16, "%d", i);
			gp_setting_set("ptp2_wifi",name,buffer);
			return GP_OK;
		}
	}

	return GP_ERROR_BAD_PARAMETERS;
}

static int
_get_nikon_wifi_profile_write(CONFIG_GET_ARGS) {
	gp_widget_new (GP_WIDGET_TOGGLE, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value(*widget, 0);
	return (GP_OK);
}

static int
_put_nikon_wifi_profile_write(CONFIG_PUT_ARGS) {
	char buffer[1024];
	char keypart[3];
	char* pos, *endptr;
	int value, i;
	CR (gp_widget_get_value(widget, &value));
	if (value) {
		struct in_addr inp;
		PTPNIKONWifiProfile profile;
		memset(&profile, 0, sizeof(PTPNIKONWifiProfile));
		profile.icon_type = 1;
		profile.key_nr = 1;

		gp_setting_get("ptp2_wifi","name",buffer);
		strncpy(profile.profile_name, buffer, 16);
		gp_setting_get("ptp2_wifi","essid",buffer);
		strncpy(profile.essid, buffer, 32);

		gp_setting_get("ptp2_wifi","accessmode",buffer);
		profile.access_mode = atoi(buffer);

		gp_setting_get("ptp2_wifi","ipaddr",buffer);
/* fixme: replacement on win32 where we do not have this helper */
#ifdef HAVE_INET_ATON
		if (buffer[0] != 0) { /* No DHCP */
			C_PARAMS_MSG (inet_aton (buffer, &inp), "failed to scan for addr in %s.", buffer);
			profile.ip_address = inp.s_addr;
			gp_setting_get("ptp2_wifi","netmask",buffer);
			C_PARAMS_MSG (inet_aton (buffer, &inp), "failed to scan for netmask in %s.", buffer);
			inp.s_addr = be32toh(inp.s_addr); /* Reverse bytes so we can use the code below. */
			profile.subnet_mask = 32;
			while (((inp.s_addr >> (32-profile.subnet_mask)) & 0x01) == 0) {
				profile.subnet_mask--;
				C_PARAMS_MSG (profile.subnet_mask > 0, "Invalid subnet mask %s: no zeros.", buffer);
			}
			/* Check there is only ones left */
			C_PARAMS_MSG ((inp.s_addr | ((0x01 << (32-profile.subnet_mask)) - 1)) == 0xFFFFFFFF,
				"Invalid subnet mask %s: misplaced zeros.", buffer);

			/* Gateway (never tested) */
			gp_setting_get("ptp2_wifi","gw",buffer);
			if (*buffer) {
				C_PARAMS_MSG (inet_aton (buffer, &inp), "failed to scan for gw in %s", buffer);
				profile.gateway_address = inp.s_addr;
			}
		}
		else
#endif
		{ /* DHCP */
			/* Never use mode 2, as mode 3 switches to mode 2
			 * if it gets no DHCP answer. */
			profile.address_mode = 3;
		}

		gp_setting_get("ptp2_wifi","channel",buffer);
		profile.wifi_channel = atoi(buffer);

		/* Encryption */
		gp_setting_get("ptp2_wifi","encryption",buffer);
		profile.encryption = atoi(buffer);

		if (profile.encryption != 0) {
			gp_setting_get("ptp2_wifi","key",buffer);
			i = 0;
			pos = buffer;
			keypart[2] = 0;
			while (*pos) {
				C_PARAMS_MSG (*(pos+1), "Bad key: '%s'", buffer);
				keypart[0] = *(pos++);
				keypart[1] = *(pos++);
				profile.key[i++] = strtol(keypart, &endptr, 16);
				C_PARAMS_MSG (endptr == keypart+2, "Bad key: '%s', '%s' is not a number.", buffer, keypart);
				if (*pos == ':')
					pos++;
			}
			if (profile.encryption == 1) /* WEP 64-bit */
				C_PARAMS_MSG (i == 5, "Bad key: '%s', %d bit length, should be 40 bit.", buffer, i*8); /* 5*8 = 40 bit + 24 bit (IV) = 64 bit */
			else if (profile.encryption == 2) /* WEP 128-bit */
				C_PARAMS_MSG (i == 13, "Bad key: '%s', %d bit length, should be 104 bit.", buffer, i*8); /* 13*8 = 104 bit + 24 bit (IV) = 128 bit */
		}

		ptp_nikon_writewifiprofile(&(camera->pl->params), &profile);
	}
	return (GP_OK);
}

static struct submenu create_wifi_profile_submenu[] = {
	{ N_("Profile name"),                   "name",         0,  PTP_VENDOR_NIKON,   0,  _get_nikon_wifi_profile_prop,       _put_nikon_wifi_profile_prop },
	{ N_("WIFI ESSID"),                     "essid",        0,  PTP_VENDOR_NIKON,   0,  _get_nikon_wifi_profile_prop,       _put_nikon_wifi_profile_prop },
	{ N_("IP address (empty for DHCP)"),    "ipaddr",       0,  PTP_VENDOR_NIKON,   0,  _get_nikon_wifi_profile_prop,       _put_nikon_wifi_profile_prop },
	{ N_("Network mask"),                   "netmask",      0,  PTP_VENDOR_NIKON,   0,  _get_nikon_wifi_profile_prop,       _put_nikon_wifi_profile_prop },
	{ N_("Default gateway"),                "gw",           0,  PTP_VENDOR_NIKON,   0,  _get_nikon_wifi_profile_prop,       _put_nikon_wifi_profile_prop },
	{ N_("Access mode"),                    "accessmode",   0,  PTP_VENDOR_NIKON,   0,  _get_nikon_wifi_profile_accessmode, _put_nikon_wifi_profile_accessmode },
	{ N_("WIFI channel"),                   "channel",      0,  PTP_VENDOR_NIKON,   0,  _get_nikon_wifi_profile_channel,    _put_nikon_wifi_profile_channel },
	{ N_("Encryption"),                     "encryption",   0,  PTP_VENDOR_NIKON,   0,  _get_nikon_wifi_profile_encryption, _put_nikon_wifi_profile_encryption },
	{ N_("Encryption key (hex)"),           "key",          0,  PTP_VENDOR_NIKON,   0,  _get_nikon_wifi_profile_prop,       _put_nikon_wifi_profile_prop },
	{ N_("Write"),                          "write",        0,  PTP_VENDOR_NIKON,   0,  _get_nikon_wifi_profile_write,      _put_nikon_wifi_profile_write },
	{ 0,0,0,0,0,0,0 },
};

static int
_get_nikon_create_wifi_profile (CONFIG_GET_ARGS)
{
	int submenuno, ret;
	CameraWidget *subwidget;

	gp_widget_new (GP_WIDGET_SECTION, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (submenuno = 0; create_wifi_profile_submenu[submenuno].name ; submenuno++ ) {
		struct submenu *cursub = create_wifi_profile_submenu+submenuno;

		ret = cursub->getfunc (camera, &subwidget, cursub, NULL);
		if (ret == GP_OK)
			gp_widget_append (*widget, subwidget);
	}

	return GP_OK;
}

static int
_put_nikon_create_wifi_profile (CONFIG_PUT_ARGS)
{
	int submenuno, ret;
	CameraWidget *subwidget;

	for (submenuno = 0; create_wifi_profile_submenu[submenuno].name ; submenuno++ ) {
		struct submenu *cursub = create_wifi_profile_submenu+submenuno;

		ret = gp_widget_get_child_by_label (widget, _(cursub->label), &subwidget);
		if (ret != GP_OK)
			continue;

		if (!gp_widget_changed (subwidget))
			continue;

		gp_widget_set_changed (subwidget, FALSE);

		ret = cursub->putfunc (camera, subwidget, NULL, NULL, NULL);
	}

	return GP_OK;
}

static struct submenu wifi_profiles_menu[] = {
	/* wifi */
	{ N_("List Wifi profiles"), "list", 0, PTP_VENDOR_NIKON, 0, _get_nikon_list_wifi_profiles, _put_nikon_list_wifi_profiles },
	{ N_("Create Wifi profile"), "new", 0, PTP_VENDOR_NIKON, 0, _get_nikon_create_wifi_profile, _put_nikon_create_wifi_profile },
	{ 0,0,0,0,0,0,0 },
};

/* Wifi profiles menu is a non-standard menu, because putfunc is always
 * called on each submenu, whether or not the value has been changed. */
static int
_get_wifi_profiles_menu (CONFIG_MENU_GET_ARGS)
{
	CameraWidget *subwidget;
	int submenuno, ret;

	if (camera->pl->params.deviceinfo.VendorExtensionID != PTP_VENDOR_NIKON)
		return (GP_ERROR_NOT_SUPPORTED);

	if (!ptp_operation_issupported (&camera->pl->params, PTP_OC_NIKON_GetProfileAllData))
		return (GP_ERROR_NOT_SUPPORTED);

	gp_widget_new (GP_WIDGET_SECTION, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);

	for (submenuno = 0; wifi_profiles_menu[submenuno].name ; submenuno++ ) {
		struct submenu *cursub = wifi_profiles_menu+submenuno;

		ret = cursub->getfunc (camera, &subwidget, cursub, NULL);
		if (ret == GP_OK)
			gp_widget_append (*widget, subwidget);
	}

	return GP_OK;
}

static int
_put_wifi_profiles_menu (CONFIG_MENU_PUT_ARGS)
{
	int submenuno, ret;
	CameraWidget *subwidget;

	for (submenuno = 0; wifi_profiles_menu[submenuno].name ; submenuno++ ) {
		struct submenu *cursub = wifi_profiles_menu+submenuno;

		ret = gp_widget_get_child_by_label (widget, _(cursub->label), &subwidget);
		if (ret != GP_OK)
			continue;

		ret = cursub->putfunc (camera, subwidget, NULL, NULL, NULL);
	}

	return GP_OK;
}

static int
_get_PTP_DeviceVersion_STR(CONFIG_GET_ARGS) {
	PTPParams	*params = &camera->pl->params;

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget,params->deviceinfo.DeviceVersion?params->deviceinfo.DeviceVersion:_("None"));
	return GP_OK;
}

static int
_get_PTP_Model_STR(CONFIG_GET_ARGS) {
	PTPParams	*params = &camera->pl->params;

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget,params->deviceinfo.Model?params->deviceinfo.Model:_("None"));
	return GP_OK;
}

static int
_get_PTP_VendorExtension_STR(CONFIG_GET_ARGS) {
	PTPParams	*params = &camera->pl->params;

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget,params->deviceinfo.VendorExtensionDesc?params->deviceinfo.VendorExtensionDesc:_("None"));
	return GP_OK;
}

static int
_get_PTP_Serial_STR(CONFIG_GET_ARGS) {
	PTPParams	*params = &camera->pl->params;

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget,params->deviceinfo.SerialNumber?params->deviceinfo.SerialNumber:_("None"));
	return GP_OK;
}

static int
_get_PTP_Manufacturer_STR(CONFIG_GET_ARGS) {
	PTPParams	*params = &camera->pl->params;

	gp_widget_new (GP_WIDGET_TEXT, _(menu->label), widget);
	gp_widget_set_name (*widget, menu->name);
	gp_widget_set_value (*widget,params->deviceinfo.Manufacturer?params->deviceinfo.Manufacturer:_("None"));
	return GP_OK;
}


static struct submenu camera_actions_menu[] = {
	/* { N_("Viewfinder Mode"), "viewfinder", PTP_DPC_CANON_ViewFinderMode, PTP_VENDOR_CANON, PTP_DTC_UINT32, _get_Canon_ViewFinderMode, _put_Canon_ViewFinderMode}, */
	/*{ N_("Synchronize camera date and time with PC"),"syncdatetime", PTP_DPC_CANON_UnixTime, PTP_VENDOR_CANON, PTP_DTC_UINT32, _get_Canon_SyncTime, _put_Canon_SyncTime },*/
	{ N_("Synchronize camera date and time with PC (UTC)"),"syncdatetimeutc", PTP_DPC_CANON_EOS_UTCTime, PTP_VENDOR_CANON, PTP_DTC_UINT32, _get_Canon_SyncTime, _put_Canon_SyncTime },
	{ N_("Synchronize camera date and time with PC"),"syncdatetime", PTP_DPC_CANON_EOS_CameraTime, PTP_VENDOR_CANON, PTP_DTC_UINT32, _get_Canon_SyncTime, _put_Canon_SyncTime },

	{ N_("Auto-Focus"),                     "autofocus",        PTP_DPC_SONY_ShutterHalfRelease, PTP_VENDOR_SONY, PTP_DTC_UINT16, _get_Sony_Autofocus,      _put_Sony_Autofocus },
	{ N_("Manual-Focus"),                   "manualfocus",      PTP_DPC_SONY_ManualFocusAdjust,  PTP_VENDOR_SONY, PTP_DTC_INT16,  _get_Sony_ManualFocus,    _put_Sony_ManualFocus },
	{ N_("Drive Pentax focus near (minimum)"), "manualfocusdrivenear", 0, PTP_VENDOR_PENTAX, 0, _get_Pentax_ModelAwareFocusDrive, _put_Pentax_ModelAwareFocusDrive },
	{ N_("Drive Pentax focus far (minimum)"), "manualfocusdrivefar", 0, PTP_VENDOR_PENTAX, 0, _get_Pentax_ModelAwareFocusDrive, _put_Pentax_ModelAwareFocusDrive },
	{ N_("Drive Pentax old-focus near (K-1 II)"), "oldfocusdrivenear", 0, PTP_VENDOR_PENTAX, PTP_OC_PENTAX_FocusControl, _get_Pentax_OldFocusDrive, _put_Pentax_OldFocusDrive },
	{ N_("Drive Pentax old-focus far (K-1 II)"), "oldfocusdrivefar", 0, PTP_VENDOR_PENTAX, PTP_OC_PENTAX_FocusControl, _get_Pentax_OldFocusDrive, _put_Pentax_OldFocusDrive },
	/* Generic `manualfocusdrive` for Pentax (issue #59): model-family dispatch
	 * to 0x9017 (new-focus) or 0x9016 (old-focus). Positive value = near,
	 * negative = far. Single bounded step per invocation. */
	{ N_("Drive Pentax Manual focus"), "manualfocusdrive", 0, PTP_VENDOR_PENTAX, 0, _get_Pentax_GenericManualFocusDrive, _put_Pentax_GenericManualFocusDrive },
	{ N_("Drive Pentax Autofocus"), "autofocusdrive", 0, PTP_VENDOR_PENTAX, PTP_OC_PENTAX_InitiateCapture, _get_Pentax_AutofocusDrive, _put_Pentax_AutofocusDrive },
	{ N_("Capture"),                        "capture",          PTP_DPC_SONY_ShutterRelease,PTP_VENDOR_SONY,PTP_DTC_UINT16, _get_Sony_Capture,              _put_Sony_Capture },
	{ N_("Power Down"),                     "powerdown",        0,  0,                  PTP_OC_PowerDown,                   _get_PowerDown,                 _put_PowerDown },
	{ N_("Focus Lock"),                     "focuslock",        0,  PTP_VENDOR_CANON,   PTP_OC_CANON_FocusLock,             _get_Canon_FocusLock,           _put_Canon_FocusLock },
	{ N_("Bulb Mode"),                      "bulb",             PTP_DPC_SONY_RequestOneShooting,PTP_VENDOR_SONY,   0,       _get_Sony_Bulb,                 _put_Sony_Bulb },
	{ N_("Bulb Mode"),                      "bulb",             0,  PTP_VENDOR_CANON,   PTP_OC_CANON_EOS_BulbStart,         _get_Canon_EOS_Bulb,            _put_Canon_EOS_Bulb },
	{ N_("Bulb Mode"),                      "bulb",             0,  PTP_VENDOR_NIKON,   PTP_OC_NIKON_TerminateCapture,      _get_Nikon_Bulb,                _put_Nikon_Bulb },
#ifdef LIBGPHOTO2_ENABLE_PENTAX_RESEARCH_CAPTURE
	{ N_("K-1 II Green Button Bulb Timer Probe"), "pentaxbulbtimerprobe", 0, PTP_VENDOR_PENTAX, PTP_OC_PENTAX_InterruptFunction, _get_Pentax_BulbTimerProbe, _put_Pentax_BulbTimerProbe },
#endif
	{ N_("Bulb Mode"),                      "bulb",             0,  PTP_VENDOR_PENTAX,  PTP_OC_PENTAX_TerminateCapture,      _get_Pentax_Bulb,              _put_Pentax_Bulb },
	{ N_("Bulb Mode"),                      "bulb",             0,  PTP_VENDOR_GP_OLYMPUS_OMD, PTP_OC_OLYMPUS_OMD_Capture,  _get_Olympus_OMD_Bulb,          _put_Olympus_OMD_Bulb },
	{ N_("Bulb Mode"),                      "bulb",             0,  PTP_VENDOR_FUJI,    PTP_OC_InitiateCapture,             _get_Fuji_Bulb,                 _put_Fuji_Bulb },
    { N_("Bulb Mode"),                      "bulb",             0,  PTP_VENDOR_PANASONIC,      PTP_OC_PANASONIC_InitiateCapture, _get_Panasonic_Bulb,       _put_Panasonic_Bulb },
	{ N_("UI Lock"),                        "uilock",           0,  PTP_VENDOR_CANON,   PTP_OC_CANON_EOS_SetUILock,         _get_Canon_EOS_UILock,          _put_Canon_EOS_UILock },
	{ N_("Popup Flash"),                    "popupflash",       0,  PTP_VENDOR_CANON,   PTP_OC_CANON_EOS_PopupBuiltinFlash, _get_Canon_EOS_PopupFlash,      _put_Canon_EOS_PopupFlash },
	{ N_("Drive Nikon DSLR Autofocus"),     "autofocusdrive",   0,  PTP_VENDOR_NIKON,   PTP_OC_NIKON_AfDrive,               _get_Nikon_AFDrive,             _put_Nikon_AFDrive },
	{ N_("Drive Canon DSLR Autofocus"),     "autofocusdrive",   0,  PTP_VENDOR_CANON,   PTP_OC_CANON_EOS_DoAf,              _get_Canon_EOS_AFDrive,         _put_Canon_EOS_AFDrive },
	{ N_("Drive Fuji Autofocus"),           "autofocusdrive",   0,  PTP_VENDOR_FUJI,    0,                                  _get_Fuji_AFDrive,              _put_Fuji_AFDrive },
	{ N_("Drive Fuji Autofocus in manual"), "autofocusdrivemanual",0,PTP_VENDOR_FUJI,   0,                                  _get_Fuji_AFDriveManual,        _put_Fuji_AFDriveManual },
	{ N_("Drive Nikon DSLR Manual focus"),  "manualfocusdrive", 0,  PTP_VENDOR_NIKON,   PTP_OC_NIKON_MfDrive,               _get_Nikon_MFDrive,             _put_Nikon_MFDrive },
	{ N_("Set Nikon Autofocus area"),       "changeafarea",     0,  PTP_VENDOR_NIKON,   PTP_OC_NIKON_ChangeAfArea,          _get_Nikon_ChangeAfArea,        _put_Nikon_ChangeAfArea },
	{ N_("Set Nikon Control Mode"),         "controlmode",      0,  PTP_VENDOR_NIKON,   PTP_OC_NIKON_ChangeCameraMode,      _get_Nikon_ControlMode,         _put_Nikon_ControlMode },
	{ N_("Drive Canon DSLR Manual focus"),  "manualfocusdrive", 0,  PTP_VENDOR_CANON,   PTP_OC_CANON_EOS_DriveLens,         _get_Canon_EOS_MFDrive,         _put_Canon_EOS_MFDrive },
	{ N_("Cancel Canon DSLR Autofocus"),    "cancelautofocus",  0,  PTP_VENDOR_CANON,   PTP_OC_CANON_EOS_AfCancel,          _get_Canon_EOS_AFCancel,        _put_Canon_EOS_AFCancel },
	{ N_("Drive Olympus OMD Manual focus"), "manualfocusdrive", 0,  PTP_VENDOR_GP_OLYMPUS_OMD, PTP_OC_OLYMPUS_OMD_MFDrive,  _get_Olympus_OMD_MFDrive,       _put_Olympus_OMD_MFDrive },
	{ N_("Drive Panasonic Manual focus"),   "manualfocusdrive", 0,  PTP_VENDOR_PANASONIC, PTP_OC_PANASONIC_ManualFocusDrive,_get_Panasonic_MFDrive,         _put_Panasonic_MFDrive },
	{ N_("Drive Fuji Manual focus"),        "manualfocusdrive", PTP_DPC_FUJI_FocusPosition, PTP_VENDOR_FUJI,  PTP_DTC_INT16,_get_INT,                       _put_INT },
	{ N_("Get Fuji focuspoint"),            "focuspoint",       PTP_DPC_FUJI_FocusPoint,  PTP_VENDOR_FUJI, PTP_DTC_STR,     _get_Fuji_FocusPoint,           _put_Fuji_FocusPoint },
	{ N_("Fuji FocusPoint Grid dimensions"),"focuspoints",      PTP_DPC_FUJI_FocusPoints, PTP_VENDOR_FUJI, 0,               _get_Fuji_FocusPoints,          _put_Fuji_FocusPoints },
	{ N_("Fuji Zoom Position"),             "zoompos",          PTP_DPC_FUJI_LensZoomPos, PTP_VENDOR_FUJI, PTP_DTC_UINT16,  _get_INT,                       _put_None },
	{ N_("Canon EOS Zoom"),                 "eoszoom",          0,  PTP_VENDOR_CANON,   PTP_OC_CANON_EOS_Zoom,              _get_Canon_EOS_Zoom,            _put_Canon_EOS_Zoom },
	{ N_("Canon EOS Zoom Position"),        "eoszoomposition",  0,  PTP_VENDOR_CANON,   PTP_OC_CANON_EOS_ZoomPosition,      _get_Canon_EOS_ZoomPosition,    _put_Canon_EOS_ZoomPosition },
	{ N_("Canon EOS Viewfinder"),           "viewfinder",       0,  PTP_VENDOR_CANON,   PTP_OC_CANON_EOS_GetViewFinderData, _get_Canon_EOS_ViewFinder,      _put_Canon_EOS_ViewFinder },
	{ N_("Panasonic Viewfinder"),           "viewfinder",       0,  PTP_VENDOR_PANASONIC, 0,                                _get_Panasonic_ViewFinder,      _put_Panasonic_ViewFinder },
	{ N_("Nikon Viewfinder"),               "viewfinder",       0,  PTP_VENDOR_NIKON,   PTP_OC_NIKON_StartLiveView,         _get_Nikon_ViewFinder,          _put_Nikon_ViewFinder },
	{ N_("Canon EOS Remote Release"),       "eosremoterelease", 0,  PTP_VENDOR_CANON,   PTP_OC_CANON_EOS_RemoteReleaseOn,   _get_Canon_EOS_RemoteRelease,   _put_Canon_EOS_RemoteRelease },
	{ N_("CHDK Script"),                    "chdk_script",      0,  PTP_VENDOR_CANON,   PTP_OC_CHDK,                        _get_Canon_CHDK_Script,         _put_Canon_CHDK_Script },
	{ N_("Movie Capture"),                  "movie",            0,  0,                  PTP_OC_InitiateOpenCapture,         _get_OpenCapture,               _put_OpenCapture },
	{ N_("Movie Capture"),                  "movie",            0,  PTP_VENDOR_NIKON,   PTP_OC_NIKON_StartMovieRecInCard,   _get_Nikon_Movie,               _put_Nikon_Movie },
	{ N_("Movie Capture"),                  "movie",            0,  PTP_VENDOR_SONY,    PTP_OC_SONY_SDIO_Connect,           _get_Sony_Movie,                _put_Sony_Movie },
	{ N_("Movie Capture"),                  "movie",            0,  PTP_VENDOR_SONY,    PTP_OC_SONY_QX_Connect,             _get_Sony_QX_Movie,             _put_Sony_QX_Movie },
	{ N_("Movie Capture"),                  "movie",            0,  PTP_VENDOR_PANASONIC,PTP_OC_PANASONIC_MovieRecControl,  _get_Panasonic_Movie,           _put_Panasonic_Movie },
	{ N_("Movie Mode"),                     "eosmoviemode",     0,  PTP_VENDOR_CANON,   0,                                  _get_Canon_EOS_MovieModeSw,     _put_Canon_EOS_MovieModeSw },
	{ N_("Focus Magnifier"),                "focusmagnifier",   PTP_DPC_SONY_FocusMagnifier,PTP_VENDOR_SONY, PTP_DTC_UINT16,_get_Sony_FocusMagnifyProp,     _put_Sony_FocusMagnifyProp },
	{ N_("Focus Magnifier Cancel"),         "focusmagnifierexit",PTP_DPC_SONY_FocusMagnifierCancel, PTP_VENDOR_SONY, PTP_DTC_UINT16, _get_Sony_FocusMagnifyProp, _put_Sony_FocusMagnifyProp },
	{ N_("Remote Key Up"),                  "remotekeyup",      PTP_DPC_SONY_RemoteKeyUp,   PTP_VENDOR_SONY, PTP_DTC_UINT16,_get_Sony_FocusMagnifyProp,     _put_Sony_FocusMagnifyProp },
	{ N_("Remote Key Down"),                "remotekeydown",    PTP_DPC_SONY_RemoteKeyDown, PTP_VENDOR_SONY, PTP_DTC_UINT16,_get_Sony_FocusMagnifyProp,     _put_Sony_FocusMagnifyProp },
	{ N_("Remote Key Left"),                "remotekeyleft",    PTP_DPC_SONY_RemoteKeyLeft, PTP_VENDOR_SONY, PTP_DTC_UINT16,_get_Sony_FocusMagnifyProp,     _put_Sony_FocusMagnifyProp },
	{ N_("Remote Key Right"),               "remotekeyright",   PTP_DPC_SONY_RemoteKeyRight,PTP_VENDOR_SONY, PTP_DTC_UINT16,_get_Sony_FocusMagnifyProp,     _put_Sony_FocusMagnifyProp },
	{ N_("Focus Magnifier"),                "focusmagnifier",   PTP_DPC_SONY_FocusMagnifierSetting,PTP_VENDOR_SONY, PTP_DTC_UINT64,_get_Sony_FocusMagnifySetting, _put_Sony_FocusMagnifySetting },
	{ N_("Spot Focus Area"),                "spotfocusarea",    PTP_DPC_SONY_AFAreaPosition,PTP_VENDOR_SONY,PTP_DTC_UINT32, _get_Sony_SpotFocusArea,        _put_Sony_SpotFocusArea },
	{ N_("Canon Disable Mode Dial"),        "disablemodedial",  0,  PTP_VENDOR_CANON,   PTP_OC_CANON_SetModeDialDisable,    _get_Canon_SetModeDialDisable,  _put_Canon_SetModeDialDisable },
	{ N_("PTP Opcode"),                     "opcode",           0,  0,                  PTP_OC_GetDeviceInfo,               _get_Generic_OPCode,            _put_Generic_OPCode },
	{ 0,0,0,0,0,0,0 },
};

static struct submenu camera_status_menu[] = {
	{ N_("Serial Number"),          "serialnumber",     0,  0,  PTP_OC_GetDeviceInfo,   _get_PTP_Serial_STR,            _put_None },
	{ N_("Camera Manufacturer"),    "manufacturer",     0,  0,  PTP_OC_GetDeviceInfo,   _get_PTP_Manufacturer_STR,      _put_None },
	{ N_("Camera Model"),           "cameramodel",      0,  0,  PTP_OC_GetDeviceInfo,   _get_PTP_Model_STR,             _put_None },
	{ N_("Device Version"),         "deviceversion",    0,  0,  PTP_OC_GetDeviceInfo,   _get_PTP_DeviceVersion_STR,     _put_None },
	{ N_("Vendor Extension"),       "vendorextension",  0,  0,  PTP_OC_GetDeviceInfo,   _get_PTP_VendorExtension_STR,   _put_None },
	{ N_("Pentax Conditions"),       "pentaxconditions", 0,  PTP_VENDOR_PENTAX, PTP_OC_PENTAX_GetAllConditions, _get_Pentax_Conditions, _put_None },
	{ N_("Pentax Live View Controls"), "pentaxliveviewcontrols", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_LiveViewControls, _put_None },
	{ N_("Pentax Shutter/Bulb Descriptor"), "pentaxpropd00f", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectProperty, _put_None },
	{ N_("Pentax Aperture Descriptor"), "pentaxprop5007", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectProperty, _put_None },
	{ N_("Pentax ISO Descriptor"), "pentaxpropd01e", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectProperty, _put_None },
	{ N_("Pentax Exposure Compensation Descriptor"), "pentaxprop5010", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectProperty, _put_None },
	{ N_("Pentax Focal Length Descriptor"), "pentaxprop5008", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectProperty, _put_None },
	{ N_("Pentax White Balance Descriptor"), "pentaxprop5005", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectProperty, _put_None },
	{ N_("Pentax Drive Mode Descriptor"), "pentaxpropd013", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectProperty, _put_None },
	{ N_("Pentax Focus Peaking Descriptor"), "pentaxpropd02b", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectProperty, _put_None },
	{ N_("Pentax PC Live View Descriptor"), "pentaxpropd035", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectProperty, _put_None },
	{ N_("Pentax Focus Peaking"), "pentaxfocuspeaking", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_FocusPeaking, _put_Pentax_FocusPeaking },
	{ N_("Pentax PC Live View Mode"), "pentaxpclvmode", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_UsbLiveViewMode, _put_Pentax_UsbLiveViewMode },
	{ N_("Pentax Exposure Bracketing Mode"), "pentaxbracketmode", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_BracketMode, _put_Pentax_BracketMode },
	{ N_("Pentax Exposure Bracketing Step"), "pentaxbracketstep", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_BracketStep, _put_Pentax_BracketStep },
	{ N_("Pentax Custom Image Mode"), "pentaxcimode", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_CIMode, _put_Pentax_CIMode },
	{ N_("Pentax Composition Adjustment"), "pentaxcompositionadjust", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_CompositionAdjust, _put_Pentax_CompositionAdjust },
	{ N_("Pentax Cross Process Type"), "pentaxcrossprocess", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_CrossProcess, _put_Pentax_CrossProcess },
	{ N_("Pentax Color Temperature"), "pentaxcolortemperature", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_ColorTemperature, _put_Pentax_ColorTemperature },
	{ N_("Pentax Custom Image Saturation"), "pentaxcisaturation", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_CISaturation, _put_Pentax_CISaturation },
	{ N_("Pentax Custom Image Hue"), "pentaxcihue", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_CIHue, _put_Pentax_CIHue },
	{ N_("Pentax Custom Image Key"), "pentaxcikey", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_CIKey, _put_Pentax_CIKey },
	{ N_("Pentax Custom Image Filter Effect"), "pentaxcifiltereffect", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_CIFilterEffect, _put_Pentax_CIFilterEffect },
	{ N_("Pentax Custom Image Monotone Toning"), "pentaxcimonotonetoning", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_CIMonotoneToning, _put_Pentax_CIMonotoneToning },
	{ N_("Pentax Custom Image Toning"), "pentaxcitoning", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_CIToning, _put_Pentax_CIToning },
	{ N_("Pentax Custom Image Fine Sharpness"), "pentaxcifinesharpness", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_CIFineSharpness, _put_Pentax_CIFineSharpness },
	{ N_("Pentax Custom Image Highlight Contrast"), "pentaxcihighlightcontrast", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_CIHighlightContrast, _put_Pentax_CIHighlightContrast },
	{ N_("Pentax Custom Image Shadow Contrast"), "pentaxcishadowcontrast", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_CIShadowContrast, _put_Pentax_CIShadowContrast },
	{ N_("Pentax Custom Image User Filter Descriptor"), "pentaxpropd02d", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectProperty, _put_None },
	{ N_("Pentax Movie Mode"), "pentaxmoviemode", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_MovieMode, _put_Pentax_MovieMode },
	{ N_("Pentax Keep Live View"), "pentaxpclvkeep", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_KeepLiveView, _put_Pentax_KeepLiveView },
	{ N_("Pentax Card Writing Mode"), "pentaxcardwritingmode", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_CardWritingMode, _put_Pentax_CardWritingMode },
	{ N_("Image Format"),           "imageformat",    0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_ImageFormat, _put_Pentax_ImageFormat },
	{ N_("Pentax RAW File Format"), "pentaxrawformat", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_RawFileFormat, _put_Pentax_RawFileFormat },
	{ N_("Image Quality"),          "imagequality",   0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_ImageQuality, _put_Pentax_ImageQuality },
	{ N_("Pentax Direct Shutter Speed"), "pentaxdirectshutter", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectShutter, _put_Pentax_DirectShutter },
	{ N_("Pentax Direct ISO Speed"), "pentaxdirectiso", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectISO, _put_Pentax_DirectISO },
	{ N_("Pentax Direct Aperture"), "pentaxdirectaperture", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectAperture, _put_Pentax_DirectAperture },
	{ N_("Pentax Direct Exposure Compensation"), "pentaxdirectev", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectEV, _put_Pentax_DirectEV },
	{ N_("Pentax Live View AF Position"), "pentaxliveviewafposition", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_LiveViewAFPosition, _put_Pentax_LiveViewAFPosition },
	{ N_("Pentax Live View Zoom"), "pentaxliveviewzoom", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_LiveViewZoom, _put_Pentax_LiveViewZoom },
	{ N_("Pentax Drive Mode"), "pentaxdrivemode", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropValue, _get_Pentax_DirectDriveMode, _put_Pentax_DirectDriveMode },
	{ N_("Pentax White Balance"), "pentaxdirectwb", 0, PTP_VENDOR_PENTAX, PTP_OC_GetDevicePropDesc, _get_Pentax_DirectWB, _put_Pentax_DirectWB },

	{ N_("Camera Model"),           "model",            PTP_DPC_CANON_CameraModel,              PTP_VENDOR_CANON,   PTP_DTC_STR,    _get_STR,                       _put_None },
	{ N_("Camera Model"),           "model",            PTP_DPC_CANON_EOS_ModelID,              PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("Firmware Version"),       "firmwareversion",  PTP_DPC_CANON_FirmwareVersion,          PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_CANON_FirmwareVersion,     _put_None },
	{ N_("PTP Version"),            "ptpversion",       PTP_DPC_CANON_EOS_PTPExtensionVersion,  PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("DPOF Version"),           "dpofversion",      PTP_DPC_CANON_EOS_DPOFVersion,          PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_INT,                       _put_None },
	{ N_("AC Power"),               "acpower",          PTP_DPC_NIKON_ACPower,                  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_None },
	{ N_("External Flash"),         "externalflash",    PTP_DPC_NIKON_ExternalFlashAttached,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_None },
	{ N_("External Flash Ready"),   "externalflashready",PTP_DPC_NIKON_ExternalFlashStatus,    PTP_VENDOR_NIKON,    PTP_DTC_UINT8,  _get_Nikon_FlashReady,          _put_None },
	{ N_("Battery Level"),          "batterylevel",     PTP_DPC_BatteryLevel,                   0,                  PTP_DTC_UINT8,  _get_BatteryLevel,              _put_None },
	{ N_("Battery Level"),          "batterylevel",     PTP_DPC_CANON_EOS_BatteryPower,         PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_BatteryLevel,    _put_None },
	{ N_("Battery Level"),          "batterylevel",     PTP_DPC_SONY_BatteryLevel,              PTP_VENDOR_SONY,    PTP_DTC_INT8,   _get_SONY_BatteryLevel,         _put_None },
	{ N_("Mirror Up Status"),       "mirrorupstatus",   PTP_DPC_NIKON_MirrorUpStatus,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_None },
	{ N_("Mirror Lock"),            "mirrorlock",       PTP_DPC_CANON_EOS_MirrorUpSetting,      PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ N_("Mirror Lock Status"),     "mirrorlockstatus", PTP_DPC_CANON_EOS_MirrorLockupState,    PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("Mirror Down Status"),     "mirrordownstatus", PTP_DPC_CANON_EOS_MirrorDownStatus,     PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("Mirror Up Shooting Count"),"mirrorupshootingcount", PTP_DPC_NIKON_MirrorUpReleaseShootingCount, PTP_VENDOR_NIKON, PTP_DTC_UINT8, _get_INT,                _put_None },
	{ N_("Continuous Shooting Count"),"continousshootingcount", PTP_DPC_NIKON_ContinousShootingCount, PTP_VENDOR_NIKON, PTP_DTC_UINT8,_get_INT,                     _put_None },
	{ N_("Camera Orientation"),     "orientation",      PTP_DPC_NIKON_CameraOrientation,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_CameraOrientation,   _put_None },
	{ N_("Camera Orientation"),     "orientation2",     PTP_DPC_NIKON_AngleLevel,               PTP_VENDOR_NIKON,   PTP_DTC_INT32,  _get_Nikon_AngleLevel,          _put_None },
	{ N_("Camera Orientation"),     "orientation",      PTP_DPC_CANON_RotationAngle,            PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_CameraOrientation,   _put_None },
	{ N_("Flash Open"),             "flashopen",        PTP_DPC_NIKON_FlashOpen,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_None },
	{ N_("Active Folder"),          "activefolder",     PTP_DPC_NIKON_ActiveFolder,             PTP_VENDOR_NIKON,   PTP_DTC_UINT16, _get_INT,                       _put_None },
	{ N_("Flash Charged"),          "flashcharged",     PTP_DPC_NIKON_FlashCharged,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_None },
	{ N_("Lens Name"),              "lensname",         PTP_DPC_NIKON_LensID,                   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_LensID,              _put_None },
	{ N_("Lens Name"),              "lensname",         PTP_DPC_CANON_EOS_LensName,             PTP_VENDOR_CANON,   PTP_DTC_STR,    _get_STR,                       _put_None },
	{ N_("Lens Name"),              "lensname",         PTP_DPC_FUJI_LensNameAndSerial,         PTP_VENDOR_FUJI,    PTP_DTC_STR,    _get_STR,                       _put_None },
	{ N_("Serial Number"),          "eosserialnumber",  PTP_DPC_CANON_EOS_SerialNumber,         PTP_VENDOR_CANON,   PTP_DTC_STR,    _get_STR,                       _put_None },
	{ N_("Shutter Counter"),        "shuttercounter",   PTP_DPC_CANON_EOS_ShutterCounter,       PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("Shutter Counter"),        "shuttercounter",   PTP_DPC_FUJI_TotalShotCount,            PTP_VENDOR_FUJI,    PTP_DTC_UINT32, _get_Fuji_Totalcount,           _put_None },
	{ N_("Available Shots"),        "availableshots",   PTP_DPC_CANON_EOS_AvailableShots,       PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("Available Shots"),        "availableshots",   PTP_DPC_NIKON_ExposureRemaining,        PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("Available Shots"),        "availableshots",   PTP_DPC_FUJI_FreeSDRAMImages,           PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_INT,                       _put_None },

	{ N_("Focal Length Minimum"),   "minfocallength",   PTP_DPC_NIKON_FocalLengthMin,           PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_FocalLength,         _put_None },
	{ N_("Focal Length Maximum"),   "maxfocallength",   PTP_DPC_NIKON_FocalLengthMax,           PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_FocalLength,         _put_None },
	{ N_("Maximum Aperture at Focal Length Minimum"), "apertureatminfocallength", PTP_DPC_NIKON_MaxApAtMinFocalLength, PTP_VENDOR_NIKON, PTP_DTC_UINT16, _get_Nikon_ApertureAtFocalLength, _put_None },
	{ N_("Maximum Aperture at Focal Length Maximum"), "apertureatmaxfocallength", PTP_DPC_NIKON_MaxApAtMaxFocalLength, PTP_VENDOR_NIKON, PTP_DTC_UINT16, _get_Nikon_ApertureAtFocalLength, _put_None },
	{ N_("Low Light"),              "lowlight",         PTP_DPC_NIKON_ExposureDisplayStatus,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_LowLight,            _put_None },
	{ N_("Light Meter"),            "lightmeter",       PTP_DPC_NIKON_LightMeter,               PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Nikon_LightMeter,          _put_None },
	{ N_("Light Meter"),            "lightmeter",       PTP_DPC_NIKON_ExposureIndicateStatus,   PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Range_INT8,                _put_None },
	{ N_("AF Locked"),              "aflocked",         PTP_DPC_NIKON_AFLockStatus,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_None },
	{ N_("AE Locked"),              "aelocked",         PTP_DPC_NIKON_AELockStatus,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_None },
	{ N_("FV Locked"),              "fvlocked",         PTP_DPC_NIKON_FVLockStatus,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_None },
	{ N_("Movie Switch"),           "eosmovieswitch",   PTP_DPC_CANON_EOS_FixedMovie,           PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("Movie Prohibit Condition"), "movieprohibit",  PTP_DPC_NIKON_MovRecProhibitCondition,  PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_MovieProhibitCondition, _put_None },
	{ N_("Liveview Prohibit Condition"), "liveviewprohibit", PTP_DPC_NIKON_LiveViewProhibitCondition, PTP_VENDOR_NIKON, PTP_DTC_UINT32, _get_Nikon_LiveViewProhibitCondition, _put_None },
	{ N_("Focus Indication"),      "focusindication",   PTP_DPC_SONY_FocusFound,                PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_FocusIndication,      _put_None },
	{ 0,0,0,0,0,0,0 },
};

static struct submenu camera_settings_menu[] = {
	{ N_("Camera Date and Time"),   "datetimeutc",          PTP_DPC_CANON_EOS_UTCTime,          PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_UINT32_as_time,            _put_UINT32_as_time },
	{ N_("Camera Date and Time"),   "datetime",             PTP_DPC_CANON_UnixTime,             PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_UINT32_as_localtime,       _put_UINT32_as_localtime },
	{ N_("Camera Date and Time"),   "datetime",             PTP_DPC_CANON_EOS_CameraTime,       PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_UINT32_as_localtime,       _put_UINT32_as_localtime },
	{ N_("Camera Date and Time"),   "datetime",             PTP_DPC_DateTime,                   0,                  PTP_DTC_STR,    _get_STR_as_time,               _put_STR_as_time },
	{ N_("Camera Date and Time"),   "datetime",             PTP_DPC_SONY_QX_DateTime,           PTP_VENDOR_SONY,    PTP_DTC_STR,    _get_STR_as_time,               _put_STR_as_time },
	{ N_("Beep Mode"),              "beep",                 PTP_DPC_CANON_BeepMode,             PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_BeepMode,            _put_Canon_BeepMode },
	{ N_("Image Comment"),          "imagecomment",         PTP_DPC_NIKON_ImageCommentString,   PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("Image Comment"),          "imagecomment",         PTP_DPC_FUJI_Comment,               PTP_VENDOR_FUJI,    PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("Device Name"),            "devicename",           PTP_DPC_FUJI_DeviceName,            PTP_VENDOR_FUJI,    PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("WLAN GUID"),              "guid",                 PTP_DPC_NIKON_GUID,                 PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("Enable Image Comment"),   "imagecommentenable",   PTP_DPC_NIKON_ImageCommentEnable,   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_Nikon_OnOff_UINT8 },
	{ N_("Info Display Error Status"),"infodisperrstatus",  PTP_DPC_NIKON_InfoDispErrStatus,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_None },
	{ N_("LCD Off Time"),           "lcdofftime",           PTP_DPC_NIKON_MonitorOff,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_LCDOffTime,          _put_Nikon_LCDOffTime },
	{ N_("Recording Media"),        "recordingmedia",       PTP_DPC_NIKON_RecordingMedia,       PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_RecordingMedia,      _put_Nikon_RecordingMedia },
	{ N_("Quick Review Time"),      "reviewtime",           PTP_DPC_CANON_EOS_QuickReviewTime,  PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_QuickReviewTime, _put_Canon_EOS_QuickReviewTime },
	{ N_("CSM Menu"),               "csmmenu",              PTP_DPC_NIKON_CSMMenu,              PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_Nikon_OnOff_UINT8 },
	{ N_("Reverse Command Dial"),   "reversedial",          PTP_DPC_NIKON_ReverseCommandDial,   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_Nikon_OnOff_UINT8 },
	{ N_("Camera Output"),          "output",               PTP_DPC_CANON_CameraOutput,         PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_CameraOutput,        _put_Canon_CameraOutput },
	{ N_("Camera Output"),          "output",               PTP_DPC_CANON_EOS_EVFOutputDevice,  PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_Canon_EOS_CameraOutput,    _put_Canon_EOS_CameraOutput },
	{ N_("Recording Destination"),  "movierecordtarget",    PTP_DPC_CANON_EOS_EVFRecordStatus,  PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_EVFRecordTarget, _put_Canon_EOS_EVFRecordTarget },
	{ N_("EVF Mode"),               "evfmode",              PTP_DPC_CANON_EOS_EVFMode,          PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_EVFMode,         _put_Canon_EOS_EVFMode },
	{ N_("Owner Name"),             "ownername",            PTP_DPC_CANON_CameraOwner,          PTP_VENDOR_CANON,   PTP_DTC_AUINT8, _get_AUINT8_as_CHAR_ARRAY,      _put_AUINT8_as_CHAR_ARRAY },
	{ N_("Owner Name"),             "ownername",            PTP_DPC_CANON_EOS_Owner,            PTP_VENDOR_CANON,   PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("Artist"),                 "artist",               PTP_DPC_CANON_EOS_Artist,           PTP_VENDOR_CANON,   PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("Artist"),                 "artist",               PTP_DPC_NIKON_ArtistName,           PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("CCD Number"),             "ccdnumber",            PTP_DPC_NIKON_CCDNumber,            PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                       _put_None },
	{ N_("Copyright"),              "copyright",            PTP_DPC_CANON_EOS_Copyright,        PTP_VENDOR_CANON,   PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("Nickname"),               "nickname",             PTP_DPC_CANON_EOS_CameraNickname,   PTP_VENDOR_CANON,   PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("Copyright"),              "copyright",            PTP_DPC_FUJI_Copyright,             PTP_VENDOR_FUJI,    PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("Copyright"),              "copyright",            PTP_DPC_NIKON_CopyrightInfo,        PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("Clean Sensor"),           "cleansensor",          PTP_DPC_NIKON_CleanImageSensor,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_CleanSensor,         _put_Nikon_CleanSensor },
	{ N_("Flicker Reduction"),      "flickerreduction",     PTP_DPC_NIKON_FlickerReduction,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlickerReduction,    _put_Nikon_FlickerReduction },
	{ N_("Custom Functions Ex"),    "customfuncex",         PTP_DPC_CANON_EOS_CustomFuncEx,     PTP_VENDOR_CANON,   PTP_DTC_STR,    _get_STR,                       _put_STR },
	{ N_("Focus Info"),             "focusinfo",            PTP_DPC_CANON_EOS_FocusInfoEx,      PTP_VENDOR_CANON,   PTP_DTC_STR,    _get_STR,                       _put_None },
	{ N_("Focus Area"),             "focusarea",            PTP_DPC_CANON_EOS_AFSelectFocusArea,PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ N_("Strobo Firing"),          "strobofiring",         PTP_DPC_CANON_EOS_StroboFiring,     PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("Flash Charging State"),   "flashcharged",         PTP_DPC_CANON_EOS_FlashChargingState,PTP_VENDOR_CANON,  PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("One Shot Raw On"),        "oneshotrawon",         PTP_DPC_CANON_EOS_OneShotRawOn,     PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("Auto Power Off"),         "autopoweroff",         PTP_DPC_CANON_EOS_AutoPowerOff,     PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ N_("Depth of Field"),         "depthoffield",         PTP_DPC_CANON_EOS_DepthOfFieldPreview, PTP_VENDOR_CANON,PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ N_("Menus and Playback"),     "menusandplayback",     PTP_DPC_NIKON_MenusAndPlayback,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_MenusAndPlayback,    _put_Nikon_MenusAndPlayback },
	{ N_("External Recording Control"), "externalrecordingcontrol", PTP_DPC_NIKON_ExternalRecordingControl, PTP_VENDOR_NIKON, PTP_DTC_UINT8, _get_Nikon_OffOn_UINT8,_put_Nikon_OffOn_UINT8 },
	{ N_("Camera Action"),          "cameraaction",         0xd208,                             PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_Fuji_Action,               _put_Fuji_Action },
	{ N_("Priority Mode"),          "prioritymode",         PTP_DPC_SONY_PriorityMode,          PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_PriorityMode,         _put_Sony_PriorityMode },
	{ N_("Priority Mode"),          "prioritymode",         PTP_DPC_FUJI_PriorityMode,          PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_Fuji_PriorityMode,         _put_Fuji_PriorityMode },

/* virtual */
	{ N_("Thumb Size"),             "thumbsize",    0,  PTP_VENDOR_NIKON,   0,  _get_Nikon_Thumbsize,   _put_Nikon_Thumbsize },
	{ N_("Fast Filesystem"),        "fastfs",       0,  PTP_VENDOR_NIKON,   0,  _get_Nikon_FastFS,      _put_Nikon_FastFS },
	{ N_("Capture Target"),         "capturetarget",0,  PTP_VENDOR_NIKON,   0,  _get_CaptureTarget,     _put_CaptureTarget },
	{ N_("Autofocus"),              "autofocus",    0,  PTP_VENDOR_NIKON,   0,  _get_Autofocus,         _put_Autofocus },
	{ N_("Capture Target"),         "capturetarget",0,  PTP_VENDOR_CANON,   0,  _get_CaptureTarget,     _put_CaptureTarget },
	{ N_("Capture Target"),         "capturetarget",0,  PTP_VENDOR_PANASONIC,0, _get_CaptureTarget,     _put_CaptureTarget },
	{ N_("Capture Target"),         "capturetarget",PTP_DPC_SONY_StillImageStoreDestination,  PTP_VENDOR_SONY,0, _get_Sony_CaptureTarget, _put_Sony_CaptureTarget },
	{ N_("Capture Target"),         "capturetarget",0,  PTP_VENDOR_PENTAX,  PTP_OC_GetDevicePropValue, _get_Pentax_CaptureTarget, _put_Pentax_CaptureTarget },
	{ N_("Autofocus"),              "autofocus",    0,  PTP_VENDOR_PENTAX,  0,  _get_Pentax_AutofocusPolicy, _put_Pentax_AutofocusPolicy },
	{ N_("CHDK"),                   "chdk",         PTP_OC_CHDK,  PTP_VENDOR_CANON, 0, _get_CHDK,       _put_CHDK },
	{ N_("Capture"),                "capture",      0,  PTP_VENDOR_CANON,   0,  _get_Canon_CaptureMode, _put_Canon_CaptureMode },
	{ N_("Remote Mode"),            "remotemode",   PTP_OC_CANON_EOS_SetRemoteMode, PTP_VENDOR_CANON, 0, _get_Canon_RemoteMode, _put_Canon_RemoteMode },
	{ N_("Event Mode"),             "eventmode",    PTP_OC_CANON_EOS_SetEventMode,  PTP_VENDOR_CANON, 0, _get_Canon_EventMode,  _put_Canon_EventMode },
	{ N_("Test OLC"),               "testolc",      PTP_OC_CANON_EOS_SetRequestOLCInfoGroup, PTP_VENDOR_CANON, 0, _get_Canon_EOS_TestOLC, _put_Canon_EOS_TestOLC },
	{ 0,0,0,0,0,0,0 },
};

/* think of this as properties of the "film" */
static struct submenu image_settings_menu[] = {
	{ N_("Image Quality"),          "imagequality",         PTP_DPC_CANON_ImageQuality,             PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_Quality,             _put_Canon_Quality },
	{ N_("Image Format"),           "imageformat",          PTP_DPC_OLYMPUS_ImageFormat,            PTP_VENDOR_GP_OLYMPUS_OMD,   PTP_DTC_UINT16,  _get_Olympus_Imageformat, _put_Olympus_Imageformat },
	{ N_("Image Format"),           "imageformat",          PTP_DPC_CANON_FullViewFileFormat,       PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_Capture_Format,      _put_Canon_Capture_Format },
	{ N_("Image Format"),           "imageformat",          PTP_DPC_CANON_EOS_ImageFormat,          PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_ImageFormat,     _put_Canon_EOS_ImageFormat },
	{ N_("Image Format SD"),        "imageformatsd",        PTP_DPC_CANON_EOS_ImageFormatSD,        PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_ImageFormat,     _put_Canon_EOS_ImageFormat },
	{ N_("Image Format CF"),        "imageformatcf",        PTP_DPC_CANON_EOS_ImageFormatCF,        PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_ImageFormat,     _put_Canon_EOS_ImageFormat },
	{ N_("Image Format"),           "imageformat",          PTP_DPC_FUJI_Quality,                   PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_Fuji_ImageFormat,          _put_Fuji_ImageFormat },
	{ N_("Image Format"),           "imageformat",          0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_UINT16, _get_Panasonic_ImageFormat,    _put_Panasonic_ImageFormat },
	{ N_("Image Format Ext HD"),    "imageformatexthd",     PTP_DPC_CANON_EOS_ImageFormatExtHD,     PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_ImageFormat,     _put_Canon_EOS_ImageFormat },
	{ N_("Film Simulation"),        "filmsimulation",       PTP_DPC_FUJI_FilmSimulation,            PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_Fuji_FilmSimulation,       _put_Fuji_FilmSimulation },
	{ N_("Image Size"),             "imagesize",            PTP_DPC_ImageSize,                      0,                  PTP_DTC_STR,    _get_STR_ENUMList,              _put_STR },
	{ N_("Raw Image Size"),         "rawimagesize",         PTP_DPC_NIKON_RawImageSize,             PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR_ENUMList,              _put_STR },
	{ N_("Image Size"),             "imagesize",            PTP_DPC_NIKON_1_ImageSize,              PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon1_ImageSize,          _put_Nikon1_ImageSize },
	{ N_("Image Size"),             "imagesize",            PTP_DPC_SONY_ImageSize,                 PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_ImageSize,            _put_Sony_ImageSize },
	{ N_("Image Size"),             "imagesize",            PTP_DPC_CANON_ImageSize,                PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_Size,                _put_Canon_Size },
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_CANON_ISOSpeed,                 PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_ISO,                 _put_Canon_ISO },
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_ExposureIndex,                  PTP_VENDOR_FUJI,    PTP_DTC_INT32,  _get_INT,                       _put_INT },
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_ExposureIndex,                  0,                  PTP_DTC_UINT16, _get_INT,                       _put_INT },
	/* ExtendedISO is queryable in vendor mode but omitted from DeviceInfo on
	 * modern Pentax bodies; expose the generic name through the guarded direct
	 * handler so callers do not need a Pentax-only config key. */
	{ N_("ISO Speed"),              "iso",                  0,                                      PTP_VENDOR_PENTAX,  PTP_OC_GetDevicePropDesc, _get_Pentax_DirectISO, _put_Pentax_DirectISO },
	{ N_("Movie ISO Speed"),        "movieiso",             PTP_DPC_NIKON_MovieISO,                 PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_CANON_EOS_ISOSpeed,             PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_ISO,                 _put_Canon_ISO },
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_SONY_QX_ISO,                    PTP_VENDOR_SONY,    PTP_DTC_UINT32, _get_Sony_ISO,                  _put_Sony_QX_ISO },
	/* these 2 iso will overwrite and conflict with each other... the older Sony do not have d226, so it should pick the next entry ... */
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_SONY_ISO2,                      PTP_VENDOR_SONY,    PTP_DTC_UINT32, _get_Sony_ISO,                  _put_Sony_ISO2 },
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_SONY_ISO,                       PTP_VENDOR_SONY,    PTP_DTC_UINT32, _get_Sony_ISO,                  _put_Sony_ISO },
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_NIKON_1_ISO,                    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_1_ISO,               _put_Nikon_1_ISO },
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_OLYMPUS_ISO,                    PTP_VENDOR_GP_OLYMPUS_OMD, PTP_DTC_UINT16, _get_Olympus_ISO,        _put_Olympus_ISO },
	{ N_("ISO Speed"),              "iso",                  0,                                      PTP_VENDOR_PANASONIC,   PTP_DTC_UINT32, _get_Panasonic_ISO,         _put_Panasonic_ISO },
	{ N_("ISO Auto"),               "isoauto",              PTP_DPC_NIKON_ISO_Auto,                 PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_Nikon_OnOff_UINT8 },
	{ N_("Auto ISO"),               "autoiso",              PTP_DPC_NIKON_ISOAuto,                  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,         _put_Nikon_OnOff_UINT8 },
	{ N_("WhiteBalance"),           "whitebalance",         PTP_DPC_OLYMPUS_WhiteBalance,           PTP_VENDOR_GP_OLYMPUS_OMD,PTP_DTC_UINT16,_get_Olympus_WhiteBalance, _put_Olympus_WhiteBalance },
	{ N_("WhiteBalance"),           "whitebalance",         PTP_DPC_CANON_WhiteBalance,             PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_WhiteBalance,        _put_Canon_WhiteBalance },
	{ N_("WhiteBalance"),           "whitebalance",         PTP_DPC_CANON_EOS_WhiteBalance,         PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_EOS_WhiteBalance,    _put_Canon_EOS_WhiteBalance },
	{ N_("Color Temperature"),      "colortemperature",     PTP_DPC_CANON_EOS_ColorTemperature,     PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ N_("Color Temperature"),      "colortemperature",     PTP_DPC_FUJI_ColorTemperature,          PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_INT,                       _put_INT },
	{ N_("Color Temperature"),      "colortemperature",     PTP_DPC_SONY_ColorTemp,                 PTP_VENDOR_SONY,    PTP_DTC_UINT16, _get_INT,                       _put_INT },
	{ N_("Color Temperature"),      "colortemperature",     PTP_DPC_OLYMPUS_ColorTemperature,       PTP_VENDOR_GP_OLYMPUS_OMD,    PTP_DTC_UINT16, _get_INT,             _put_INT },
	/* Modern Pentax bodies can omit 0x5005 from DeviceInfo even though
	 * GetDevicePropDesc/GetDevicePropValue work in Pentax vendor mode.  Keep
	 * the public name used by consumers and route it through the IT2-faithful
	 * Pentax handler. */
	{ N_("WhiteBalance"),           "whitebalance",         0,                                      PTP_VENDOR_PENTAX,  PTP_OC_GetDevicePropDesc, _get_Pentax_DirectWB,          _put_Pentax_DirectWB },
	{ N_("WhiteBalance"),           "whitebalance",         PTP_DPC_WhiteBalance,                   0,                  PTP_DTC_UINT16, _get_WhiteBalance,              _put_WhiteBalance },
	{ N_("WhiteBalance"),           "whitebalance",         PTP_DPC_NIKON_1_WhiteBalance,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_1_WhiteBalance,      _put_Nikon_1_WhiteBalance },
	{ N_("WhiteBalance Adjust A"),  "whitebalanceadjusta",  PTP_DPC_CANON_EOS_WhiteBalanceAdjustA,  PTP_VENDOR_CANON,   PTP_DTC_INT32,  _get_Canon_EOS_WBAdjust,        _put_Canon_EOS_WBAdjust },
	{ N_("WhiteBalance Adjust B"),  "whitebalanceadjustb",  PTP_DPC_CANON_EOS_WhiteBalanceAdjustB,  PTP_VENDOR_CANON,   PTP_DTC_INT32,  _get_Canon_EOS_WBAdjust,        _put_Canon_EOS_WBAdjust },
	{ N_("WhiteBalance Adjust A"),  "whitebalanceadjusta",  PTP_DPC_OLYMPUS_WhiteBalanceAdjustA,    PTP_VENDOR_GP_OLYMPUS_OMD,   PTP_DTC_UINT16,  _get_Olympus_WhiteBalanceAdjust,  _put_Olympus_WhiteBalanceAdjust },
	{ N_("WhiteBalance Adjust B"),  "whitebalanceadjustb",  PTP_DPC_OLYMPUS_WhiteBalanceAdjustB,    PTP_VENDOR_GP_OLYMPUS_OMD,   PTP_DTC_UINT16,  _get_Olympus_WhiteBalanceAdjust,  _put_Olympus_WhiteBalanceAdjust },
	{ N_("WhiteBalance X A"),       "whitebalancexa",       PTP_DPC_CANON_EOS_WhiteBalanceXA,       PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("WhiteBalance X B"),       "whitebalancexb",       PTP_DPC_CANON_EOS_WhiteBalanceXB,       PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                       _put_None },
	{ N_("Photo Effect"),           "photoeffect",          PTP_DPC_CANON_PhotoEffect,              PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_PhotoEffect,         _put_Canon_PhotoEffect },
	{ N_("Color Model"),            "colormodel",           PTP_DPC_NIKON_ColorModel,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_ColorModel,          _put_Nikon_ColorModel },
	{ N_("Color Space"),            "colorspace",           PTP_DPC_NIKON_ColorSpace,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_ColorSpace,          _put_Nikon_ColorSpace },
	{ N_("Color Space"),            "colorspace",           PTP_DPC_CANON_EOS_ColorSpace,           PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_ColorSpace,      _put_Canon_EOS_ColorSpace },
	{ N_("Color Space"),            "colorspace",           PTP_DPC_FUJI_ColorSpace,                PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_Canon_EOS_ColorSpace,      _put_Canon_EOS_ColorSpace }, /* uses 1 for sRGB, and 2 for AdobeRGB too, same as EOS */
	{ N_("Grain Effect"),           "graineffect",          PTP_DPC_FUJI_GrainEffect,               PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_Fuji_GrainEffect,          _put_Fuji_GrainEffect },
	{ N_("Video Format"),           "videoformat",          PTP_DPC_VideoFormat,                    0,                  PTP_DTC_UINT32, _get_VideoFormat,               _put_VideoFormat },
	{ N_("Video Resolution"),       "videoresolution",      PTP_DPC_VideoResolution,                0,                  PTP_DTC_STR   , _get_STR_ENUMList,              _put_STR },
	{ N_("Video Quality"),          "videoquality",         PTP_DPC_VideoQuality,                   0,                  PTP_DTC_UINT16, _get_INT,                       _put_INT },
	{ N_("Video Framerate"),        "videoframerate",       PTP_DPC_VideoFrameRate,                 0,                  PTP_DTC_UINT32, _get_Video_Framerate,           _put_Video_Framerate },
	{ N_("Video Contrast"),         "videocontrast",        PTP_DPC_VideoContrast,                  0,                  PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ N_("Video Brightness"),       "videobrightness",      PTP_DPC_VideoBrightness,                0,                  PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ N_("Audio Format"),           "audioformat",          PTP_DPC_AudioFormat,                    0,                  PTP_DTC_UINT32, _get_Audio_Format,              _put_Audio_Format },
	{ N_("Audio Bitrate"),          "audiobitrate",         PTP_DPC_AudioBitrate,                   0,                  PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ N_("Audio Sampling Rate"),    "audiosamplingrate",    PTP_DPC_AudioSamplingRate,              0,                  PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ N_("Audio Bit per Sample"),   "audiobitpersample",    PTP_DPC_AudioBitPerSample,              0,                  PTP_DTC_UINT16, _get_INT,                       _put_INT },
	{ N_("Audio Volume"),           "audiovolume",          PTP_DPC_AudioVolume,                    0,                  PTP_DTC_UINT32, _get_INT,                       _put_INT },
	{ 0,0,0,0,0,0,0 },
};

static struct submenu capture_settings_menu[] = {
	{ N_("Long Exp Noise Reduction"),       "longexpnr",                PTP_DPC_NIKON_LongExposureNoiseReduction, PTP_VENDOR_NIKON, PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Long Exp Noise Reduction"),       "longexpnr",                PTP_DPC_NIKON_1_LongExposureNoiseReduction, PTP_VENDOR_NIKON,PTP_DTC_UINT8, _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Auto Focus Mode 2"),              "autofocusmode2",           PTP_DPC_NIKON_A4AFActivation,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Zoom"),                           "zoom",                     PTP_DPC_CANON_Zoom,                     PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_ZoomRange,               _put_Canon_ZoomRange },
	{ N_("Zoom"),                           "zoom",                     PTP_DPC_CANON_EOS_PowerZoomPosition,    PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_Canon_EOS_ZoomRange,           _put_Canon_EOS_ZoomRange },
	{ N_("Zoom"),                           "zoom",                     PTP_DPC_SONY_Zoom,                      PTP_VENDOR_SONY,    PTP_DTC_UINT32, _get_Sony_Zoom,                     _put_Sony_Zoom },
	{ N_("Zoom Speed"),                     "zoomspeed",                PTP_DPC_CANON_EOS_PowerZoomSpeed,       PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_INT,                           _put_INT },
	{ N_("Assist Light"),                   "assistlight",              PTP_DPC_CANON_AssistLight,              PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_AssistLight,             _put_Canon_AssistLight },
	{ N_("Rotation Flag"),                  "autorotation",             PTP_DPC_CANON_RotationScene,            PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_AutoRotation,            _put_Canon_AutoRotation },
	{ N_("Self Timer"),                     "selftimer",                PTP_DPC_CANON_SelfTime,                 PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_SelfTimer,               _put_Canon_SelfTimer },
	{ N_("Assist Light"),                   "assistlight",              PTP_DPC_NIKON_AFAssist,                 PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Exposure Compensation"),          "exposurecompensation",     PTP_DPC_OLYMPUS_ExposureCompensation,   PTP_VENDOR_GP_OLYMPUS_OMD, PTP_DTC_UINT16, _get_Olympus_ExpCompensation,_put_Olympus_ExpCompensation },
	{ N_("Exposure Compensation"),          "exposurecompensation",     PTP_DPC_SONY_ExposureCompensation,      PTP_VENDOR_SONY,    PTP_DTC_INT16,  _get_ExpCompensation,               _put_Sony_ExpCompensation2 },
	{ N_("Exposure Compensation"),          "exposurecompensation",     PTP_DPC_SONY_QX_ExposureCompensation,   PTP_VENDOR_SONY,    PTP_DTC_INT16,  _get_ExpCompensation,               _put_ExpCompensation },
	{ N_("Exposure Compensation"),          "exposurecompensation",     PTP_DPC_ExposureBiasCompensation,       PTP_VENDOR_SONY,    PTP_DTC_INT16,  _get_ExpCompensation,               _put_Sony_ExpCompensation },
	{ N_("Exposure Compensation"),          "exposurecompensation",     PTP_DPC_ExposureBiasCompensation,       0,                  PTP_DTC_INT16,  _get_ExpCompensation,               _put_ExpCompensation },
	{ N_("Movie Exposure Compensation"),    "movieexposurecompensation",PTP_DPC_NIKON_MovieExposureBiasCompensation,PTP_VENDOR_NIKON,PTP_DTC_INT16, _get_ExpCompensation,               _put_ExpCompensation },
	{ N_("Exposure Compensation"),          "exposurecompensation",     PTP_DPC_CANON_ExpCompensation,          PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_ExpCompensation,         _put_Canon_ExpCompensation },
	{ N_("Exposure Compensation"),          "exposurecompensation",     PTP_DPC_CANON_EOS_ExpCompensation,      PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_ExpCompensation2,        _put_Canon_ExpCompensation2 },
	{ N_("Exposure Compensation"),          "exposurecompensation",     0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_Exposure,            _put_Panasonic_Exposure },
	{ N_("White Balance"),                  "whitebalance",             0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_Whitebalance,        _put_Panasonic_Whitebalance },
	{ N_("Color temperature"),              "colortemperature",         0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_ColorTemp,           _put_Panasonic_ColorTemp },
	{ N_("Adjust A/B"),                     "whitebalanceadjustab",     0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_AdjustAB,            _put_Panasonic_AdjustAB },
	{ N_("Adjust G/M"),                     "whitebalanceadjustgm",     0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_AdjustGM,            _put_Panasonic_AdjustGM },
	{ N_("AF Mode"),                        "afmode",                   0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_AFMode,              _put_Panasonic_AFMode },
	{ N_("MF Adjust"),                      "mfadjust",                 0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_MFAdjust,            _put_Panasonic_MFAdjust },
	{ N_("Exp mode"),                       "expmode",                  0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_ExpMode,             _put_Panasonic_ExpMode },
	{ N_("Start/Stop recording"),           "recording",                0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_Recording,           _put_Panasonic_Recording },
	/* these cameras also have PTP_DPC_ExposureBiasCompensation, avoid overlap */
	{ N_("Exposure Compensation"),          "exposurecompensation2",    PTP_DPC_NIKON_ExposureCompensation,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Flash Compensation"),             "flashcompensation",        PTP_DPC_CANON_FlashCompensation,        PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_ExpCompensation,         _put_Canon_ExpCompensation },
	{ N_("AEB Exposure Compensation"),      "aebexpcompensation",       PTP_DPC_CANON_AEBExposureCompensation,  PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_ExpCompensation,         _put_Canon_ExpCompensation },
	{ N_("Flash Mode"),                     "flashmode",                PTP_DPC_CANON_FlashMode,                PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_FlashMode,               _put_Canon_FlashMode },
	{ N_("Flash Mode"),                     "flashmode",                PTP_DPC_FlashMode,                      0,                  PTP_DTC_UINT16, _get_FlashMode,                     _put_FlashMode },
	{ N_("Nikon Flash Mode"),               "nikonflashmode",           PTP_DPC_NIKON_FlashMode,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_InternalFlashMode,       _put_Nikon_InternalFlashMode },
	{ N_("Flash Commander Mode"),           "flashcommandermode",       PTP_DPC_NIKON_FlashCommanderMode,       PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashCommanderMode,      _put_Nikon_FlashCommanderMode },
	{ N_("Flash Commander Power"),          "flashcommanderpower",      PTP_DPC_NIKON_FlashModeCommanderPower,  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashCommanderPower,     _put_Nikon_FlashCommanderPower },
	{ N_("Flash Command Channel"),          "flashcommandchannel",      PTP_DPC_NIKON_FlashCommandChannel,      PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashCommandChannel,     _put_Nikon_FlashCommandChannel },
	{ N_("Flash Command Self Mode"),        "flashcommandselfmode",     PTP_DPC_NIKON_FlashCommandSelfMode,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashCommandSelfMode,    _put_Nikon_FlashCommandSelfMode },
	{ N_("Flash Command Self Compensation"), "flashcommandselfcompensation", PTP_DPC_NIKON_FlashCommandSelfCompensation, PTP_VENDOR_NIKON, PTP_DTC_UINT8, _get_Nikon_FlashCommandXCompensation, _put_Nikon_FlashCommandXCompensation },
	{ N_("Flash Command Self Value"),       "flashcommandselfvalue",    PTP_DPC_NIKON_FlashCommandSelfValue,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashCommandXValue,      _put_Nikon_FlashCommandXValue },
	{ N_("Flash Command A Mode"),           "flashcommandamode",        PTP_DPC_NIKON_FlashCommandAMode,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashCommandXMode,       _put_Nikon_FlashCommandXMode },
	{ N_("Flash Command A Compensation"),   "flashcommandacompensation", PTP_DPC_NIKON_FlashCommandACompensation, PTP_VENDOR_NIKON, PTP_DTC_UINT8,  _get_Nikon_FlashCommandXCompensation, _put_Nikon_FlashCommandXCompensation },
	{ N_("Flash Command A Value"),          "flashcommandavalue",       PTP_DPC_NIKON_FlashCommandAValue,       PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashCommandXValue,      _put_Nikon_FlashCommandXValue },
	{ N_("Flash Command B Mode"),           "flashcommandbmode",        PTP_DPC_NIKON_FlashCommandBMode,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashCommandXMode,       _put_Nikon_FlashCommandXMode },
	{ N_("Flash Command B Compensation"),   "flashcommandbcompensation", PTP_DPC_NIKON_FlashCommandBCompensation, PTP_VENDOR_NIKON, PTP_DTC_UINT8,  _get_Nikon_FlashCommandXCompensation, _put_Nikon_FlashCommandXCompensation },
	{ N_("Flash Command B Value"),          "flashcommandbvalue",       PTP_DPC_NIKON_FlashCommandBValue,       PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashCommandXValue,      _put_Nikon_FlashCommandXValue },
	{ N_("AF Area Illumination"),           "af-area-illumination",     PTP_DPC_NIKON_AFAreaIllumination,       PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_AFAreaIllum,             _put_Nikon_AFAreaIllum },
	{ N_("AF Beep Mode"),                   "afbeep",                   PTP_DPC_NIKON_BeepOff,                  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OffOn_UINT8,             _put_Nikon_OffOn_UINT8 },
	{ N_("F-Number"),                       "f-number",                 PTP_DPC_FNumber,                        PTP_VENDOR_SONY,    PTP_DTC_UINT16, _get_Sony_FNumber,                  _put_Sony_FNumber },
	{ N_("F-Number"),                       "f-number",                 PTP_DPC_SONY_QX_Aperture,               PTP_VENDOR_SONY,    PTP_DTC_UINT16, _get_FNumber,                       _put_FNumber },
	{ N_("F-Number"),                       "f-number",                 PTP_DPC_FNumber,                        0,                  PTP_DTC_UINT16, _get_FNumber,                       _put_FNumber },
	{ N_("F-Number"),                       "f-number",                 0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_FNumber,             _put_Panasonic_FNumber },
	{ N_("Live View Size"),                 "liveviewsize",             0,                                      PTP_VENDOR_PANASONIC,PTP_DTC_INT32, _get_Panasonic_LiveViewSize,        _put_Panasonic_LiveViewSize },
	{ N_("Movie F-Number"),                 "movief-number",            PTP_DPC_NIKON_MovieFNumber,             PTP_VENDOR_NIKON,   PTP_DTC_UINT16, _get_FNumber,                       _put_FNumber },
	{ N_("Flexible Program"),               "flexibleprogram",          PTP_DPC_NIKON_FlexibleProgram,          PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Range_INT8,                    _put_Range_INT8 },
	{ N_("Image Quality"),                  "imagequality",             PTP_DPC_SONY_CompressionSetting,        PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_300_CompressionSetting,   _put_Sony_300_CompressionSetting },
	{ N_("Image Quality"),                  "imagequality",             PTP_DPC_CompressionSetting,             PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_CompressionSetting,            _put_Sony_CompressionSetting },
	{ N_("Image Quality"),                  "imagequality",             PTP_DPC_CompressionSetting,             0,                  PTP_DTC_UINT8,  _get_CompressionSetting,            _put_CompressionSetting },
	{ N_("JPEG Quality"),                   "jpegquality",              PTP_DPC_SONY_JpegQuality,               PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_300_JpegCompressionSetting, _put_Sony_300_JpegCompressionSetting },
	{ N_("PC Save Image Size"),             "pcsaveimgsize",            PTP_DPC_SONY_PcSaveImageSize,           PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_PcSaveImageSize,          _put_Sony_PcSaveImageSize },
	{ N_("RAW+J PC Save Image"),            "pcsaveimgformat",          PTP_DPC_SONY_PcSaveImageFormat,         PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_PcSaveImageFormat,        _put_Sony_PcSaveImageFormat },
	{ N_("Focus Distance"),                 "focusdistance",            PTP_DPC_FocusDistance,                  0,                  PTP_DTC_UINT16, _get_FocusDistance,                 _put_FocusDistance },
	{ N_("Focal Length"),                   "focallength",              PTP_DPC_FocalLength,                    0,                  PTP_DTC_UINT32, _get_FocalLength,                   _put_FocalLength },
	{ N_("Focal Position"),                 "focalposition",            PTP_DPC_SONY_FocalPosition,             PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_FocalPosition,            _put_None },
	{ N_("Focus Mode"),                     "focusmode",                PTP_DPC_FocusMode,                      PTP_VENDOR_SONY,    PTP_DTC_UINT16, _get_FocusMode,                     _put_Sony_FocusMode },
	{ N_("Focus Mode"),                     "focusmode",                PTP_DPC_FocusMode,                      0,                  PTP_DTC_UINT16, _get_FocusMode,                     _put_FocusMode },
	{ N_("Focus Mode"),                     "focusmode",                PTP_DPC_OLYMPUS_FocusMode,              PTP_VENDOR_GP_OLYMPUS_OMD,  PTP_DTC_UINT16, _get_FocusMode,             _put_FocusMode },
	/* Nikon DSLR have both PTP focus mode and Nikon specific focus mode */
	{ N_("Focus Mode 2"),                   "focusmode2",               PTP_DPC_NIKON_AutofocusMode,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_AFMode,                  _put_Nikon_AFMode },
	{ N_("Focus Mode"),                     "focusmode",                PTP_DPC_CANON_EOS_FocusMode,            PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_Canon_EOS_FocusMode,           _put_Canon_EOS_FocusMode },
	{ N_("Continuous AF"),                  "continuousaf",             PTP_DPC_CANON_EOS_ContinousAFMode,      PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_Canon_EOS_ContinousAF,         _put_Canon_EOS_ContinousAF },
	{ N_("Effect Mode"),                    "effectmode",               PTP_DPC_EffectMode,                     0,                  PTP_DTC_UINT16, _get_EffectMode,                    _put_EffectMode },
	{ N_("Effect Mode"),                    "effectmode",               PTP_DPC_NIKON_EffectMode,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_NIKON_EffectMode,              _put_NIKON_EffectMode },
	{ N_("Exposure Program"),               "expprogram",               PTP_DPC_ExposureProgramMode,            0,                  PTP_DTC_UINT16, _get_ExposureProgram,               _put_ExposureProgram },
	{ N_("Exposure Program"),               "expprogram",               PTP_DPC_ExposureProgramMode,            PTP_VENDOR_SONY,    PTP_DTC_UINT32, _get_Sony_ExposureProgram_Mode3,    _put_Sony_ExposureProgram_Mode3 },
	{ N_("Exposure Program"),               "expprogram2",              PTP_DPC_NIKON_1_Mode,                   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_NIKON_1_ExposureProgram,       _put_NIKON_1_ExposureProgram },
	{ N_("User Mode"),                      "usermode",                 PTP_DPC_NIKON_UserMode,                 PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_NIKON_UserMode,                _put_NIKON_UserMode },
	{ N_("Scene Mode"),                     "scenemode",                PTP_DPC_NIKON_SceneMode,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_NIKON_SceneMode,               _put_NIKON_SceneMode },
	{ N_("Aspect Ratio"),                   "aspectratio",              PTP_DPC_SONY_AspectRatio,               PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_AspectRatio,              _put_Sony_AspectRatio },
	{ N_("Aspect Ratio"),                   "aspectratio",              PTP_DPC_OLYMPUS_AspectRatio,            PTP_VENDOR_GP_OLYMPUS_OMD, PTP_DTC_UINT32,  _get_Olympus_AspectRatio,   _put_Olympus_AspectRatio },
	{ N_("Aspect Ratio"),                   "aspectratio",              PTP_DPC_CANON_EOS_MultiAspect,          PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_Canon_EOS_AspectRatio,         _put_Canon_EOS_AspectRatio },
	{ N_("AF Method"),                      "afmethod",                 PTP_DPC_CANON_EOS_LvAfSystem,           PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_Canon_EOS_AFMethod,            _put_Canon_EOS_AFMethod },
	{ N_("Storage Device"),                 "storageid",                PTP_DPC_CANON_EOS_CurrentStorage,       PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_Canon_EOS_StorageID  ,         _put_Canon_EOS_StorageID },
	{ N_("High ISO Noise Reduction"),       "highisonr",                PTP_DPC_CANON_EOS_HighISONoiseReduction,PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_HighIsoNr,           _put_Canon_EOS_HighIsoNr },
	{ N_("HDR Mode"),                       "hdrmode",                  PTP_DPC_NIKON_HDRMode,                  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("HDR High Dynamic"),               "hdrhighdynamic",           PTP_DPC_NIKON_HDRHighDynamic,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_HDRHighDynamic,          _put_Nikon_HDRHighDynamic },
	{ N_("HDR Smoothing"),                  "hdrsmoothing",             PTP_DPC_NIKON_HDRSmoothing,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_HDRSmoothing,            _put_Nikon_HDRSmoothing },
	{ N_("Still Capture Mode"),             "capturemode",              PTP_DPC_StillCaptureMode,               0,                  PTP_DTC_UINT16, _get_CaptureMode,                   _put_CaptureMode },
	{ N_("Still Capture Mode"),             "capturemode",              PTP_DPC_StillCaptureMode,               PTP_VENDOR_SONY,    PTP_DTC_UINT32, _get_Sony3_CaptureMode,             _put_Sony3_CaptureMode },
	{ N_("Still Capture Mode"),             "capturemode",              PTP_DPC_FUJI_ReleaseMode,               PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_Fuji_ReleaseMode,              _put_Fuji_ReleaseMode },
	{ N_("Canon Shooting Mode"),            "shootingmode",             PTP_DPC_CANON_ShootingMode,             PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_ShootMode,               _put_Canon_ShootMode },
	{ N_("Canon Auto Exposure Mode"),       "autoexposuremode",         PTP_DPC_CANON_EOS_AutoExposureMode,     PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_AutoExposureMode,    _put_Canon_EOS_AutoExposureMode },
	{ N_("Canon Auto Exposure Mode Dial"),  "autoexposuremodedial",     PTP_DPC_CANON_EOS_AEModeDial,           PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_AutoExposureMode,    _put_Canon_EOS_AutoExposureMode },
	{ N_("Drive Mode"),                     "drivemode",                PTP_DPC_CANON_EOS_DriveMode,            PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_DriveMode,           _put_Canon_EOS_DriveMode },
	{ N_("Picture Style"),                  "picturestyle",             PTP_DPC_CANON_EOS_PictureStyle,         PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_EOS_PictureStyle,        _put_Canon_EOS_PictureStyle },
	{ N_("Focus Metering Mode"),            "focusmetermode",           PTP_DPC_FocusMeteringMode,              0,                  PTP_DTC_UINT16, _get_FocusMetering,                 _put_FocusMetering },
	{ N_("Focus Metering Mode"),            "exposuremetermode",        PTP_DPC_OLYMPUS_ExposureMeteringMode,   PTP_VENDOR_GP_OLYMPUS_OMD, PTP_DTC_UINT16, _get_ExposureMetering,       _put_ExposureMetering },
	{ N_("Exposure Metering Mode"),         "exposuremetermode",        PTP_DPC_ExposureMeteringMode,           0,                  PTP_DTC_UINT16, _get_ExposureMetering,              _put_ExposureMetering },
	{ N_("Aperture"),                       "aperture",                 PTP_DPC_OLYMPUS_Aperture,               PTP_VENDOR_GP_OLYMPUS_OMD,   PTP_DTC_UINT16, _get_Olympus_Aperture,     _put_Olympus_Aperture },
	{ N_("Aperture"),                       "aperture",                 PTP_DPC_CANON_Aperture,                 PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_Aperture,                _put_Canon_Aperture },
	{ N_("Aperture"),                       "aperture",                 PTP_DPC_FUJI_Aperture,                  PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_Fuji_Aperture,                 _put_Fuji_Aperture },
	{ N_("AV Open"),                        "avopen",                   PTP_DPC_CANON_AvOpen,                   PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_Aperture,                _put_Canon_Aperture },
	{ N_("AV Max"),                         "avmax",                    PTP_DPC_CANON_AvMax,                    PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_Aperture,                _put_Canon_Aperture },
	{ N_("Aperture"),                       "aperture",                 PTP_DPC_CANON_EOS_Aperture,             PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_Aperture,                _put_Canon_Aperture },
	{ N_("Aperture"),                       "aperture",                 PTP_DPC_NIKON_1_FNumber,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_1_Aperture,              _put_Nikon_1_Aperture },
	{ N_("Shutterspeed"),                   "shutterspeed2",            PTP_DPC_NIKON_1_ShutterSpeed,           PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Nikon_1_ShutterSpeedI,         _put_Nikon_1_ShutterSpeedI },
	{ N_("Shutterspeed"),                   "shutterspeed2",            PTP_DPC_NIKON_1_ShutterSpeed,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_1_ShutterSpeedU,         _put_Nikon_1_ShutterSpeedU },
	{ N_("Aperture 2"),                     "aperture2",                PTP_DPC_NIKON_1_FNumber2,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_1_Aperture,              _put_Nikon_1_Aperture },
	/* Pentax generic `aperture` compatibility alias (issue #53). Reuses the
	 * same safe handlers as `pentaxdirectaperture`, which gate on
	 * supported_model && vendor_mode_enabled and target PTP_DPC_FNumber.
	 * The existing `f-number` / `pentaxdirectaperture` names are preserved. */
	{ N_("Aperture"),                       "aperture",                 0,                                      PTP_VENDOR_PENTAX,  PTP_OC_GetDevicePropDesc, _get_Pentax_DirectAperture, _put_Pentax_DirectAperture },
	/* Modern Pentax bodies likewise omit 0x5010 from the generic menu path.
	 * Benro Connect requests the standard name `exposurecompensation` (code
	 * 267), while the Pentax-specific entry is `pentaxdirectev`. Route the
	 * standard name through the same descriptor-driven handler so K-1 II gets
	 * its camera-advertised enumeration, without fabricating a range or
	 * changing any non-Pentax vendor row. */
	{ N_("Exposure Compensation"),          "exposurecompensation",       0,                                      PTP_VENDOR_PENTAX,  PTP_OC_GetDevicePropDesc, _get_Pentax_DirectEV, _put_Pentax_DirectEV },
	{ N_("Focusing Point"),                 "focusingpoint",            PTP_DPC_CANON_FocusingPoint,            PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_FocusingPoint,           _put_Canon_FocusingPoint },
	{ N_("Sharpness"),                      "sharpness",                PTP_DPC_Sharpness,                      0,                  PTP_DTC_UINT8,  _get_Sharpness,                     _put_Sharpness },
	{ N_("Capture Delay"),                  "capturedelay",             PTP_DPC_CaptureDelay,                   0,                  PTP_DTC_UINT32, _get_Milliseconds,                  _put_Milliseconds },
	{ N_("Shutter Speed"),                  "shutterspeed",             PTP_DPC_ExposureTime,                   PTP_VENDOR_FUJI,    PTP_DTC_UINT32,	_get_Fuji_New_ShutterSpeed,         _put_Fuji_New_ShutterSpeed },
	{ N_("Shutter Speed"),                  "shutterspeed",             PTP_DPC_ExposureTime,                   0,                  PTP_DTC_UINT32, _get_ExpTime,                       _put_ExpTime },
	{ N_("Shutter Speed"),                  "shutterspeed",             PTP_DPC_CANON_ShutterSpeed,             PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_ShutterSpeed,            _put_Canon_ShutterSpeed },
	{ N_("Shutter Speed"),                  "shutterspeed",             0,                                      PTP_VENDOR_PANASONIC, PTP_DTC_INT32,_get_Panasonic_Shutter,             _put_Panasonic_Shutter },
	/* these cameras also have PTP_DPC_ExposureTime, avoid overlap */
	{ N_("Shutter Speed 2"),                "shutterspeed2",            PTP_DPC_NIKON_ExposureTime,             PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_ShutterSpeed,            _put_Nikon_ShutterSpeed },
	{ N_("Movie Shutter Speed 2"),          "movieshutterspeed",        PTP_DPC_NIKON_MovieShutterSpeed,        PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_ShutterSpeed,            _put_Nikon_ShutterSpeed },
	/* olympus uses also a 16 bit/16bit separation */
	{ N_("Shutter Speed"),                  "shutterspeed",             PTP_DPC_OLYMPUS_Shutterspeed,           PTP_VENDOR_GP_OLYMPUS_OMD,   PTP_DTC_UINT32, _get_Olympus_ShutterSpeed, _put_Olympus_ShutterSpeed },
	{ N_("Shutter Speed"),                  "shutterspeed",             PTP_DPC_CANON_EOS_ShutterSpeed,         PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_ShutterSpeed,            _put_Canon_ShutterSpeed },
	{ N_("Shutter Speed"),                  "shutterspeed",             PTP_DPC_FUJI_ShutterSpeed,              PTP_VENDOR_FUJI,    PTP_DTC_INT16,  _get_Fuji_ShutterSpeed,             _put_Fuji_ShutterSpeed },
	{ N_("Shutter Speed"),                  "shutterspeed",             PTP_DPC_SONY_ShutterSpeed,              PTP_VENDOR_SONY,    PTP_DTC_UINT32, _get_Sony_ShutterSpeed,             _put_Sony_ShutterSpeed },
	/* Modern Pentax bodies omit the vendor shutter property from DeviceInfo.
	 * Keep the generic name reachable through the same model/vendor-mode gates,
	 * descriptor lookup and conditions verification as pentaxdirectshutter. */
	{ N_("Shutter Speed"),                  "shutterspeed",             0,                                      PTP_VENDOR_PENTAX,  PTP_OC_GetDevicePropDesc, _get_Pentax_DirectShutter, _put_Pentax_DirectShutter },
	{ N_("Shutter Speed"),                  "shutterspeed",             PTP_DPC_GP_SIGMA_FP_ShutterSpeed,       PTP_VENDOR_GP_SIGMAFP,PTP_DTC_UINT64, _get_SigmaFP_ShutterSpeed,        _put_SigmaFP_ShutterSpeed },
	{ N_("Aperture"),                       "aperture",                 PTP_DPC_GP_SIGMA_FP_Aperture,           PTP_VENDOR_GP_SIGMAFP,PTP_DTC_UINT64, _get_SigmaFP_Aperture,            _put_SigmaFP_Aperture },
	{ N_("Metering Mode"),                  "meteringmode",             PTP_DPC_CANON_MeteringMode,             PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_MeteringMode,            _put_Canon_MeteringMode },
	{ N_("Metering Mode"),                  "meteringmode",             PTP_DPC_CANON_EOS_MeteringMode,         PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_MeteringMode,            _put_Canon_MeteringMode },
	{ N_("AF Distance"),                    "afdistance",               PTP_DPC_CANON_AFDistance,               PTP_VENDOR_CANON,   PTP_DTC_UINT8,  _get_Canon_AFDistance,              _put_Canon_AFDistance },
	{ N_("Focus Area Wrap"),                "focusareawrap",            PTP_DPC_NIKON_FocusAreaWrap,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Exposure Delay Mode"),            "exposuredelaymode",        PTP_DPC_NIKON_ExposureDelayMode,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Exposure Lock"),                  "exposurelock",             PTP_DPC_NIKON_AELockMode,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("AE-L/AF-L Mode"),                 "aelaflmode",               PTP_DPC_NIKON_AELAFLMode,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_AELAFLMode,              _put_Nikon_AELAFLMode },
	{ N_("Live View AF Mode"),              "liveviewafmode",           PTP_DPC_NIKON_LiveViewAFArea,           PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Nikon_LiveViewAFI,             _put_Nikon_LiveViewAFI },
	{ N_("Live View AF Mode"),              "liveviewafmode",           PTP_DPC_NIKON_LiveViewAFArea,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_LiveViewAFU,             _put_Nikon_LiveViewAFU },
	{ N_("Live View AF Focus"),             "liveviewaffocus",          PTP_DPC_NIKON_LiveViewAFFocus,          PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_LiveViewAFFocus,         _put_Nikon_LiveViewAFFocus },
	{ N_("Live View Exposure Preview"),     "liveviewexposurepreview",  PTP_DPC_NIKON_LiveViewExposurePreview,  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OffOn_UINT8,             _put_Nikon_OffOn_UINT8 },
	{ N_("Live View Image Zoom Ratio"),     "liveviewimagezoomratio",   PTP_DPC_NIKON_LiveViewImageZoomRatio,   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_LiveViewImageZoomRatio,  _put_Nikon_LiveViewImageZoomRatio },
	{ N_("Live View White Balance"),        "liveviewwhitebalance",     PTP_DPC_NIKON_LiveViewWhiteBalance,     PTP_VENDOR_NIKON,   PTP_DTC_UINT16, _get_WhiteBalance,                  _put_WhiteBalance },
	{ N_("Live View Size"),                 "liveviewsize",             PTP_DPC_FUJI_LiveViewImageSize,         PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_Fuji_LiveViewSize,             _put_Fuji_LiveViewSize },
	{ N_("Live View Size"),                 "liveviewsize",             PTP_DPC_SONY_QX_LiveviewResolution,     PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_QX_LiveViewSize,          _put_Sony_QX_LiveViewSize },
	{ N_("Live View Size"),                 "liveviewsize",             PTP_DPC_CANON_EOS_EVFOutputDevice,      PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_Canon_LiveViewSize,            _put_Canon_LiveViewSize },
	{ N_("Live View Setting Effect"),       "liveviewsettingeffect",    PTP_DPC_SONY_LiveViewSettingEffect,     PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_LiveViewSettingEffect,    _put_Sony_LiveViewSettingEffect },
	{ N_("File Number Sequencing"),         "filenrsequencing",         PTP_DPC_NIKON_FileNumberSequence,       PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Flash Sign"),                     "flashsign",                PTP_DPC_NIKON_FlashSign,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Modelling Flash"),                "modelflash",               PTP_DPC_NIKON_E4ModelingFlash,          PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OffOn_UINT8,             _put_Nikon_OffOn_UINT8 },
	{ N_("Viewfinder Grid"),                "viewfindergrid",           PTP_DPC_NIKON_GridDisplay,              PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Image Review"),                   "imagereview",              PTP_DPC_NIKON_ImageReview,              PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Image Rotation Flag"),            "imagerotationflag",        PTP_DPC_NIKON_ImageRotation,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Release without CF card"),        "nocfcardrelease",          PTP_DPC_NIKON_NoCFCard,                 PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Flash Mode Manual Power"),        "flashmodemanualpower",     PTP_DPC_NIKON_FlashModeManualPower,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashModeManualPower,    _put_Nikon_FlashModeManualPower },
	{ N_("Auto Focus Area"),                "autofocusarea",            PTP_DPC_NIKON_AutofocusArea,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_AutofocusArea,           _put_Nikon_AutofocusArea },
	{ N_("Focus Area"),                     "focusarea",                PTP_DPC_SONY_FocusArea,                 PTP_VENDOR_SONY,    PTP_DTC_UINT16, _get_Sony_FocusArea,                _put_Sony_FocusArea },
	{ N_("Flash Exposure Compensation"),    "flashexposurecompensation", PTP_DPC_NIKON_FlashExposureCompensation, PTP_VENDOR_NIKON, PTP_DTC_INT8,   _get_Nikon_FlashExposureCompensation, _put_Nikon_FlashExposureCompensation },
	{ N_("Bracketing"),                     "bracketing",               PTP_DPC_NIKON_Bracketing,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Bracketing"),                     "bracketmode",              PTP_DPC_NIKON_E6ManualModeBracketing,   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_ManualBracketMode,       _put_Nikon_ManualBracketMode },
	{ N_("Bracket Mode"),                   "bracketmode",              PTP_DPC_CANON_EOS_BracketMode,          PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_BracketMode,             _put_Canon_BracketMode },
	{ N_("EV Step"),                        "evstep",                   PTP_DPC_NIKON_EVStep,                   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_EVStep,                  _put_Nikon_EVStep },
	{ N_("Bracket Set"),                    "bracketset",               PTP_DPC_NIKON_BracketSet,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_BracketSet,              _put_Nikon_BracketSet },
	{ N_("Bracket Order"),                  "bracketorder",             PTP_DPC_NIKON_BracketOrder,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_BracketOrder,            _put_Nikon_BracketOrder },
	{ N_("AE Bracketing Step"),             "aebracketingstep",         PTP_DPC_NIKON_AutoExposureBracketStep,  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_AEBracketStep,           _put_Nikon_AEBracketStep },
	{ N_("WB Bracketing Step"),             "wbbracketingstep",         PTP_DPC_NIKON_WhiteBalanceBracketStep,  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_WBBracketStep,           _put_Nikon_WBBracketStep },
	{ N_("AE Bracketing Pattern"),          "aebracketingpattern",      PTP_DPC_NIKON_AutoExposureBracketProgram,PTP_VENDOR_NIKON,  PTP_DTC_UINT8,  _get_Nikon_BracketPattern,          _put_Nikon_BracketPattern },
	{ N_("WB Bracketing Pattern"),          "wbbracketingpattern",      PTP_DPC_NIKON_WhiteBalanceBracketProgram,PTP_VENDOR_NIKON,  PTP_DTC_UINT8,  _get_Nikon_BracketPattern,          _put_Nikon_BracketPattern },
	{ N_("AE Bracketing Count"),            "aebracketingcount",        PTP_DPC_NIKON_AutoExposureBracketCount, PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_INT,                           _put_None },
	{ N_("ADL Bracketing Pattern"),         "adlbracketingpattern",     PTP_DPC_NIKON_ADLBracketingPattern,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_ADLBracketPattern,       _put_Nikon_ADLBracketPattern },
	{ N_("ADL Bracketing Step"),            "adlbracketingstep",        PTP_DPC_NIKON_ADLBracketingStep,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_ADLBracketStep,          _put_Nikon_ADLBracketStep },
	{ N_("WB Preset Comment 1"),            "wbpresetcomment1",         PTP_DPC_NIKON_WhiteBalancePresetName1,  PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                           _put_STR },
	{ N_("WB Preset Comment 2"),            "wbpresetcomment2",         PTP_DPC_NIKON_WhiteBalancePresetName2,  PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                           _put_STR },
	{ N_("WB Preset Comment 3"),            "wbpresetcomment3",         PTP_DPC_NIKON_WhiteBalancePresetName3,  PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                           _put_STR },
	{ N_("WB Preset Comment 4"),            "wbpresetcomment4",         PTP_DPC_NIKON_WhiteBalancePresetName4,  PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                           _put_STR },
	{ N_("WB Preset Comment 5"),            "wbpresetcomment5",         PTP_DPC_NIKON_WhiteBalancePresetName5,  PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                           _put_STR },
	{ N_("WB Preset Comment 6"),            "wbpresetcomment6",         PTP_DPC_NIKON_WhiteBalancePresetName6,  PTP_VENDOR_NIKON,   PTP_DTC_STR,    _get_STR,                           _put_STR },
	{ N_("Burst Number"),                   "burstnumber",              PTP_DPC_BurstNumber,                    0,                  PTP_DTC_UINT16, _get_INT,                           _put_INT },
	{ N_("Burst Interval"),                 "burstinterval",            PTP_DPC_BurstInterval,                  0,                  PTP_DTC_UINT16, _get_Milliseconds,                  _put_Milliseconds },
	{ N_("Maximum Shots"),                  "maximumshots",             PTP_DPC_NIKON_MaximumShots,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_INT,                           _put_None },

	/* Newer Nikons have UINT8 ranges */
	{ N_("Auto White Balance Bias"),        "autowhitebias",            PTP_DPC_NIKON_WhiteBalanceAutoBias,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_UWBBias,                 _put_Nikon_UWBBias },
	{ N_("Tungsten White Balance Bias"),    "tungstenwhitebias",        PTP_DPC_NIKON_WhiteBalanceTungstenBias, PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_UWBBias,                 _put_Nikon_UWBBias },
	{ N_("Fluorescent White Balance Bias"), "flourescentwhitebias",     PTP_DPC_NIKON_WhiteBalanceFluorescentBias, PTP_VENDOR_NIKON, PTP_DTC_UINT8, _get_Nikon_UWBBias,                 _put_Nikon_UWBBias },
	{ N_("Daylight White Balance Bias"),    "daylightwhitebias",        PTP_DPC_NIKON_WhiteBalanceDaylightBias, PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_UWBBias,                 _put_Nikon_UWBBias },
	{ N_("Flash White Balance Bias"),       "flashwhitebias",           PTP_DPC_NIKON_WhiteBalanceFlashBias,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_UWBBias,                 _put_Nikon_UWBBias },
	{ N_("Cloudy White Balance Bias"),      "cloudywhitebias",          PTP_DPC_NIKON_WhiteBalanceCloudyBias,   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_UWBBias,                 _put_Nikon_UWBBias },
	{ N_("Shady White Balance Bias"),       "shadewhitebias",           PTP_DPC_NIKON_WhiteBalanceShadeBias,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_UWBBias,                 _put_Nikon_UWBBias },
	{ N_("Natural light auto White Balance Bias"), "naturallightautowhitebias", PTP_DPC_NIKON_WhiteBalanceNaturalLightAutoBias, PTP_VENDOR_NIKON, PTP_DTC_UINT16, _get_Nikon_UWBBias,   _put_Nikon_UWBBias },
	/* older Nikons have INT8 ranges */
	{ N_("Auto White Balance Bias"),        "autowhitebias",            PTP_DPC_NIKON_WhiteBalanceAutoBias,     PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Nikon_WBBias,                  _put_Nikon_WBBias },
	{ N_("Tungsten White Balance Bias"),    "tungstenwhitebias",        PTP_DPC_NIKON_WhiteBalanceTungstenBias, PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Nikon_WBBias,                  _put_Nikon_WBBias },
	{ N_("Fluorescent White Balance Bias"), "flourescentwhitebias",     PTP_DPC_NIKON_WhiteBalanceFluorescentBias, PTP_VENDOR_NIKON, PTP_DTC_INT8,  _get_Nikon_WBBias,                  _put_Nikon_WBBias },
	{ N_("Daylight White Balance Bias"),    "daylightwhitebias",        PTP_DPC_NIKON_WhiteBalanceDaylightBias, PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Nikon_WBBias,                  _put_Nikon_WBBias },
	{ N_("Flash White Balance Bias"),       "flashwhitebias",           PTP_DPC_NIKON_WhiteBalanceFlashBias,    PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Nikon_WBBias,                  _put_Nikon_WBBias },
	{ N_("Cloudy White Balance Bias"),      "cloudywhitebias",          PTP_DPC_NIKON_WhiteBalanceCloudyBias,   PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Nikon_WBBias,                  _put_Nikon_WBBias },
	{ N_("Shady White Balance Bias"),       "shadewhitebias",           PTP_DPC_NIKON_WhiteBalanceShadeBias,    PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Nikon_WBBias,                  _put_Nikon_WBBias },

	{ N_("White Balance Bias Preset Nr"),   "whitebiaspresetno",        PTP_DPC_NIKON_WhiteBalancePresetNo,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_WBBiasPreset,            _put_Nikon_WBBiasPreset },
	{ N_("White Balance Bias Preset 0"),    "whitebiaspreset0",         PTP_DPC_NIKON_WhiteBalancePresetVal0,   PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_WBBiasPresetVal,         _put_None },
	{ N_("White Balance Bias Preset 1"),    "whitebiaspreset1",         PTP_DPC_NIKON_WhiteBalancePresetVal1,   PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_WBBiasPresetVal,         _put_None },
	{ N_("White Balance Bias Preset 2"),    "whitebiaspreset2",         PTP_DPC_NIKON_WhiteBalancePresetVal2,   PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_WBBiasPresetVal,         _put_None },
	{ N_("White Balance Bias Preset 3"),    "whitebiaspreset3",         PTP_DPC_NIKON_WhiteBalancePresetVal3,   PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_WBBiasPresetVal,         _put_None },
	{ N_("White Balance Bias Preset 4"),    "whitebiaspreset4",         PTP_DPC_NIKON_WhiteBalancePresetVal4,   PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_WBBiasPresetVal,         _put_None },
	{ N_("Selftimer Delay"),                "selftimerdelay",           PTP_DPC_NIKON_SelfTimer,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_SelfTimerDelay,          _put_Nikon_SelfTimerDelay },
	{ N_("Center Weight Area"),             "centerweightsize",         PTP_DPC_NIKON_CenterWeightArea,         PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_CenterWeight,            _put_Nikon_CenterWeight },
	{ N_("Flash Shutter Speed"),            "flashshutterspeed",        PTP_DPC_NIKON_FlashShutterSpeed,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FlashShutterSpeed,       _put_Nikon_FlashShutterSpeed },
	{ N_("Remote Timeout"),                 "remotetimeout",            PTP_DPC_NIKON_RemoteTimeout,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_RemoteTimeout,           _put_Nikon_RemoteTimeout },
	{ N_("Remote Mode"),                    "remotemode",               PTP_DPC_NIKON_RemoteMode,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_RemoteMode,              _put_Nikon_RemoteMode },
	{ N_("Application Mode"),               "applicationmode",          PTP_DPC_NIKON_ApplicationMode,          PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_ApplicationMode,         _put_Nikon_ApplicationMode },
	{ N_("Application Mode"),               "applicationmode",          PTP_OC_NIKON_ChangeApplicationMode,     PTP_VENDOR_NIKON,   0,              _get_Nikon_ApplicationMode2,        _put_Nikon_ApplicationMode2 },
	{ N_("Optimize Image"),                 "optimizeimage",            PTP_DPC_NIKON_OptimizeImage,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OptimizeImage,           _put_Nikon_OptimizeImage },
	{ N_("Sharpening"),                     "sharpening",               PTP_DPC_NIKON_ImageSharpening,          PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_Sharpening,              _put_Nikon_Sharpening },
	{ N_("Tone Compensation"),              "tonecompensation",         PTP_DPC_NIKON_ToneCompensation,         PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_ToneCompensation,        _put_Nikon_ToneCompensation },
	{ N_("Saturation"),                     "saturation",               PTP_DPC_NIKON_Saturation,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_Saturation,              _put_Nikon_Saturation },
	{ N_("Hue Adjustment"),                 "hueadjustment",            PTP_DPC_NIKON_HueAdjustment,            PTP_VENDOR_NIKON,   PTP_DTC_INT8,   _get_Nikon_HueAdjustment,           _put_Nikon_HueAdjustment },
	{ N_("Auto Exposure Bracketing"),       "aeb",                      PTP_DPC_CANON_EOS_AEB,                  PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_AEB,                 _put_Canon_EOS_AEB },
	{ N_("Auto Lighting Optimization"),     "alomode",                  PTP_DPC_CANON_EOS_AloMode,              PTP_VENDOR_CANON,   PTP_DTC_UINT16, _get_Canon_EOS_AloMode,             _put_Canon_EOS_AloMode },
	{ N_("Movie Sound"),                    "moviesound",               PTP_DPC_NIKON_MovVoice,                 PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OffOn_UINT8,             _put_Nikon_OffOn_UINT8 },
	{ N_("Manual Movie Setting"),           "manualmoviesetting",       PTP_DPC_NIKON_ManualMovieSetting,       PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Microphone"),                     "microphone",               PTP_DPC_NIKON_MovMicrophone,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_Microphone,              _put_Nikon_Microphone },
	{ N_("Reverse Indicators"),             "reverseindicators",        PTP_DPC_NIKON_IndicatorDisp,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OffOn_UINT8,             _put_Nikon_OffOn_UINT8 },
	{ N_("Auto Distortion Control"),        "autodistortioncontrol",    PTP_DPC_NIKON_AutoDistortionControl,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },
	{ N_("Vignette Correction"),            "vignettecorrection",       PTP_DPC_NIKON_VignetteCtrl,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_VignetteCorrection,      _put_Nikon_VignetteCorrection },
	{ N_("Video Mode"),                     "videomode",                PTP_DPC_NIKON_VideoMode,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_VideoMode,               _put_Nikon_VideoMode },
	{ N_("Sensor Crop"),                    "sensorcrop",               PTP_DPC_SONY_SensorCrop,                PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_SensorCrop,               _put_Sony_SensorCrop },
	{ N_("HDMI Output Data Depth"),         "hdmioutputdatadepth",      PTP_DPC_NIKON_HDMIOutputDataDepth,      PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_HDMIDataDepth,           _put_Nikon_HDMIDataDepth },
	{ N_("Face Detection"),                 "facedetection",            PTP_DPC_NIKON_FaceDetection,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_FaceDetection,           _put_Nikon_FaceDetection },
	{ N_("Movie Servo AF"),                 "movieservoaf",             PTP_DPC_CANON_EOS_MovieServoAF,         PTP_VENDOR_CANON,   PTP_DTC_UINT32, _get_Canon_EOS_MovieServoAF,        _put_Canon_EOS_MovieServoAF },
	{ N_("Image Stabilization"),            "imagestabilization",       PTP_DPC_SONY_ImageStabilization,        PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_ImageStabilization,       _put_Sony_ImageStabilization },
	{ N_("Shutter Type"),                   "shuttertype",              PTP_DPC_SONY_ShutterType,               PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_ShutterType,              _put_Sony_ShutterType },
	{ N_("Focal Distance Meters"),          "focaldistancemeters",      PTP_DPC_SONY_FocalDistanceInMeter,      PTP_VENDOR_SONY,    PTP_DTC_UINT32, _get_Sony_FocalDistanceMeters,      _put_None },
	{ N_("Silent Mode"),                    "silentmode",               PTP_DPC_SONY_SilentMode,                PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_SilentMode,               _put_Sony_SilentMode },
	{ N_("Shutter Lag Timing"),             "shutterlagtiming",         PTP_DPC_SONY_ShutterLagTiming,          PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_ShutterLagTiming,         _put_Sony_ShutterLagTiming },
	{ N_("DRange Optimizer"),               "dro",                      PTP_DPC_SONY_DRangeOptimize,            PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_DRangeOptimizer,          _put_Sony_DRangeOptimizer },

	{ 0,0,0,0,0,0,0 },
};

/* Nikon camera specific values, as unfortunately the values are handled differently
 * A generic fallback for the "rest" of the Nikons is in the main menu.
 */
static struct submenu nikon_1_j3_camera_settings[] = {
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_NIKON_1_ISO,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_1_J3_ISO,                _put_Nikon_1_J3_ISO },
	{ 0,0,0,0,0,0,0 },
};
static struct submenu nikon_1_s1_camera_settings[] = {
	{ N_("ISO Speed"),              "iso",                  PTP_DPC_NIKON_1_ISO,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_1_S1_ISO,                _put_Nikon_1_S1_ISO },
	{ 0,0,0,0,0,0,0 },
};
/* Nikon D90. Marcus Meissner <marcus@jet.franken.de> */
static struct submenu nikon_d90_camera_settings[] = {
	{ N_("Meter Off Time"),         "meterofftime",         PTP_DPC_NIKON_MeterOff,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_MeterOffTime,        _put_Nikon_D90_MeterOffTime },
	{ 0,0,0,0,0,0,0 },
};

/* Nikon D7000. Marcus Meissner <marcus@jet.franken.de> */
static struct submenu nikon_d7000_camera_settings[] = {
	{ N_("Assign Func Button"),     "funcbutton",           PTP_DPC_NIKON_F4AssignFuncButton,   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7000_FuncButton,        _put_Nikon_D7000_FuncButton },
	{ N_("Assign Preview Button"),  "previewbutton",        PTP_DPC_NIKON_PreviewButton,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7000_FuncButton,        _put_Nikon_D7000_FuncButton },
	{ 0,0,0,0,0,0,0 },
};

/* Nikon D7100. Daniel Wagenaar <wagenadl@uc.edu> */
static struct submenu nikon_d7100_camera_settings[] = {
	{ N_("Assign Func Button"),     "funcbutton",           PTP_DPC_NIKON_F4AssignFuncButton,   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7000_FuncButton,        _put_Nikon_D7000_FuncButton },
	{ N_("Assign Preview Button"),  "previewbutton",        PTP_DPC_NIKON_PreviewButton,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7000_FuncButton,        _put_Nikon_D7000_FuncButton },
	{ 0,0,0,0,0,0,0 },
};

static struct submenu nikon_d40_capture_settings[] = {
	{ N_("Image Quality"),          "imagequality",         PTP_DPC_CompressionSetting,         PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D40_Compression,         _put_Nikon_D40_Compression },
	{ 0,0,0,0,0,0,0 },
};

static struct submenu nikon_d850_capture_settings[] = {
	{ N_("Image Quality"),                  "imagequality",         PTP_DPC_CompressionSetting,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D850_Compression,       _put_Nikon_D850_Compression },
	{ N_("Image Rotation Flag"),            "imagerotationflag",    PTP_DPC_NIKON_ImageRotation,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OffOn_UINT8,            _put_Nikon_OffOn_UINT8 },
	{ N_("Active D-Lighting"),              "dlighting",            PTP_DPC_NIKON_ActiveDLighting,  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D850_ActiveDLighting,   _put_Nikon_D850_ActiveDLighting },
	{ N_("Continuous Shooting Speed Slow"), "shootingspeed",        PTP_DPC_NIKON_D1ShootingSpeed,  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D850_ShootingSpeed,     _put_Nikon_D850_ShootingSpeed },
	{ N_("Movie Resolution"),               "moviequality",         PTP_DPC_NIKON_MovScreenSize,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D850_MovieQuality,      _put_Nikon_D850_MovieQuality },
	{ N_("Center Weight Area"),             "centerweightsize",     PTP_DPC_NIKON_CenterWeightArea, PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D850_CenterWeight,      _put_Nikon_D850_CenterWeight },
	{ N_("Focus Metering Mode"),            "focusmetermode",       PTP_DPC_FocusMeteringMode,      PTP_VENDOR_NIKON,   PTP_DTC_UINT16, _get_Nikon_D850_FocusMetering,     _put_Nikon_D850_FocusMetering },
	{ 0,0,0,0,0,0,0 },
};

static struct submenu nikon_d7500_capture_settings[] = {
	{ N_("Image Quality"), "imagequality", PTP_DPC_CompressionSetting, PTP_VENDOR_NIKON, PTP_DTC_UINT8, _get_Nikon_D7500_Compression, _put_Nikon_D7500_Compression },
	{ 0,0,0,0,0,0,0 },
};

/* D780 has the same list as the D7500 */
static struct submenu nikon_d780_capture_settings[] = {
	{ N_("Image Quality"), "imagequality", PTP_DPC_CompressionSetting, PTP_VENDOR_NIKON, PTP_DTC_UINT8, _get_Nikon_D7500_Compression, _put_Nikon_D7500_Compression },
	{ 0,0,0,0,0,0,0 },
};

/* D500 has the same list as the D850 */
static struct submenu nikon_d500_capture_settings[] = {
	{ N_("Image Quality"), "imagequality", PTP_DPC_CompressionSetting, PTP_VENDOR_NIKON, PTP_DTC_UINT8, _get_Nikon_D850_Compression, _put_Nikon_D850_Compression },
	{ 0,0,0,0,0,0,0 },
};

/* D5000...
 * compression is same as D90
 */
static struct submenu nikon_d5000_capture_settings[] = {
	{ N_("Image Quality"),                  "imagequality",         PTP_DPC_CompressionSetting,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_Compression,     _put_Nikon_D90_Compression },
	{ N_("Live View Image Zoom Ratio"),     "liveviewimagezoomratio", PTP_DPC_NIKON_LiveViewImageZoomRatio, PTP_VENDOR_NIKON, PTP_DTC_UINT8, _get_Nikon_LiveViewImageZoomRatio_D5000, _put_Nikon_LiveViewImageZoomRatio_D5000 },
	{ 0,0,0,0,0,0,0 },
};

static struct submenu nikon_z6_capture_settings[] = {
	{ N_("Image Quality"),                  "imagequality",         PTP_DPC_CompressionSetting,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D850_Compression,    _put_Nikon_D850_Compression },
	{ N_("Focus Metering Mode"),            "focusmetermode",       PTP_DPC_FocusMeteringMode,      PTP_VENDOR_NIKON,   PTP_DTC_UINT16, _get_Nikon_D850_FocusMetering,  _put_Nikon_D850_FocusMetering },
	{ N_("Minimum Shutter Speed"),          "minimumshutterspeed",  PTP_DPC_NIKON_PADVPMode,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_Z6_PADVPValue,       _put_Nikon_Z6_PADVPValue },
	{ 0,0,0,0,0,0,0 },
};

static struct submenu nikon_d5100_capture_settings[] = {
	{ N_("Movie Quality"),          "moviequality",         PTP_DPC_NIKON_MovScreenSize,        0,                  PTP_DTC_UINT8,  _get_Nikon_D5100_MovieQuality,      _put_Nikon_D5100_MovieQuality },
	{ N_("Exposure Program"),       "expprogram",           PTP_DPC_ExposureProgramMode,        0,                  PTP_DTC_UINT16, _get_NIKON_D5100_ExposureProgram,   _put_NIKON_D5100_ExposureProgram },
	{ N_("Minimum Shutter Speed"),  "minimumshutterspeed",  PTP_DPC_NIKON_PADVPMode,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_PADVPValue,          _put_Nikon_D90_PADVPValue },
	{ 0,0,0,0,0,0,0 },
};

/* Nikon D7100. Daniel Wagenaar <wagenadl@uc.edu> */
static struct submenu nikon_d7100_capture_settings[] = {
	{ N_("Movie Resolution"),               "moviequality",         PTP_DPC_NIKON_MovScreenSize,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7100_MovieQuality,      _put_Nikon_D7100_MovieQuality },
	{ N_("Movie Quality"),                  "moviequality2",        PTP_DPC_NIKON_MovQuality,       PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7100_MovieQuality2,     _put_Nikon_D7100_MovieQuality2 },
	{ N_("Exposure Program"),               "expprogram",           PTP_DPC_ExposureProgramMode,    0,                  PTP_DTC_UINT16, _get_NIKON_D7100_ExposureProgram,   _put_NIKON_D7100_ExposureProgram },
	{ N_("Minimum Shutter Speed"),          "minimumshutterspeed",  PTP_DPC_NIKON_PADVPMode,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7100_PADVPValue,        _put_Nikon_D7100_PADVPValue },
	{ N_("Continuous Shooting Speed Slow"), "shootingspeed",        PTP_DPC_NIKON_D1ShootingSpeed,  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7100_ShootingSpeed,     _put_Nikon_D7100_ShootingSpeed },
	{ N_("ISO Auto Hi Limit"),              "isoautohilimit",       PTP_DPC_NIKON_ISOAutoHiLimit,   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7100_ISOAutoHiLimit,    _put_Nikon_D7100_ISOAutoHiLimit },
	{ N_("Flash Sync. Speed"),              "flashsyncspeed",       PTP_DPC_NIKON_FlashSyncSpeed,   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7100_FlashSyncSpeed,    _put_Nikon_D7100_FlashSyncSpeed },
	{ N_("Focus Metering"),                 "focusmetering",        PTP_DPC_FocusMeteringMode,      PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D7100_FocusMetering,     _put_Nikon_D7100_FocusMetering },
	{ 0,0,0,0,0,0,0 },
};
static struct submenu nikon_d90_capture_settings[] = {
	{ N_("Minimum Shutter Speed"),          "minimumshutterspeed",  PTP_DPC_NIKON_PADVPMode,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_PADVPValue,      _put_Nikon_D90_PADVPValue },
	{ N_("ISO Auto Hi Limit"),              "isoautohilimit",       PTP_DPC_NIKON_ISOAutoHiLimit,   PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_ISOAutoHiLimit,  _put_Nikon_D90_ISOAutoHiLimit },
	{ N_("Active D-Lighting"),              "dlighting",            PTP_DPC_NIKON_ActiveDLighting,  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_ActiveDLighting, _put_Nikon_D90_ActiveDLighting },
	{ N_("Image Quality"),                  "imagequality",         PTP_DPC_CompressionSetting,     PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_Compression,     _put_Nikon_D90_Compression },
	{ N_("Continuous Shooting Speed Slow"), "shootingspeed",        PTP_DPC_NIKON_D1ShootingSpeed,  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_ShootingSpeed,   _put_Nikon_D90_ShootingSpeed },
	{ 0,0,0,0,0,0,0 },
};

/* One D3s reporter is Matthias Blaicher */
static struct submenu nikon_d3s_capture_settings[] = {
	{ N_("Minimum Shutter Speed"),          "minimumshutterspeed",      PTP_DPC_NIKON_PADVPMode,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_PADVPValue,              _put_Nikon_D3s_PADVPValue },
	{ N_("ISO Auto Hi Limit"),              "isoautohilimit",           PTP_DPC_NIKON_ISOAutoHiLimit,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_ISOAutoHiLimit,          _put_Nikon_D3s_ISOAutoHiLimit },
	{ N_("Continuous Shooting Speed Slow"), "shootingspeed",            PTP_DPC_NIKON_D1ShootingSpeed,          PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_ShootingSpeed,           _put_Nikon_D3s_ShootingSpeed },
	{ N_("Continuous Shooting Speed High"), "shootingspeedhigh",        PTP_DPC_NIKON_ContinuousSpeedHigh,      PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_ShootingSpeedHigh,       _put_Nikon_D3s_ShootingSpeedHigh },
	{ N_("Flash Sync. Speed"),              "flashsyncspeed",           PTP_DPC_NIKON_FlashSyncSpeed,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_FlashSyncSpeed,          _put_Nikon_D3s_FlashSyncSpeed },
	{ N_("Flash Shutter Speed"),            "flashshutterspeed",        PTP_DPC_NIKON_FlashShutterSpeed,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_FlashShutterSpeed,       _put_Nikon_D3s_FlashShutterSpeed },
	{ N_("Image Quality"),                  "imagequality",             PTP_DPC_CompressionSetting,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_Compression,             _put_Nikon_D3s_Compression },
	{ N_("JPEG Compression Policy"),        "jpegcompressionpolicy",    PTP_DPC_NIKON_JPEG_Compression_Policy,  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_JPEGCompressionPolicy,   _put_Nikon_D3s_JPEGCompressionPolicy },
	{ N_("AF-C Mode Priority"),             "afcmodepriority",          PTP_DPC_NIKON_A1AFCModePriority,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_AFCModePriority,         _put_Nikon_D3s_AFCModePriority },
	{ N_("AF-S Mode Priority"),             "afsmodepriority",          PTP_DPC_NIKON_A2AFSModePriority,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_AFSModePriority,         _put_Nikon_D3s_AFSModePriority },
	{ N_("AF Activation"),                  "afactivation",             PTP_DPC_NIKON_A4AFActivation,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_AFActivation,            _put_Nikon_D3s_AFActivation },
	{ N_("Dynamic AF Area"),                "dynamicafarea",            PTP_DPC_NIKON_DynamicAFArea,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_DynamicAFArea,           _put_Nikon_D3s_DynamicAFArea },
	{ N_("AF Lock On"),                     "aflockon",                 PTP_DPC_NIKON_AFLockOn,                 PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_AFLockOn,                _put_Nikon_D3s_AFLockOn },
	{ N_("AF Area Point"),                  "afareapoint",              PTP_DPC_NIKON_AFAreaPoint,              PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_AFAreaPoint,             _put_Nikon_D3s_AFAreaPoint },
	{ N_("AF On Button"),                   "afonbutton",               PTP_DPC_NIKON_NormalAFOn,               PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_NormalAFOn,              _put_Nikon_D3s_NormalAFOn },

	/* same as D90 */
	{ N_("Active D-Lighting"),              "dlighting",                PTP_DPC_NIKON_ActiveDLighting,          PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_ActiveDLighting,         _put_Nikon_D90_ActiveDLighting },

	{ 0,0,0,0,0,0,0 },
};

static struct submenu nikon_generic_capture_settings[] = {
	/* filled in with D90 values */
	{ N_("Minimum Shutter Speed"),          "minimumshutterspeed",      PTP_DPC_NIKON_PADVPMode,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_PADVPValue,          _put_Nikon_D90_PADVPValue },
	{ N_("ISO Auto Hi Limit"),              "isoautohilimit",           PTP_DPC_NIKON_ISOAutoHiLimit,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_ISOAutoHiLimit,      _put_Nikon_D90_ISOAutoHiLimit },
	{ N_("Active D-Lighting"),              "dlighting",                PTP_DPC_NIKON_ActiveDLighting,          PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_ActiveDLighting,     _put_Nikon_D90_ActiveDLighting },
	{ N_("High ISO Noise Reduction"),       "highisonr",                PTP_DPC_NIKON_NrHighISO,                PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_HighISONR,           _put_Nikon_D90_HighISONR },
	{ N_("Movie High ISO Noise Reduction"), "moviehighisonr",           PTP_DPC_NIKON_MovieNrHighISO,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_HighISONR,           _put_Nikon_D90_HighISONR },
	{ N_("Continuous Shooting Speed Slow"), "shootingspeed",            PTP_DPC_NIKON_D1ShootingSpeed,          PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D90_ShootingSpeed,       _put_Nikon_D90_ShootingSpeed },
	{ N_("Maximum continuous release"),     "maximumcontinousrelease",  PTP_DPC_NIKON_D2MaximumShots,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Range_UINT8,                   _put_Range_UINT8 },
	{ N_("Movie Quality"),                  "moviequality",             PTP_DPC_NIKON_MovScreenSize,            PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_MovieQuality,            _put_Nikon_MovieQuality },
	{ N_("Movie Quality"),                  "moviequality",             PTP_DPC_NIKON_1_MovQuality,             PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_1_MovieQuality,          _put_Nikon_1_MovieQuality },
	{ N_("Movie Loop Length"),              "movielooplength",          PTP_DPC_NIKON_MovieLoopLength,          PTP_VENDOR_NIKON,   PTP_DTC_UINT32, _get_Nikon_MovieLoopLength,         _put_Nikon_MovieLoopLength },
	{ N_("High ISO Noise Reduction"),       "highisonr",                PTP_DPC_NIKON_1_HiISONoiseReduction,    PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_1_HighISONR,             _put_Nikon_1_HighISONR },
	{ N_("Auto ISO"),                       "autoiso",                  PTP_DPC_NIKON_ISOAuto,                  PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_OnOff_UINT8,             _put_Nikon_OnOff_UINT8 },

	{ N_("Raw Compression"),                "rawcompression",           PTP_DPC_NIKON_RawCompression,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_RawCompression,          _put_Nikon_RawCompression },
	{ N_("Raw Compression"),                "rawcompression",           PTP_DPC_FUJI_RawCompression,            PTP_VENDOR_FUJI,    PTP_DTC_UINT16, _get_Fuji_RawCompression,           _put_Fuji_RawCompression },

	{ N_("Image Quality 2"),                "imagequality2",            PTP_DPC_NIKON_1_ImageCompression,       PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_1_Compression,           _put_Nikon_1_Compression },
	{ N_("Image Quality"),                  "imagequality",             PTP_DPC_SONY_QX_CompressionSetting,     PTP_VENDOR_SONY,    PTP_DTC_UINT8,  _get_Sony_QX_Compression,           _put_Sony_QX_Compression },

	/* And some D3s values */
	{ N_("Continuous Shooting Speed High"), "shootingspeedhigh",        PTP_DPC_NIKON_ContinuousSpeedHigh,      PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_ShootingSpeedHigh,   _put_Nikon_D3s_ShootingSpeedHigh },
	{ N_("Flash Sync. Speed"),              "flashsyncspeed",           PTP_DPC_NIKON_FlashSyncSpeed,           PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_FlashSyncSpeed,      _put_Nikon_D3s_FlashSyncSpeed },
	{ N_("Flash Shutter Speed"),            "flashshutterspeed",        PTP_DPC_NIKON_FlashShutterSpeed,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_D3s_FlashShutterSpeed,   _put_Nikon_D3s_FlashShutterSpeed },

	{ N_("Live View Size"),                 "liveviewsize",             PTP_DPC_NIKON_LiveViewImageSize,        PTP_VENDOR_NIKON,   PTP_DTC_UINT8,  _get_Nikon_LiveViewSize,            _put_Nikon_LiveViewSize },
	{ N_("Live View Zoom Area"),            "liveviewzoomarea",         PTP_DPC_NIKON_LiveViewZoomArea,         PTP_VENDOR_NIKON,   PTP_DTC_UINT16, _get_INT,                           _put_INT },

	{ 0,0,0,0,0,0,0 },
};


static struct menu menus[] = {
	{ N_("Camera Actions"),             "actions",          0,      0,      camera_actions_menu,            NULL,   NULL },

	{ N_("Camera Settings"),            "settings",         0x4b0,  0x0428, nikon_d7000_camera_settings,    NULL,   NULL },
	{ N_("Camera Settings"),            "settings",         0x4b0,  0x0430, nikon_d7100_camera_settings,    NULL,   NULL },
	{ N_("Camera Settings"),            "settings",         0x4b0,  0x0421, nikon_d90_camera_settings,      NULL,   NULL },
	{ N_("Camera Settings"),            "settings",         0x4b0,  0x0606, nikon_1_s1_camera_settings,     NULL,   NULL },
	{ N_("Camera Settings"),            "settings",         0x4b0,  0x0605, nikon_1_j3_camera_settings,     NULL,   NULL },
	{ N_("Camera Settings"),            "settings",         0,      0,      camera_settings_menu,           NULL,   NULL },

	{ N_("Camera Status Information"),  "status",           0,      0,      camera_status_menu,             NULL,   NULL },
	{ N_("Image Settings"),             "imgsettings",      0,      0,      image_settings_menu,            NULL,   NULL },


	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0421, nikon_d90_capture_settings,     NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0423, nikon_d5000_capture_settings,   NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x043c, nikon_d500_capture_settings,    NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0426, nikon_d3s_capture_settings,     NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0429, nikon_d5100_capture_settings,   NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0430, nikon_d7100_capture_settings,   NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0440, nikon_d7500_capture_settings,   NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0446, nikon_d780_capture_settings,    NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0414, nikon_d40_capture_settings,     NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0441, nikon_d850_capture_settings,    NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0442, nikon_z6_capture_settings,      NULL,   NULL },	/* Z7 */
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0443, nikon_z6_capture_settings,      NULL,   NULL }, /* Z6 */
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0444, nikon_z6_capture_settings,      NULL,   NULL }, /* Z50 */
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0448, nikon_z6_capture_settings,      NULL,   NULL }, /* Z5 guessed */
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x044b, nikon_z6_capture_settings,      NULL,   NULL }, /* Z7_2 guessed */
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x044c, nikon_z6_capture_settings,      NULL,   NULL }, /* Z6_2 guessed */
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x044f, nikon_z6_capture_settings,      NULL,   NULL }, /* Zfc guessed */
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0450, nikon_z6_capture_settings,      NULL,   NULL }, /* Z9 */
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0451, nikon_z6_capture_settings,      NULL,   NULL }, /* Z8 */
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0x0452, nikon_z6_capture_settings,      NULL,   NULL }, /* Z30 guessed */
	{ N_("Capture Settings"),           "capturesettings",  0x4b0,  0,      nikon_generic_capture_settings, NULL,   NULL },
	{ N_("Capture Settings"),           "capturesettings",  0,      0,      capture_settings_menu,          NULL,   NULL },

	{ N_("WIFI profiles"),              "wifiprofiles",     0,      0,      NULL,                           _get_wifi_profiles_menu, _put_wifi_profiles_menu },
};

/* Choose one EV implementation for get, list and set. A K-1 II answers
 * the standard descriptor even when DeviceInfo omits it. Routing that
 * property through the generic setter would skip IT2's conditions gate. */
static int
have_config_entry (Camera *camera, const struct submenu *entry)
{
	PTPParams *params = &camera->pl->params;

	if (entry->getfunc == _get_Pentax_DirectEV)
		return params->pentax.supported_model && params->pentax.vendor_mode_enabled &&
			ptp_operation_issupported (params, PTP_OC_GetDevicePropDesc);
	if (params->pentax.supported_model && !entry->vendorid &&
	    entry->propid == PTP_DPC_ExposureBiasCompensation)
		return 0;
	return have_prop (camera, entry->vendorid, entry->propid) ||
		(!entry->propid && have_prop (camera, entry->vendorid, entry->type));
}

/* Callers commonly pass a section-qualified widget path such as
 * "/main/imgsettings/iso" -- the form gphoto2's own tooling reports for a
 * configuration -- but the single-widget paths below compare the requested name
 * against a bare submenu name ("iso").  A qualified name therefore matches
 * nothing, and instead of one descriptor fetch the whole tree gets walked.
 * These helpers read such a path apart; anything that is not a "/main/..." path
 * is left alone, so callers that pass bare names behave exactly as before. */

/* Is this a "/main/<section>/<leaf>" widget path? */
static int
_confname_is_path (const char *confname)
{
	const char *slash;

	if (!confname || strncmp (confname, "/main/", 6))
		return 0;
	slash = strrchr (confname + 6, '/');
	/* Needs a non-empty section and a non-empty leaf. */
	return slash && (slash > confname + 6) && slash[1];
}

/* The leaf component of a widget path, or the name itself when it is not one. */
static const char *
_confname_leaf (const char *confname)
{
	const char *slash;

	if (!_confname_is_path (confname))
		return confname;
	slash = strrchr (confname + 6, '/');
	return slash + 1;
}

/* Does menu_name name the section this request asks for?  A request that is not a
 * widget path answers yes for every menu, as before.  Honouring the section matters
 * because several menus carry rows with the same leaf name -- ignoring it would let a
 * mistyped path silently resolve to a different property. */
static int
_confname_section_matches (const char *confname, const char *menu_name)
{
	const char *slash;
	size_t	len;

	if (!_confname_is_path (confname))
		return 1;
	slash = strrchr (confname + 6, '/');
	len = slash - (confname + 6);
	if (!menu_name || strlen (menu_name) != len)
		return 0;
	return !strncmp (menu_name, confname + 6, len);
}

/* Does this submenu entry answer the requested name? */
static int
_confname_matches (const char *confname, const char *menu_name, const char *entry_name)
{
	return _confname_section_matches (confname, menu_name) &&
		!strcmp (_confname_leaf (confname), entry_name);
}

/* K-3 III 2.20 advertises writable Custom Image properties with no
 * choices in some image modes. Keep the raw value available for diagnostics
 * without bypassing the named controls through the generic Other section. */
static int
pentax_empty_ci_enum (const PTPParams *params, const PTPDevicePropDesc *dpd)
{
	if (!params->pentax.supported_model || !params->pentax.vendor_mode_enabled ||
	    params->pentax.model_no != PENTAX_MODEL_K3_MARK_III ||
	    dpd->FormFlag != PTP_DPFF_Enumeration || dpd->FORM.Enum.NumberOfValues)
		return 0;
	switch (dpd->DevicePropCode) {
	case PTP_DPC_PENTAX_CustomImageFilterEffect:
	case PTP_DPC_PENTAX_CustomImageMonotoneToning:
	case PTP_DPC_PENTAX_CustomImageToning:
	case PTP_DPC_PENTAX_CustomImageCrossProcess:
		return 1;
	default:
		return 0;
	}
}

/*
 * Can do 3 things:
 * - get the whole widget dialog tree (confname = NULL, list = NULL, widget = rootwidget)
 * - get the named single widget  (confname = the specified property, widget = property widget, list = NULL)
 * - get a flat ascii list of configuration names (confname = NULL, widget = NULL, list = list to fill in)
 */
static int
_get_config (Camera *camera, const char *confname, CameraWidget **outwidget, CameraList *list, GPContext *context)
{
	CameraWidget	*section, *widget, *window;
	unsigned int	menuno, submenuno;
	int 		ret;
	uint32_t	*setprops = NULL;
	unsigned int	i;
	int		nrofsetprops = 0;
	PTPParams	*params = &camera->pl->params;
	CameraAbilities	ab;

	enum {
		MODE_GET,
		MODE_LIST,
		MODE_SINGLE_GET
	} mode = MODE_GET;

	if (confname)
		mode = MODE_SINGLE_GET;
	if (list) {
		gp_list_reset (list);
		mode = MODE_LIST;
	}

	SET_CONTEXT(camera, context);
	memset (&ab, 0, sizeof(ab));
	gp_camera_get_abilities (camera, &ab);
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
		(ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteRelease) ||
		 ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn)
		)
	) {
		if (!params->eos_captureenabled)
			camera_prepare_capture (camera, context);
		ptp_check_eos_events (params);
		camera_keep_device_on (camera);
	}

	if (mode == MODE_GET) {
		gp_widget_new (GP_WIDGET_WINDOW, _("Camera and Driver Configuration"), &window);
		gp_widget_set_name (window, "main");
		*outwidget = window;
	}

	for (menuno = 0; menuno < ARRAYSIZE(menus) ; menuno++ ) {
		if (!menus[menuno].submenus) { /* Custom menu */
			if (mode == MODE_GET) {
				struct menu *cur = menus+menuno;
				ret = cur->getfunc(camera, &section, cur);
				if (ret == GP_OK)
					gp_widget_append(window, section);
			} /* else ... not supported in single get and list */
			continue;
		}
		if ((menus[menuno].usb_vendorid != 0) && (ab.port == GP_PORT_USB)) {
			if (menus[menuno].usb_vendorid != ab.usb_vendor)
				continue;
			if (	menus[menuno].usb_productid &&
				(menus[menuno].usb_productid != ab.usb_product)
			)
				continue;
			GP_LOG_D ("usb vendor/product specific path entered");
		}

		if (mode == MODE_GET) {
			/* Standard menu with submenus */
			ret = gp_widget_get_child_by_label (window, _(menus[menuno].label), &section);
			if (ret != GP_OK) {
				gp_widget_new (GP_WIDGET_SECTION, _(menus[menuno].label), &section);
				gp_widget_set_name (section, menus[menuno].name);
				gp_widget_append (window, section);
			}
		}
		for (submenuno = 0; menus[menuno].submenus[submenuno].name ; submenuno++ ) {
			struct submenu *cursub = menus[menuno].submenus+submenuno;
			widget = NULL;

			if (have_config_entry (camera, cursub)) {
				int			j;

				/* Do not handle a property we have already handled.
				 * needed for the vendor specific but different configs.
				 */
				if (cursub->propid) {
					for (j=0;j<nrofsetprops;j++)
						if (setprops[j] == cursub->propid)
							break;
					if (j<nrofsetprops) {
						GP_LOG_D ("Property '%s' / 0x%04x already handled before, skipping.", cursub->label, cursub->propid );
						continue;
					}
					if (nrofsetprops)
						C_MEM (setprops = realloc(setprops,sizeof(setprops[0])*(nrofsetprops+1)));
					else
						C_MEM (setprops = malloc(sizeof(setprops[0])));
					setprops[nrofsetprops++] = cursub->propid;
				}
				/* ok, looking good */
				if (	((cursub->propid & 0x7000) == 0x5000) ||
					(NIKON_1(params) && ((cursub->propid & 0xf000) == 0xf000))
				) {
					PTPDevicePropDesc	dpd;

					if ((mode == MODE_SINGLE_GET) && !_confname_matches (confname, menus[menuno].name, cursub->name))
						continue;

					if (mode == MODE_GET) {
						/* prevent getting the same property twice, some sony cameras have two */
						/* property settings with the same name, and only the first can be set. */
						/* for example Sony DSC-RX0M2 when connected with mode 2 the following */
						/* will be displayed twice: iso, exposurecompensation & shutterspeed */
						CameraWidget* child = NULL;
						int r = gp_widget_get_child_by_name(section, cursub->name, &child);
						if (r == GP_OK && child != NULL) {
							continue;
						}
					} else if (mode == MODE_LIST) {
						/* The Pentax vendor alias above is the canonical public
						 * whitebalance control.  Do not list the generic 0x5005
						 * row a second time when a body also advertises the
						 * property in DeviceInfo. */
						if (cursub->propid == PTP_DPC_WhiteBalance &&
						    config_vendor_matches (camera, PTP_VENDOR_PENTAX))
							continue;
						gp_list_append (list, cursub->name, NULL);
						continue;
					}

					GP_LOG_D ("Getting property '%s' / 0x%04x", cursub->label, cursub->propid );
					memset(&dpd,0,sizeof(dpd));
					ret = LOG_ON_PTP_E(ptp_generic_getdevicepropdesc(params,cursub->propid,&dpd));
					if (ret != PTP_RC_OK)
						continue;

					if (cursub->type != dpd.DataType) {
						GP_LOG_E ("Type of property '%s' expected: 0x%04x got: 0x%04x", cursub->label, cursub->type, dpd.DataType );
						/* str is incompatible to all others */
						if ((PTP_DTC_STR == cursub->type) || (PTP_DTC_STR == dpd.DataType))
							continue;
						/* array is not compatible to non-array */
						if (((cursub->type ^ dpd.DataType) & PTP_DTC_ARRAY_MASK) == PTP_DTC_ARRAY_MASK)
							continue;
						/* FIXME: continue to search here instead of below? */
					}
					ret = cursub->getfunc (camera, &widget, cursub, &dpd);
					if ((ret == GP_OK) && (dpd.GetSet == PTP_DPGS_Get))
						gp_widget_set_readonly (widget, 1);
					ptp_free_devicepropdesc(&dpd);

					if (ret != GP_OK) {
						/* the type might not have matched, try the next */
						GP_LOG_E ("Widget get of property '%s' failed, trying to see if we have another...", cursub->label);
						nrofsetprops--;
						continue;
					}
					if (mode == MODE_SINGLE_GET) {
						*outwidget = widget;
						free (setprops);
						return GP_OK;
					}
				} else {
					/* if it is a OPC, check for its presence. Otherwise just create the widget. */
					if (	((cursub->type & 0x7000) != 0x1000) ||
						 ptp_operation_issupported(params, cursub->type)
					) {
						if ((mode == MODE_SINGLE_GET) && !_confname_matches (confname, menus[menuno].name, cursub->name))
							continue;
						if (mode == MODE_LIST) {
							gp_list_append (list, cursub->name, NULL);
							continue;
						}

						GP_LOG_D ("Getting function prop '%s' / 0x%04x", cursub->label, cursub->type );
						ret = cursub->getfunc (camera, &widget, cursub, NULL);
						if (ret == GP_OK && cursub->putfunc == _put_None) {
							gp_widget_set_readonly(widget, 1);
						}
						if (mode == MODE_SINGLE_GET) {
							if (ret != GP_OK) {
								free (setprops);
								return ret;
							}
							*outwidget = widget;
							free (setprops);
							return GP_OK;
						}
					} else
						continue;
				}
				if (ret != GP_OK) {
					GP_LOG_D ("Failed to parse value of property '%s' / 0x%04x: error code %d", cursub->label, cursub->propid, ret);
					continue;
				}
				if (mode == MODE_GET)
					gp_widget_append (section, widget);
				continue;
			}
			/* Canon EOS special handling */
			if (have_eos_prop(params,cursub->vendorid,cursub->propid)) {
				PTPDevicePropDesc	dpd;

				if ((mode == MODE_SINGLE_GET) && !_confname_matches (confname, menus[menuno].name, cursub->name))
					continue;
				if (mode == MODE_LIST) {
					gp_list_append (list, cursub->name, NULL);
					continue;
				}
				GP_LOG_D ("Getting property '%s' / 0x%04x", cursub->label, cursub->propid );
				memset(&dpd,0,sizeof(dpd));
				ptp_canon_eos_getdevicepropdesc (params,cursub->propid, &dpd);
				ret = cursub->getfunc (camera, &widget, cursub, &dpd);
				ptp_free_devicepropdesc(&dpd);
				if (ret != GP_OK) {
					GP_LOG_D ("Failed to parse value of property '%s' / 0x%04x: error code %d", cursub->label, cursub->propid, ret);
					continue;
				}
				if (cursub->putfunc == _put_None) {
					gp_widget_set_readonly(widget, 1);
				}
				if (mode == MODE_SINGLE_GET) {
					*outwidget = widget;
					free (setprops);
					return GP_OK;
				}
				if (mode == MODE_GET)
					gp_widget_append (section, widget);
				continue;
			}
			/* Sigma FP special handling */
			if (have_sigma_prop(params,cursub->vendorid,cursub->propid)) {
				PTPDevicePropDesc	dpd;

				if ((mode == MODE_SINGLE_GET) && !_confname_matches (confname, menus[menuno].name, cursub->name))
					continue;
				if (mode == MODE_LIST) {
					gp_list_append (list, cursub->name, NULL);
					continue;
				}
				GP_LOG_D ("Getting property '%s' / 0x%04x", cursub->label, cursub->propid );
				memset(&dpd,0,sizeof(dpd));
				ret = cursub->getfunc (camera, &widget, cursub, &dpd);
				if (ret != GP_OK) {
					GP_LOG_D ("Failed to parse value of property '%s' / 0x%04x: error code %d", cursub->label, cursub->propid, ret);
					continue;
				}
				if (cursub->putfunc == _put_None) {
					gp_widget_set_readonly(widget, 1);
				}
				if (mode == MODE_SINGLE_GET) {
					*outwidget = widget;
					free (setprops);
					return GP_OK;
				}
				if (mode == MODE_GET)
					gp_widget_append (section, widget);
				continue;
			}
		}
	}

	if (!params->deviceinfo.DeviceProps_len) {
		free (setprops);
		return GP_OK;
	}

	if (mode == MODE_GET) {
		/* Last menu is "Other", a generic property fallback window. */
		gp_widget_new (GP_WIDGET_SECTION, _("Other PTP Device Properties"), &section);
		gp_widget_set_name (section, "other");
		gp_widget_append (window, section);
	}

	for (i=0;i<params->deviceinfo.DeviceProps_len;i++) {
		uint16_t		propid = params->deviceinfo.DeviceProps[i];
		char			buf[21], *label;
		PTPDevicePropDesc	dpd;
		CameraWidgetType	type;

#if 0 /* enable this for suppression of generic properties for already decoded ones */
		int j;

		for (j=0;j<nrofsetprops;j++)
			if (setprops[j] == propid)
				break;
		if (j<nrofsetprops) {
			GP_LOG_D ("Property 0x%04x already handled before, skipping.", propid );
			continue;
		}
#endif

		sprintf(buf,"%04x", propid);
		if ((mode == MODE_SINGLE_GET) && !_confname_matches (confname, "other", buf))
			continue;
		if (mode == MODE_LIST) {
			gp_list_append (list, buf, NULL);
			continue;
		}

		ret = ptp_generic_getdevicepropdesc (params,propid,&dpd);
		if (ret != PTP_RC_OK)
			continue;

		label = (char*)ptp_get_property_description(params, propid);
		if (!label) {
			sprintf (buf, N_("PTP Property 0x%04x"), propid);
			label = buf;
		}
		switch (dpd.FormFlag) {
		case PTP_DPFF_None:
			type = GP_WIDGET_TEXT;
			break;
		case PTP_DPFF_Range:
			type = GP_WIDGET_RANGE;
			switch (dpd.DataType) {
			/* simple ranges might just be enumerations */
#define X(dtc,val) 							\
			case dtc: 					\
				if (	((dpd.FORM.Range.MaxValue.val - dpd.FORM.Range.MinValue.val) < 128) &&	\
					(dpd.FORM.Range.StepSize.val == 1)) {						\
					type = GP_WIDGET_MENU;								\
				} \
				break;

		X(PTP_DTC_INT8,i8)
		X(PTP_DTC_UINT8,u8)
		X(PTP_DTC_INT16,i16)
		X(PTP_DTC_UINT16,u16)
		X(PTP_DTC_INT32,i32)
		X(PTP_DTC_UINT32,u32)
#undef X
			default:break;
			}
			break;
		case PTP_DPFF_Enumeration:
			if (pentax_empty_ci_enum (params, &dpd)) {
				type = GP_WIDGET_TEXT;
				dpd.GetSet = PTP_DPGS_Get;
			} else
				type = GP_WIDGET_MENU;
			break;
		default:
			type = GP_WIDGET_TEXT;
			break;
		}
		gp_widget_new (type, _(label), &widget);
		sprintf(buf,"%04x", propid);
		gp_widget_set_name (widget, buf);
		switch (dpd.FormFlag) {
		case PTP_DPFF_None: break;
		case PTP_DPFF_Range:
			switch (dpd.DataType) {
#define X(dtc,val,vartype,format) 										\
			case dtc: 								\
				if (type == GP_WIDGET_RANGE) {					\
					gp_widget_set_range ( widget, (float) dpd.FORM.Range.MinValue.val, (float) dpd.FORM.Range.MaxValue.val, (float) dpd.FORM.Range.StepSize.val);\
				} else {							\
					vartype k;							\
					for (k=dpd.FORM.Range.MinValue.val;k<=dpd.FORM.Range.MaxValue.val;k+=dpd.FORM.Range.StepSize.val) { \
						sprintf (buf, #format, k); 			\
						gp_widget_add_choice (widget, buf);		\
						if (dpd.FORM.Range.StepSize.val == 0) break;	\
					}							\
				} 								\
				break;

		X(PTP_DTC_INT8,i8,int8_t,%d)
		X(PTP_DTC_UINT8,u8,uint8_t,%u)
		X(PTP_DTC_INT16,i16,int16_t,%d)
		X(PTP_DTC_UINT16,u16,uint16_t,%u)
		X(PTP_DTC_INT32,i32,int32_t,%d)
		X(PTP_DTC_UINT32,u32,uint32_t,%u)
		X(PTP_DTC_INT64,i64,int64_t,%ld)
		X(PTP_DTC_UINT64,u64,uint64_t,%lu)
#undef X
			default:break;
			}
			break;
		case PTP_DPFF_Enumeration:
			switch (dpd.DataType) {
#define X(dtc,val,fmt) 									\
			case dtc: { 							\
				int k;							\
				for (k=0;k<dpd.FORM.Enum.NumberOfValues;k++) {		\
					sprintf (buf, fmt, dpd.FORM.Enum.SupportedValue[k].val); \
					gp_widget_add_choice (widget, buf);		\
				}							\
				break;							\
			}

		X(PTP_DTC_INT8,i8,"%d")
		X(PTP_DTC_UINT8,u8,"%d")
		X(PTP_DTC_INT16,i16,"%d")
		X(PTP_DTC_UINT16,u16,"%d")
		X(PTP_DTC_INT32,i32,"%d")
		X(PTP_DTC_UINT32,u32,"%d")
		X(PTP_DTC_INT64,i64,"%ld")
		X(PTP_DTC_UINT64,u64,"%ld")
#undef X
			case PTP_DTC_STR: {
				int k;
				for (k=0;k<dpd.FORM.Enum.NumberOfValues;k++)
					gp_widget_add_choice (widget, dpd.FORM.Enum.SupportedValue[k].str);
				break;
			}
			default:break;
			}
			break;
		}
		switch (dpd.DataType) {
#define X(dtc,val,fmt) 							\
		case dtc:						\
			if (type == GP_WIDGET_RANGE) {			\
				float f = dpd.CurrentValue.val;		\
				gp_widget_set_value (widget, &f);	\
			} else {					\
				sprintf (buf, fmt, dpd.CurrentValue.val);	\
				gp_widget_set_value (widget, buf);	\
			}\
			break;

		X(PTP_DTC_INT8,i8,"%d")
		X(PTP_DTC_UINT8,u8,"%d")
		X(PTP_DTC_INT16,i16,"%d")
		X(PTP_DTC_UINT16,u16,"%d")
		X(PTP_DTC_INT32,i32,"%d")
		X(PTP_DTC_UINT32,u32,"%d")
		X(PTP_DTC_INT64,i64,"%ld")
		X(PTP_DTC_UINT64,u64,"%ld")
#undef X
		case PTP_DTC_STR:
			/* only set string if we have a string based widget */
			if ((type == GP_WIDGET_TEXT) || (type == GP_WIDGET_MENU) || (type == GP_WIDGET_RADIO))
				gp_widget_set_value (widget, dpd.CurrentValue.str);
			break;
		default:
			break;
		}
		if (dpd.GetSet == PTP_DPGS_Get)
			gp_widget_set_readonly (widget, 1);
		ptp_free_devicepropdesc(&dpd);
		if (mode == MODE_GET)
			gp_widget_append (section, widget);
		if (mode == MODE_SINGLE_GET) {
			*outwidget = widget;
			free (setprops);
			return GP_OK;
		}
	}
	free (setprops);
	if (mode == MODE_SINGLE_GET) {
		/* if we get here, we have not found anything */
		/*gp_context_error (context, _("Property '%s' not found."), confname);*/
		return GP_ERROR_BAD_PARAMETERS;
	}
	return GP_OK;
}

int
camera_get_config (Camera *camera, CameraWidget **window, GPContext *context)
{
	return _get_config (camera, NULL, window, NULL, context);
}

int
camera_list_config (Camera *camera, CameraList *list, GPContext *context)
{
	return _get_config (camera, NULL, NULL, list, context);
}

int
camera_get_single_config (Camera *camera, const char *confname, CameraWidget **widget, GPContext *context)
{
	return _get_config (camera, confname, widget, NULL, context);
}

static int
_has_better_matching_property(unsigned int menuno, unsigned int submenuno, PTPDevicePropDesc* dpd, CameraAbilities* ab,
	const char* confname, CameraWidget* subwindow)
{
	CameraWidget	*section, *widget;
	int		ret;
	uint32_t	propid = dpd->DevicePropCode;
	enum {
		MODE_SET, MODE_SINGLE_SET
	} mode = MODE_SET;

	if (confname) mode = MODE_SINGLE_SET;
	for (; menuno < ARRAYSIZE(menus) ; menuno++ )
	{
		if (mode == MODE_SET) {
			ret = gp_widget_get_child_by_label (subwindow, _(menus[menuno].label), &section);
			if (ret != GP_OK)
				continue;
		}

		if ((menus[menuno].usb_vendorid != 0) && (ab->port == GP_PORT_USB)) {
			if (menus[menuno].usb_vendorid != ab->usb_vendor)
				continue;
			if (	menus[menuno].usb_productid &&
				(menus[menuno].usb_productid != ab->usb_product)
			)
				continue;
		}

		if (!menus[menuno].submenus)
		{
			continue;
		}

		/* Standard menu with submenus */
		for (; menus[menuno].submenus[submenuno].label ; submenuno++ ) {
			struct submenu *cursub = menus[menuno].submenus+submenuno;

			if (mode == MODE_SET) {
				ret = gp_widget_get_child_by_label (section, _(cursub->label), &widget);
				if (ret != GP_OK)
					continue;

				if (!gp_widget_changed (widget))
					continue;
			}

			if (	propid == cursub->propid ||
				((cursub->propid == 0) && cursub->type == propid)) {
				if ((mode == MODE_SINGLE_SET) && !_confname_matches (confname, menus[menuno].name, cursub->name))
					continue;

				if (cursub->type == dpd->DataType)
				{
					GP_LOG_E ("Found better match for prop 0x%04x  menu name: %s vendor: 0x%04x",
						propid, cursub->name, cursub->vendorid);
					return 1;
				}
			}

		}
		submenuno = 0;
	}

	return 0;
}

static int
_set_config (Camera *camera, const char *confname, CameraWidget *window, GPContext *context)
{
	CameraWidget	*section, *widget = window, *subwindow;
	uint16_t	ret_ptp;
	unsigned int	menuno, submenuno;
	int		ret;
	PTPParams	*params = &camera->pl->params;
	PTPPropValue	propval;
	unsigned int	i;
	CameraAbilities	ab;
	enum {
		MODE_SET, MODE_SINGLE_SET
	} mode = MODE_SET;

	if (confname) mode = MODE_SINGLE_SET;

	SET_CONTEXT(camera, context);
	memset (&ab, 0, sizeof(ab));
	gp_camera_get_abilities (camera, &ab);

	camera->pl->checkevents = TRUE;
	if (	(params->deviceinfo.VendorExtensionID == PTP_VENDOR_CANON) &&
		(ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteRelease) ||
		 ptp_operation_issupported(params, PTP_OC_CANON_EOS_RemoteReleaseOn)
		)
	) {
		if (!params->eos_captureenabled)
			camera_prepare_capture (camera, context);
		ptp_check_eos_events (params);
	}

	if (mode == MODE_SET)
		CR (gp_widget_get_child_by_label (window, _("Camera and Driver Configuration"), &subwindow));
	for (menuno = 0; menuno < ARRAYSIZE(menus) ; menuno++ ) {
		if (mode == MODE_SET) {
			ret = gp_widget_get_child_by_label (subwindow, _(menus[menuno].label), &section);
			if (ret != GP_OK)
				continue;
		}

		if (!menus[menuno].submenus) { /* Custom menu */
			if (mode == MODE_SET)
				menus[menuno].putfunc(camera, section);
			continue;
		}
		if ((menus[menuno].usb_vendorid != 0) && (ab.port == GP_PORT_USB)) {
			if (menus[menuno].usb_vendorid != ab.usb_vendor)
				continue;
			if (	menus[menuno].usb_productid &&
				(menus[menuno].usb_productid != ab.usb_product)
			)
				continue;
			GP_LOG_D ("usb vendor/product specific path entered");
		}

		/* Standard menu with submenus */
		for (submenuno = 0; menus[menuno].submenus[submenuno].label ; submenuno++ ) {
			struct submenu *cursub = menus[menuno].submenus+submenuno;
			int alreadyset = 0;

			ret = GP_OK;
			if (mode == MODE_SET) {
				ret = gp_widget_get_child_by_label (section, _(cursub->label), &widget);
				if (ret != GP_OK)
					continue;

				if (!gp_widget_changed (widget))
					continue;
			}

			if (have_config_entry (camera, cursub)) {
				if ((mode == MODE_SINGLE_SET) && !_confname_matches (confname, menus[menuno].name, cursub->name))
					continue;

				GP_LOG_D ("Setting property '%s' / 0x%04x", cursub->label, cursub->propid );
				if (	((cursub->propid & 0x7000) == 0x5000) ||
					(NIKON_1(params) && ((cursub->propid & 0xf000) == 0xf000))
				){
					PTPDevicePropDesc dpd;

					memset(&dpd,0,sizeof(dpd));
					memset(&propval,0,sizeof(propval));

					C_PTP (ptp_generic_getdevicepropdesc(params,cursub->propid,&dpd));
					if (cursub->type != dpd.DataType) {
						GP_LOG_E ("Type of property '%s' expected: 0x%04x got: 0x%04x", cursub->label, cursub->type, dpd.DataType );
						/* str is incompatible to all others */
						if ((PTP_DTC_STR == cursub->type) || (PTP_DTC_STR == dpd.DataType))
							continue;
						/* array is not compatible to non-array */
						if (((cursub->type ^ dpd.DataType) & PTP_DTC_ARRAY_MASK) == PTP_DTC_ARRAY_MASK)
							continue;
						/* check rest of menu for a better item matching this property, if a
						 * better match is found skip this one */
						if (_has_better_matching_property(menuno, submenuno, &dpd, &ab, confname, subwindow)) {
							GP_LOG_D ("Better matching property found, skipping...");
							continue;
						}
					}
					if (dpd.GetSet == PTP_DPGS_GetSet) {
						ret = cursub->putfunc (camera, widget, &propval, &dpd, &alreadyset);
					} else {
						gp_context_error (context, _("Sorry, the property '%s' / 0x%04x is currently read-only."), _(cursub->label), cursub->propid);
						ret = GP_ERROR_NOT_SUPPORTED;
					}
					if (ret == GP_OK) {
						if (!alreadyset) {
							ret_ptp = LOG_ON_PTP_E (ptp_generic_setdevicepropvalue (params, cursub->propid, &propval, cursub->type));
							if (ret_ptp != PTP_RC_OK) {
								gp_context_error (context, _("The property '%s' / 0x%04x was not set (0x%04x: %s)"),
										  _(cursub->label), cursub->propid, ret_ptp, _(ptp_strerror(ret_ptp, params->deviceinfo.VendorExtensionID)));
								ret = translate_ptp_result (ret_ptp);
							}
						}
						ptp_free_propvalue (cursub->type, &propval);
					}
					ptp_free_devicepropdesc(&dpd);
					if (ret != GP_OK) {
						continue; /* see if we have another match */
					}
				} else {
					ret = cursub->putfunc (camera, widget, NULL, NULL, NULL);
					if (ret < GP_OK && cursub->getfunc == _get_Pentax_DirectEV)
						return ret;
				}
				gp_widget_set_changed (widget, FALSE); /* clear flag */
				if (mode == MODE_SINGLE_SET)
					return ret;
			}
			/* Canon EOS special handling */
			if (have_eos_prop(params,cursub->vendorid,cursub->propid)) {
				PTPDevicePropDesc	dpd;

				if ((mode == MODE_SINGLE_SET) && !_confname_matches (confname, menus[menuno].name, cursub->name))
					continue;
				if ((cursub->propid & 0x7000) == 0x5000) {
					GP_LOG_D ("Setting property '%s' / 0x%04x", cursub->label, cursub->propid);
					memset(&dpd,0,sizeof(dpd));
					ptp_canon_eos_getdevicepropdesc (params,cursub->propid, &dpd);
					ret = cursub->putfunc (camera, widget, &propval, &dpd, &alreadyset);
					if (ret == GP_OK) {
						if (!alreadyset) {
							ret_ptp = LOG_ON_PTP_E (ptp_canon_eos_setdevicepropvalue (params, cursub->propid, &propval, cursub->type));
							if (ret_ptp != PTP_RC_OK) {
								gp_context_error (context, _("The property '%s' / 0x%04x was not set (0x%04x: %s)."),
										  _(cursub->label), cursub->propid, ret_ptp, _(ptp_strerror(ret_ptp, params->deviceinfo.VendorExtensionID)));
								ret = translate_ptp_result (ret_ptp);
							}
						}
						ptp_free_propvalue(cursub->type, &propval);
					} else
						gp_context_error (context, _("Parsing the value of widget '%s' / 0x%04x failed with %d."), _(cursub->label), cursub->propid, ret);
					ptp_free_devicepropdesc(&dpd);
				} else {
					GP_LOG_D ("Setting virtual property '%s' / 0x%04x", cursub->label, cursub->propid);
					/* if it is a OPC, check for its presence. Otherwise just use the widget. */
					if (	((cursub->type & 0x7000) != 0x1000) ||
						 ptp_operation_issupported(params, cursub->type)
					)
						ret = cursub->putfunc (camera, widget, &propval, &dpd, &alreadyset);
					else
						continue;
				}
				gp_widget_set_changed (widget, FALSE); /* clear flag */
				if (mode == MODE_SINGLE_SET)
					return ret;
			}
			/* Sigma FP special handling */
			if (have_sigma_prop(params,cursub->vendorid,cursub->propid)) {
				PTPDevicePropDesc	dpd; /* fake, unused here for now */

				if ((mode == MODE_SINGLE_SET) && !_confname_matches (confname, menus[menuno].name, cursub->name))
					continue;
				gp_widget_set_changed (widget, FALSE); /* clear flag */
				GP_LOG_D ("Setting property '%s' / 0x%04x", cursub->label, cursub->propid);
				memset(&dpd,0,sizeof(dpd));
				ret = cursub->putfunc (camera, widget, &propval, &dpd, &alreadyset);
				if (ret != GP_OK)
					gp_context_error (context, _("Parsing the value of widget '%s' / 0x%04x failed with %d."), _(cursub->label), cursub->propid, ret);
				if (mode == MODE_SINGLE_SET)
					return ret;
			}
			if (ret != GP_OK)
				return ret;
		}
	}
	if (!params->deviceinfo.DeviceProps_len)
		return GP_OK;

	if (mode == MODE_SET)
		CR (gp_widget_get_child_by_label (subwindow, _("Other PTP Device Properties"), &section));
	/* Generic property setter */
	for (i=0;i<params->deviceinfo.DeviceProps_len;i++) {
		uint16_t		propid = params->deviceinfo.DeviceProps[i];
		CameraWidgetType	type;
		char			buf[20], *label, *xval;
		PTPDevicePropDesc	dpd;

		if (mode == MODE_SINGLE_SET) {
			sprintf(buf,"%04x", propid);
			if (!_confname_matches (confname, "other", buf))
				continue;
		}
		label = (char*)ptp_get_property_description(params, propid);
		if (!label) {
			sprintf (buf, N_("PTP Property 0x%04x"), propid);
			label = buf;
		}
		if (mode == MODE_SET) {
			ret = gp_widget_get_child_by_label (section, _(label), &widget);
			if (ret != GP_OK)
				continue;
			if (!gp_widget_changed (widget))
				continue;
			gp_widget_set_changed (widget, FALSE);
		}

		gp_widget_get_type (widget, &type);

		memset (&dpd,0,sizeof(dpd));
		memset (&propval,0,sizeof(propval));
		ret = ptp_generic_getdevicepropdesc (params,propid,&dpd);
		if (ret != PTP_RC_OK)
			continue;
		if (pentax_empty_ci_enum (params, &dpd)) {
			ptp_free_devicepropdesc (&dpd);
			return GP_ERROR_NOT_SUPPORTED;
		}
		if (dpd.GetSet != PTP_DPGS_GetSet) {
			gp_context_error (context, _("Sorry, the property '%s' / 0x%04x is currently read-only."), _(label), propid);
			return GP_ERROR_NOT_SUPPORTED;
		}

		switch (dpd.DataType) {
#define X(dtc,val) 							\
		case dtc:						\
			if (type == GP_WIDGET_RANGE) {			\
				float f;				\
				gp_widget_get_value (widget, &f);	\
				propval.val = f;			\
			} else {					\
				long x;					\
				ret = gp_widget_get_value (widget, &xval);	\
				sscanf (xval, "%ld", &x);		\
				propval.val = x;			\
			}\
			break;

		X(PTP_DTC_INT8,i8)
		X(PTP_DTC_UINT8,u8)
		X(PTP_DTC_INT16,i16)
		X(PTP_DTC_UINT16,u16)
		X(PTP_DTC_INT32,i32)
		X(PTP_DTC_UINT32,u32)
		X(PTP_DTC_INT64,i64)
		X(PTP_DTC_UINT64,u64)
#undef X
		case PTP_DTC_STR: {
			char *val;
			gp_widget_get_value (widget, &val);
			C_MEM (propval.str = strdup(val));
			break;
		}
		default:
			break;
		}

		/* TODO: ret is ignored here, this is inconsistent with the code above */
		ret = LOG_ON_PTP_E (ptp_generic_setdevicepropvalue (params, propid, &propval, dpd.DataType));
		if (ret != PTP_RC_OK) {
			gp_context_error (context, _("The property '%s' / 0x%04x was not set (0x%04x: %s)."),
					  _(label), propid, ret, _(ptp_strerror(ret, params->deviceinfo.VendorExtensionID)));
			ret = GP_ERROR;
		}
		ptp_free_propvalue (dpd.DataType, &propval);
		ptp_free_devicepropdesc (&dpd);
		if (mode == MODE_SINGLE_SET)
			return GP_OK;
	}
	if (mode == MODE_SINGLE_SET) {
		/* if we get here, we have not found anything */
		gp_context_error (context, _("Property '%s' not found."), confname);
		return GP_ERROR_BAD_PARAMETERS;
	}
	return GP_OK;
}

int
camera_set_config (Camera *camera, CameraWidget *window, GPContext *context)
{
	return _set_config (camera, NULL, window, context);
}

int
camera_set_single_config (Camera *camera, const char *confname, CameraWidget *widget, GPContext *context)
{
	return _set_config (camera, confname, widget, context);
}

int
camera_lookup_by_property(Camera *camera, PTPDevicePropDesc *dpd, char **name, char **content, GPContext *context)
{
	unsigned int	menuno, submenuno;
	int 		ret;
	PTPParams	*params = &camera->pl->params;
	CameraAbilities	ab;
	uint32_t	propid = dpd->DevicePropCode;
	CameraWidget	*widget;

	*name = NULL;
	*content = NULL;

	SET_CONTEXT(camera, context);

	memset (&ab, 0, sizeof(ab));
	gp_camera_get_abilities (camera, &ab);

	for (menuno = 0; menuno < ARRAYSIZE(menus) ; menuno++ ) {
		if (!menus[menuno].submenus) { /* Custom menu ... not exposed to by-property method */
			continue;
		}
		if ((menus[menuno].usb_vendorid != 0) && (ab.port == GP_PORT_USB)) {
			if (menus[menuno].usb_vendorid != ab.usb_vendor)
				continue;
			if (	menus[menuno].usb_productid &&
				(menus[menuno].usb_productid != ab.usb_product)
			)
				continue;
			GP_LOG_D ("usb vendor/product specific path entered");
		}

		for (submenuno = 0; menus[menuno].submenus[submenuno].name ; submenuno++ ) {
			struct submenu		*cursub = menus[menuno].submenus+submenuno;
			CameraWidgetType	type;

			widget = NULL;

			if (	(cursub->propid == propid) &&
				have_prop(camera,cursub->vendorid,cursub->propid)
			) {

				/* ok, looking good */
				if (	((cursub->propid & 0x7000) == 0x5000) ||
					(NIKON_1(params) && ((cursub->propid & 0xf000) == 0xf000))
				) {
					GP_LOG_D ("Getting table based PTP property '%s' / 0x%04x", cursub->label, cursub->propid );
					if (cursub->type != dpd->DataType) {
						GP_LOG_E ("Type of property '%s' expected: 0x%04x got: 0x%04x", cursub->label, cursub->type, dpd->DataType );
						/* str is incompatible to all others */
						if ((PTP_DTC_STR == cursub->type) || (PTP_DTC_STR == dpd->DataType))
							continue;
						/* array is not compatible to non-array */
						if (((cursub->type ^ dpd->DataType) & PTP_DTC_ARRAY_MASK) == PTP_DTC_ARRAY_MASK)
							continue;
						/* FIXME: continue to search here instead of below? */
						continue;
					}
					ret = cursub->getfunc (camera, &widget, cursub, dpd);

					if (ret != GP_OK) {
						/* the type might not have matched, try the next */
						GP_LOG_E ("Widget get of property '%s' failed, trying to see if we have another...", cursub->label);
						continue;
					}
					CR (gp_widget_get_name (widget, (const char**)name));
					C_MEM (*name = strdup(*name?*name:"<null>"));
					CR (gp_widget_get_type (widget, &type));
					switch (type) {
					case GP_WIDGET_RADIO:
					case GP_WIDGET_MENU:
					case GP_WIDGET_TEXT: {
						char *val;
						CR (gp_widget_get_value (widget, &val));
						C_MEM (*content = strdup(val?val:"<null>"));
						break;
					}
					case GP_WIDGET_RANGE: {
						float fval;
						CR (gp_widget_get_value (widget, &fval));
						*content = aprintf("%f", fval);
						break;
					}
					default:
						C_MEM (*content = strdup("Unhandled type"));
						/* FIXME: decode value ... ? date? toggle? */
						break;
					}
					gp_widget_free (widget);
					return GP_OK;
				}
				continue;
			}
			/* Canon EOS special handling */
			if (	(cursub->propid == propid) &&
				have_eos_prop(params,cursub->vendorid,cursub->propid)
			) {
				GP_LOG_D ("Getting EOS property '%s' / 0x%04x", cursub->label, cursub->propid );
				ret = cursub->getfunc (camera, &widget, cursub, dpd);
				if (ret != GP_OK) {
					GP_LOG_D ("Failed to parse value of property '%s' / 0x%04x: error code %d", cursub->label, cursub->propid, ret);
					continue;
				}
				CR (gp_widget_get_name (widget, (const char**)name));
				C_MEM (*name = strdup(*name));
				CR (gp_widget_get_type (widget, &type));
				switch (type) {
				case GP_WIDGET_RADIO:
				case GP_WIDGET_MENU:
				case GP_WIDGET_TEXT: {
					char *val;
					CR (gp_widget_get_value (widget, &val));
					if (val != NULL)
						C_MEM (*content = strdup(val));
					else
						C_MEM (*content = strdup("<null>"));
					break;
				}
				case GP_WIDGET_RANGE: {
					float fval;
					CR (gp_widget_get_value (widget, &fval));
					*content = aprintf("%f", fval);
					break;
				}
				default:
					C_MEM (*content = strdup("Unhandled type"));
					/* FIXME: decode value ... ? date? toggle? */
					break;
				}
				gp_widget_free (widget);
				return GP_OK;
			}
			/* Sigma FP special handling */
			if (	(cursub->propid == propid) &&
				have_sigma_prop(params,cursub->vendorid,cursub->propid)
			) {
				GP_LOG_D ("Getting Sigma property '%s' / 0x%04x", cursub->label, cursub->propid );
				ret = cursub->getfunc (camera, &widget, cursub, dpd);
				if (ret != GP_OK) {
					GP_LOG_D ("Failed to parse value of property '%s' / 0x%04x: error code %d", cursub->label, cursub->propid, ret);
					continue;
				}
				CR (gp_widget_get_name (widget, (const char**)name));
				C_MEM (*name = strdup(*name));
				CR (gp_widget_get_type (widget, &type));
				switch (type) {
				case GP_WIDGET_RADIO:
				case GP_WIDGET_MENU:
				case GP_WIDGET_TEXT: {
					char *val;
					CR (gp_widget_get_value (widget, &val));
					C_MEM (*content = strdup(val?val:"NULL"));
					break;
				}
				case GP_WIDGET_RANGE: {
					float fval;
					CR (gp_widget_get_value (widget, &fval));
					*content = aprintf("%f", fval);
					break;
				}
				default:
					C_MEM (*content = strdup("Unhandled type"));
					/* FIXME: decode value ... ? date? toggle? */
					break;
				}
				gp_widget_free (widget);
				return GP_OK;
			}
		}
	}

	if (have_prop(camera, params->deviceinfo.VendorExtensionID, propid)) {
		const char *label;

		GP_LOG_D ("Getting generic PTP property 0x%04x", propid );

		label = ptp_get_property_description(params, propid);
		*name = label ? strdup(label) : aprintf (N_("PTP Property 0x%04x"), propid);

		switch (dpd->DataType) {
#define X(dtc,val,fmt) 							\
		case dtc:						\
			*content = aprintf (fmt, dpd->CurrentValue.val);\
			return GP_OK;					\

		X(PTP_DTC_INT8,i8,"%d")
		X(PTP_DTC_UINT8,u8,"%d")
		X(PTP_DTC_INT16,i16,"%d")
		X(PTP_DTC_UINT16,u16,"%d")
		X(PTP_DTC_INT32,i32,"%d")
		X(PTP_DTC_UINT32,u32,"%d")
		X(PTP_DTC_INT64,i64,"%ld")
		X(PTP_DTC_UINT64,u64,"%ld")
#undef X
		case PTP_DTC_STR:
			C_MEM (*content = strdup (dpd->CurrentValue.str?dpd->CurrentValue.str:"<null>"));
			return GP_OK;
		default:
			*content = aprintf("Unknown type 0x%04x", dpd->DataType);
			return GP_OK;
		}
	}
	/* not found */
	return GP_ERROR_BAD_PARAMETERS;
}

int
camera_keep_device_on(Camera *camera)
{
	PTPParams *params = &camera->pl->params;

	if (ptp_operation_issupported(params, PTP_OC_CANON_EOS_KeepDeviceOn)) {
		/* GP_LOG_D("time since last ping: %dms", time_since(params->starttime)); */
		/* use params->starttime which is not used for EOS devices otherwise to
		 * ping the EOS about every 10s. Interestingly, the EOS R8 has an Auto Power Off
		 * timer that can be set to 15s minimum but it does not power off for at least
		 * several minutes while still connected to USB, even without any traffic. */
		if (time_since(params->starttime) > 10 * 1000) {
			C_PTP (ptp_canon_eos_keepdeviceon (params));
			params->starttime = time_now();
		}
	}
	return GP_OK;
}
