/* CWA - CWebView Audio container, version 1.
 *
 * The container is shared by every CWebView target.  It preserves the
 * source media type and codec; it does not transcode or imply that every
 * platform can decode every codec.  All integer fields are little-endian
 * and are serialized explicitly (never by writing a native C struct).
 *
 * Fixed header (24 bytes):
 *   0  char[4]  "CWAF"
 *   4  u16      version (1)
 *   6  u16      flags (reserved; must be zero in v1)
 *   8  u16      original media type (CWA_MEDIA_*)
 *  10  u16      codec (CWA_CODEC_*)
 *  12  u32      header size, including this fixed header
 *  16  u64      DATA payload size in bytes
 *
 * Chunks follow the header until EOF:
 *   u32 fourcc, u32 payload size, payload bytes
 * Exactly one DATA chunk is required and its size must match data_size.
 * META and unknown chunks are preserved by the container but ignored by
 * the runtime parser.  A future version may add chunks without changing
 * the fixed header.  Version 1 uses one DATA chunk (maximum 4 GiB minus
 * one byte); a future chunked version can add incremental multi-chunk
 * streaming without changing the media/codec identifiers.
 */
#ifndef CWV_CWA_H
#define CWV_CWA_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CWV_CWA_HEADER_SIZE 24u
#define CWV_CWA_VERSION 1u
#define CWV_CWA_FOURCC(a,b,c,d) ((unsigned long)(unsigned char)(a) | \
    ((unsigned long)(unsigned char)(b) << 8) | \
    ((unsigned long)(unsigned char)(c) << 16) | \
    ((unsigned long)(unsigned char)(d) << 24))
#define CWV_CWA_CHUNK_DATA CWV_CWA_FOURCC('D','A','T','A')
#define CWV_CWA_CHUNK_META CWV_CWA_FOURCC('M','E','T','A')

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
    CWV_CWA_CODEC_MIDI = 21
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
} CwvCwaInfo;

/* Validate a complete v1 CWA buffer and return zero-copy DATA/META views.
 * Returns 1 on success, 0 on malformed or unsupported input. */
int cwv_cwa_parse(const unsigned char *buf, size_t len, CwvCwaInfo *out);
int cwv_cwa_is(const unsigned char *buf, size_t len);
const char *cwv_cwa_media_type_name(unsigned media_type);
const char *cwv_cwa_codec_name(unsigned codec);

#ifdef __cplusplus
}
#endif
#endif /* CWV_CWA_H */
