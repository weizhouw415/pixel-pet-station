#pragma once
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void pet_voice_start(void);
bool pet_voice_send(const uint8_t *data,size_t len);
int pet_voice_page(void);
void pet_voice_status(int status);
#ifdef __cplusplus
}
#endif
