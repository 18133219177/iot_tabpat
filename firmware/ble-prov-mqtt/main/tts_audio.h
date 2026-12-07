#pragma once
#include <stdbool.h>
#include "mqtt_client.h"
void tts_audio_init(esp_mqtt_client_handle_t client, const char *device_id);
void tts_audio_subscribe(void);
bool tts_audio_event(esp_mqtt_event_handle_t event);
void tts_audio_disconnected(void);
