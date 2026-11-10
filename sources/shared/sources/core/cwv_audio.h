#ifndef CWV_AUDIO_H
#define CWV_AUDIO_H
#include <stddef.h>
#include <stdint.h>
#include "core/cwv_renderer.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Play a native CWA asset. Legacy CWA v1 WAV files remain supported while
 * v2 stores decoded PCM in the compact runtime-native representation. */
int cwv_audio_play_url(CwvRenderer *renderer, const char *url,
                       int loop, double volume);
void cwv_audio_pause(void);
void cwv_audio_resume(void);
void cwv_audio_stop(void);
void cwv_audio_set_volume(double volume);
void cwv_audio_shutdown(void);

#ifdef __cplusplus
}
#endif
#endif
