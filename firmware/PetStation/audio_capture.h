#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
bool pet_audio_init(void);
bool pet_audio_resume(void);
bool pet_audio_pause(void);
int pet_audio_read(void *buffer, size_t length);
#ifdef __cplusplus
}
#endif
