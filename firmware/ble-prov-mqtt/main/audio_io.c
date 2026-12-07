/*
 * audio_io.c — 双独立 I2S 音频引擎（MAX98357A 功放 + INMP441 麦克风）
 *
 * 引脚分配（ESP32-S3-N8R2）：
 *   - I2S_NUM_0 (TX -> MAX98357A): BCLK=GPIO15, LRC=GPIO16, DIN=GPIO17, 16kHz 16-bit Stereo
 *   - I2S_NUM_1 (RX <- INMP441):   SCK=GPIO40,  WS=GPIO41,  SD=GPIO42,  16kHz 32-bit Mono Left (L/R=GND)
 */

#include "audio_io.h"

#include <math.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#define TAG "AUDIO"

#define AUDIO_SAMPLE_RATE 16000

/* MAX98357A (I2S0 TX) */
#define PIN_SPK_BCLK GPIO_NUM_15
#define PIN_SPK_LRC  GPIO_NUM_16
#define PIN_SPK_DIN  GPIO_NUM_17

/* INMP441 (I2S1 RX) */
#define PIN_MIC_SCK  GPIO_NUM_40
#define PIN_MIC_WS   GPIO_NUM_41
#define PIN_MIC_SD   GPIO_NUM_42

#define MIC_FRAME_SAMPLES 256  /* 16ms @ 16kHz */
#define TWO_PI            6.2831853f

static i2s_chan_handle_t s_tx_chan = NULL;
static i2s_chan_handle_t s_rx_chan = NULL;
static QueueHandle_t s_sfx_q = NULL;
static SemaphoreHandle_t s_mic_lock = NULL;
static SemaphoreHandle_t s_tx_lock = NULL;

static volatile bool s_muted = false;
static volatile int s_vol_pct = 35;
static volatile bool s_speaking = false;
static unsigned s_voice_level;

unsigned audio_speech_level(void)
{
    return __atomic_load_n(&s_voice_level, __ATOMIC_RELAXED);
}
static audio_mic_t s_mic = { .db = -90.0f };

/* PSRAM 录音缓冲：10 秒 @ 16kHz 16-bit mono = 320KB */
#define AUDIO_REC_MAX_SAMPLES (AUDIO_SAMPLE_RATE * 10)
static int16_t *s_rec_buf = NULL;
static volatile size_t s_rec_len = 0;
static volatile bool s_recording = false;
static volatile bool s_rec_busy = false;

/* 7 个代表频段中心频率（Hz）：低音 / 人声基频 / 人声清晰度 / 拍手高频 */
static const float BAND_FREQS[AUDIO_EQ_BANDS] = {
    180.0f, 340.0f, 620.0f, 1100.0f, 2000.0f, 3400.0f, 5200.0f
};
static float s_goertzel_coeff[AUDIO_EQ_BANDS];

static void init_goertzel(void)
{
    for (int i = 0; i < AUDIO_EQ_BANDS; i++) {
        float w = TWO_PI * BAND_FREQS[i] / (float)AUDIO_SAMPLE_RATE;
        s_goertzel_coeff[i] = 2.0f * cosf(w);
    }
}

/* ---------------- 播音：写入单声道 16-bit PCM（自动扩成 L=R 立体声给 MAX98357A） ---------------- */
bool audio_write_pcm16(const int16_t *samples, size_t count)
{
    if (!s_tx_chan || !samples || count == 0 || s_muted) return false;

    int vol = s_vol_pct;
    if (vol <= 0) return false;
    if (vol > 100) vol = 100;

    int16_t stereo[256]; /* 128 stereo frames per chunk */
    size_t idx = 0;
    while (idx < count) {
        if (s_muted || s_vol_pct <= 0) return false;
        vol = s_vol_pct;
        size_t chunk = count - idx;
        if (chunk > 128) chunk = 128;
        unsigned magnitude = 0;
        for (size_t i = 0; i < chunk; i++) {
            if (s_speaking) magnitude += abs((int)samples[idx + i]);
            int32_t s = ((int32_t)samples[idx + i] * vol) / 100;
            if (s > 32767) s = 32767;
            if (s < -32768) s = -32768;
            stereo[i * 2]     = (int16_t)s;
            stereo[i * 2 + 1] = (int16_t)s;
        }
        size_t written = 0;
        if (i2s_channel_write(s_tx_chan, stereo, chunk * 2 * sizeof(int16_t), &written, pdMS_TO_TICKS(100)) != ESP_OK ||
            written != chunk * 2 * sizeof(int16_t)) return false;
        if (s_speaking) {
            unsigned mean = magnitude / chunk;
            unsigned target = mean > 60 ? (mean - 60) / 22 : 0;
            if (target > 100) target = 100;
            unsigned old = audio_speech_level();
            unsigned level = target >= old ? (old + target * 2) / 3 : (old * 3 + target) / 4;
            __atomic_store_n(&s_voice_level, level, __ATOMIC_RELAXED);
        }
        idx += chunk;
    }
    return true;
}

/* 发送短暂静音冲刷 DMA，避免音效结束留尾音 */
static void play_silence_ms(int ms)
{
    if (!s_tx_chan) return;
    int16_t zeros[128] = { 0 };
    int total = (AUDIO_SAMPLE_RATE * ms) / 1000;
    while (total > 0) {
        int n = total > 64 ? 64 : total;
        size_t written = 0;
        i2s_channel_write(s_tx_chan, zeros, n * 2 * sizeof(int16_t), &written, pdMS_TO_TICKS(50));
        total -= n;
    }
}

/* 合成平滑滑音（起止频率 + 淡入淡出包络，无咔哒声） */
static void play_sweep(float f0, float f1, int ms, float amp)
{
    if (!s_tx_chan || s_muted) return;
    int total = (AUDIO_SAMPLE_RATE * ms) / 1000;
    if (total <= 0) return;

    int16_t buf[128];
    float phase = 0.0f;
    int fade = total / 6;
    if (fade < 32) fade = 32;
    if (fade > 320) fade = 320;

    int i = 0;
    while (i < total) {
        int chunk = total - i;
        if (chunk > 128) chunk = 128;
        for (int j = 0; j < chunk; j++) {
            int n = i + j;
            float t = (float)n / (float)total;
            float freq = f0 + (f1 - f0) * t;
            phase += TWO_PI * freq / (float)AUDIO_SAMPLE_RATE;
            if (phase >= TWO_PI) phase -= TWO_PI;

            float env = 1.0f;
            if (n < fade) env = (float)n / (float)fade;
            else if (n > total - fade) env = (float)(total - n) / (float)fade;

            float val = sinf(phase) * env * amp * 28000.0f;
            buf[j] = (int16_t)val;
        }
        audio_write_pcm16(buf, (size_t)chunk);
        i += chunk;
    }
}

static void render_sfx(audio_sfx_t sfx)
{
    switch (sfx) {
    case AUDIO_SFX_BOOT:
        /* 赛博开机三和弦上行提示音 */
        play_sweep(523.25f, 523.25f, 75, 0.55f);
        play_sweep(659.25f, 659.25f, 75, 0.55f);
        play_sweep(783.99f, 1046.5f, 150, 0.65f);
        break;
    case AUDIO_SFX_TAP:
        play_sweep(880.0f, 1180.0f, 45, 0.40f);
        break;
    case AUDIO_SFX_WHOA:
        play_sweep(420.0f, 1260.0f, 180, 0.60f);
        break;
    case AUDIO_SFX_DIZZY:
        play_sweep(760.0f, 440.0f, 110, 0.50f);
        play_sweep(440.0f, 680.0f, 110, 0.50f);
        play_sweep(680.0f, 360.0f, 130, 0.50f);
        break;
    case AUDIO_SFX_LOVE:
        play_sweep(659.25f, 880.0f, 95, 0.50f);
        play_silence_ms(30);
        play_sweep(880.0f, 1174.6f, 140, 0.55f);
        break;
    case AUDIO_SFX_WAKE:
        play_sweep(440.0f, 880.0f, 120, 0.48f);
        break;
    case AUDIO_SFX_SLEEP:
        play_sweep(700.0f, 330.0f, 160, 0.42f);
        break;
    default:
        break;
    }
    play_silence_ms(40);
}

static void audio_tx_task(void *arg)
{
    (void)arg;
    audio_sfx_t sfx;
    while (true) {
        if (xQueueReceive(s_sfx_q, &sfx, portMAX_DELAY) == pdTRUE) {
            if (xSemaphoreTake(s_tx_lock, 0) == pdTRUE) {
                render_sfx(sfx);
                xSemaphoreGive(s_tx_lock);
            }
        }
    }
}

/* ---------------- 录音：INMP441 实时采集 + 去直流 + 7 频段能量估算 ---------------- */
static void audio_rx_task(void *arg)
{
    (void)arg;
    static int32_t raw[MIC_FRAME_SAMPLES];
    static float pcm[MIC_FRAME_SAMPLES];
    float dc = 0.0f;
    float smooth_bands[AUDIO_EQ_BANDS] = { 0 };
    float smooth_lvl = 0.0f;

    while (true) {
        size_t bytes_read = 0;
        esp_err_t err = i2s_channel_read(s_rx_chan, raw, sizeof(raw), &bytes_read, pdMS_TO_TICKS(200));
        if (err != ESP_OK || bytes_read == 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        int n = (int)(bytes_read / sizeof(int32_t));
        if (n <= 0) continue;

        /* INMP441 输出 24-bit 左对齐在 32-bit 槽内，右移 16 位转有符号 16-bit 并滤除直流偏置 */
        double sum_sq = 0.0;
        bool rec_on = s_recording && (s_rec_buf != NULL);
        size_t rec_pos = s_rec_len;
        for (int i = 0; i < n; i++) {
            float s = (float)(raw[i] >> 16);
            dc = dc * 0.992f + s * 0.008f;
            float ac = s - dc;
            pcm[i] = ac;
            sum_sq += (double)ac * (double)ac;
            if (rec_on && rec_pos < AUDIO_REC_MAX_SAMPLES) {
                /* 2.5x 温和增益，保证桌面 30~60cm 距离说话给 Whisper 足够清晰度 */
                float boosted = ac * 2.5f;
                if (boosted > 32767.0f) boosted = 32767.0f;
                else if (boosted < -32768.0f) boosted = -32768.0f;
                s_rec_buf[rec_pos++] = (int16_t)boosted;
            }
        }
        if (rec_on) {
            s_rec_len = rec_pos;
            if (rec_pos >= AUDIO_REC_MAX_SAMPLES) {
                s_recording = false;
            }
        }

        float rms = sqrtf((float)(sum_sq / (double)n));
        float db = (rms > 1.0f) ? (20.0f * log10f(rms / 32768.0f)) : -90.0f;

        /* 映射到 0..100（-58dB 安静环境 -> 0，-14dB 拍手/近距离说话 -> 100） */
        float norm = (db + 58.0f) * (100.0f / 44.0f);
        if (norm < 0.0f) norm = 0.0f;
        if (norm > 100.0f) norm = 100.0f;
        smooth_lvl = (norm > smooth_lvl) ? (smooth_lvl * 0.35f + norm * 0.65f)
                                         : (smooth_lvl * 0.80f + norm * 0.20f);

        /* 7 频段 Goertzel 实时频谱（单帧 256 点在 240MHz ESP32-S3 上耗时 < 0.3ms） */
        uint8_t out_bands[AUDIO_EQ_BANDS];
        for (int b = 0; b < AUDIO_EQ_BANDS; b++) {
            float coeff = s_goertzel_coeff[b];
            float q0 = 0.0f, q1 = 0.0f, q2 = 0.0f;
            for (int i = 0; i < n; i++) {
                q0 = coeff * q1 - q2 + pcm[i];
                q2 = q1;
                q1 = q0;
            }
            float power = q1 * q1 + q2 * q2 - q1 * q2 * coeff;
            if (power < 0.0f) power = 0.0f;
            float mag = sqrtf(power) / (float)(n / 2);
            float bdb = (mag > 1.0f) ? (20.0f * log10f(mag / 32768.0f)) : -90.0f;
            float bn = (bdb + 64.0f) * (100.0f / 46.0f);
            if (bn < 0.0f) bn = 0.0f;
            if (bn > 100.0f) bn = 100.0f;
            smooth_bands[b] = (bn > smooth_bands[b]) ? (smooth_bands[b] * 0.30f + bn * 0.70f)
                                                     : (smooth_bands[b] * 0.78f + bn * 0.22f);
            out_bands[b] = (uint8_t)(smooth_bands[b] + 0.5f);
        }

        if (xSemaphoreTake(s_mic_lock, pdMS_TO_TICKS(5)) == pdTRUE) {
            s_mic.mic_ok = true;
            s_mic.rms = (int)(rms + 0.5f);
            if (s_mic.rms > s_mic.peak_rms) s_mic.peak_rms = s_mic.rms;
            s_mic.db = db;
            s_mic.level = (uint8_t)(smooth_lvl + 0.5f);
            memcpy(s_mic.bands, out_bands, sizeof(out_bands));
            s_mic.frames++;
            xSemaphoreGive(s_mic_lock);
        }
    }
}

void audio_io_start(void)
{
    init_goertzel();
    s_mic_lock = xSemaphoreCreateMutex();
    s_tx_lock = xSemaphoreCreateMutex();
    configASSERT(s_tx_lock);
    s_sfx_q = xQueueCreate(6, sizeof(audio_sfx_t));

    /* 1. 初始化 I2S_NUM_0 (MAX98357A TX) */
    i2s_chan_config_t tx_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    tx_cfg.dma_desc_num = 6;
    tx_cfg.dma_frame_num = 256;
    tx_cfg.auto_clear = true;
    if (i2s_new_channel(&tx_cfg, &s_tx_chan, NULL) == ESP_OK) {
        i2s_std_config_t std_tx = {
            .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
            .gpio_cfg = {
                .mclk = I2S_GPIO_UNUSED,
                .bclk = PIN_SPK_BCLK,
                .ws   = PIN_SPK_LRC,
                .dout = PIN_SPK_DIN,
                .din  = I2S_GPIO_UNUSED,
                .invert_flags = { false, false, false },
            },
        };
        if (i2s_channel_init_std_mode(s_tx_chan, &std_tx) == ESP_OK &&
            i2s_channel_enable(s_tx_chan) == ESP_OK) {
            xTaskCreatePinnedToCore(audio_tx_task, "audio_tx", 3072, NULL, 4, NULL, 0);
            ESP_LOGI(TAG, "MAX98357A I2S0 TX ready (BCLK=%d LRC=%d DIN=%d, %dHz)",
                     PIN_SPK_BCLK, PIN_SPK_LRC, PIN_SPK_DIN, AUDIO_SAMPLE_RATE);
        } else {
            ESP_LOGE(TAG, "MAX98357A I2S0 TX init failed");
            s_tx_chan = NULL;
        }
    }

    /* 2. 初始化 I2S_NUM_1 (INMP441 RX) */
    i2s_chan_config_t rx_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    rx_cfg.dma_desc_num = 6;
    rx_cfg.dma_frame_num = MIC_FRAME_SAMPLES;
    if (i2s_new_channel(&rx_cfg, NULL, &s_rx_chan) == ESP_OK) {
        i2s_std_config_t std_rx = {
            .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
            .gpio_cfg = {
                .mclk = I2S_GPIO_UNUSED,
                .bclk = PIN_MIC_SCK,
                .ws   = PIN_MIC_WS,
                .dout = I2S_GPIO_UNUSED,
                .din  = PIN_MIC_SD,
                .invert_flags = { false, false, false },
            },
        };
        std_rx.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
        if (i2s_channel_init_std_mode(s_rx_chan, &std_rx) == ESP_OK &&
            i2s_channel_enable(s_rx_chan) == ESP_OK) {
            xTaskCreatePinnedToCore(audio_rx_task, "audio_rx", 4096, NULL, 3, NULL, 0);
            ESP_LOGI(TAG, "INMP441 I2S1 RX ready (SCK=%d WS=%d SD=%d, %dHz)",
                     PIN_MIC_SCK, PIN_MIC_WS, PIN_MIC_SD, AUDIO_SAMPLE_RATE);
        } else {
            ESP_LOGE(TAG, "INMP441 I2S1 RX init failed");
            s_rx_chan = NULL;
        }
    }
}

void audio_set_muted(bool muted)
{
    s_muted = muted;
}

void audio_set_volume(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    s_vol_pct = pct;
}

void audio_play_sfx(audio_sfx_t sfx)
{
    if (!s_sfx_q || !s_tx_chan || s_muted) return;
    xQueueSend(s_sfx_q, &sfx, 0);
}

void audio_mic_get(audio_mic_t *out)
{
    if (!out) return;
    if (s_mic_lock && xSemaphoreTake(s_mic_lock, pdMS_TO_TICKS(10)) == pdTRUE) {
        *out = s_mic;
        xSemaphoreGive(s_mic_lock);
    } else {
        memset(out, 0, sizeof(*out));
        out->db = -90.0f;
    }
}

void audio_mic_reset_peak(void)
{
    if (s_mic_lock && xSemaphoreTake(s_mic_lock, pdMS_TO_TICKS(10)) == pdTRUE) {
        s_mic.peak_rms = 0;
        xSemaphoreGive(s_mic_lock);
    }
}

/* Own I2S for the entire utterance; UI/microphone/MQTT continue on their tasks. */
bool audio_play_speech(const int16_t *samples, size_t count)
{
    if (!audio_speech_begin()) return false;
    bool ok = audio_write_pcm16(samples, count);
    audio_speech_end();
    return ok;
}

bool audio_speech_begin(void)
{
    if (s_muted || !s_tx_chan || !s_tx_lock || xSemaphoreTake(s_tx_lock,pdMS_TO_TICKS(3000))!=pdTRUE) return false;
    s_speaking=true;
    return true;
}
void audio_speech_end(void)
{
    __atomic_store_n(&s_voice_level, 0, __ATOMIC_RELAXED);
    play_silence_ms(120);
    s_speaking=false;
    xSemaphoreGive(s_tx_lock);
}

bool audio_is_speaking(void)
{
    return s_speaking;
}

bool audio_rec_start(void)
{
    if (!s_rx_chan || s_recording || s_rec_busy) return false;
    if (!s_rec_buf) {
        s_rec_buf = heap_caps_malloc(AUDIO_REC_MAX_SAMPLES * sizeof(int16_t),
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_rec_buf) {
            ESP_LOGE(TAG, "PSRAM alloc failed for mic recorder");
            return false;
        }
    }
    s_rec_len = 0;
    s_rec_busy = true;
    s_recording = true;
    return true;
}

size_t audio_rec_stop(const int16_t **out_pcm)
{
    s_recording = false;
    /* 等正在跑的那 16ms 帧落盘 */
    vTaskDelay(pdMS_TO_TICKS(25));
    size_t n = s_rec_len;
    if (out_pcm) *out_pcm = s_rec_buf;
    return n;
}

void audio_rec_release(void)
{
    s_recording = false;
    s_rec_len = 0;
    s_rec_busy = false;
}

bool audio_is_recording(void)
{
    return s_recording;
}
