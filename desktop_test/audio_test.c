#include "core/cwv_audio.h"
#include "core/cwv_cwa.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static unsigned char fixture[24 + 8 + 44 + 2];
static int play_calls, pause_calls, resume_calls, stop_calls;
static unsigned seen_rate, seen_channels;
static size_t seen_frames;

static void wr16(unsigned char *p, unsigned v) { p[0]=(unsigned char)v; p[1]=(unsigned char)(v>>8); }
static void wr32(unsigned char *p, unsigned v) { p[0]=(unsigned char)v; p[1]=(unsigned char)(v>>8); p[2]=(unsigned char)(v>>16); p[3]=(unsigned char)(v>>24); }

int load_audio_resource(CwvRenderer *r, const char *url, unsigned char **out, size_t *size) {
    (void)r; (void)url;
    *out = (unsigned char *)malloc(sizeof(fixture));
    if (!*out) return -1;
    memcpy(*out, fixture, sizeof(fixture)); *size = sizeof(fixture); return 0;
}
int cwv_audio_platform_play(const int16_t *samples, size_t frames, unsigned rate,
                            unsigned channels, int loop, double volume) {
    assert(samples && samples[0] == 1234); assert(loop == 1); assert(volume > 0.74 && volume < 0.76);
    play_calls++; seen_rate=rate; seen_channels=channels; seen_frames=frames; return 0;
}
void cwv_audio_platform_pause(void) { pause_calls++; }
void cwv_audio_platform_resume(void) { resume_calls++; }
void cwv_audio_platform_stop(void) { stop_calls++; }
void cwv_audio_platform_set_volume(double volume) { assert(volume >= 0.0 && volume <= 1.0); }
void cwv_audio_platform_shutdown(void) {}

int main(void) {
    unsigned char *wav = fixture + 32;
    CwvRenderer renderer; memset(&renderer, 0, sizeof(renderer));
    memcpy(fixture, "CWAF", 4); wr16(fixture+4, 1); wr16(fixture+8, CWV_CWA_MEDIA_WAV);
    wr16(fixture+10, CWV_CWA_CODEC_PCM_S16LE); wr32(fixture+12, 24); /* 46-byte RIFF */
    fixture[16]=46; wr32(fixture+24, (unsigned long)CWV_CWA_CHUNK_DATA); wr32(fixture+28, 46);
    memcpy(wav, "RIFF", 4); wr32(wav+4, 38); memcpy(wav+8, "WAVEfmt ", 8);
    wr32(wav+16, 16); wr16(wav+20, 1); wr16(wav+22, 1); wr32(wav+24, 44100);
    wr32(wav+28, 88200); wr16(wav+32, 2); wr16(wav+34, 16);
    memcpy(wav+36, "data", 4); wr32(wav+40, 2); wr16(wav+44, 1234);
    assert(cwv_audio_play_url(&renderer, "tone.cwa", 1, 0.75) == 0);
    assert(play_calls == 1 && seen_rate == 44100 && seen_channels == 1 && seen_frames == 1);
    cwv_audio_pause(); cwv_audio_play_url(&renderer, "tone.cwa", 1, 0.75);
    assert(pause_calls == 1 && resume_calls == 1 && play_calls == 1);
    cwv_audio_set_volume(0.5); cwv_audio_stop();
    assert(stop_calls >= 1);
    return 0;
}
