// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Logging shim for the shared jcidbus bindings (jcidbus/*.cpp): JCI_LOGC(fmt, ...).
// navigation_hud_svc builds with -DNH_JCI (nh_logf); the .so uses cphud/log.h (LOGC).
#ifndef JCIDBUS_LOG_H
#define JCIDBUS_LOG_H

#ifdef NH_JCI
extern "C" void nh_logf(const char *fmt, ...);
#define JCI_LOGC(...) nh_logf(__VA_ARGS__)
#else
#include "../cphud/log.h"
#define JCI_LOGC(...) LOGC(__VA_ARGS__)
#endif

#endif
