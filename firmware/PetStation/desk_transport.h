#pragma once

#include <stddef.h>
#include <stdint.h>

bool deskHostOnline();
bool deskSend(const uint8_t *data, size_t len);
void deskReceivePacket(const uint8_t *data, size_t len, bool bluetooth);
void deskReceiveSerial(const char *hex);
