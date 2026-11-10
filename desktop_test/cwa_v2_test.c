#include "core/cwv_cwa.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(const char *path, const char *kind)
{
    FILE *file = fopen(path, "rb");
    unsigned char *blob;
    long length;
    CwvCwaInfo info;
    int16_t *samples = NULL;
    size_t frames = 0, i;
    unsigned rate = 0, channels = 0;
    assert(file);
    assert(fseek(file, 0, SEEK_END) == 0); length = ftell(file); assert(length > 0);
    assert(fseek(file, 0, SEEK_SET) == 0);
    blob = (unsigned char *)malloc((size_t)length); assert(blob);
    assert(fread(blob, 1, (size_t)length, file) == (size_t)length); fclose(file);
    assert(cwv_cwa_parse(blob, (size_t)length, &info));
    assert(info.version == 2 && info.codec == CWV_CWA_CODEC_CWA_RICE);
    assert(cwv_cwa_decode_s16(&info, &samples, &frames, &rate, &channels));
    assert(rate == 44100 && channels == 1);
    if (!strcmp(kind, "s16")) {
        const int16_t expected[] = { 0, 1200, 2400, 3600, 2400, 1200, 0, -1200 };
        assert(frames == 8);
        for (i = 0; i < frames; ++i) assert(samples[i] == expected[i]);
    } else if (!strcmp(kind, "u8")) {
        const int16_t expected[] = { -32768, 0, 32512, -16384, 16384 };
        assert(frames == 5);
        for (i = 0; i < frames; ++i) assert(samples[i] == expected[i]);
    } else if (!strcmp(kind, "s24")) {
        const int16_t expected[] = { -32768, -1, -1, 1, 32767 };
        assert(frames == 5);
        for (i = 0; i < frames; ++i) assert(samples[i] == expected[i]);
    } else if (!strcmp(kind, "s32")) {
        const int16_t expected[] = { -32768, -1, -1, 0, 1, 32767 };
        assert(frames == 6);
        for (i = 0; i < frames; ++i) assert(samples[i] == expected[i]);
    } else if (!strcmp(kind, "f32")) {
        const int16_t expected[] = { -32768, -16383, 0, 16383, 32767, 0 };
        assert(frames == 6);
        for (i = 0; i < frames; ++i) assert(samples[i] == expected[i]);
    } else if (!strcmp(kind, "sine")) {
        assert(frames == 44100);
        assert(samples[0] == 0 && samples[1] == 1252 && samples[2] == 2501 && samples[3] == 3739);
    } else assert(0 && "unknown test kind");
    free(samples); free(blob);
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    check(argv[1], argv[2]);
    puts("CWA V2 TEST PASSED (native PCM decode)");
    return 0;
}
