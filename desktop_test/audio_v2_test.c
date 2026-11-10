#include "core/cwv_audio.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static const char *fixture_path;
static unsigned calls, seen_rate, seen_channels;
static size_t seen_frames;

int load_audio_resource(CwvRenderer *renderer, const char *url,
                        unsigned char **out, size_t *size)
{
    FILE *file;
    long length;
    (void)renderer; (void)url;
    file = fopen(fixture_path, "rb"); if (!file) return -1;
    fseek(file, 0, SEEK_END); length = ftell(file); fseek(file, 0, SEEK_SET);
    if (length <= 0) { fclose(file); return -1; }
    *out = (unsigned char *)malloc((size_t)length);
    if (!*out || fread(*out, 1, (size_t)length, file) != (size_t)length) {
        free(*out); *out = NULL; fclose(file); return -1;
    }
    fclose(file); *size = (size_t)length; return 0;
}
int cwv_audio_platform_play(const int16_t *samples, size_t frames,
                            unsigned rate, unsigned channels, int loop, double volume)
{
    assert(samples && frames == 8 && samples[1] == 1200);
    assert(loop == 1 && volume > 0.74 && volume < 0.76);
    calls++; seen_rate=rate; seen_channels=channels; seen_frames=frames; return 0;
}
void cwv_audio_platform_pause(void) {}
void cwv_audio_platform_resume(void) {}
void cwv_audio_platform_stop(void) {}
void cwv_audio_platform_set_volume(double volume) { (void)volume; }
void cwv_audio_platform_shutdown(void) {}

int main(int argc, char **argv)
{
    CwvRenderer renderer;
    assert(argc == 2); fixture_path=argv[1];
    cwv_audio_shutdown();
    assert(cwv_audio_play_url(&renderer, "native.cwa", 1, 0.75) == 0);
    assert(calls == 1 && seen_rate == 44100 && seen_channels == 1 && seen_frames == 8);
    cwv_audio_stop();
    puts("AUDIO V2 TEST PASSED (native CWA playback route)");
    return 0;
}
