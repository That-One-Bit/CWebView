/* CWA - CWebView Audio, legacy v1 reader + native v2 format.
 *
 * All integers are little-endian and serialized explicitly.
 *
 * Both versions use the same 24-byte fixed header:
 *   0  char[4]  "CWAF"
 *   4  u16      version (1 or 2)
 *   6  u16      flags (zero)
 *   8  u16      source media type
 *  10  u16      payload codec (v1 source codec; v2 native CWA codec)
 *  12  u32      header size
 *  16  u64      DATA size (v1) or SAMP size (v2)
 *
 * V1 contains DATA and optional META chunks. V2 contains SAMP (native PCM
 * blocks), AUDI (sample properties), ORIG (exact source bytes, raw/DEFLATE),
 * and optional META. The runtime decodes SAMP directly; ORIG exists for tools
 * to reproduce the imported source and is ignored during playback.
 */
#ifndef CWV_CWA_H
#define CWV_CWA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CWV_CWA_HEADER_SIZE 24u
#define CWV_CWA_VERSION 1u
#define CWV_CWA_VERSION_NATIVE 2u
#define CWV_CWA_FOURCC(a,b,c,d) ((unsigned long)(unsigned char)(a) | \
    ((unsigned long)(unsigned char)(b) << 8) | \
    ((unsigned long)(unsigned char)(c) << 16) | \
    ((unsigned long)(unsigned char)(d) << 24))
#define CWV_CWA_CHUNK_DATA CWV_CWA_FOURCC('D','A','T','A')
#define CWV_CWA_CHUNK_META CWV_CWA_FOURCC('M','E','T','A')
#define CWV_CWA_CHUNK_SAMP CWV_CWA_FOURCC('S','A','M','P')
#define CWV_CWA_CHUNK_AUDI CWV_CWA_FOURCC('A','U','D','I')
#define CWV_CWA_CHUNK_ORIG CWV_CWA_FOURCC('O','R','I','G')
#define CWV_CWA_CHUNK_MIME CWV_CWA_FOURCC('M','I','M','E')

typedef enum CwvCwaMediaType {
    CWV_CWA_MEDIA_UNKNOWN = 0,
    CWV_CWA_MEDIA_WAV = 1,
    CWV_CWA_MEDIA_MP3 = 2,
    CWV_CWA_MEDIA_MP4_AUDIO = 3,
    CWV_CWA_MEDIA_AAC = 4,
    CWV_CWA_MEDIA_OGG = 5,
    CWV_CWA_MEDIA_FLAC = 6,
    CWV_CWA_MEDIA_MIDI = 7
} CwvCwaMediaType;

typedef enum CwvCwaCodec {
    CWV_CWA_CODEC_UNKNOWN = 0,
    CWV_CWA_CODEC_PCM_U8 = 1,
    CWV_CWA_CODEC_PCM_S16LE = 2,
    CWV_CWA_CODEC_PCM_S24LE = 3,
    CWV_CWA_CODEC_PCM_S32LE = 4,
    CWV_CWA_CODEC_FLOAT32LE = 5,
    CWV_CWA_CODEC_MP3 = 16,
    CWV_CWA_CODEC_AAC = 17,
    CWV_CWA_CODEC_VORBIS = 18,
    CWV_CWA_CODEC_OPUS = 19,
    CWV_CWA_CODEC_FLAC = 20,
    CWV_CWA_CODEC_MIDI = 21,
    CWV_CWA_CODEC_CWA_RICE = 32
} CwvCwaCodec;

typedef struct CwvCwaInfo {
    unsigned version;
    unsigned flags;
    unsigned media_type;
    unsigned codec;
    unsigned header_size;
    unsigned long long data_size;
    const unsigned char *data;
    size_t data_length;
    const unsigned char *meta;
    size_t meta_length;
    unsigned sample_rate;
    unsigned channels;
    unsigned sample_bits;
    unsigned sample_format;
    unsigned long long frames;
    const unsigned char *original;
    size_t original_length;
    /* (87) Original source MIME type from the MIME chunk (zero-copy view).
     * Empty when the container predates the chunk or records none. */
    const unsigned char *mime;
    size_t mime_length;
} CwvCwaInfo;

/* Validate CWA v1/v2 and return zero-copy payload/metadata views. */
int cwv_cwa_parse(const unsigned char *buf, size_t len, CwvCwaInfo *out);
int cwv_cwa_is(const unsigned char *buf, size_t len);
const char *cwv_cwa_media_type_name(unsigned media_type);
const char *cwv_cwa_codec_name(unsigned codec);

/* (87) Copy the recorded original-source MIME type into `out` (NUL-terminated).
 * Returns `out`, or NULL when the container records no MIME type. */
const char *cwv_cwa_mime_text(const CwvCwaInfo *info, char *out, size_t cap);

/* Decode native CWA v2 SAMP blocks to platform-ready interleaved S16 PCM.
 * v1 is decoded by cwv_wav_decode_s16 instead. */
int cwv_cwa_decode_s16(const CwvCwaInfo *info, int16_t **samples_out,
                       size_t *frames_out, unsigned *sample_rate_out,
                       unsigned *channels_out);

#ifdef __cplusplus
}
#endif
#endif /* CWV_CWA_H */
