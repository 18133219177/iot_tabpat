#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mqtt_client.h"
void tts_stream_init(esp_mqtt_client_handle_t client, const char *status_topic);
bool tts_stream_busy(void);
bool tts_stream_interrupt(void);
void tts_stream_accept(const uint8_t *packet, size_t size, bool legacy_busy);
void tts_stream_disconnected(void);
