/* Bounded progressive playback. Only this task writes speech to I2S. */
#include "tts_stream.h"
#include "audio_io.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#define CAPACITY 128000u
#define MAX_AUDIO 1440000u
#define START_BYTES 16000u     /* 500ms @ 16kHz PCM16，正好对齐 2 个 8KB 分包 */
#define REBUFFER_BYTES 16000u
typedef struct { uint32_t offset, size, crc; } frame_t;
typedef struct {
    uint8_t *ring;
    uint32_t id, received, consumed, reported, underruns;
    bool active, playing, ended, rebuffer;
    const char *error;
    int64_t first_rx, last_rx, ready_at, write_at, end_at;
    frame_t history[64];
    unsigned history_count, history_next;
} stream_t;
static stream_t s;
static uint32_t retired_ids[16];
static unsigned retired_count, retired_next;
static SemaphoreHandle_t lock;
static esp_mqtt_client_handle_t client;
static char topic[64];

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static bool retired(uint32_t id) {
    for (unsigned i=0;i<retired_count;i++) if (retired_ids[i]==id) return true;
    return false;
}
static void retire(uint32_t id) {
    retired_ids[retired_next]=id; retired_next=(retired_next+1)%16;
    if (retired_count<16) retired_count++;
}
static void report(const stream_t *v, const char *status, const char *detail) {
    char json[512];
    snprintf(json,sizeof(json),"{\"transfer_id\":%lu,\"status\":\"%s\",\"detail\":\"%s\",\"rx_bytes\":%lu,\"played_bytes\":%lu,\"underruns\":%lu,\"first_rx_us\":%lld,\"last_rx_us\":%lld,\"ready_us\":%lld,\"write_us\":%lld,\"end_us\":%lld}",
        (unsigned long)v->id,status,detail,(unsigned long)v->received,(unsigned long)v->consumed,(unsigned long)v->underruns,
        (long long)v->first_rx,(long long)v->last_rx,(long long)v->ready_at,(long long)v->write_at,(long long)v->end_at);
    esp_mqtt_client_enqueue(client,topic,json,0,1,0,true);
}
bool tts_stream_busy(void) {
    if (!lock) return false;
    xSemaphoreTake(lock,portMAX_DELAY); bool active=s.active; xSemaphoreGive(lock); return active;
}
/* Let the playback task release its own I2S and ring-buffer resources. */
bool tts_stream_interrupt(void) {
    if (!lock) return false;
    xSemaphoreTake(lock,portMAX_DELAY);
    bool interrupted = s.active && !s.error;
    if (interrupted) s.error = "touch_interrupted";
    xSemaphoreGive(lock);
    return interrupted;
}

void tts_stream_disconnected(void) {
    if (!lock) return;
    xSemaphoreTake(lock,portMAX_DELAY);
    if (s.active) s.error="stream_disconnected";
    xSemaphoreGive(lock);
}
void tts_stream_accept(const uint8_t *p, size_t size, bool legacy_busy) {
    if (size<20 || memcmp(p,"TTS2",4)) return;
    uint32_t id=le32(p+4), offset=le32(p+8), flags=le32(p+12), crc=le32(p+16);
    size_t bytes=size-20;
    bool first=false;
    const char *error=NULL;
    stream_t snapshot={.id=id};
    xSemaphoreTake(lock,portMAX_DELAY);
    if (retired(id)) goto unlock;
    if (legacy_busy || (s.active && s.id!=id)) { error="device_busy"; retire(id); goto unlock; }
    if (flags>2 || offset%2 || offset>MAX_AUDIO || bytes%2 || bytes>8000 ||
        (flags==0 && (!bytes || bytes>MAX_AUDIO-offset)) || (flags!=0 && bytes) ||
        crc!=esp_rom_crc32_le(0,p+20,bytes)) { error="invalid_stream_frame"; goto fail; }
    if (flags==2) {
        if (s.active) s.error="stream_cancelled"; else retire(id);
        goto unlock;
    }
    if (!s.active) {
        if (offset || flags) { error="missing_first_frame"; goto fail; }
        uint8_t *ring=heap_caps_malloc(CAPACITY,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if (!ring) { error="not_enough_audio_memory"; goto fail; }
        memset(&s,0,sizeof(s)); s.ring=ring; s.id=id; s.active=true;
        s.first_rx=s.last_rx=esp_timer_get_time(); first=true;
    }
    if (s.error) goto unlock;
    if (flags==1) {
        if (offset!=s.received) { error="invalid_stream_end"; goto fail; }
        if (!s.ended) { s.ended=true; s.end_at=esp_timer_get_time(); }
        if (!s.ready_at) s.ready_at=esp_timer_get_time();
        goto unlock;
    }
    if (offset<s.received && bytes<=s.received-offset) {
        /* Old duplicates cannot replay. Recent duplicates must match metadata. */
        uint32_t oldest=s.received;
        for (unsigned i=0;i<s.history_count;i++) {
            if (s.history[i].offset<oldest) oldest=s.history[i].offset;
            if (s.history[i].offset==offset) {
                if (s.history[i].size==bytes && s.history[i].crc==crc) goto unlock;
                error="conflicting_stream_frame"; goto fail;
            }
        }
        if (offset>=oldest || offset+bytes>oldest) { error="overlapping_stream_frame"; goto fail; }
        goto unlock;
    }
    if (s.ended || offset!=s.received || bytes>CAPACITY-(s.received-s.consumed)) {
        error="stream_order_or_overflow"; goto fail;
    }
    size_t position=s.received%CAPACITY;
    size_t n=bytes < CAPACITY-position ? bytes : CAPACITY-position;
    memcpy(s.ring+position,p+20,n); memcpy(s.ring,p+20+n,bytes-n);
    s.history[s.history_next]=(frame_t){offset,bytes,crc}; s.history_next=(s.history_next+1)%64;
    if (s.history_count<64) s.history_count++;
    s.received+=bytes; s.last_rx=esp_timer_get_time();
    if (!s.ready_at && s.received>=START_BYTES) s.ready_at=s.last_rx;
    goto unlock;
fail:
    if (s.active && s.id==id) { s.error=error; error=NULL; }
    else retire(id);
unlock:
    if (first) snapshot=s;
    xSemaphoreGive(lock);
    if (error) report(&snapshot,"error",error);
    else if (first) report(&snapshot,"received","stream_first_packet");
}

static void finish(bool owns_audio, const char *error) {
    if (owns_audio) audio_speech_end();
    xSemaphoreTake(lock,portMAX_DELAY);
    stream_t snapshot=s;
    if (!error) error=s.error;
    free(s.ring); retire(s.id); memset(&s,0,sizeof(s));
    xSemaphoreGive(lock);
    report(&snapshot,error ? "error":"done",error ? error:"stream_played");
}
static void task(void *arg) {
    (void)arg;
    int16_t samples[320];
    bool owns_audio=false;
    for (;;) {
        xSemaphoreTake(lock,portMAX_DELAY);
        if (!s.active) { xSemaphoreGive(lock); vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        int64_t now=esp_timer_get_time();
        if (!s.error && (now-s.first_rx>90000000 || (!s.ended && now-s.last_rx>10000000))) s.error="stream_timeout";
        if (s.error) { xSemaphoreGive(lock); finish(owns_audio,NULL); owns_audio=false; continue; }
        if (!s.playing) {
            /* 攒够 START_BYTES (500ms) 或流已结束即刻起播，不再额外空等 350ms */
            if (!s.ready_at) {
                xSemaphoreGive(lock); vTaskDelay(pdMS_TO_TICKS(10)); continue;
            }
            xSemaphoreGive(lock);
            owns_audio=audio_speech_begin();
            if (!owns_audio) { finish(false,"audio_busy_or_muted"); continue; }
            xSemaphoreTake(lock,portMAX_DELAY);
            s.playing=true;
            xSemaphoreGive(lock);
            continue;
        }
        uint32_t available=s.received-s.consumed;
        if (!available && s.ended) { xSemaphoreGive(lock); finish(owns_audio,NULL); owns_audio=false; continue; }
        if ((!available || s.rebuffer) && !s.ended) {
            if (!s.rebuffer) { s.rebuffer=true; s.underruns++; }
            if (available<REBUFFER_BYTES) {
                xSemaphoreGive(lock); memset(samples,0,sizeof(samples));
                if (!audio_write_pcm16(samples,320)) { finish(owns_audio,"audio_write_failed"); owns_audio=false; }
                continue;
            }
        }
        s.rebuffer=false;
        size_t bytes=available<sizeof(samples)?available:sizeof(samples);
        size_t pos=s.consumed%CAPACITY;
        size_t n=bytes<CAPACITY-pos?bytes:CAPACITY-pos;
        memcpy(samples,s.ring+pos,n); memcpy((uint8_t *)samples+n,s.ring,bytes-n);
        xSemaphoreGive(lock);
        int64_t write_started=esp_timer_get_time();
        if (!audio_write_pcm16(samples,bytes/2)) { finish(owns_audio,"audio_write_failed"); owns_audio=false; continue; }
        xSemaphoreTake(lock,portMAX_DELAY);
        bool first_write=s.write_at==0;
        if (first_write) s.write_at=write_started;
        s.consumed+=bytes;
        bool progress=s.consumed-s.reported>=16000;
        if (progress) s.reported=s.consumed;
        stream_t snapshot=s;
        xSemaphoreGive(lock);
        if (first_write) report(&snapshot,"playing","stream_pcm16_16000_mono");
        if (progress) report(&snapshot,"progress","stream_credit");
    }
}
void tts_stream_init(esp_mqtt_client_handle_t mqtt, const char *status_topic) {
    client=mqtt; snprintf(topic,sizeof(topic),"%s",status_topic);
    lock=xSemaphoreCreateMutex(); configASSERT(lock);
    BaseType_t result=xTaskCreate(task,"tts_stream",8192,NULL,4,NULL); configASSERT(result==pdPASS);
}
