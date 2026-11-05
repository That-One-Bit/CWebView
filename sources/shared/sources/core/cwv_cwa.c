/* Shared CWA v1 container validation and metadata access. */
#include "core/cwv_cwa.h"
#include <string.h>

static unsigned rd16(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static unsigned rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) |
           ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static unsigned long long rd64(const unsigned char *p)
{
    return (unsigned long long)rd32(p) |
           ((unsigned long long)rd32(p + 4) << 32);
}

int cwv_cwa_is(const unsigned char *buf, size_t len)
{
    return buf && len >= CWV_CWA_HEADER_SIZE &&
           buf[0] == 'C' && buf[1] == 'W' &&
           buf[2] == 'A' && buf[3] == 'F';
}

int cwv_cwa_parse(const unsigned char *buf, size_t len, CwvCwaInfo *out)
{
    size_t pos;
    unsigned header_size;
    unsigned long long declared_data_size;
    int found_data = 0;
    CwvCwaInfo info;

    if (!cwv_cwa_is(buf, len) || !out) return 0;
    memset(&info, 0, sizeof(info));
    info.version = rd16(buf + 4);
    info.flags = rd16(buf + 6);
    info.media_type = rd16(buf + 8);
    info.codec = rd16(buf + 10);
    header_size = rd32(buf + 12);
    declared_data_size = rd64(buf + 16);

    if (info.version != CWV_CWA_VERSION || info.flags != 0 ||
        header_size < CWV_CWA_HEADER_SIZE || header_size > len)
        return 0;
    if (declared_data_size > 0xFFFFFFFFULL ||
        declared_data_size > (unsigned long long)((size_t)-1))
        return 0;
    info.header_size = header_size;
    info.data_size = declared_data_size;

    pos = header_size;
    while (pos < len) {
        unsigned long fourcc;
        unsigned chunk_size;
        const unsigned char *chunk_data;
        if (len - pos < 8) return 0;
        fourcc = (unsigned long)rd32(buf + pos);
        chunk_size = rd32(buf + pos + 4);
        pos += 8;
        if ((size_t)chunk_size > len - pos) return 0;
        chunk_data = buf + pos;

        if (fourcc == CWV_CWA_CHUNK_DATA) {
            if (found_data || (unsigned long long)chunk_size != declared_data_size)
                return 0;
            info.data = chunk_data;
            info.data_length = chunk_size;
            found_data = 1;
        } else if (fourcc == CWV_CWA_CHUNK_META) {
            if (info.meta) return 0;
            info.meta = chunk_data;
            info.meta_length = chunk_size;
        }
        pos += (size_t)chunk_size;
    }
    if (!found_data || pos != len) return 0;
    *out = info;
    return 1;
}

const char *cwv_cwa_media_type_name(unsigned media_type)
{
    switch (media_type) {
    case CWV_CWA_MEDIA_WAV: return "WAV";
    case CWV_CWA_MEDIA_MP3: return "MP3";
    case CWV_CWA_MEDIA_MP4_AUDIO: return "MP4 audio";
    case CWV_CWA_MEDIA_AAC: return "AAC";
    case CWV_CWA_MEDIA_OGG: return "Ogg";
    case CWV_CWA_MEDIA_FLAC: return "FLAC";
    case CWV_CWA_MEDIA_MIDI: return "MIDI";
    default: return "unknown";
    }
}

const char *cwv_cwa_codec_name(unsigned codec)
{
    switch (codec) {
    case CWV_CWA_CODEC_PCM_U8: return "PCM unsigned 8-bit";
    case CWV_CWA_CODEC_PCM_S16LE: return "PCM signed 16-bit LE";
    case CWV_CWA_CODEC_PCM_S24LE: return "PCM signed 24-bit LE";
    case CWV_CWA_CODEC_PCM_S32LE: return "PCM signed 32-bit LE";
    case CWV_CWA_CODEC_FLOAT32LE: return "32-bit float LE";
    case CWV_CWA_CODEC_MP3: return "MP3";
    case CWV_CWA_CODEC_AAC: return "AAC";
    case CWV_CWA_CODEC_VORBIS: return "Vorbis";
    case CWV_CWA_CODEC_OPUS: return "Opus";
    case CWV_CWA_CODEC_FLAC: return "FLAC";
    case CWV_CWA_CODEC_MIDI: return "MIDI";
    default: return "unknown";
    }
}
