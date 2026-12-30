#include "sound_fx.h"
#include "board.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define PCM_RATE 16000
#define BLOCK_FRAMES 256
#define DMA_BLOCKS 4

static i2c_master_dev_handle_t codec;
static i2s_chan_handle_t tx_channel;
static bool s_ready;
static volatile bool s_enabled = true;
static QueueHandle_t s_queue;

static bool IRAM_ATTR on_dma(i2s_chan_handle_t chan, i2s_event_data_t *ev, void *arg)
{
    (void)chan; (void)ev; (void)arg;
    return false;
}

static bool IRAM_ATTR tx_overflow(i2s_chan_handle_t chan, i2s_event_data_t *ev, void *arg)
{
    (void)chan; (void)ev; (void)arg;
    return false;
}

#include "codec.inc"

static void write_stereo_buf(const int32_t *buf, int frames)
{
    size_t sent = 0;
    (void)i2s_channel_write(tx_channel, buf, (size_t)frames * 8, &sent, pdMS_TO_TICKS(150));
}

static int32_t clamp_pcm(float s)
{
    if (s > 30000.0f) s = 30000.0f;
    if (s < -30000.0f) s = -30000.0f;
    return (int32_t)((uint32_t)(int32_t)s << 16);
}

static void emit_tone(int freq_hz, int dur_ms, int gain)
{
    if (!tx_channel || freq_hz <= 0 || dur_ms <= 0) return;
    int total = (PCM_RATE * dur_ms) / 1000;
    int32_t buf[256];
    float phase = 0.0f;
    float step = (2.0f * 3.14159265f * (float)freq_hz) / (float)PCM_RATE;
    int pos = 0;
    while (pos < total) {
        int n = total - pos;
        if (n > 128) n = 128;
        for (int i = 0; i < n; ++i) {
            int p = pos + i;
            float env = 1.0f;
            if (p < 48) env = (float)p / 48.0f;
            else if (p > total - 96) env = (float)(total - p) / 96.0f;
            if (env < 0) env = 0;
            /* Rich warm synth voice (fundamental + gentle 2nd harmonic) at full clean loudness */
            float w = 0.80f * sinf(phase) + 0.20f * sinf(phase * 2.0f);
            int32_t v = clamp_pcm(w * env * (float)gain);
            buf[i * 2] = v;
            buf[i * 2 + 1] = v;
            phase += step;
        }
        write_stereo_buf(buf, n);
        pos += n;
    }
}

static void emit_sweep(float f0, float f1, int dur_ms, int gain)
{
    int total = (PCM_RATE * dur_ms) / 1000;
    int32_t buf[256];
    float phase = 0.0f;
    int pos = 0;
    while (pos < total) {
        int n = total - pos;
        if (n > 128) n = 128;
        for (int i = 0; i < n; ++i) {
            int p = pos + i;
            float u = (float)p / (float)total;
            float freq = f0 + (f1 - f0) * u;
            float env = (u < 0.08f) ? (u / 0.08f) : (u > 0.85f ? (1.0f - u) / 0.15f : 1.0f);
            float w = 0.72f * sinf(phase) + 0.28f * sinf(phase * 2.0f);
            int32_t v = clamp_pcm(w * env * (float)gain);
            buf[i * 2] = v;
            buf[i * 2 + 1] = v;
            phase += (2.0f * 3.14159265f * freq) / (float)PCM_RATE;
        }
        write_stereo_buf(buf, n);
        pos += n;
    }
}

static void emit_silence(int dur_ms)
{
    int total = (PCM_RATE * dur_ms) / 1000;
    int32_t buf[256];
    memset(buf, 0, sizeof buf);
    while (total > 0) {
        int n = total > 128 ? 128 : total;
        write_stereo_buf(buf, n);
        total -= n;
    }
}

static void emit_chord(float f1, float f2, float f3, int dur_ms, int gain)
{
    int total = (PCM_RATE * dur_ms) / 1000;
    int32_t buf[256];
    float p1 = 0, p2 = 0, p3 = 0;
    float s1 = (2.0f * 3.14159265f * f1) / (float)PCM_RATE;
    float s2 = (2.0f * 3.14159265f * f2) / (float)PCM_RATE;
    float s3 = (2.0f * 3.14159265f * f3) / (float)PCM_RATE;
    int pos = 0;
    while (pos < total) {
        int n = total - pos;
        if (n > 128) n = 128;
        for (int i = 0; i < n; ++i) {
            float u = (float)(pos + i) / (float)total;
            float env = (u < 0.03f) ? (u / 0.03f) : powf(1.0f - u, 1.35f);
            float w = (sinf(p1) + sinf(p2) + sinf(p3)) / 3.0f;
            int32_t v = clamp_pcm(w * env * (float)gain);
            buf[i * 2] = v;
            buf[i * 2 + 1] = v;
            p1 += s1; p2 += s2; p3 += s3;
        }
        write_stereo_buf(buf, n);
        pos += n;
    }
}

/* Synced to the 2.15s "Key-Turn" boot animation:
 *   0-340ms:  CRT scanline split sweep
 *   340-740ms: Counter-rotating cipher ratchet clicks
 *   740-1060ms: Vault latch snap chord (eyes wide + sparks)
 *   1060-1860ms: Warm retro resolve (wordmark + wink) */
static void emit_boot_jingle(void)
{
    emit_sweep(170.0f, 540.0f, 340, 21000);
    for (int i = 0; i < 5; ++i) {
        emit_tone(1250 + i * 110, 18, 22000);
        emit_silence(62);
    }
    emit_chord(523.25f, 659.25f, 783.99f, 320, 28000); /* C5 + E5 + G5 snap */
    emit_tone(784, 110, 25000);  /* G5 */
    emit_tone(659, 110, 25000);  /* E5 */
    emit_tone(1047, 130, 27000); /* C6 */
    emit_chord(523.25f, 783.99f, 1046.5f, 450, 27000); /* Final resolve + tail */
}

static void sfx_task(void *arg)
{
    (void)arg;
    sfx_id_t id;
    for (;;) {
        if (xQueueReceive(s_queue, &id, portMAX_DELAY) != pdTRUE) continue;
        if (!s_ready || !s_enabled) continue;
        if (i2s_channel_enable(tx_channel) != ESP_OK) continue;
        (void)codec_write(0x31, 0x00);
        (void)codec_write(0x32, 0xbf); /* Full 0 dB clean DAC output */
        switch (id) {
        case SFX_BOOT:   emit_boot_jingle(); break;
        case SFX_TICK:   emit_tone(980, 14, 15000); break;
        case SFX_UNLOCK: emit_tone(587, 65, 25000); emit_tone(880, 95, 26000); emit_chord(587.33f, 880.0f, 1174.66f, 220, 27000); break;
        case SFX_DENIED: emit_tone(210, 90, 27000); emit_silence(35); emit_tone(145, 130, 28000); break;
        case SFX_ARM:    emit_tone(1100, 38, 22000); emit_tone(1480, 30, 20000); break;
        case SFX_LOCK:   emit_tone(784, 48, 23000); emit_tone(523, 60, 24000); emit_tone(330, 90, 25000); break;
        case SFX_PAIR:   emit_tone(740, 48, 23000); emit_tone(988, 65, 24000); break;
        case SFX_WARN:   emit_tone(460, 75, 26000); emit_silence(30); emit_tone(460, 75, 26000); break;
        default: break;
        }
        (void)codec_write(0x31, 0x60);
        (void)i2s_channel_disable(tx_channel);
    }
}

bool sound_fx_init(void)
{
    i2c_master_bus_handle_t bus = (i2c_master_bus_handle_t)board_i2c_bus();
    if (!bus) return false;
    const i2c_device_config_t cfg = { .device_address = 0x18, .scl_speed_hz = 100000 };
    if (i2c_master_bus_add_device(bus, &cfg, &codec) != ESP_OK) return false;
    if (codec_init() != ESP_OK || i2s_init() != ESP_OK) return false;
    s_queue = xQueueCreate(6, sizeof(sfx_id_t));
    if (!s_queue) return false;
    s_ready = true;
    xTaskCreate(sfx_task, "sfx", 4096, NULL, 2, NULL);
    return true;
}

void sound_fx_set_enabled(bool on) { s_enabled = on; }
bool sound_fx_enabled(void) { return s_enabled; }

void sound_fx_play(sfx_id_t id)
{
    if (!s_ready || !s_enabled || !s_queue || id == SFX_NONE) return;
    (void)xQueueSend(s_queue, &id, 0);
}
