#pragma once

#include <lvgl.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

using DeskPetPainter = void (*)(lv_obj_t *, int);
using DeskAiSelection = void (*)(int);

void deskInit(lv_obj_t *screen, DeskPetPainter painter, DeskAiSelection selection);
void deskSetClock(const struct tm &clock);
void deskTick(bool modalOpen, bool animate);
void deskAddStandbyClock(lv_obj_t *screen);
void deskRefreshPets();
void deskSetAiVisible(bool visible);
bool deskAiVisible();
void deskAddSettings(lv_obj_t *panel);
// Transport supplies authenticated, ordered desk messages. All UI calls hold the LVGL lock.
void deskReceive(const uint8_t *data, size_t len);
