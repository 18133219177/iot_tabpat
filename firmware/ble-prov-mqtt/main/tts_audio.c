/* Bounded store-and-play PCM receiver. MQTT callbacks never write to I2S. */
#include "tts_audio.h"
#include "audio_io.h"
#include "tts_stream.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#define MAX_AUDIO 1440000u
#define MAX_PACKET 8020u
static esp_mqtt_client_handle_t s_client;
static char s_audio_topic[64], s_status_topic[64];
static SemaphoreHandle_t s_lock;
static uint8_t s_packet[MAX_PACKET];
static size_t s_packet_used;
static bool s_packet_audio;
static uint8_t *s_pcm;
static uint32_t s_id, s_total, s_used, s_crc, s_retired[16];
static unsigned s_retired_count, s_retired_next;
static bool s_ready, s_playing;
static int64_t s_received_at;
static int64_t s_first_at, s_ready_at, s_write_at;

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}

typedef struct { int64_t first,last,ready,write; } timing_t;
static timing_t timing(void) { return (timing_t){s_first_at,s_received_at,s_ready_at,s_write_at}; }
static void report_timing(uint32_t id, const char *status, const char *detail,timing_t t)
{
    char json[384];
    snprintf(json, sizeof(json), "{\"transfer_id\":%lu,\"status\":\"%s\",\"detail\":\"%s\",\"first_rx_us\":%lld,\"last_rx_us\":%lld,\"ready_us\":%lld,\"write_us\":%lld}",
             (unsigned long)id, status, detail,(long long)t.first,(long long)t.last,(long long)t.ready,(long long)t.write);
    esp_mqtt_client_enqueue(s_client, s_status_topic, json, 0, 1, 0, true);
}

static void report(uint32_t id,const char *status,const char *detail) {
    xSemaphoreTake(s_lock,portMAX_DELAY);
    timing_t t=id==s_id?timing():(timing_t){0};
    xSemaphoreGive(s_lock);
    report_timing(id,status,detail,t);
}

/* Caller owns lock; never called on the buffer while the playback task owns it. */
static void retire(uint32_t id)
{
    s_retired[s_retired_next] = id;
    s_retired_next = (s_retired_next + 1) % 16;
    if (s_retired_count < 16) s_retired_count++;
}

static bool retired(uint32_t id)
{
    for (unsigned i = 0; i < s_retired_count; i++) if (s_retired[i] == id) return true;
    return false;
}

static void reset(void)
{
    free(s_pcm);
    s_pcm = NULL;
    retire(s_id);
    s_used = s_total = 0;
    s_ready = s_playing = false;
}

static void accept_packet(const uint8_t *packet, size_t size)
{
    if (size>=20 && !memcmp(packet,"TTS2",4)) {
        xSemaphoreTake(s_lock,portMAX_DELAY); bool busy=s_pcm!=NULL; xSemaphoreGive(s_lock);
        tts_stream_accept(packet,size,busy); return;
    }
    if (size <= 20 || memcmp(packet, "TTS1", 4)) return;
    uint32_t id = le32(packet+4), offset = le32(packet+8), total = le32(packet+12), crc = le32(packet+16);
    size_t bytes = size - 20;
    const char *error = NULL;
    if (tts_stream_busy()) { report(id,"error","device_busy"); return; }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (retired(id) || (s_pcm && id == s_id && (s_playing || s_ready))) {
        xSemaphoreGive(s_lock);
        return;  /* QoS1 duplicate cannot replay a completed utterance. */
    }
    if (s_pcm && id != s_id) {
        error = "device_busy";
        retire(id);
        goto unlock;
    }
    if (total == 0 || total > MAX_AUDIO || total % 2 || offset % 2 || bytes % 2 ||
        offset > total || bytes > total - offset) {
        error = "invalid_audio_frame";
        if (s_pcm) reset(); else retire(id);
        goto unlock;
    }
    if (!s_pcm) {
        if (offset != 0) {
            error = "missing_first_frame";
            retire(id);
            goto unlock;
        }
        s_pcm = heap_caps_malloc(total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_pcm) {
            error = "not_enough_audio_memory";
            retire(id);
            goto unlock;
        }
        s_id = id; s_total = total; s_crc = crc; s_used = 0;
        s_first_at=esp_timer_get_time(); s_ready_at=s_write_at=0;
    }
    if (total != s_total || crc != s_crc || offset > s_used ||
        (offset < s_used && (offset + bytes > s_used || memcmp(s_pcm + offset, packet+20, bytes)))) {
        error = "out_of_order_or_conflicting_frame";
        reset();
    } else if (offset == s_used) {
        memcpy(s_pcm + offset, packet+20, bytes);
        s_used += bytes;
        s_received_at = esp_timer_get_time();
        s_ready = s_used == s_total;
        if (s_ready) s_ready_at=s_received_at;
    }
unlock:
    xSemaphoreGive(s_lock);
    if (error) report(id, "error", error);
}

static void playback_task(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_pcm && s_ready && !s_playing) {
            s_playing = true;
            uint8_t *pcm = s_pcm;
            uint32_t total = s_total, id = s_id, crc = s_crc;
            xSemaphoreGive(s_lock);
            const char *status = "error", *detail = "audio_checksum_mismatch";
            if (esp_rom_crc32_le(0, pcm, total) == crc) {
                bool ok=audio_speech_begin();
                if (ok) {
                    size_t first_samples=total/2<320?total/2:320;
                    int64_t write_started=esp_timer_get_time();
                    ok=audio_write_pcm16((const int16_t *)pcm,first_samples);
                    if (ok) {
                        xSemaphoreTake(s_lock,portMAX_DELAY); s_write_at=write_started; xSemaphoreGive(s_lock);
                        report(id, "playing", "pcm16_16000_mono");
                        if (total/2>first_samples) ok=audio_write_pcm16((const int16_t *)pcm+first_samples,total/2-first_samples);
                    }
                    audio_speech_end();
                }
                status = ok ? "done" : "error";
                detail = ok ? "played" : "muted_or_i2s_write_failed";
            }
            xSemaphoreTake(s_lock, portMAX_DELAY);
            timing_t t=timing();
            reset();
            xSemaphoreGive(s_lock);
            /* The sender can start the next sentence immediately after this receipt. */
            report_timing(id, status, detail,t);
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        } else if (s_pcm && !s_playing && esp_timer_get_time() - s_received_at > 15000000) {
            uint32_t expired_id = s_id;
            timing_t t=timing();
            reset();
            xSemaphoreGive(s_lock);
            report_timing(expired_id, "error", "audio_receive_timeout",t);
            continue;
        }
        xSemaphoreGive(s_lock);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void tts_audio_init(esp_mqtt_client_handle_t client, const char *device_id)
{
    s_client = client;
    snprintf(s_audio_topic, sizeof(s_audio_topic), "iotlab/%s/tts/audio", device_id);
    snprintf(s_status_topic, sizeof(s_status_topic), "iotlab/%s/tts/status", device_id);
    tts_stream_init(client,s_status_topic);
    s_lock = xSemaphoreCreateMutex();
    configASSERT(s_lock);
    BaseType_t result = xTaskCreate(playback_task, "tts_play", 4096, NULL, 3, NULL);
    configASSERT(result == pdPASS);
}

void tts_audio_subscribe(void)
{
    esp_mqtt_client_subscribe(s_client, s_audio_topic, 1);
}

void tts_audio_disconnected(void)
{
    tts_stream_disconnected();
    s_packet_audio = false;
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_pcm && !s_playing) reset();
    xSemaphoreGive(s_lock);
}

bool tts_audio_event(esp_mqtt_event_handle_t e)
{
    if (e->current_data_offset == 0) {
        s_packet_audio = e->topic && e->topic_len == strlen(s_audio_topic) &&
                         !memcmp(e->topic, s_audio_topic, e->topic_len);
        s_packet_used = 0;
    }
    if (!s_packet_audio) return false;
    /* Retained sound must never unexpectedly play on reconnect. */
    if (e->retain || e->total_data_len < 20 || e->total_data_len > MAX_PACKET ||
        e->current_data_offset < 0 || e->data_len < 0 ||
        (size_t)e->current_data_offset != s_packet_used ||
        (size_t)e->data_len > MAX_PACKET - s_packet_used) return true;
    memcpy(s_packet + s_packet_used, e->data, e->data_len);
    s_packet_used += e->data_len;
    if (s_packet_used == e->total_data_len) {
        accept_packet(s_packet, s_packet_used);
        s_packet_audio = false;
    }
    return true;
}
