#include "desk_transport.h"
#include "desk_ui.h"
#include "voice_key.h"
#include <Arduino.h>
#include <esp_random.h>
#include <mbedtls/gcm.h>

extern "C" bool pet_voice_send(const uint8_t *, size_t);
extern "C" bool example_lvgl_lock(int timeout_ms);
extern "C" void example_lvgl_unlock(void);

namespace {
constexpr uint8_t incomingType = 0xb5;
constexpr uint8_t outgoingType = 0xb4;
constexpr size_t frameOverhead = 29;  // Type, nonce, and authentication tag.
constexpr size_t maxPlain = 120;
constexpr char hexDigits[] = "0123456789abcdef";
uint8_t session[8];
uint8_t retiredSessions[4][8];
size_t nextRetired;
uint32_t sequence;
uint32_t lastHeartbeat;
bool seenHeartbeat;
bool viaBluetooth;

uint32_t readUint32(const uint8_t *bytes) {
  return uint32_t(bytes[0]) | uint32_t(bytes[1]) << 8 |
         uint32_t(bytes[2]) << 16 | uint32_t(bytes[3]) << 24;
}

int fromHex(char digit) {
  if (digit >= '0' && digit <= '9') return digit - '0';
  if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
  return -1;
}
}  // namespace

// Transport state and UI are accessed while holding the LVGL lock.
bool deskHostOnline() {
  return seenHeartbeat && millis() - lastHeartbeat < 8000;
}

bool deskSend(const uint8_t *data, size_t len) {
  if (!deskHostOnline() || (len != 2 && len != 6)) return false;
  uint8_t plain[22];
  memcpy(plain, session, 8);
  esp_fill_random(plain + 8, 8);
  memcpy(plain + 16, data, len);
  const size_t plainLength = len + 16;
  uint8_t packet[sizeof(plain) + frameOverhead];
  packet[0] = outgoingType;
  esp_fill_random(packet + 1, 12);

  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  const bool encrypted = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, VOICE_KEY, 256) == 0 &&
    mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, plainLength, packet + 1, 12,
      packet, 1, plain, packet + 13, 16, packet + 13 + plainLength) == 0;
  mbedtls_gcm_free(&ctx);
  if (!encrypted) return false;
  const size_t frameLength = plainLength + frameOverhead;
  if (viaBluetooth) return pet_voice_send(packet, frameLength);

  char hex[sizeof(packet) * 2 + 1];
  for (size_t i = 0; i < frameLength; ++i) {
    hex[i * 2] = hexDigits[packet[i] >> 4];
    hex[i * 2 + 1] = hexDigits[packet[i] & 15];
  }
  hex[frameLength * 2] = 0;
  return Serial.printf("PET_DESK,%s\n", hex) > 0;
}

void deskReceivePacket(const uint8_t *data, size_t len, bool bluetooth) {
  if (len < frameOverhead + 13 || len > frameOverhead + maxPlain || data[0] != incomingType) return;
  uint8_t plain[maxPlain];
  const size_t plainLength = len - frameOverhead;
  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  const bool verified = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, VOICE_KEY, 256) == 0 &&
    mbedtls_gcm_auth_decrypt(&ctx, plainLength, data + 1, 12, data, 1,
      data + len - 16, 16, data + 13, plain) == 0;
  mbedtls_gcm_free(&ctx);
  if (!verified || !example_lvgl_lock(500)) return;

  const bool heartbeat = plain[12] == 0x10 && plainLength == 15;
  if (memcmp(session, plain, sizeof(session)) != 0) {
    bool retired = false;
    for (const auto &old : retiredSessions) {
      if (memcmp(old, plain, sizeof(session)) == 0) retired = true;
    }
    if (!heartbeat || retired) {
      example_lvgl_unlock();
      return;
    }
    memcpy(retiredSessions[nextRetired], session, sizeof(session));
    nextRetired = (nextRetired + 1) % 4;
    memcpy(session, plain, sizeof(session));
    sequence = 0;
  }

  const uint32_t frameSequence = readUint32(plain + 8);
  if (frameSequence > sequence && (heartbeat || (deskHostOnline() && viaBluetooth == bluetooth))) {
    sequence = frameSequence;
    if (heartbeat) {
      if (!deskHostOnline() || viaBluetooth != bluetooth) {
        Serial.printf("PET_DESK_READY,%s\n", bluetooth ? "BLE" : "USB");
      }
      lastHeartbeat = millis();
      seenHeartbeat = true;
      viaBluetooth = bluetooth;
    }
    deskReceive(plain + 12, plainLength - 12);
  }
  example_lvgl_unlock();
}

void deskReceiveSerial(const char *hex) {
  const size_t len = strlen(hex);
  if (len % 2 || len > (frameOverhead + maxPlain) * 2) return;
  uint8_t packet[frameOverhead + maxPlain];
  for (size_t i = 0; i < len / 2; ++i) {
    const int high = fromHex(hex[2 * i]), low = fromHex(hex[2 * i + 1]);
    if (high < 0 || low < 0) return;
    packet[i] = (high << 4) | low;
  }
  deskReceivePacket(packet, len / 2, false);
}
