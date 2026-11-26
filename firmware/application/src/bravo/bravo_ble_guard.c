// BRAVO fork: BLE disconnect policy.
// On disconnect the upstream handler always starts a short sleep timer.
// Restarting advertising unconditionally lets a host reconnect while the
// System OFF path is already running, which derails shutdown. Re-advertise
// only when the device will stay awake anyway (USB power, active tag
// emulation or field generator); otherwise let it power off.
//
// Dalong "disable sleep permanent" (cmd 6061) overrides shutdown: the
// device stays advertising and the caller skips its sleep timer.

#include "bravo_ble_guard.h"
#include "bravo_compat.h"
#include "ble_main.h"
#include "tag_emulation.h"
#include "nrfx_power.h"
#include "syssleep.h"

// Defined as a global in app_main.c (upstream already exposes it).
extern volatile bool m_is_field_on;

bool bravo_ble_on_disconnected(void) {
    // 用户通过按键主动关了 BLE：断连后不自动重开广播（防止系统伙伴服务回连），
    // 返回 false 让上游启动 sleep timer 正常休眠。
    if (bravo_compat_ble_user_off()) {
        return false;
    }
    if (bravo_compat_sleep_blocked()) {
        advertising_start(false);
        return true;
    }
    // 围栏扩展（PartnerAgent）会话结束：继续广播，按按键唤醒的正常休眠周期走，
    // 让系统伙伴服务还能发现设备；立即关机会让系统扫描扑空，触发反复重连。
    // 用时间窗而非一次性标记：PA 断开后系统会立刻自动重连一条链路，
    // 那条链路的断开同样必须按围栏会话处理
    if (bravo_compat_take_fence_session() || bravo_compat_fence_session_recent()) {
        // 围栏/PA 会话：继续广播并保持唤醒，由用户按键关机（SettingsButtonShutdown）。
        // 不自动休眠：设备一旦睡下，系统伙伴服务的扫描会超时并进入 10 分钟抑制，
        // 抑制期内再按键也不会拉起扩展，表现为“PA 不连接”。
        advertising_start(false);
        return true;
    }
    if (nrfx_power_usbstatus_get() != NRFX_POWER_USB_STATE_DISCONNECTED ||
            g_is_tag_emulating || m_is_field_on) {
        advertising_start(false);
    }
    return false;
}
