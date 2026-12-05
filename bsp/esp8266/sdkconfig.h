// Minimal freestanding compatibility shim for ESP8266_RTOS_SDK v3.4 Wi-Fi/PHY headers
#ifndef ZENRTOS_ESP8266_SDKCONFIG_SHIM_H
#define ZENRTOS_ESP8266_SDKCONFIG_SHIM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define CONFIG_IDF_TARGET_ESP8266       1
#define CONFIG_ESP8266_XTAL_FREQ_26     1
#define CONFIG_ESP8266_XTAL_FREQ        26
#define CONFIG_ESP8266_DEFAULT_CPU_FREQ_MHZ 80
#define CONFIG_ESP8266_PHY_MAX_WIFI_TX_POWER 20
#define CONFIG_ESP_PHY_INIT_DATA_VDD33_CONST 33
#define CONFIG_WIFI_PPT_TASKSTACK_SIZE  2048
#define CONFIG_SCAN_AP_MAX              16
#define CONFIG_ESP8266_WIFI_RX_BUFFER_NUM                 8
#define CONFIG_ESP8266_WIFI_RX_PKT_NUM                    4
#define CONFIG_ESP8266_WIFI_LEFT_CONTINUOUS_RX_BUFFER_NUM 4
#define CONFIG_ESP8266_WIFI_TX_PKT_NUM                    4
#define CONFIG_ESP8266_WIFI_AMPDU_RX_ENABLED              0
#define CONFIG_ESP8266_WIFI_NVS_ENABLED                   0
#define CONFIG_ESP8266_WIFI_RX_BA_WIN_SIZE                4
#define CONFIG_ESP8266_WIFI_QOS_ENABLED                   0

typedef int32_t  esp_err_t;
typedef uint32_t _lock_t;
typedef const char *esp_event_base_t;
typedef struct esp_netif_obj esp_netif_t;

#ifndef BIT
#define BIT(nr) (1UL << (nr))
#endif

#define ESP_OK                  0
#define ESP_FAIL                (-1)
#define ESP_ERR_NO_MEM          0x101
#define ESP_ERR_INVALID_ARG     0x102
#define ESP_ERR_INVALID_STATE   0x103
#define ESP_ERR_NOT_FOUND       0x105
#define ESP_ERR_NOT_SUPPORTED   0x106
#define ESP_ERR_TIMEOUT         0x107
#define ESP_ERR_WIFI_BASE       0x3000

#define ESP_EVENT_DECLARE_BASE(id) extern esp_event_base_t const id

#endif // ZENRTOS_ESP8266_SDKCONFIG_SHIM_H
