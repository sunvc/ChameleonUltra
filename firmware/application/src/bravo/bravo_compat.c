// BRAVO fork: dalong/Nolet app 6000-range command compatibility.
//
// Sources: Nolet companion app bundle (chameleonCommands.js,
// chameleonUltraAdapter.js). The app speaks the same Proxgrind frame
// transport; the command IDs and payload formats here match that bundle.
// Paywall commands store data without enforcing any restriction, and the
// trial counter reports unlimited.

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "app_status.h"
#include "app_cmd.h"
#include "app_timer.h"
#include "ble.h"
#include "ble_gap.h"
#include "ble_main.h"
#include "dataframe.h"
#include "fds_util.h"
#include "settings.h"
#include "tag_emulation.h"
#include "rfid_main.h"
#include "nfc_mf1.h"

#include "bravo_compat.h"
#include "bravo_polling.h"

#define NRF_LOG_MODULE_NAME bravo_compat
#include "nrf_log.h"
#include "nrf_log_ctrl.h"
#include "nrf_log_default_backends.h"
NRF_LOG_MODULE_REGISTER();

// Private FDS record (upstream fds_ids.h ends in the 0x12xx/0x13xx range)
#define BRAVO_COMPAT_FDS_FILE_ID    0x1400
#define BRAVO_COMPAT_FDS_RECORD_KEY 0x0001

#define BRAVO_COMPAT_CFG_VERSION   1
#define BRAVO_SLOT_COUNT           TAG_MAX_SLOT_NUM  // 32-slot poll list length
#define BRAVO_KEY_LEN              48
#define BRAVO_BLE_NAME_LEN         31  // BLE GAP max adv-safe name length

// Dalong/Nolet command IDs
#define CMD_GET_LICENSE_KEY            6042
#define CMD_SET_LICENSE_KEY            6043
#define CMD_SET_SECRET_KEY             6044
#define CMD_GET_TRIAL_LEFT             6045
#define CMD_GET_IC_POLLING             6046
#define CMD_SET_IC_POLLING             6047
#define CMD_GET_ID_POLLING             6048
#define CMD_SET_ID_POLLING             6049
#define CMD_GET_CUSTOM_GIT             6050
#define CMD_GET_SLEEP_TIME             6051
#define CMD_SET_SLEEP_TIME             6052
#define CMD_SET_FENCE_KEY              6053
#define CMD_GET_DISABLE_SLEEP          6060
#define CMD_SET_DISABLE_SLEEP          6061
#define CMD_SET_SLOT_POLL_LIST         6001  // collides with upstream APDU_SEND
#define CMD_GET_SLOT_POLL_LIST         1763  // 0x6e3
#define CMD_GET_BLE_NAME               6076
#define CMD_SET_BLE_NAME               6077
#define CMD_SET_FENCE_ACTIVE_SLOT      6068
#define CMD_CHECK_FENCE_STATUS         6069
#define CMD_GET_BUTTON_TOGGLE_BLE      6054  // BRAVO: 按键点击切换蓝牙开关（读）
#define CMD_SET_BUTTON_TOGGLE_BLE      6055  // BRAVO: 按键点击切换蓝牙开关（写）

#define BTN_TOGGLE_BLE_A               0x01  // reserved[0] bit0 = A 键
#define BTN_TOGGLE_BLE_B               0x02  // reserved[0] bit1 = B 键
// BRAVO: 用户主动关闭 BLE 的意图——纯运行时状态，不持久化。
// 掉电/复位自动清零，避免残留导致 App 永远连不上。
static volatile bool m_ble_user_off = false;

typedef struct {
    uint8_t version;
    uint8_t sleep_permanent;
    uint8_t license[BRAVO_KEY_LEN];
    uint8_t secret[BRAVO_KEY_LEN];
    uint8_t fence_key[BRAVO_KEY_LEN];
    uint8_t ble_name[BRAVO_BLE_NAME_LEN + 1];
    // BRAVO: reserved[0] bit0/bit1 = A/B 按键点击切换 BLE 开关；reserved[1] 保留
    // （user_off 已改为运行时变量，不再存这里）
    uint8_t reserved[2];
} PACKED bravo_compat_config_t;

STATIC_ASSERT(sizeof(bravo_compat_config_t) % 4 == 0);
STATIC_ASSERT(sizeof(bravo_compat_config_t) == 180);

static bravo_compat_config_t m_cfg;
// 本次 BLE 会话是否由围栏扩展（PartnerAgent）发起：它只发 6069/6068，
// 断开后不应立即关机，而是继续广播并走按键唤醒的正常休眠流程
static bool m_fence_session = false;
// 最近一次围栏命令的时间戳（app_timer 计数），用于覆盖系统侧后续自动连接的断开事件
static uint32_t m_fence_last_ticks = 0;
#define FENCE_SESSION_WINDOW_MS  (30 * 1000)

bool bravo_compat_take_fence_session(void) {
    bool v = m_fence_session;
    m_fence_session = false;
    return v;
}

// 近 30 秒内出现过围栏命令即视为围栏会话：PA 断开后系统会立刻自动重连再断开，
// 那条链路也必须按“继续广播”处理，否则设备会在几秒内关机
bool bravo_compat_fence_session_recent(void) {
    if (m_fence_last_ticks == 0) {
        return false;
    }
    uint32_t elapsed = app_timer_cnt_diff_compute(app_timer_cnt_get(), m_fence_last_ticks);
    return elapsed < APP_TIMER_TICKS(FENCE_SESSION_WINDOW_MS);
}

static void cfg_defaults(void) {
    memset(&m_cfg, 0, sizeof(m_cfg));
    m_cfg.version = BRAVO_COMPAT_CFG_VERSION;
}

static void cfg_save(void) {
    if (!fds_write_sync(BRAVO_COMPAT_FDS_FILE_ID, BRAVO_COMPAT_FDS_RECORD_KEY,
                        sizeof(m_cfg), &m_cfg)) {
        NRF_LOG_WARNING("BRAVO compat config save failed.");
    }
}

static void cfg_load(void) {
    bravo_compat_config_t stored;
    uint16_t len = sizeof(stored);
    if (fds_read_sync(BRAVO_COMPAT_FDS_FILE_ID, BRAVO_COMPAT_FDS_RECORD_KEY,
                      &len, (uint8_t *)&stored) &&
            len == sizeof(stored) &&
            stored.version == BRAVO_COMPAT_CFG_VERSION) {
        m_cfg = stored;
    }
}

static void apply_ble_name(void) {
    if (m_cfg.ble_name[0] == 0) {
        return;
    }
    ble_gap_conn_sec_mode_t sec_mode;
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&sec_mode);
    uint16_t name_len = (uint16_t)strlen((const char *)m_cfg.ble_name);
    if (name_len > 0) {
        (void)sd_ble_gap_device_name_set(&sec_mode, m_cfg.ble_name, name_len);
    }
}

void bravo_compat_init(void) {
    cfg_defaults();
    cfg_load();
    apply_ble_name();  // BLE stack is already initialized at this point
}

bool bravo_compat_sleep_blocked(void) {
    return m_cfg.sleep_permanent != 0;
}

static data_frame_tx_t *ok_empty(uint16_t cmd) {
    return data_frame_make(cmd, STATUS_SUCCESS, 0, NULL);
}

static void store_key(uint8_t *dst, const uint8_t *data, uint16_t length) {
    memset(dst, 0, BRAVO_KEY_LEN);
    if (length > 0) {
        uint16_t n = length > BRAVO_KEY_LEN ? BRAVO_KEY_LEN : length;
        memcpy(dst, data, n);
    }
}

static data_frame_tx_t *get_stored_string(uint16_t cmd, const uint8_t *buf) {
    uint16_t len = 0;
    while (len < BRAVO_KEY_LEN && buf[len] != 0) {
        len++;
    }
    return data_frame_make(cmd, STATUS_SUCCESS, len, (uint8_t *)buf);
}

data_frame_tx_t *bravo_cmd_get_license_key(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    return get_stored_string(cmd, m_cfg.license);
}

data_frame_tx_t *bravo_cmd_set_license_key(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    store_key(m_cfg.license, data, length);
    cfg_save();
    return ok_empty(cmd);
}

data_frame_tx_t *bravo_cmd_set_secret_key(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    store_key(m_cfg.secret, data, length);
    cfg_save();
    return ok_empty(cmd);
}

data_frame_tx_t *bravo_cmd_get_trial(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    // No paywall: report 0 used, 65535 remaining (big-endian per app parser)
    uint8_t payload[4] = {0x00, 0x00, 0xFF, 0xFF};
    return data_frame_make(cmd, STATUS_SUCCESS, sizeof(payload), payload);
}

static data_frame_tx_t *get_gate(uint16_t cmd, bool hf) {
    uint8_t v = bravo_polling_get_sense_gate(hf) ? 1 : 0;
    return data_frame_make(cmd, STATUS_SUCCESS, 1, &v);
}

static data_frame_tx_t *set_gate(uint16_t cmd, uint16_t length, uint8_t *data, bool hf) {
    if (length != 1) {
        return data_frame_make(cmd, STATUS_PAR_ERR, 0, NULL);
    }
    bravo_polling_set_sense_gate(hf, data[0] != 0);
    return ok_empty(cmd);
}

data_frame_tx_t *bravo_cmd_get_ic_polling(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    return get_gate(cmd, true);
}

data_frame_tx_t *bravo_cmd_set_ic_polling(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    return set_gate(cmd, length, data, true);
}

data_frame_tx_t *bravo_cmd_get_id_polling(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    return get_gate(cmd, false);
}

data_frame_tx_t *bravo_cmd_set_id_polling(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    return set_gate(cmd, length, data, false);
}

data_frame_tx_t *bravo_cmd_get_custom_git(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    return data_frame_make(cmd, STATUS_SUCCESS, strlen(GIT_VERSION), (uint8_t *)GIT_VERSION);
}

data_frame_tx_t *bravo_cmd_get_sleep_time(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    // settings stores seconds; getter returns milliseconds, convert back
    uint8_t seconds = (uint8_t)(settings_get_sleep_timeout() / 1000U);
    return data_frame_make(cmd, STATUS_SUCCESS, 1, &seconds);
}

data_frame_tx_t *bravo_cmd_set_sleep_time(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    if (length != 1) {
        return data_frame_make(cmd, STATUS_PAR_ERR, 0, NULL);
    }
    // App clamps 1..20; upstream settings range is 5..60
    uint8_t seconds = data[0] < 5 ? 5 : (data[0] > 60 ? 60 : data[0]);
    settings_set_sleep_timeout(seconds);
    settings_save_config();
    return ok_empty(cmd);
}

data_frame_tx_t *bravo_cmd_set_fence_key(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    store_key(m_cfg.fence_key, data, length);
    cfg_save();
    return ok_empty(cmd);
}

data_frame_tx_t *bravo_cmd_get_disable_sleep(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    uint8_t v = m_cfg.sleep_permanent;
    return data_frame_make(cmd, STATUS_SUCCESS, 1, &v);
}

data_frame_tx_t *bravo_cmd_set_disable_sleep(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    if (length != 1) {
        return data_frame_make(cmd, STATUS_PAR_ERR, 0, NULL);
    }
    m_cfg.sleep_permanent = data[0] ? 1 : 0;
    cfg_save();
    return ok_empty(cmd);
}

// ── BRAVO: 按键点击时额外切换 BLE 广播开关（A/B 分开）──────────────
uint8_t bravo_compat_get_button_toggle_ble_mask(void) {
    return m_cfg.reserved[0] & (BTN_TOGGLE_BLE_A | BTN_TOGGLE_BLE_B);
}

void bravo_compat_set_button_toggle_ble_mask(uint8_t mask) {
    m_cfg.reserved[0] = (uint8_t)((m_cfg.reserved[0] & ~((uint8_t)(BTN_TOGGLE_BLE_A | BTN_TOGGLE_BLE_B))) |
                                  (mask & (BTN_TOGGLE_BLE_A | BTN_TOGGLE_BLE_B)));
    cfg_save();
}

bool bravo_compat_ble_user_off(void) {
    return m_ble_user_off;
}

void bravo_compat_clear_ble_user_off(void) {
    if (m_ble_user_off) {
        m_ble_user_off = false;
        NRF_LOG_INFO("BLE user-off cleared (button wakeup)");
    }
}

// 按键松开时调用：若该键对应开关打开，则【单向关闭】蓝牙——
// 停广播 + 断开所有链路。不再支持"再按一次开启"；要恢复蓝牙只能靠
// 按键唤醒/USB 插入（check_wakeup_src）或重新上电。
// m_ble_user_off 让断连钩子不重广播、不让系统伙伴服务回连。
// 休眠唤醒的第一次按键由 app_main 的 skip_once 跳过，不会抢占。
void bravo_compat_button_toggle_ble(char which) {
    uint8_t bit = (which == 'a' || which == 'A') ? BTN_TOGGLE_BLE_A : BTN_TOGGLE_BLE_B;
    if ((bravo_compat_get_button_toggle_ble_mask() & bit) == 0) {
        return;
    }
    // 已经关着（无广播无连接）就不重复操作
    if (!advertising_is_running() && !g_is_ble_connected) {
        return;
    }
    // 真正关闭：停广播 + 断开所有链路。手机靠配对直连时不依赖广播，
    // 只停广播断不干净，必须主动断链。
    advertising_stop();
    m_ble_user_off = true;
    NRF_LOG_INFO("Button %c BLE OFF (advertising stop + disconnect all)", which);
    ble_disconnect_all();
}

data_frame_tx_t *bravo_cmd_get_button_toggle_ble(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    uint8_t v = bravo_compat_get_button_toggle_ble_mask();
    return data_frame_make(cmd, STATUS_SUCCESS, 1, &v);
}

data_frame_tx_t *bravo_cmd_set_button_toggle_ble(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    if (length != 1) {
        return data_frame_make(cmd, STATUS_PAR_ERR, 0, NULL);
    }
    bravo_compat_set_button_toggle_ble_mask(data[0]);
    return ok_empty(cmd);
}

data_frame_tx_t *bravo_cmd_get_ble_name(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    return get_stored_string(cmd, m_cfg.ble_name);
}

data_frame_tx_t *bravo_cmd_set_ble_name(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    if (length == 0 || length > BRAVO_BLE_NAME_LEN) {
        return data_frame_make(cmd, STATUS_PAR_ERR, 0, NULL);
    }
    memset(m_cfg.ble_name, 0, sizeof(m_cfg.ble_name));
    memcpy(m_cfg.ble_name, data, length);
    apply_ble_name();
    cfg_save();
    return ok_empty(cmd);
}

data_frame_tx_t *bravo_cmd_get_slot_poll_list(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    uint8_t list[TAG_MAX_SLOT_NUM];
    bravo_polling_get_slot_list(list);
    return data_frame_make(cmd, STATUS_SUCCESS, sizeof(list), list);
}

// Re-wrap an inner command response under an outer fence command id.
// Inner frame fields are big-endian per the Proxgrind frame spec.
static data_frame_tx_t *rewrap(uint16_t outer_cmd, data_frame_tx_t *sub) {
    if (sub == NULL) {
        return data_frame_make(outer_cmd, STATUS_CMD_ERR, 0, NULL);
    }
    uint16_t inner_status = (uint16_t)(((uint16_t)sub->buffer[4] << 8) | sub->buffer[5]);
    uint16_t payload_len = (uint16_t)(((uint16_t)sub->buffer[6] << 8) | sub->buffer[7]);
    return data_frame_make(outer_cmd, inner_status, payload_len, &sub->buffer[9]);
}

data_frame_tx_t *bravo_cmd_set_fence_active_slot(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    m_fence_session = true;
    m_fence_last_ticks = app_timer_cnt_get();
    // Companion app sends SET_ACTIVE_SLOT_BY_FENCE as a 1-byte slot index;
    // activate that slot (fence-triggered switch).
    if (length == 1) {
        uint8_t slot = data[0];
        if (slot >= TAG_MAX_SLOT_NUM) {
            return data_frame_make(cmd, STATUS_PAR_ERR, 0, NULL);
        }
        uint8_t now = tag_emulation_get_slot();
        // 用户可见槽位被显式改成围栏目标：取消轮询原槽恢复，并立即落盘，
        // 否则下一次休眠（system_off_enter → bravo_polling_on_sleep）会把槽位覆盖回去
        bravo_polling_cancel_restore();
        tag_emulation_change_slot(slot, true);
        apply_slot_change(now, slot);  // LED marquee to the new slot
        tag_emulation_save();
        return data_frame_make(cmd, STATUS_SUCCESS, 0, NULL);
    }
    // Legacy forwarder form: 3-byte [slot, subcmd BE16].
    if (length == 3 && data[0] < TAG_MAX_SLOT_NUM) {
        uint16_t subcmd = (uint16_t)(((uint16_t)data[1] << 8) | data[2]);
        uint8_t original = tag_emulation_get_slot();
        tag_emulation_set_slot(data[0]);
        data_frame_tx_t *sub = app_cmd_execute(subcmd, 0, 0, NULL);
        tag_emulation_set_slot(original);
        return rewrap(cmd, sub);
    }
    return data_frame_make(cmd, STATUS_PAR_ERR, 0, NULL);
}

data_frame_tx_t *bravo_cmd_ack(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status; (void)length; (void)data;
    return data_frame_make(cmd, STATUS_SUCCESS, 0, NULL);
}

// 6072: fence card type write, 5 bytes [slot, sense, enable, tag_type BE16].
data_frame_tx_t *bravo_cmd_set_fence_card(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    if (length == 5) {
        uint8_t slot = data[0];
        uint16_t type = (uint16_t)(((uint16_t)data[3] << 8) | data[4]);
        if (slot < TAG_MAX_SLOT_NUM && is_tag_specific_type_valid((tag_specific_type_t)type)) {
            tag_emulation_change_type(slot, (tag_specific_type_t)type);
            if (data[2] != 0) {
                tag_emulation_slot_set_enable(slot, get_sense_type_from_tag_type((tag_specific_type_t)type), true);
            }
            return data_frame_make(cmd, STATUS_SUCCESS, 0, NULL);
        }
    }
    return data_frame_make(cmd, STATUS_PAR_ERR, 0, NULL);
}

// 6064: fence anti-collision write. Payload is identical to upstream
// cmd 4001 (uidlen|uid|atqa|sak|atslen|ats), so reuse that handler.
data_frame_tx_t *bravo_cmd_fence_anticoll(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    return rewrap(cmd, app_cmd_execute(4001, status, length, data));
}

// 6067: fence MF1 block write. Payload matches upstream 4000
// ([block_index][16-byte blocks...]), so reuse that handler.
data_frame_tx_t *bravo_cmd_fence_block_write(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    return rewrap(cmd, app_cmd_execute(4000, status, length, data));
}

data_frame_tx_t *bravo_cmd_check_fence_status(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    (void)status;
    m_fence_session = true;
    m_fence_last_ticks = app_timer_cnt_get();
    // The companion app probes fence support with a zero-length 6069 and
    // classifies the response by its status/payload. Answer "supported".
    if (length == 0) {
        uint8_t ready = 1;
        return data_frame_make(cmd, STATUS_SUCCESS, 1, &ready);
    }
    // With a 2-byte payload [subcmd BE16], run that command on the current
    // slot and return its result (dalong forwarder semantics).
    if (length == 2) {
        uint16_t subcmd = (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
        return rewrap(cmd, app_cmd_execute(subcmd, 0, 0, NULL));
    }
    return data_frame_make(cmd, STATUS_PAR_ERR, 0, NULL);
}

data_frame_tx_t *bravo_compat_intercept(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data) {
    // 6001 collides with upstream HF14A_4_APDU_SEND. The dalong/Nolet app
    // always uses it as the 32-slot poll list, so route it here before the
    // upstream table sees it (APDU_SEND becomes unreachable).
    // 6001 collides with upstream HF14A_4_APDU_SEND. The dalong app uses a
    // 32-byte payload (one byte per slot) for the poll list; other clients
    // (GUI, CLI) use 6001 for APDU send with arbitrary lengths. Only treat
    // the exact slot-count payload as the poll list and let everything else
    // fall through to the upstream APDU handler.
    if (cmd == CMD_SET_SLOT_POLL_LIST && length == BRAVO_SLOT_COUNT) {
        if (!bravo_polling_set_slot_list(data, length)) {
            return data_frame_make(cmd, STATUS_PAR_ERR, 0, NULL);
        }
        return ok_empty(cmd);
    }
    // 4009 MF1 emulator config: dalong app appears to expect 6 fields
    // (upstream returns 5). Append PRNG type as the 6th.
    if (cmd == 4009) {
        uint8_t info[6] = {0};
        info[0] = nfc_tag_mf1_is_detection_enable();
        info[1] = nfc_tag_mf1_is_gen1a_magic_mode();
        info[2] = nfc_tag_mf1_is_gen2_magic_mode();
        info[3] = nfc_tag_mf1_is_use_mf1_coll_res();
        info[4] = nfc_tag_mf1_get_write_mode();
        info[5] = nfc_tag_mf1_get_prng_type();
        return data_frame_make(cmd, STATUS_SUCCESS, 6, info);
    }
    (void)status;
    return NULL;
}
