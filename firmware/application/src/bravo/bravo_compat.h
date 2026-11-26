#ifndef BRAVO_COMPAT_H
#define BRAVO_COMPAT_H

#include <stdint.h>
#include <stdbool.h>
#include "dataframe.h"

// BRAVO fork: compatibility with the dalong/Nolet companion-app 6000-range
// command set. Storage lives in a private FDS file; no paywall is enforced.

void bravo_compat_init(void);

// True while "disable sleep permanent" (cmd 6061) is on. The BLE disconnect
// hook consults this to keep the device awake and advertising.
bool bravo_compat_sleep_blocked(void);
// 读取并清除“本次是围栏扩展会话”标记
bool bravo_compat_take_fence_session(void);
// 近 30 秒内是否出现过围栏命令
bool bravo_compat_fence_session_recent(void);

// Early command intercept, run before the upstream command table.
// Returns a response when the cmd is owned by this module, NULL otherwise.
// Needed for 6001, which collides with upstream HF14A_4_APDU_SEND.
data_frame_tx_t *bravo_compat_intercept(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);

// Table-registered command processors
data_frame_tx_t *bravo_cmd_get_license_key(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_license_key(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_secret_key(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_get_trial(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_get_ic_polling(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_ic_polling(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_get_id_polling(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_id_polling(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_get_custom_git(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_get_sleep_time(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_sleep_time(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_fence_key(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_get_disable_sleep(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_disable_sleep(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_get_ble_name(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_ble_name(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_get_slot_poll_list(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_fence_active_slot(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_check_fence_status(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
// Generic "accept and acknowledge" handler for fence commands whose exact
// semantics are still being mapped from app captures.
data_frame_tx_t *bravo_cmd_ack(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_fence_card(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_fence_anticoll(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_fence_block_write(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);

// BRAVO fork: 按键点击时是否额外切换 BLE 广播的开关（A/B 分开）。
// bit0 = A 键, bit1 = B 键；存于 bravo compat config 的 reserved 字节。
uint8_t bravo_compat_get_button_toggle_ble_mask(void);
void bravo_compat_set_button_toggle_ble_mask(uint8_t mask);
// 用户 BLE 开关意图（0=开/默认，1=用户主动关）。advertising_start 会尊重它，
// 使"关广播"不会被唤醒路径或断连钩子重开。
bool bravo_compat_ble_user_off(void);
// 清除"用户主动关闭 BLE"意图（按键唤醒时调用，恢复原行为：开广播）
void bravo_compat_clear_ble_user_off(void);
// 按键按下时调用：若该键开关打开则翻转用户 BLE 意图并开/关广播。
void bravo_compat_button_toggle_ble(char which);
data_frame_tx_t *bravo_cmd_get_button_toggle_ble(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);
data_frame_tx_t *bravo_cmd_set_button_toggle_ble(uint16_t cmd, uint16_t status, uint16_t length, uint8_t *data);

#endif
