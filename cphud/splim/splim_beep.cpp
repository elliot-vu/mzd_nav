// SPDX-License-Identifier: AGPL-3.0-or-later
// Chỉ gọi từ thread engine (DbusConn tĩnh không khoá).
#include "splim_beep.h"
#include "dbus_wire.h"
#include <stdint.h>
#include <string.h>

namespace {
DbusConn g_hmi;
bool     g_hmi_init = false;
const char kHmiSock[] = "/tmp/dbus_hmi_socket";

bool ensure(SplimLog log)
{
    if (!g_hmi_init) { dbus_conn_init(&g_hmi, log); g_hmi_init = true; }
    if (g_hmi.fd >= 0) return true;
    return dbus_conn_open(&g_hmi, kHmiSock, 2) == 0;
}

bool send_beep()
{
    int32_t v = 2;                              // beep dài cyclic
    uint8_t body[4];
    memcpy(body, &v, 4);                        // little-endian
    return dbus_send_call(&g_hmi, "com.jci.audiosettings", "/com/jci/audiosettings",
                          "com.jci.audiosettings", "BLM_BeepPlay", "i", body, sizeof body, nullptr) == 0;
}
}

void splim_beep_overspeed(SplimLog log)
{
    if (!ensure(log)) return;
    if (send_beep()) return;
    dbus_conn_close(&g_hmi);                    // gửi lỗi -> nối lại 1 lần
    if (ensure(log)) send_beep();
}
