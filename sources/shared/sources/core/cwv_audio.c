/* Shared native CWA -> platform PCM playback bridge (plus legacy v1 WAV). */
#include "core/cwv_audio.h"
#include "core/cwv_cwa.h"
#include "core/cwv_wav.h"
#include "core/cwv_platform.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

extern int load_audio_resource(CwvRenderer *r, const char *url,
                               unsigned char **data, size_t *size);

static int16_t *g_samples;
static size_t g_frames;
static double g_volume = 1.0;
static char g_url[1024];
static int g_paused;

int cwv_audio_play_url(CwvRenderer *renderer, const char *url,
                       int loop, double volume)
{
    unsigned char *file_data = NULL;
    size_t file_size = 0;
    CwvCwaInfo cwa;
    int16_t *samples = NULL;
    size_t frames = 0;
    unsigned rate = 0, channels = 0;

    if (!renderer || !url || !*url) return -1;
    if (g_samples && strcmp(g_url, url) == 0 && g_paused) {
        cwv_audio_resume();
        return 0;
    }
    if (load_audio_resource(renderer, url, &file_data, &file_size) < 0 || !file_data)
        return -2;
    if (!cwv_cwa_parse(file_data, file_size, &cwa)) {
        free(file_data);
        return -3;
    }
    if (cwa.version == 2) {
        if (!cwv_cwa_decode_s16(&cwa, &samples, &frames, &rate, &channels)) {
            free(file_data);
            return -5;
        }
    } else {
        if (cwa.media_type != CWV_CWA_MEDIA_WAV) {
            free(file_data);
            return -4;
        }
        if (!cwv_wav_decode_s16(cwa.data, cwa.data_length, &samples,
                                &frames, &rate, &channels)) {
            free(file_data);
            return -5;
        }
    }
    free(file_data);
    cwv_audio_stop();
    g_samples = samples;
    g_frames = frames;
    snprintf(g_url, sizeof(g_url), "%s", url);
    g_paused = 0;
    g_volume = volume < 0.0 ? 0.0 : (volume > 1.0 ? 1.0 : volume);
    if (cwv_audio_platform_play(g_samples, g_frames, rate, channels,
                               loop != 0, g_volume) < 0) {
        free(g_samples);
        g_samples = NULL;
        g_frames = 0;
        return -6;
    }
    return 0;
}

void cwv_audio_pause(void) { cwv_audio_platform_pause(); g_paused = 1; }
void cwv_audio_resume(void) { cwv_audio_platform_resume(); g_paused = 0; }
void cwv_audio_stop(void)
{
    cwv_audio_platform_stop();
    free(g_samples);
    g_samples = NULL;
    g_frames = 0;
    g_url[0] = 0;
    g_paused = 0;
}
void cwv_audio_set_volume(double volume)
{
    g_volume = volume < 0.0 ? 0.0 : (volume > 1.0 ? 1.0 : volume);
    cwv_audio_platform_set_volume(g_volume);
}
void cwv_audio_shutdown(void) { cwv_audio_stop(); cwv_audio_platform_shutdown(); }
