/* Shared RIFF/WAVE PCM decoder. Output is interleaved signed 16-bit PCM. */
#ifndef CWV_WAV_H
#define CWV_WAV_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Decode uncompressed PCM/IEEE-float WAVE data to a malloc'd S16 buffer.
 * Supports mono/stereo, 8/16/24/32-bit integer PCM and 32-bit float.
 * Returns 1 on success; caller frees *samples_out. */
int cwv_wav_decode_s16(const unsigned char *data, size_t size,
                       int16_t **samples_out, size_t *frames_out,
                       unsigned *sample_rate_out, unsigned *channels_out);

#ifdef __cplusplus
}
#endif
#endif
