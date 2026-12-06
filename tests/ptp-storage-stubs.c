/* Link-only stubs for the two PTP object-queries pentax_report_storage_info()
 * issues (#405, commit dc2848f84).
 *
 * pentax-utils.c gained those calls in #405. The standalone Pentax unit tests
 * compile pentax-utils.c directly and never link camlibs/ptp2/ptp.c, so before
 * this file existed the whole host build failed at link with
 * "undefined reference to `ptp_getstorageids'", taking down
 * test-pentax-session, test-pentax-bulb-action, test-pentax-reconcile and
 * test-pentax-utils together -- and making `ninja` / `meson compile` exit
 * non-zero for reasons unrelated to whatever a change actually touched.
 *
 * These tests do not exercise storage reporting, so the stubs are deliberately
 * inert rather than faking a card: ptp_getstorageids reports an empty list,
 * which sends pentax_report_storage_info() down its documented early-return
 * path (free_array + return 0) instead of inventing capacity numbers a test
 * might then assert against. A test that DOES want storage reporting should
 * supply its own fixture rather than edit this file, so the inertness here
 * stays visible.
 *
 * Same convention as the ptp_* mocks already inlined in
 * tests/test-pentax-camera-exit.c and tests/test-pentax-session.c; kept in one
 * file because four targets need the identical pair.
 */

#include "config.h"

#include <stdint.h>

#include "ptp.h"

uint16_t
ptp_getstorageids (PTPParams *params, PTPStorageIDs *storageids)
{
	if (!params || !storageids)
		return PTP_RC_GeneralError;
	/* len 0: the helper logs "body reports no storages" and returns 0. */
	array_init (storageids);
	return PTP_RC_OK;
}

uint16_t
ptp_getstorageinfo (PTPParams *params, uint32_t storageid,
	PTPStorageInfo *storageinfo)
{
	if (!params || !storageinfo)
		return PTP_RC_GeneralError;
	/* Unreachable while ptp_getstorageids reports len 0. Present so the link
	 * link succeeds and a future fixture can drive it. */
	return PTP_RC_GeneralError;
}
