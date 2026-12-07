/*
 * mic_audio.c — 对称于 tts_audio.c 的上行语音分包发送模块（MIC1 协议）
 *
 * 按住触摸板说话 -> INMP441 录音入 PSRAM（16kHz 16-bit mono，最长 10 秒）
 * 松手 -> 后台任务以 20B 头 + 8000B 载荷（QoS1）发往 iotlab/<id>/mic/audio
 * 网关重组校验 CRC32 -> 本地 CUDA Whisper 转文字 -> DeepSeek + CosyVoice 回复播报
 */

#include "mic_audio.h"
#include "audio_io.h"
#include "tts_stream.h"
#include "pet_ui.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define TAG "MIC_UP"

#define MIC_CHUNK_BYTES 8000u
#define MIC_MIN_SAMPLES 4800u   /* 0.30 秒最短有效录音 */

static esp_mqtt_client_handle_t s_client = NULL;
static char s_audio_topic[64];
static char s_status_topic[64];
static TaskHandle_t s_upload_task = NULL;

static volatile bool s_mqtt_up = false;
static volatile bool s_uploading = false;
static const int16_t *s_pending_pcm = NULL;
static size_t s_pending_samples = 0;

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void upload_task(void *arg)
{
    (void)arg;
    static uint8_t pkt[20 + MIC_CHUNK_BYTES];

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        const int16_t *pcm = s_pending_pcm;
        size_t samples = s_pending_samples;
        s_pending_pcm = NULL;
        s_pending_samples = 0;

        if (!pcm || samples < MIC_MIN_SAMPLES || !s_client || !s_mqtt_up) {
            audio_rec_release();
            s_uploading = false;
            pet_ui_set_voice_state(PET_VOICE_IDLE);
            continue;
        }

        uint32_t total = (uint32_t)(samples * sizeof(int16_t));
        uint32_t id = esp_random();
        if (id == 0) id = 1;
        uint32_t crc = esp_rom_crc32_le(0, (const uint8_t *)pcm, total);

        ESP_LOGI(TAG, "uploading id=%lu (%u ms, %lu bytes)",
                 (unsigned long)id, (unsigned)(samples * 1000 / 16000), (unsigned long)total);

        bool ok = true;
        uint32_t offset = 0;
        const uint8_t *raw = (const uint8_t *)pcm;
        while (offset < total) {
            if (!s_mqtt_up) { ok = false; break; }
            uint32_t chunk = total - offset;
            if (chunk > MIC_CHUNK_BYTES) chunk = MIC_CHUNK_BYTES;

            memcpy(pkt, "MIC1", 4);
            put_le32(pkt + 4, id);
            put_le32(pkt + 8, offset);
            put_le32(pkt + 12, total);
            put_le32(pkt + 16, crc);
            memcpy(pkt + 20, raw + offset, chunk);

            int msg_id = esp_mqtt_client_publish(s_client, s_audio_topic, (const char *)pkt,
                                                 (int)(20 + chunk), 1, 0);
            if (msg_id < 0) {
                ESP_LOGE(TAG, "publish failed at offset %lu", (unsigned long)offset);
                ok = false;
                break;
            }
            offset += chunk;
            vTaskDelay(pdMS_TO_TICKS(25));
        }

        audio_rec_release();
        s_uploading = false;
        if (ok) {
            ESP_LOGI(TAG, "upload complete id=%lu", (unsigned long)id);
        } else {
            pet_ui_set_voice_state(PET_VOICE_IDLE);
            audio_play_sfx(AUDIO_SFX_SLEEP);
        }
    }
}

void mic_audio_init(esp_mqtt_client_handle_t client, const char *device_id)
{
    s_client = client;
    snprintf(s_audio_topic, sizeof(s_audio_topic), "iotlab/%s/mic/audio", device_id);
    snprintf(s_status_topic, sizeof(s_status_topic), "iotlab/%s/mic/status", device_id);
    if (!s_upload_task) {
        BaseType_t ok = xTaskCreatePinnedToCore(upload_task, "mic_up", 4096, NULL, 3, &s_upload_task, 0);
        configASSERT(ok == pdPASS);
    }
}

void mic_audio_subscribe(void)
{
    s_mqtt_up = true;
    if (s_client) {
        esp_mqtt_client_subscribe(s_client, s_status_topic, 1);
    }
}

void mic_audio_disconnected(void)
{
    s_mqtt_up = false;
    if (audio_is_recording()) {
        audio_rec_stop(NULL);
        audio_rec_release();
    }
    pet_ui_set_voice_state(PET_VOICE_IDLE);
}

bool mic_audio_event(esp_mqtt_event_handle_t e)
{
    if (!e->topic || e->topic_len != (int)strlen(s_status_topic) ||
        memcmp(e->topic, s_status_topic, e->topic_len) != 0) {
        return false;
    }
    char buf[192] = { 0 };
    int n = e->data_len < (int)sizeof(buf) - 1 ? e->data_len : (int)sizeof(buf) - 1;
    if (n > 0) memcpy(buf, e->data, n);
    ESP_LOGI(TAG, "mic status: %s", buf);
    if (strstr(buf, "\"empty\"") || strstr(buf, "\"error\"")) {
        pet_ui_set_voice_state(PET_VOICE_IDLE);
        audio_play_sfx(AUDIO_SFX_SLEEP);
    }
    return true;
}

/* Only the touch task owns this flag. Upload takes ownership on release. */
static bool touch_capture;

void mic_audio_prepare(void)
{
    touch_capture = false;
    if (!s_mqtt_up || s_uploading) return;
    if (tts_stream_interrupt()) {
        ESP_LOGI(TAG, "touch interrupted voice playback");
        /* A bounded drain avoids recording the speaker tail. */
        for (unsigned i = 0; i < 30 && tts_stream_busy(); ++i)
            vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (!audio_is_speaking() && !tts_stream_busy())
        touch_capture = audio_rec_start();
}

void mic_audio_discard(void)
{
    if (!touch_capture) return;
    touch_capture = false;
    audio_rec_stop(NULL);
    audio_rec_release();
}

void mic_audio_talk_start(void)
{
    if (!s_mqtt_up || s_uploading || audio_is_speaking()) {
        mic_audio_discard();
        ESP_LOGW(TAG, "talk ignored (mqtt=%d up=%d spk=%d)", s_mqtt_up, s_uploading, audio_is_speaking());
        return;
    }
    if (!touch_capture || !audio_is_recording()) {
        mic_audio_prepare();
        if (!touch_capture) return;
    }
    pet_ui_set_voice_state(PET_VOICE_LISTENING);
    ESP_LOGI(TAG, "recording started (hold touch to speak)...");
}

void mic_audio_talk_stop(void)
{
    if (!touch_capture) return;
    touch_capture = false;
    const int16_t *pcm = NULL;
    size_t samples = audio_rec_stop(&pcm);
    if (samples < MIC_MIN_SAMPLES) {
        ESP_LOGI(TAG, "recording too short (%u samples), ignored", (unsigned)samples);
        audio_rec_release();
        pet_ui_set_voice_state(PET_VOICE_IDLE);
        return;
    }
    s_pending_pcm = pcm;
    s_pending_samples = samples;
    s_uploading = true;
    audio_play_sfx(AUDIO_SFX_WAKE);
    pet_ui_set_voice_state(PET_VOICE_THINKING);
    if (s_upload_task) {
        xTaskNotifyGive(s_upload_task);
    }
}
