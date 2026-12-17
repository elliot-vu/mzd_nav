// SPDX-License-Identifier: AGPL-3.0-or-later
//
// CarPlay -> HUD bridge for Mazda Connect (CMU150).
// Copyright (C) 2026 KID MIXER-MODER.
//
// Part of an AGPL-3.0 work - see NOTICE.md for full attribution.
//
// Self-resolving thunks for libjcidbus connection lifecycle.
// See libjcidbus.h for the rationale and the hand-derived ABI, and
// jcidbus_thunk.h for the JCI_THUNK / JCI_THUNK_VOID macros.

#define LOG_TAG "LIBJCIDBUS"
#include "jcidbus_log.h"

#include "libjcidbus.h"
#include "jcidbus_thunk.h"

#include <dlfcn.h>

namespace {

void *jci_open(const char *name, const char *abs1, const char *abs2)
{
	void *h = dlopen(name, RTLD_NOW | RTLD_GLOBAL);
	if (!h) h = dlopen(abs1, RTLD_NOW | RTLD_GLOBAL);
	if (!h) h = dlopen(abs2, RTLD_NOW | RTLD_GLOBAL);
	return h;
}

// Resolve one libjcidbus symbol by name. libjcidbus is a direct
// DT_NEEDED of blmjciaapa (always resident), but we still dlopen it
// once (RTLD_NOW|RTLD_GLOBAL, refcount bump) so resolution is robust
// regardless of how the process happens to be linked, and fall back
// to the global scope if the dlopen didn't take.
void *jci_sym(const char *name)
{
	static void *handle = jci_open("libjcidbus.so", "/jci/lib/libjcidbus.so", "/lib/libjcidbus.so");
	void *sym = dlsym(handle ? handle : RTLD_DEFAULT, name);
	if (sym == nullptr) {
		JCI_LOGC("jci: dlsym(%s) failed: %s", name, dlerror());
	}
	return sym;
}

} // namespace

JCI_THUNK(void *, JCIDBUS_conn_create,
          (void *error_cb, int reserved), (error_cb, reserved), nullptr)
JCI_THUNK(int, JCIDBUS_conn_connect,
          (void *conn, const char *name, int jcibus, void *reserved),
          (conn, name, jcibus, reserved), 0)
JCI_THUNK(int, JCIDBUS_worker_start, (void *conn), (conn), -1)
JCI_THUNK_VOID(JCIDBUS_worker_stop, (void *conn), (conn))
JCI_THUNK_VOID(JCIDBUS_conn_disconnect, (void *conn), (conn))
JCI_THUNK_VOID(JCIDBUS_conn_free, (void *conn), (conn))
