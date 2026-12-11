#pragma once
#include "FreeRTOS.h"
TickType_t xTaskGetTickCount(void);
void vTaskDelayUntil(TickType_t *,TickType_t);
BaseType_t xTaskCreatePinnedToCore(void (*)(void *),const char *,uint32_t,void *,unsigned,TaskHandle_t *,int);
unsigned uxTaskGetStackHighWaterMark(TaskHandle_t);
