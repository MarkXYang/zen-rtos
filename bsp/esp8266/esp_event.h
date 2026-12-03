#ifndef ZENRTOS_ESP8266_EVENT_H
#define ZENRTOS_ESP8266_EVENT_H
#include "sdkconfig.h"
#include "esp_wifi_types.h"

typedef enum {
    SYSTEM_EVENT_WIFI_READY = 0,
    SYSTEM_EVENT_SCAN_DONE,
    SYSTEM_EVENT_STA_START,
    SYSTEM_EVENT_STA_STOP,
    SYSTEM_EVENT_STA_CONNECTED,
    SYSTEM_EVENT_STA_DISCONNECTED,
    SYSTEM_EVENT_STA_AUTHMODE_CHANGE,
    SYSTEM_EVENT_STA_GOT_IP,
    SYSTEM_EVENT_STA_LOST_IP,
    SYSTEM_EVENT_AP_START,
    SYSTEM_EVENT_AP_STOP,
    SYSTEM_EVENT_AP_STACONNECTED,
    SYSTEM_EVENT_AP_STADISCONNECTED,
    SYSTEM_EVENT_MAX
} system_event_id_t;

typedef struct {
    system_event_id_t event_id;
    uint8_t event_info[128];
} system_event_t;

typedef esp_err_t (*system_event_handler_t)(system_event_t *event);

esp_err_t esp_event_send(system_event_t *event);
esp_err_t esp_event_post(esp_event_base_t event_base, int32_t event_id,
                         void *event_data, size_t event_data_size, uint32_t ticks_to_wait);
#endif
