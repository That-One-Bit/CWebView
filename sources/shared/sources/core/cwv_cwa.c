/* Shared CWA v1/v2 container validation and native PCM decoder. */
#include "core/cwv_cwa.h"
#include <stdlib.h>
#include <string.h>
#include <limits.h>

static unsigned rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned rd32(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24); }
static unsigned long long rd64(const unsigned char *p) { return (unsigned long long)rd32(p) | ((unsigned long long)rd32(p + 4) << 32); }

static float rd_float32(const unsigned char *p)
{
    uint32_t raw = (uint32_t)rd32(p);
    float value;
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    raw = ((raw & 0x000000FFu) << 24) | ((raw & 0x0000FF00u) << 8) |
          ((raw & 0x00FF0000u) >> 8) | ((raw & 0xFF000000u) >> 24);
#endif
    memcpy(&value, &raw, sizeof(value));
    return value;
}

int cwv_cwa_is(const unsigned char *buf, size_t len)
{
    return buf && len >= CWV_CWA_HEADER_SIZE && buf[0] == 'C' &&
           buf[1] == 'W' && buf[2] == 'A' && buf[3] == 'F';
}

int cwv_cwa_parse(const unsigned char *buf, size_t len, CwvCwaInfo *out)
{
    size_t pos;
    unsigned header_size;
    unsigned long long declared_size;
    int found_data = 0, found_audio = 0;
    CwvCwaInfo info;
    if (!cwv_cwa_is(buf, len) || !out) return 0;
    memset(&info, 0, sizeof(info));
    info.version = rd16(buf + 4); info.flags = rd16(buf + 6);
    info.media_type = rd16(buf + 8); info.codec = rd16(buf + 10);
    header_size = rd32(buf + 12); declared_size = rd64(buf + 16);
    if ((info.version != 1 && info.version != CWV_CWA_VERSION_NATIVE) ||
        info.flags != 0 || header_size < CWV_CWA_HEADER_SIZE || header_size > len ||
        declared_size > 0xFFFFFFFFULL || declared_size > (unsigned long long)(size_t)-1)
        return 0;
    info.header_size = header_size; info.data_size = declared_size;
    pos = header_size;
    while (pos < len) {
        unsigned long fourcc;
        unsigned chunk_size;
        const unsigned char *chunk_data;
        if (len - pos < 8) return 0;
        fourcc = (unsigned long)rd32(buf + pos);
        chunk_size = rd32(buf + pos + 4); pos += 8;
        if ((size_t)chunk_size > len - pos) return 0;
        chunk_data = buf + pos;
        if (info.version == 1 && fourcc == CWV_CWA_CHUNK_DATA) {
            if (found_data || (unsigned long long)chunk_size != declared_size) return 0;
            info.data = chunk_data; info.data_length = chunk_size; found_data = 1;
        } else if (info.version == 2 && fourcc == CWV_CWA_CHUNK_SAMP) {
            if (found_data || (unsigned long long)chunk_size != declared_size) return 0;
            info.data = chunk_data; info.data_length = chunk_size; found_data = 1;
        } else if (fourcc == CWV_CWA_CHUNK_META) {
            if (info.meta) return 0;
            info.meta = chunk_data; info.meta_length = chunk_size;
        } else if (info.version == 2 && fourcc == CWV_CWA_CHUNK_AUDI) {
            if (found_audio || chunk_size != 20) return 0;
            info.sample_rate = rd32(chunk_data);
            info.channels = rd16(chunk_data + 4);
            info.sample_bits = rd16(chunk_data + 6);
            info.frames = rd64(chunk_data + 8);
            info.sample_format = rd16(chunk_data + 16);
            if (rd16(chunk_data + 18) != 0 || info.sample_rate < 8000 ||
                info.sample_rate > 384000 || !info.frames || info.channels < 1 || info.channels > 8 ||
                (info.sample_bits != 8 && info.sample_bits != 16 &&
                 info.sample_bits != 24 && info.sample_bits != 32) ||
                (info.sample_format != 1 && info.sample_format != 2) ||
                (info.sample_format == 2 && info.sample_bits != 32)) return 0;
            found_audio = 1;
        } else if (info.version == 2 && fourcc == CWV_CWA_CHUNK_ORIG) {
            if (info.original || chunk_size < 9) return 0;
            info.original = chunk_data; info.original_length = chunk_size;
        } else if (fourcc == CWV_CWA_CHUNK_MIME) {
            /* (87) The original source MIME type, independent of CWA itself.
             * Bounded and printable-ASCII so a hostile file cannot smuggle
             * control characters into a UI or log line. */
            size_t mi;
            if (info.mime || chunk_size < 1 || chunk_size > 128) return 0;
            for (mi = 0; mi < chunk_size; mi++)
                if (chunk_data[mi] < 0x20 || chunk_data[mi] > 0x7E) return 0;
            info.mime = chunk_data; info.mime_length = chunk_size;
        }
        pos += (size_t)chunk_size;
    }
    if (!found_data || pos != len || (info.version == 2 &&
        (!found_audio || !info.original || info.codec != CWV_CWA_CODEC_CWA_RICE))) return 0;
    *out = info;
    return 1;
}

const char *cwv_cwa_mime_text(const CwvCwaInfo *info, char *out, size_t cap)
{
    size_t n;
    if (!out || cap < 2) return NULL;
    out[0] = 0;
    if (!info || !info->mime || !info->mime_length) return NULL;
    n = info->mime_length;
    if (n > cap - 1) n = cap - 1;
    memcpy(out, info->mime, n);
    out[n] = 0;
    return out;
}

const char *cwv_cwa_media_type_name(unsigned media_type)
{
    switch (media_type) {
    case CWV_CWA_MEDIA_WAV: return "WAV"; case CWV_CWA_MEDIA_MP3: return "MP3";
    case CWV_CWA_MEDIA_MP4_AUDIO: return "MP4 audio"; case CWV_CWA_MEDIA_AAC: return "AAC";
    case CWV_CWA_MEDIA_OGG: return "Ogg"; case CWV_CWA_MEDIA_FLAC: return "FLAC";
    case CWV_CWA_MEDIA_MIDI: return "MIDI"; default: return "unknown";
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
    case CWV_CWA_CODEC_MP3: return "MP3"; case CWV_CWA_CODEC_AAC: return "AAC";
    case CWV_CWA_CODEC_VORBIS: return "Vorbis"; case CWV_CWA_CODEC_OPUS: return "Opus";
    case CWV_CWA_CODEC_FLAC: return "FLAC"; case CWV_CWA_CODEC_MIDI: return "MIDI";
    case CWV_CWA_CODEC_CWA_RICE: return "CWA lossless PCM"; default: return "unknown";
    }
}

static int read_bit(const unsigned char *data, size_t size, size_t *bitpos, unsigned *out)
{
    if (size > (size_t)-1 / 8u || *bitpos >= size * 8u) return 0;
    *out = (data[*bitpos >> 3] >> (7u - (*bitpos & 7u))) & 1u;
    (*bitpos)++;
    return 1;
}
static int read_bits(const unsigned char *data, size_t size, size_t *bitpos, unsigned count, unsigned long long *out)
{
    unsigned i, bit; unsigned long long value = 0;
    for (i = 0; i < count; ++i) { if (!read_bit(data, size, bitpos, &bit)) return 0; value = (value << 1) | bit; }
    *out = value; return 1;
}
static int32_t read_signed(const unsigned char *p, unsigned bits)
{
    unsigned long long value = 0; unsigned i, bytes = bits / 8;
    for (i = 0; i < bytes; ++i) value |= (unsigned long long)p[i] << (8u * i);
    if (value & (1ULL << (bits - 1))) value |= (~0ULL) << bits;
    return (int32_t)(int64_t)value;
}
static int64_t shift_signed(int64_t value, unsigned shift)
{
    int64_t divisor = (int64_t)1 << shift;
    if (value >= 0) return value / divisor;
    return -(((-value) + divisor - 1) / divisor);
}
static int16_t to_s16(int64_t value, unsigned bits)
{
    if (bits == 8) value *= 256;
    else if (bits == 24) value = shift_signed(value, 8);
    else if (bits == 32) value = shift_signed(value, 16);
    if (value < -32768) value = -32768;
    if (value > 32767) value = 32767;
    return (int16_t)value;
}

int cwv_cwa_decode_s16(const CwvCwaInfo *info, int16_t **samples_out,
                       size_t *frames_out, unsigned *sample_rate_out,
                       unsigned *channels_out)
{
    size_t pos = 0, total_samples, i;
    size_t frames;
    unsigned channels, bits, width, format;
    int16_t *samples;
    if (!info || info->version != 2 || !info->data || !samples_out ||
        !frames_out || !sample_rate_out || !channels_out || info->frames > (size_t)-1)
        return 0;
    frames = (size_t)info->frames; channels = info->channels; bits = info->sample_bits;
    format = info->sample_format; width = bits / 8;
    if (!frames || channels > 2 || frames > (size_t)-1 / channels) return 0;
    total_samples = frames * channels;
    if (total_samples > (size_t)-1 / sizeof(int16_t)) return 0;
    samples = (int16_t *)malloc(total_samples * sizeof(int16_t));
    if (!samples) return 0;
    {
        size_t done = 0;
        while (done < frames) {
            unsigned block_frames, mode, ch;
            const unsigned char *block;
            if (info->data_length - pos < 8) { free(samples); return 0; }
            block = info->data + pos;
            block_frames = rd32(block); mode = block[4];
            if (!block_frames || block_frames > frames - done || block[5] || block[6] || block[7]) { free(samples); return 0; }
            pos += 8;
            if (mode == 0) {
                size_t bytes = (size_t)block_frames * channels * width;
                if (bytes > info->data_length - pos) { free(samples); return 0; }
                for (i = 0; i < (size_t)block_frames * channels; ++i) {
                    const unsigned char *p = info->data + pos + i * width;
                    if (format == 2) {
                        float value = rd_float32(p);
                        if (!(value == value)) value = 0.0f;
                        if (value <= -1.0f) samples[done * channels + i] = -32768;
                        else if (value >= 1.0f) samples[done * channels + i] = 32767;
                        else samples[done * channels + i] = (int16_t)(value * 32767.0f);
                    } else samples[done * channels + i] = to_s16(read_signed(p, bits), bits);
                }
                pos += bytes;
            } else if (mode == 1 && format == 1) {
                for (ch = 0; ch < channels; ++ch) {
                    unsigned k, order, byte_count, seed, history_index;
                    int64_t history[4] = { 0, 0, 0, 0 };
                    const unsigned char *encoded;
                    size_t bitpos = 0;
                    if (info->data_length - pos < 8u) { free(samples); return 0; }
                    k = info->data[pos]; order = info->data[pos + 1];
                    if (rd16(info->data + pos + 2) != 0) { free(samples); return 0; }
                    byte_count = rd32(info->data + pos + 4); pos += 8;
                    if (k > 31 || order > 4 || order > block_frames ||
                        (size_t)order * width > info->data_length - pos ||
                        byte_count > info->data_length - pos - (size_t)order * width) {
                        free(samples); return 0;
                    }
                    for (seed = 0; seed < order; ++seed) {
                        int64_t seed_value = read_signed(info->data + pos, bits);
                        pos += width;
                        for (history_index = 3; history_index > 0; --history_index)
                            history[history_index] = history[history_index - 1];
                        history[0] = seed_value;
                        samples[(done + seed) * channels + ch] = to_s16(seed_value, bits);
                    }
                    encoded = info->data + pos;
                    for (i = order; i < block_frames; ++i) {
                        unsigned bit, quotient = 0; unsigned long long remainder, code;
                        int64_t delta, value, prediction;
                        do {
                            if (!read_bit(encoded, byte_count, &bitpos, &bit)) { free(samples); return 0; }
                            if (!bit && ++quotient > 0x100000u) { free(samples); return 0; }
                        } while (!bit);
                        if (!read_bits(encoded, byte_count, &bitpos, k, &remainder)) { free(samples); return 0; }
                        code = ((unsigned long long)quotient << k) | remainder;
                        delta = (code & 1u) ? -(int64_t)((code >> 1) + 1u) : (int64_t)(code >> 1);
                        if (order == 0) prediction = 0;
                        else if (order == 1) prediction = history[0];
                        else if (order == 2) prediction = 2 * history[0] - history[1];
                        else if (order == 3) prediction = 3 * history[0] - 3 * history[1] + history[2];
                        else prediction = 4 * history[0] - 6 * history[1] + 4 * history[2] - history[3];
                        value = prediction + delta;
                        if (value < -(1LL << (bits - 1)) || value > ((1LL << (bits - 1)) - 1)) { free(samples); return 0; }
                        for (seed = 3; seed > 0; --seed) history[seed] = history[seed - 1];
                        history[0] = value;
                        samples[(done + i) * channels + ch] = to_s16(value, bits);
                    }
                    if ((bitpos + 7u) / 8u != byte_count ||
                        ((bitpos & 7u) && byte_count &&
                         (encoded[byte_count - 1] & ((1u << (8u - (bitpos & 7u))) - 1u)))) {
                        free(samples); return 0;
                    }
                    pos += byte_count;
                }
            } else { free(samples); return 0; }
            done += block_frames;
        }
    }
    if (pos != info->data_length) { free(samples); return 0; }
    *samples_out = samples; *frames_out = frames;
    *sample_rate_out = info->sample_rate; *channels_out = channels;
    return 1;
}
