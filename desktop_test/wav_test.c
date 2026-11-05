#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "core/cwv_wav.h"

static void wr16(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
}
static void wr32(unsigned char *p, unsigned long v) {
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

int main(void) {
    unsigned char wav[48];
    int16_t *samples = NULL;
    size_t frames = 0;
    unsigned rate = 0, channels = 0;
    memset(wav, 0, sizeof(wav));
    memcpy(wav, "RIFF", 4); wr32(wav + 4, 40); memcpy(wav + 8, "WAVE", 4);
    memcpy(wav + 12, "fmt ", 4); wr32(wav + 16, 16);
    wr16(wav + 20, 1); wr16(wav + 22, 2);
    wr32(wav + 24, 44100); wr32(wav + 28, 176400);
    wr16(wav + 32, 4); wr16(wav + 34, 16);
    memcpy(wav + 36, "data", 4); wr32(wav + 40, 4);
    wr16(wav + 44, 0x8000); wr16(wav + 46, 0x7fff);

    assert(cwv_wav_decode_s16(wav, sizeof(wav), &samples, &frames, &rate, &channels));
    assert(frames == 1 && rate == 44100 && channels == 2);
    assert(samples[0] == -32768 && samples[1] == 32767);
    free(samples);
    samples = NULL;
    assert(!cwv_wav_decode_s16(wav, sizeof(wav) - 1, &samples, &frames, &rate, &channels));
    wr32(wav + 40, 5);
    assert(!cwv_wav_decode_s16(wav, sizeof(wav), &samples, &frames, &rate, &channels));
    return 0;
}
