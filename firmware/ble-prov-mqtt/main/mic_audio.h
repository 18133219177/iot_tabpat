#pragma once

#include <stdbool.h>
#include "mqtt_client.h"

void mic_audio_init(esp_mqtt_client_handle_t client, const char *device_id);
void mic_audio_subscribe(void);
void mic_audio_disconnected(void);
bool mic_audio_event(esp_mqtt_event_handle_t e);
void mic_audio_prepare(void);
void mic_audio_discard(void);
void mic_audio_talk_start(void);
void mic_audio_talk_stop(void);
