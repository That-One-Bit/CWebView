#include <assert.h>
#include <string.h>
#include "core/cwv_cwa.h"

static void wr16(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
}
static void wr32(unsigned char *p, unsigned long v) {
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}
static void wr64(unsigned char *p, unsigned long long v) {
    wr32(p, (unsigned long)v); wr32(p + 4, (unsigned long)(v >> 32));
}

int main(void) {
    unsigned char blob[24 + 8 + 4 + 8 + 4];
    CwvCwaInfo info;
    memset(blob, 0, sizeof(blob));
    memcpy(blob, "CWAF", 4);
    wr16(blob + 4, 1); wr16(blob + 6, 0);
    wr16(blob + 8, CWV_CWA_MEDIA_WAV);
    wr16(blob + 10, CWV_CWA_CODEC_PCM_S16LE);
    wr32(blob + 12, 24); wr64(blob + 16, 4);
    wr32(blob + 24, (unsigned long)CWV_CWA_CHUNK_DATA);
    wr32(blob + 28, 4);
    blob[32] = 0x11; blob[33] = 0x22; blob[34] = 0x33; blob[35] = 0x44;
    wr32(blob + 36, (unsigned long)CWV_CWA_CHUNK_META);
    wr32(blob + 40, 4);
    memcpy(blob + 44, "test", 4);

    assert(cwv_cwa_is(blob, sizeof(blob)));
    assert(cwv_cwa_parse(blob, sizeof(blob), &info));
    assert(info.version == 1 && info.media_type == CWV_CWA_MEDIA_WAV);
    assert(info.codec == CWV_CWA_CODEC_PCM_S16LE && info.data_size == 4);
    assert(info.data_length == 4 && info.data[0] == 0x11 && info.data[3] == 0x44);
    assert(info.meta_length == 4 && !memcmp(info.meta, "test", 4));
    assert(!strcmp(cwv_cwa_media_type_name(info.media_type), "WAV"));
    assert(!strcmp(cwv_cwa_codec_name(info.codec), "PCM signed 16-bit LE"));

    assert(!cwv_cwa_parse(blob, 23, &info));              /* truncated header */
    assert(!cwv_cwa_parse(blob, sizeof(blob) - 1, &info)); /* truncated chunk */
    wr32(blob + 28, 3);
    assert(!cwv_cwa_parse(blob, sizeof(blob), &info));    /* size mismatch */
    wr32(blob + 28, 4);
    wr32(blob + 36, (unsigned long)CWV_CWA_CHUNK_DATA);
    assert(!cwv_cwa_parse(blob, sizeof(blob), &info));    /* duplicate DATA */
    return 0;
}
