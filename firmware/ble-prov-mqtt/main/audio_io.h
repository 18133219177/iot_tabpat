#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_EQ_BANDS 7

typedef enum {
    AUDIO_SFX_BOOT = 0,
    AUDIO_SFX_TAP,
    AUDIO_SFX_WHOA,
    AUDIO_SFX_DIZZY,
    AUDIO_SFX_LOVE,
    AUDIO_SFX_WAKE,
    AUDIO_SFX_SLEEP,
} audio_sfx_t;

typedef struct {
    bool mic_ok;
    int rms;                      /* 当前 16-bit PCM RMS (0..32767) */
    int peak_rms;                 /* 近期峰值 RMS（便于串口查看拍手/人声峰值） */
    float db;                     /* 估算 dBFS (-90..0) */
    uint8_t level;                /* 归一化音量 0..100 */
    uint8_t bands[AUDIO_EQ_BANDS];/* 7 段实时频谱能量 0..100（驱动 MOOD_MUSIC） */
    uint32_t frames;              /* 累计采音帧数 */
} audio_mic_t;

void audio_io_start(void);
void audio_set_muted(bool muted);
void audio_set_volume(int pct);   /* 0..100，默认 35 */
void audio_play_sfx(audio_sfx_t sfx);
bool audio_write_pcm16(const int16_t *samples, size_t count);
void audio_mic_get(audio_mic_t *out);
void audio_mic_reset_peak(void);

bool audio_play_speech(const int16_t *samples, size_t count);
bool audio_is_speaking(void);
unsigned audio_speech_level(void);
bool audio_speech_begin(void);
void audio_speech_end(void);

/* PSRAM 按住说话录音缓冲（16kHz 16-bit mono，最长 10 秒） */
bool   audio_rec_start(void);
size_t audio_rec_stop(const int16_t **out_pcm);
void   audio_rec_release(void);
bool   audio_is_recording(void);
