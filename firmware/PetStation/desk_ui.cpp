#include "desk_ui.h"
#include "desk_app_icons.h"
#include "desk_transport.h"

#include <Arduino.h>
#include <esp_random.h>
#include <string.h>

extern "C" const lv_font_t pet_text_font;
extern "C" const lv_font_t pet_flip_font;

namespace {
constexpr int width = 640, height = 172;
constexpr uint32_t background = 0x101d28, ink = 0xf3ebd8, secondary = 0xafc3c4;
constexpr uint32_t border = 0x314751, mint = 0x98dbbf, amber = 0xefcc8c;
constexpr uint32_t tile = 0x1c2e38;
constexpr unsigned inboxCapacity = 12, textCapacity = 480;
constexpr uint32_t peekDuration = 6000, launchTimeout = 8000;
constexpr const char *appNames[] = {"微信", "钉钉", "飞书", "协作", "邮件", "编程"};
constexpr const char *weekdays[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};

// One-bit masks for the clock and app shortcuts.
constexpr uint8_t digits[][7] = {
    {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},
    {14, 17, 1, 2, 4, 8, 31}, {30, 1, 1, 14, 1, 1, 30},
    {2, 6, 10, 18, 31, 2, 2}, {31, 16, 16, 30, 1, 1, 30},
    {14, 16, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8},
    {14, 17, 17, 14, 17, 17, 14}, {14, 17, 17, 15, 1, 1, 14},
};
constexpr uint8_t icons[][8] = {
    {0xff, 0xc3, 0xa5, 0x99, 0x81, 0x81, 0xff, 0x00}, // Inbox
    {0x00, 0x66, 0x66, 0x00, 0x66, 0x66, 0x00, 0x00}, // Apps
};
constexpr uint32_t iconColors[] = {mint, mint};

enum class View { Home, Inbox, Detail, Apps };
enum Action { Back, Inbox, Apps, Latest, Assistant0, Assistant1, LaunchDetail, Capture, Preview };
enum class Launch { None, Waiting, Opened, Offline, Unavailable, Failed, TimedOut };

struct Message {
    uint32_t id = 0;
    uint32_t localTime = 0;
    uint8_t app = 0;
    uint8_t titleLength = 0;
    bool seen = false;
    char text[textCapacity + 2] = {};

    const char *title() const { return text; }
    const char *body() const { return text + titleLength + 1; }
    void clearText() { titleLength = 0; memset(text, 0, sizeof(text)); }
};

DeskPetPainter paintPet;
DeskAiSelection selectAssistant;
lv_obj_t *deskPage, *deskHeader, *deskBody, *deskTime, *standbyTime, *standbyDate, *deskDate, *rail, *homePets[2];
lv_obj_t *captureLabel, *previewLabel, *previewButton, *feedback;
lv_obj_t *inboxList;
lv_obj_t *appBadges[5], *appBadgeLabels[5];
uint8_t dockBadges[5];
View view = View::Home;
bool aiVisible = false, modal = false, hostOnline = false, previewEnabled = false;
uint8_t captureState = 0;
char clockText[] = "--:--";
char dateText[40] = "--/--";
Message inbox[inboxCapacity];
Message assembly;
uint16_t assemblyLength, assemblyReceived;
unsigned inboxCount;
uint32_t peekUntil, detailId, peekId, launchId, launchUntil;
unsigned launchSlot;
Launch launchState = Launch::None;

uint32_t read32(const uint8_t *p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

uint16_t read16(const uint8_t *p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }

void setVisible(lv_obj_t *obj, bool visible) {
    if (visible) lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t *block(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

void colorBlock(lv_obj_t *obj, uint32_t color, uint32_t outline = 0, int radius = 0) {
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_border_width(obj, outline ? 1 : 0, 0);
    if (outline) lv_obj_set_style_border_color(obj, lv_color_hex(outline), 0);
}

lv_obj_t *text(lv_obj_t *parent, int x, int y, const char *value, uint32_t color = ink) {
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_style_text_font(obj, &pet_text_font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_label_set_text(obj, value);
    return obj;
}

void dots(lv_obj_t *obj, int w, int h = 20) {
    lv_obj_set_size(obj, w, h);
    lv_obj_update_layout(obj);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
}

void navigate(lv_event_t *);
void settingsAction(lv_event_t *);

lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, intptr_t action,
                 uint32_t color = tile, lv_event_cb_t callback = navigate) {
    lv_obj_t *obj = block(parent, x, y, w, h);
    if (color) colorBlock(obj, color, border, 8);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(obj, lv_color_hex(0x38554e), LV_STATE_PRESSED);
    lv_obj_add_event_cb(obj, callback, LV_EVENT_CLICKED, reinterpret_cast<void *>(action));
    return obj;
}

void pixels(lv_event_t *event) {
    lv_obj_t *obj = lv_event_get_target(event);
    unsigned spec = reinterpret_cast<uintptr_t>(lv_event_get_user_data(event));
    int scale = spec & 0xff;
    unsigned icon = (spec >> 8) & 0xff;
    lv_area_t bounds;
    lv_obj_get_coords(obj, &bounds);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(event);
    lv_draw_rect_dsc_t style;
    lv_draw_rect_dsc_init(&style);
    style.bg_color = lv_color_hex(iconColors[icon]);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            if (!(icons[icon][y] & (0x80 >> x))) continue;
            const int left = bounds.x1 + x * scale, top = bounds.y1 + y * scale;
            lv_area_t area = {lv_coord_t(left), lv_coord_t(top), lv_coord_t(left + scale - 1), lv_coord_t(top + scale - 1)};
            lv_draw_rect(ctx, &style, &area);
        }
    }
}

void drawIcon(lv_obj_t *parent, int x, int y, unsigned icon, int scale) {
    if (icon < 6) {
        lv_obj_t *img = lv_img_create(parent);
        lv_img_set_src(img, (scale == 2 ? deskAppIcons16 : deskAppIcons32)[icon]);
        lv_obj_set_pos(img, x, y);
        return;
    }
    lv_obj_t *obj = block(parent, x, y, scale * 8, scale * 8);
    lv_obj_add_event_cb(obj, pixels, LV_EVENT_DRAW_MAIN_END,
                        reinterpret_cast<void *>(((icon - 6) << 8) | scale));
}

struct ClockLayout {
    int cellWidth;
    int cellHeight;
    int digitGap;
    int colonWidth;
    int colonInset;

    constexpr int width() const { return cellWidth * 20 + digitGap * 3 + colonWidth; }
    constexpr int height() const { return cellHeight * 7; }
};

constexpr ClockLayout homeClock{8, 8, 6, 16, 0};


void drawClock(lv_event_t *event) {
    auto *obj = lv_event_get_target(event);
    const ClockLayout &layout = homeClock;
    lv_area_t bounds;
    lv_obj_get_coords(obj, &bounds);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(event);
    lv_draw_rect_dsc_t style;
    lv_draw_rect_dsc_init(&style);
    int cursor = bounds.x1;
    auto pixel = [&](int x, int y) {
        lv_area_t area = {lv_coord_t(x), lv_coord_t(y), lv_coord_t(x + layout.cellWidth - 1), lv_coord_t(y + layout.cellHeight - 1)};
        lv_draw_rect(ctx, &style, &area);
    };
    for (const char *p = clockText; *p; ++p) {
        if (*p == ':') {
            style.bg_color = lv_color_hex(mint);
            pixel(cursor + layout.colonInset, bounds.y1 + layout.cellHeight * 2);
            pixel(cursor + layout.colonInset, bounds.y1 + layout.cellHeight * 4);
            cursor += layout.colonWidth;
            continue;
        }
        style.bg_color = lv_color_hex(ink);
        for (int y = 0; y < 7; ++y) {
            uint8_t mask = *p == '-' ? (y == 3 ? 14 : 0) : digits[*p - '0'][y];
            for (int x = 0; x < 5; ++x) {
                if (mask & (16 >> x)) pixel(cursor + x * layout.cellWidth, bounds.y1 + y * layout.cellHeight);
            }
        }
        cursor += 5 * layout.cellWidth + layout.digitGap;
    }
}

constexpr int flipWidth = 438, flipHeight = 127, tileWidth = 96, hinge = 63;
constexpr int flipColumns[] = {0, 106, 236, 342};
constexpr uint8_t timeOffsets[] = {0, 1, 3, 4};
constexpr int flipFrames = 4;
char previousTime[sizeof(clockText)] = "--:--";
int flipFrame = flipFrames;

void drawFlipDigit(lv_draw_ctx_t *ctx, lv_area_t tile, char numeral, lv_coord_t from, lv_coord_t to) {
    if (to < from) return;
    const lv_area_t slice = {tile.x1, from, tile.x2, to};
    const lv_area_t *original = ctx->clip_area;
    lv_area_t clipped;
    if (!_lv_area_intersect(&clipped, original, &slice)) return;
    ctx->clip_area = &clipped;
    lv_draw_label_dsc_t label;
    lv_draw_label_dsc_init(&label);
    label.font = &pet_flip_font;
    label.align = LV_TEXT_ALIGN_CENTER;
    label.color = lv_color_hex(0xf1ede0);
    tile.y1 += (flipHeight - lv_font_get_line_height(label.font)) / 2;
    const char value[] = {numeral, 0};
    lv_draw_label(ctx, &label, &tile, value, nullptr);
    ctx->clip_area = original;
}

void drawFlipClock(lv_event_t *event) {
    lv_area_t bounds;
    lv_obj_get_coords(lv_event_get_target(event), &bounds);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(event);
    lv_draw_rect_dsc_t panel;
    lv_draw_rect_dsc_init(&panel);
    panel.radius = 9;
    panel.bg_color = lv_color_hex(0x151713);
    panel.bg_grad.dir = LV_GRAD_DIR_VER;
    panel.bg_grad.stops[0].color = lv_color_hex(0x1b1d1a);
    panel.bg_grad.stops[1].color = lv_color_hex(0x131513);
    panel.bg_grad.stops_count = 2;
    panel.border_width = 1;
    panel.border_opa = LV_OPA_COVER;
    panel.border_color = lv_color_hex(0x292b27);

    lv_draw_rect_dsc_t detail;
    lv_draw_rect_dsc_init(&detail);
    for (unsigned i = 0; i < 4; ++i) {
        const lv_coord_t x = bounds.x1 + flipColumns[i];
        lv_area_t tile = {x, bounds.y1, lv_coord_t(x + tileWidth - 1), bounds.y2};
        lv_draw_rect(ctx, &panel, &tile);
        const char current = clockText[timeOffsets[i]], old = previousTime[timeOffsets[i]];
        const lv_coord_t split = tile.y1 + hinge;
        if (old == current || flipFrame == flipFrames) {
            drawFlipDigit(ctx, tile, current, tile.y1, tile.y2);
        } else if (flipFrame < 2) {
            const lv_coord_t folded = tile.y1 + hinge * (flipFrame + 1) / 2;
            drawFlipDigit(ctx, tile, current, tile.y1, folded - 1);
            drawFlipDigit(ctx, tile, old, folded, tile.y2);
        } else {
            drawFlipDigit(ctx, tile, current, tile.y1, split - 1);
            const lv_coord_t bottom = split + (tile.y2 - split) * (flipFrame - 1) / 3;
            drawFlipDigit(ctx, tile, current, split, bottom);
            drawFlipDigit(ctx, tile, old, bottom + 1, tile.y2);
        }
        detail.bg_color = lv_color_black();
        detail.radius = 0;
        const lv_area_t seam = {x, split, tile.x2, lv_coord_t(split + 1)};
        lv_draw_rect(ctx, &detail, &seam);
    }
    detail.bg_color = lv_color_hex(0x888d81);
    detail.radius = LV_RADIUS_CIRCLE;
    const lv_coord_t dotX = bounds.x1 + 216;
    constexpr int dotOffsets[] = {48, 80};
    for (int offset : dotOffsets) {
        const lv_coord_t y = bounds.y1 + offset;
        const lv_area_t dot = {dotX, y, lv_coord_t(dotX + 5), lv_coord_t(y + 5)};
        lv_draw_rect(ctx, &detail, &dot);
    }
}

void redrawFlip(void *obj, int32_t value) {
    flipFrame = value;
    lv_obj_invalidate(static_cast<lv_obj_t *>(obj));
}

Message *findMessage(uint32_t id) {
    for (unsigned i = 0; i < inboxCount; ++i) {
        if (inbox[i].id == id) return &inbox[i];
    }
    return nullptr;
}

void messageTime(const Message &message, char *result, size_t capacity, bool includeDate) {
    struct tm local;
    time_t ts = message.localTime;
    if (ts && gmtime_r(&ts, &local)) {
        strftime(result, capacity, includeDate ? "%m/%d %H:%M" : "%H:%M", &local);
    } else {
        snprintf(result, capacity, "--:--");
    }
}

const char *summary(const Message &message) {
    if (*message.title()) return message.title();
    if (*message.body()) return message.body();
    return "有新消息";
}

bool hasDockBadges() {
    for (uint8_t badge : dockBadges) if (badge) return true;
    return false;
}

void badgeText(uint8_t value, char *result, size_t capacity) {
    if (value == 255) result[0] = 0;
    else if (value == 100) snprintf(result, capacity, "99+");
    else snprintf(result, capacity, "%u", unsigned(value));
}

void updateRail() {
    if (!rail) return;
    lv_obj_clean(rail);
    if (const Message *message = findMessage(peekId)) {
        lv_obj_t *card = button(rail, 0, 0, 150, 110, Latest, 0x213b38);
        lv_obj_set_style_border_color(card, lv_color_hex(0x527569), 0);
        drawIcon(card, 13, 13, 6, 2);
        text(card, 39, 13, appNames[message->app], mint);
        dots(text(card, 13, 44, summary(*message)), 124, 48);
        return;
    }
    lv_obj_t *messages = button(rail, 0, 0, 150, 50, Inbox);
    drawIcon(messages, 13, 17, 6, 2);
    text(messages, 40, 17, "消息");
    unsigned unread = 0;
    for (unsigned i = 0; i < inboxCount; ++i) if (!inbox[i].seen) ++unread;
    if (unread) {
        char count[6];
        snprintf(count, sizeof(count), "%u", unread);
        lv_obj_t *pill = block(messages, 111, 13, 27, 24);
        colorBlock(pill, 0x304d47, 0, 8);
        lv_obj_center(text(pill, 0, 0, count, mint));
    }
    if (hasDockBadges()) colorBlock(block(messages, unread ? 99 : 126, 18, 12, 12), 0xd54049, 0, 6);
    lv_obj_t *applications = button(rail, 0, 60, 150, 50, Apps);
    drawIcon(applications, 13, 17, 7, 2);
    text(applications, 40, 17, "应用");
}

void home() {
    deskTime = block(deskBody, 18, 27, 205, 56);
    lv_obj_add_event_cb(deskTime, drawClock, LV_EVENT_DRAW_MAIN_END, nullptr);
    deskDate = text(deskBody, 18, 99, dateText, secondary);
    colorBlock(block(deskBody, 245, 109, 194, 3), 0x4d6963, 0, 1);
    for (int i = 0; i < 2; ++i) {
        const int pet = 1 - i;
        const int x = 246 + i * 96;
        homePets[pet] = block(deskBody, x, 10, 96, 96);
        button(deskBody, x, 1, 96, 118, pet ? Assistant1 : Assistant0, 0);
    }
    deskRefreshPets();
    rail = block(deskBody, 475, 14, 150, 110);
    updateRail();
}

void renderFeedback();

void renderInbox() {
    feedback = text(deskBody, 15, 114, "");
    renderFeedback();
    if (!inboxCount && !hasDockBadges()) {
        lv_obj_center(text(deskBody, 0, 0, "暂时没有收到提醒", secondary));
        return;
    }
    inboxList = block(deskBody, 13, 7, 614, 104);
    lv_obj_add_flag(inboxList, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(inboxList, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(inboxList, LV_SCROLLBAR_MODE_AUTO);
    int y = 0;
    if (hasDockBadges()) {
        text(inboxList, 5, 0, "Mac 未读", secondary);
        y = 23;
        for (unsigned app = 0; app < 5; ++app) {
            if (!dockBadges[app]) continue;
            lv_obj_t *row = button(inboxList, 0, y, 606, 37, 16 + app);
            drawIcon(row, 14, 10, app, 2);
            text(row, 40, 10, appNames[app]);
            char value[8];
            badgeText(dockBadges[app], value, sizeof(value));
            char summary[40];
            if (*value) snprintf(summary, sizeof(summary), "%s 条未读", value);
            else snprintf(summary, sizeof(summary), "有未读消息");
            text(row, 118, 10, summary, secondary);
            colorBlock(block(row, 552, 14, 8, 8), 0xd54049, 0, 4);
            text(row, 574, 10, ">", mint);
            y += 41;
        }
        if (inboxCount) { text(inboxList, 5, y, "通知", secondary); y += 23; }
    }
    for (unsigned i = 0; i < inboxCount; ++i) {
        Message &message = inbox[i];
        lv_obj_t *row = button(inboxList, 0, y + i * 41, 606, 37, 32 + i);
        drawIcon(row, 14, 11, 6, 2);
        text(row, 40, 10, appNames[message.app], message.seen ? secondary : mint);
        dots(text(row, 118, 10, summary(message)), 420);
        char received[16];
        messageTime(message, received, sizeof(received), false);
        text(row, 546, 10, received, secondary);
    }
}

void renderFeedback() {
    if (!feedback) return;
    char message[80] = {};
    uint32_t color = secondary;
    switch (launchState) {
        case Launch::Waiting: snprintf(message, sizeof(message), "正在打开 %s...", appNames[launchSlot]); break;
        case Launch::Opened: snprintf(message, sizeof(message), "已打开 %s", appNames[launchSlot]); color = mint; break;
        case Launch::Offline: snprintf(message, sizeof(message), "电脑未连接"); color = amber; break;
        case Launch::Unavailable: snprintf(message, sizeof(message), "Mac 上找不到 %s", appNames[launchSlot]); color = amber; break;
        case Launch::Failed: snprintf(message, sizeof(message), "无法打开 %s", appNames[launchSlot]); color = amber; break;
        case Launch::TimedOut: snprintf(message, sizeof(message), "Mac 未回应"); color = amber; break;
        case Launch::None: if (!hostOnline) snprintf(message, sizeof(message), "电脑未连接"); break;
    }
    lv_label_set_text(feedback, message);
    lv_obj_set_style_text_color(feedback, lv_color_hex(color), 0);
}

void renderDetail() {
    Message *message = findMessage(detailId);
    if (!message) return;
    char received[16], heading[48];
    messageTime(*message, received, sizeof(received), true);
    snprintf(heading, sizeof(heading), "%s  %s", appNames[message->app], received);
    drawIcon(deskBody, 15, 7, message->app, 2);
    text(deskBody, 41, 7, heading, mint);
    lv_obj_t *pane = block(deskBody, 13, 29, 620, 62);
    colorBlock(pane, tile, border, 7);
    lv_obj_add_flag(pane, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(pane, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(pane, LV_SCROLLBAR_MODE_AUTO);
    int y = 7;
    if (*message->title()) {
        lv_obj_t *title = text(pane, 10, y, message->title());
        lv_obj_set_width(title, 596);
        lv_obj_update_layout(title);
        y += lv_obj_get_height(title) + 3;
    }
    if (*message->body() || !*message->title()) {
        lv_obj_t *body = text(pane, 10, y, *message->body() ? message->body() : "有新消息", secondary);
        lv_obj_set_width(body, 596);
        lv_obj_set_style_text_line_space(body, 3, 0);
        lv_obj_set_style_pad_bottom(body, 7, 0);
    }
    lv_obj_t *open = button(deskBody, 468, 95, 158, 37, LaunchDetail, mint);
    snprintf(heading, sizeof(heading), "在 Mac 打开%s", appNames[message->app]);
    lv_obj_center(text(open, 0, 0, heading, 0x112923));
    feedback = text(deskBody, 15, 106, "");
    renderFeedback();
}

void refreshAppBadges() {
    for (unsigned i = 0; i < 5; ++i) {
        const uint8_t badge = dockBadges[i];
        setVisible(appBadges[i], badge != 0);
        char number[8];
        badgeText(badge, number, sizeof(number));
        lv_obj_set_width(appBadges[i], badge == 255 ? 12 : badge >= 100 ? 37 : badge >= 10 ? 29 : 22);
        lv_obj_set_height(appBadges[i], badge == 255 ? 12 : 21);
        lv_label_set_text(appBadgeLabels[i], number);
    }
}

void renderApps() {
    for (unsigned i = 0; i < 6; ++i) {
        lv_obj_t *obj = button(deskBody, 13 + 103 * i, 13, 98, 85, 16 + i);
        drawIcon(obj, 33, 12, i, 4);
        if (i < 5) {
            appBadges[i] = block(obj, 59, 5, 22, 21);
            colorBlock(appBadges[i], 0xd54049, 0, 11);
            appBadgeLabels[i] = text(appBadges[i], 0, 0, "", 0xffffff);
            lv_obj_center(appBadgeLabels[i]);
        }
        lv_obj_t *name = text(obj, 0, 57, appNames[i]);
        lv_obj_set_width(name, 98);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    }
    refreshAppBadges();
    feedback = text(deskBody, 15, 110, "");
    renderFeedback();
}

void show(View next) {
    view = next;
    deskTime = deskDate = rail = homePets[0] = homePets[1] = feedback = inboxList = nullptr;
    lv_obj_clean(deskBody);
    const char *heading = next == View::Home ? "桌面时钟" : next == View::Inbox ? "<  消息" :
                          next == View::Detail ? "<  消息详情" : "<  常用应用";
    lv_label_set_text(deskHeader, heading);
    switch (next) {
        case View::Home: home(); break;
        case View::Inbox: renderInbox(); break;
        case View::Detail: renderDetail(); break;
        case View::Apps: renderApps(); break;
    }
}

void updateDockBadges(const uint8_t *values) {
    if (memcmp(dockBadges, values, sizeof(dockBadges)) == 0) return;
    memcpy(dockBadges, values, sizeof(dockBadges));
    if (aiVisible) return;
    if (view == View::Apps) refreshAppBadges();
    if (view == View::Home) updateRail();
    if (view == View::Inbox) {
        const int position = inboxList ? lv_obj_get_scroll_y(inboxList) : 0;
        show(View::Inbox);
        if (inboxList) {
            lv_obj_update_layout(inboxList);
            lv_obj_scroll_to_y(inboxList, position, LV_ANIM_OFF);
        }
    }
}

void clearDockBadges() {
    static constexpr uint8_t empty[5] = {};
    updateDockBadges(empty);
}

void requestLaunch(unsigned slot) {
    if (launchState == Launch::Waiting) return;
    launchSlot = slot;
    if (!deskHostOnline()) {
        launchState = Launch::Offline;
        return renderFeedback();
    }
    do { launchId = esp_random(); } while (!launchId);
    uint8_t out[] = {
        1, uint8_t(launchId), uint8_t(launchId >> 8),
        uint8_t(launchId >> 16), uint8_t(launchId >> 24), uint8_t(slot)
    };
    launchUntil = millis() + launchTimeout;
    launchState = deskSend(out, sizeof(out)) ? Launch::Waiting : Launch::Offline;
    renderFeedback();
}

void openMessage(Message &message) {
    detailId = message.id;
    message.seen = true;
    peekId = 0;
    if (launchState != Launch::Waiting) launchState = Launch::None;
    show(View::Detail);
}

void navigate(lv_event_t *event) {
    const int action = reinterpret_cast<intptr_t>(lv_event_get_user_data(event));
    if (action >= 32 && action < 32 + int(inboxCount)) return openMessage(inbox[action - 32]);
    if (action >= 16 && action < 22) return requestLaunch(action - 16);
    switch (action) {
        case Back:
            peekId = 0;
            if (view != View::Home) show(view == View::Detail ? View::Inbox : View::Home);
            break;
        case Inbox: show(View::Inbox); break;
        case Apps:
            if (launchState != Launch::Waiting) launchState = Launch::None;
            show(View::Apps);
            break;
        case Latest:
            if (Message *message = findMessage(peekId)) openMessage(*message);
            break;
        case Assistant0: selectAssistant(0); break;
        case Assistant1: selectAssistant(1); break;
        case LaunchDetail:
            if (const Message *message = findMessage(detailId)) requestLaunch(message->app);
            break;
    }
}

void refreshSettings() {
    if (!captureLabel) return;
    const char *capture = !hostOnline ? "电脑未连接" : captureState == 1 ? "待授权" :
                          captureState == 2 ? "已开启" : captureState == 3 ? "不可用" : "已关闭";
    lv_label_set_text(captureLabel, capture);
    lv_label_set_text(previewLabel, previewEnabled ? "显示摘要" : "仅来源");
    const bool canPreview = hostOnline && (captureState == 2 || previewEnabled);
    if (canPreview) lv_obj_add_flag(previewButton, LV_OBJ_FLAG_CLICKABLE);
    else lv_obj_clear_flag(previewButton, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_text_color(previewLabel, lv_color_hex(canPreview ? ink : secondary), 0);
}

void clearPreviews() {
    bool hadText = false;
    for (unsigned i = 0; i < inboxCount; ++i) {
        if (*inbox[i].title() || *inbox[i].body()) {
            hadText = true;
            inbox[i].clearText();
        }
    }
    assembly = Message{};
    if (hadText && !aiVisible) {
        if (view == View::Home) updateRail();
        else if (view == View::Detail || view == View::Inbox) show(view);
    }
}

void settingsAction(lv_event_t *event) {
    if (!deskHostOnline()) return;
    const int action = reinterpret_cast<intptr_t>(lv_event_get_user_data(event));
    if (action == Preview && !previewEnabled && captureState != 2) return;
    const bool enabled = action == Capture ? captureState != 2 : !previewEnabled;
    const uint8_t out[] = {uint8_t(action == Capture ? 3 : 2), uint8_t(enabled)};
    if (deskSend(out, sizeof(out)) && !enabled) {
        if (action == Preview) previewEnabled = false;
        clearPreviews();
        refreshSettings();
    }
}

void finishMessage() {
    const unsigned titleLength = assembly.titleLength;
    if (memchr(assembly.text, 0, assemblyLength)) return;
    memmove(assembly.text + titleLength + 1, assembly.text + titleLength,
            assemblyLength - titleLength);
    assembly.text[titleLength] = 0;
    assembly.text[assemblyLength + 1] = 0;
    if (!previewEnabled || captureState != 2) assembly.clearText();
    const uint32_t id = assembly.id;
    if (findMessage(id)) return;

    if (inboxCount < inboxCapacity) ++inboxCount;
    memmove(inbox + 1, inbox, (inboxCount - 1) * sizeof(Message));
    inbox[0] = assembly;
    if (aiVisible || modal) return;
    if (view == View::Home) {
        peekId = id;
        peekUntil = millis() + peekDuration;
        updateRail();
    } else if (view == View::Inbox) {
        show(View::Inbox);
    }
}

void receiveMessage(const uint8_t *data, size_t len) {
    if (len < 15) return;
    const uint32_t id = read32(data + 1), localTime = read32(data + 6);
    const uint8_t app = data[5], titleLength = data[14];
    const uint16_t offset = read16(data + 10), total = read16(data + 12);
    const size_t part = len - 15;
    if (!id || app >= 5 || total > textCapacity || titleLength > total || offset + part > total) return;
    if (!offset) {
        assembly = Message{};
        assembly.id = id;
        assembly.app = app;
        assembly.localTime = localTime;
        assembly.titleLength = titleLength;
        assemblyLength = total;
        assemblyReceived = 0;
    }
    if (assembly.id != id || assembly.app != app || assembly.localTime != localTime ||
        assembly.titleLength != titleLength || assemblyLength != total || offset != assemblyReceived) return;
    memcpy(assembly.text + offset, data + 15, part);
    assemblyReceived += part;
    if (assemblyReceived == total) {
        finishMessage();
        assembly = Message{};
    }
}
} // namespace

void deskInit(lv_obj_t *screen, DeskPetPainter painter, DeskAiSelection selection) {
    paintPet = painter;
    selectAssistant = selection;
    deskPage = block(screen, 0, 0, width, height);
    colorBlock(deskPage, background);
    lv_obj_t *back = button(deskPage, 0, 0, 175, 34, Back, 0);
    deskHeader = text(back, 14, 9, "", mint);
    colorBlock(block(deskPage, 10, 34, 620, 1), border);
    deskBody = block(deskPage, 0, 35, width, height - 35);
    show(View::Home);
}

void deskAddStandbyClock(lv_obj_t *screen) {
    standbyTime = block(screen, (width - flipWidth) / 2, 28, flipWidth, flipHeight);
    lv_obj_add_event_cb(standbyTime, drawFlipClock, LV_EVENT_DRAW_MAIN_END, nullptr);
    standbyDate = text(screen, 0, 0, "", 0x9da39a);
    lv_obj_align(standbyDate, LV_ALIGN_BOTTOM_RIGHT, -12, -12);
}

void deskSetClock(const struct tm &clock) {
    memcpy(previousTime, clockText, sizeof(clockText));
    strftime(clockText, sizeof(clockText), "%H:%M", &clock);
    snprintf(dateText, sizeof(dateText), "%d月%d日  %s", clock.tm_mon + 1, clock.tm_mday, weekdays[clock.tm_wday]);
    if (deskTime) lv_obj_invalidate(deskTime);
    if (deskDate) lv_label_set_text(deskDate, dateText);
    if (!standbyTime) return;
    const char *shortWeekday[] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    char subtitle[24];
    snprintf(subtitle, sizeof(subtitle), "%02d/%02d  %s", clock.tm_mon + 1, clock.tm_mday,
             shortWeekday[clock.tm_wday]);
    if (strcmp(lv_label_get_text(standbyDate), subtitle) != 0) lv_label_set_text(standbyDate, subtitle);

    if (previousTime[0] != '-' && strcmp(previousTime, clockText) != 0 &&
        lv_obj_get_screen(standbyTime) == lv_scr_act()) {
        lv_anim_t flip;
        lv_anim_init(&flip);
        lv_anim_set_var(&flip, standbyTime);
        lv_anim_set_exec_cb(&flip, redrawFlip);
        lv_anim_set_values(&flip, 0, flipFrames);
        lv_anim_set_time(&flip, 180);
        lv_anim_start(&flip);
    } else {
        lv_anim_del(standbyTime, redrawFlip);
        redrawFlip(standbyTime, flipFrames);
    }
}

void deskTick(bool modalOpen, bool animate) {
    modal = modalOpen;
    const uint32_t now = millis();
    if (peekId && int32_t(now - peekUntil) >= 0) {
        peekId = 0;
        updateRail();
    }
    const bool online = deskHostOnline();
    if (online != hostOnline) {
        hostOnline = online;
        refreshSettings();
        if (!online) { clearPreviews(); clearDockBadges(); }
        else if (launchState == Launch::Offline) launchState = Launch::None;
        renderFeedback();
    }
    if (launchState == Launch::Waiting && (!online || int32_t(now - launchUntil) >= 0)) {
        launchState = online ? Launch::TimedOut : Launch::Offline;
        renderFeedback();
    }
    if (animate) deskRefreshPets();
}

void deskRefreshPets() {
    if (!aiVisible && !modal && homePets[0]) {
        paintPet(homePets[0], 0);
        paintPet(homePets[1], 1);
    }
}

void deskSetAiVisible(bool visible) {
    aiVisible = visible;
    setVisible(deskPage, !visible);
    if (!visible) {
        peekId = 0;
        show(View::Home);
    }
}

bool deskAiVisible() { return aiVisible; }

void deskAddSettings(lv_obj_t *panel) {
    text(panel, 5, 76, "通知转发", mint);
    lv_obj_t *capture = button(panel, 76, 68, 58, 32, Capture, tile, settingsAction);
    captureLabel = text(capture, 0, 0, "");
    lv_obj_center(captureLabel);
    previewButton = button(panel, 140, 68, 76, 32, Preview, tile, settingsAction);
    previewLabel = text(previewButton, 0, 0, "");
    lv_obj_center(previewLabel);
    refreshSettings();
}

void deskReceive(const uint8_t *data, size_t len) {
    if (!len) return;
    switch (data[0]) {
        case 0x10:
            if (len != 3 || data[1] > 1 || data[2] > 3) return;
            previewEnabled = data[1];
            captureState = data[2];
            if (!previewEnabled || captureState != 2) clearPreviews();
            if (captureState != 2) clearDockBadges();
            refreshSettings();
            break;
        case 0x11: receiveMessage(data, len); break;
        case 0x12:
            if (len != 6 || launchState != Launch::Waiting || read32(data + 1) != launchId) return;
            launchState = data[5] == 0 ? Launch::Opened : data[5] == 1 ? Launch::Unavailable : Launch::Failed;
            renderFeedback();
            break;
        case 0x14:
            if (len == 6 && captureState == 2) updateDockBadges(data + 1);
            break;
        case 0x13:
            if (len == 1) clearPreviews();
            else if (len == 2 && data[1] == 1) {
                for (Message &message : inbox) message = Message{};
                inboxCount = 0;
                peekId = 0;
                assembly = Message{};
                if (!aiVisible && view != View::Apps) show(view == View::Detail ? View::Inbox : view);
            }
            break;
    }
}
