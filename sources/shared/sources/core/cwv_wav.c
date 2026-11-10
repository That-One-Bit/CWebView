/* Small, defensive RIFF/WAVE decoder for the shared audio pipeline. */
#include "core/cwv_wav.h"
#include <stdlib.h>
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

static int16_t clamp_s16(long value)
{
    if (value < -32768L) value = -32768L;
    if (value > 32767L) value = 32767L;
    return (int16_t)value;
}

static int16_t decode_sample(const unsigned char *p, unsigned bits,
                             unsigned format)
{
    if (format == 3 && bits == 32) {
        float value = rd_float32(p);
        if (!(value == value)) value = 0.0f;
        if (value <= -1.0f) return (int16_t)-32768;
        if (value >= 1.0f) return (int16_t)32767;
        return clamp_s16((long)(value * 32767.0f));
    }
    if (bits == 8) return (int16_t)(((int)p[0] - 128) << 8);
    if (bits == 16) {
        uint16_t raw = (uint16_t)rd16(p);
        int16_t value;
        memcpy(&value, &raw, sizeof(value));
        return value;
    }
    if (bits == 24) {
        long value = (long)p[0] | ((long)p[1] << 8) | ((long)p[2] << 16);
        if (value & 0x800000L) value |= ~0xFFFFFFL;
        return clamp_s16(value >> 8);
    }
    {
        uint32_t raw = (uint32_t)rd32(p);
        int32_t value;
        memcpy(&value, &raw, sizeof(value));
        if (value >= 0) return clamp_s16((long)(value / 65536));
        return clamp_s16((long)(-((-(int64_t)value + 65535) / 65536)));
    }
}

int cwv_wav_decode_s16(const unsigned char *data, size_t size,
                       int16_t **samples_out, size_t *frames_out,
                       unsigned *sample_rate_out, unsigned *channels_out)
{
    size_t pos, riff_end, data_pos = 0, data_size = 0;
    unsigned format = 0, channels = 0, sample_rate = 0;
    unsigned byte_rate = 0, block_align = 0, bits = 0;
    int have_fmt = 0, have_data = 0;
    size_t frames, sample_count, i;
    unsigned bytes_per_sample;
    int16_t *samples;

    if (!data || size < 12 || !samples_out || !frames_out ||
        !sample_rate_out || !channels_out) return 0;
    if (memcmp(data, "RIFF", 4) || memcmp(data + 8, "WAVE", 4)) return 0;
    riff_end = (size_t)rd32(data + 4) + 8u;
    if (riff_end < 12 || riff_end > size) return 0;

    pos = 12;
    while (pos < riff_end) {
        unsigned chunk_size;
        size_t chunk_pos, next;
        if (riff_end - pos < 8) return 0;
        chunk_size = rd32(data + pos + 4);
        chunk_pos = pos + 8;
        if ((size_t)chunk_size > riff_end - chunk_pos) return 0;
        next = chunk_pos + (size_t)chunk_size;
        if (data[pos] == 'f' && data[pos + 1] == 'm' &&
            data[pos + 2] == 't' && data[pos + 3] == ' ') {
            if (have_fmt || chunk_size < 16) return 0;
            format = rd16(data + chunk_pos);
            channels = rd16(data + chunk_pos + 2);
            sample_rate = rd32(data + chunk_pos + 4);
            byte_rate = rd32(data + chunk_pos + 8);
            block_align = rd16(data + chunk_pos + 12);
            bits = rd16(data + chunk_pos + 14);
            have_fmt = 1;
        } else if (data[pos] == 'd' && data[pos + 1] == 'a' &&
                   data[pos + 2] == 't' && data[pos + 3] == 'a') {
            if (have_data) return 0;
            data_pos = chunk_pos;
            data_size = chunk_size;
            have_data = 1;
        }
        pos = next + (chunk_size & 1u);
        if (pos > riff_end) return 0;
    }
    if (!have_fmt || !have_data || (format != 1 && format != 3)) return 0;
    if (channels < 1 || channels > 2 || sample_rate < 8000 || sample_rate > 192000)
        return 0;
    if (format == 1 && bits != 8 && bits != 16 && bits != 24 && bits != 32)
        return 0;
    if (format == 3 && bits != 32) return 0;
    bytes_per_sample = bits / 8;
    if (block_align != channels * bytes_per_sample ||
        byte_rate != sample_rate * block_align ||
        data_size == 0 || data_size % block_align != 0)
        return 0;

    frames = data_size / block_align;
    if (frames > (size_t)-1 / channels) return 0;
    sample_count = frames * channels;
    if (sample_count > (size_t)-1 / sizeof(int16_t)) return 0;
    samples = (int16_t *)malloc(sample_count * sizeof(int16_t));
    if (!samples) return 0;
    for (i = 0; i < sample_count; ++i)
        samples[i] = decode_sample(data + data_pos + i * bytes_per_sample,
                                   bits, format);

    *samples_out = samples;
    *frames_out = frames;
    *sample_rate_out = sample_rate;
    *channels_out = channels;
    return 1;
}
