#ifndef ZENRTOS_ESP8266_FREERTOS_SHIM_H
#define ZENRTOS_ESP8266_FREERTOS_SHIM_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint32_t TickType_t;
typedef int32_t  BaseType_t;
typedef uint32_t UBaseType_t;
#define portMAX_DELAY 0xFFFFFFFFUL
#endif
