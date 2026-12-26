#ifndef BLE_MAIN_H
#define BLE_MAIN_H

#include "ble_bas.h"
#include "ble_gatts.h"
#include "ble_nus.h"
#include "nrfx_saadc.h"

extern uint16_t batt_lvl_in_milli_volts;
extern uint8_t percentage_batt_lvl;
// BRAVO fork: 是否有任意 BLE 链路连接（ble_main.c 定义为 volatile bool）
extern volatile bool g_is_ble_connected;

typedef void (*lf_adc_callback_t)(nrf_saadc_value_t *, size_t);

void ble_slave_init(void);
void advertising_start(bool erase_bonds);
void advertising_stop(void);
// BRAVO fork: 当前是否正在广播（供按键 TOGGLE_BLE 动作判断开/关）
bool advertising_is_running(void);
// BRAVO fork: 断开所有活动 BLE 链路（PA 围栏会话下按键关蓝牙时用）
void ble_disconnect_all(void);
void ble_disconnect(void);
void delete_bonds_all(void);
void nus_data_response(uint8_t *p_data, uint16_t length);
bool is_nus_working(void);
void set_ble_connect_key(uint8_t *key);

void register_lf_adc_callback(lf_adc_callback_t cb);
void unregister_lf_adc_callback(void);

#endif
