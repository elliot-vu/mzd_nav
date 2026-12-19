// SPDX-License-Identifier: AGPL-3.0-or-later
//
// CarPlay -> HUD bridge for Mazda Connect (CMU150).
// Copyright (C) 2026 KID MIXER-MODER.
//
// Part of an AGPL-3.0 work - see NOTICE.md for full attribution.
//
// Self-resolving thunks for the OEM HUD setters (libjcivbsnaviclient).
// See jci_vbs_navi_client.h for the rationale and the hand-derived
// ABI, and jcidbus_thunk.h for the JCI_THUNK macro.

#define LOG_TAG "LIBJCIVBSNAVICLIENT"
#include "../jcidbus/jcidbus_log.h"

#include "jci_vbs_navi_client.h"
#include "../jcidbus/jcidbus_thunk.h"

#include <dlfcn.h>

namespace {

void *jci_open(const char *name, const char *abs1, const char *abs2)
{
	void *h = dlopen(name, RTLD_NOW | RTLD_GLOBAL);
	if (!h) h = dlopen(abs1, RTLD_NOW | RTLD_GLOBAL);
	if (!h) h = dlopen(abs2, RTLD_NOW | RTLD_GLOBAL);
	return h;
}

// Resolve one symbol by name. The OEM client lib is normally already
// resident (transitive DT_NEEDED via the lds-dbus client libs); we
// still dlopen it (RTLD_NOW|RTLD_GLOBAL, refcount bump) once so we
// don't depend on that incidental chain across firmware versions, and
// fall back to the global scope if the dlopen didn't take.
void *jci_sym(const char *name)
{
	static void *handle = jci_open("libjcivbsnaviclient.so", "/jci/lib/libjcivbsnaviclient.so",
	                               "/usr/lib/libjcivbsnaviclient.so");
	void *sym = dlsym(handle ? handle : RTLD_DEFAULT, name);
	if (sym == nullptr) {
		JCI_LOGC("jci: dlsym(%s) failed: %s", name, dlerror());
	}
	return sym;
}

} // namespace

JCI_THUNK(int, VBS_NAVI_SetHUDDisplayMsgReq,
          (void *conn, VbsNaviHudDisplay *disp, void *unused, void *cb, void *user),
          (conn, disp, unused, cb, user), -1)
JCI_THUNK(int, VBS_NAVI_TMC_SetHUD_Display_Msg2,
          (void *conn, VbsNaviHudMsg2 *msg2, void *unused, void *cb, void *user),
          (conn, msg2, unused, cb, user), -1)
JCI_THUNK(int, VBS_NAVI_GetHUDStatus,
          (void *conn, void *cb, void *user), (conn, cb, user), -1)
