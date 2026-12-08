// Pixel Pet Station: interface based on Waveshare ESP32-S3-Touch-LCD-3.49 V2 example.
#include "user_config.h"
#include "lvgl_port.h"
#include "i2c_bsp.h"
#include "src/lcd_bl_bsp/lcd_bl_pwm_bsp.h"
#include <lvgl.h>
#include <Preferences.h>
#include <atomic>
#include <time.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <mbedtls/gcm.h>
#include "voice_key.h"
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLE2902.h>
#include "ble_identity.h"
#include "audio_capture.h"
#include "voice_capture.h"
#include "desk_ui.h"
#include "desk_transport.h"
extern "C" bool example_lvgl_lock(int timeout_ms);
extern "C" void example_lvgl_unlock(void);
extern "C" const lv_font_t pet_font;
extern "C" const lv_font_t pet_number_font;
extern "C" const lv_font_t pet_small_font;
extern "C" const lv_font_t pet_text_font;

static Preferences screen_preferences;
static uint32_t screen_last_activity=0;
static std::atomic<bool> screen_standby{false};
static unsigned int screen_timeout=10;
static lv_obj_t *standby_screen, *standby_battery;
static uint32_t normal_cpu_mhz;

static bool wake_screen();
extern "C" bool pet_screen_is_standby(void) { return screen_standby.load(); }

extern "C" bool pet_screen_touch(bool pressed) {
  static bool suppress = false;
  if (!pressed) { suppress = false; return false; }
  if (wake_screen()) suppress = true;
  return suppress;
}

extern "C" bool pet_screen_button(void) {
  if (!example_lvgl_lock(500)) return true;
  const bool woke = wake_screen();
  example_lvgl_unlock();
  return woke;
}
static int page=0, states[2]={6,6}, primary=-1, weekly=-1, frame=0;
static unsigned long last_rx=0;
static uint32_t quota_reset[2]={0,0}, credit_balance=0xffffffff, reset_cards=0xffffffff;
static uint32_t clock_epoch=0;
static int64_t clock_sync_us=0;
static uint32_t displayed_minute=UINT32_MAX;
static bool clock_from_ble=false;
static lv_obj_t *clock_label;
static int battery_mv=0, battery_pct=-1;
static volatile int voice_status=0;
static lv_obj_t *screen, *ai_panel, *pets[2], *titles_obj[2], *subtitles_obj[2], *badges_obj[2], *markers[2], *usage, *quota_number[2], *quota_fill[2], *quota_time[2], *credit_number, *cards_number, *connection_icon, *battery_label, *battery_fill;
static const uint32_t bg=0x151f2b, mint=0x9ce4c9, orange=0xefa982, amber=0xf3cc81, red=0xf3a099, gray=0x9faebc;
static const char *titles[]={"空闲中","工作中","等待操作","已完成","出错中","连接断开","状态未知"};
static const char *subtitles[]={"等待任务","正在处理","需要你确认","任务已完成","需要关注","等待重连","等待数据"};
static const char *badges[]={"待命","工作中","等待操作","已完成","需要关注","连接断开","状态未知"};
static uint32_t state_color(int s) { return s==2?amber:s==4?red:(s==5||s==6)?gray:mint; }
static void rect(lv_obj_t *parent,int x,int y,int w,int h,uint32_t c,int radius=0) {
  lv_obj_t *o=lv_obj_create(parent);lv_obj_remove_style_all(o);lv_obj_set_pos(o,x,y);lv_obj_set_size(o,w,h);lv_obj_set_style_bg_color(o,lv_color_hex(c),0);lv_obj_set_style_bg_opa(o,LV_OPA_COVER,0);lv_obj_set_style_radius(o,radius,0);lv_obj_clear_flag(o,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
}
static lv_obj_t *label(lv_obj_t *parent,int x,int y,const char *s,uint32_t c,const lv_font_t *font=&pet_font) {
  lv_obj_t *o=lv_label_create(parent);lv_obj_set_pos(o,x,y);lv_obj_set_style_text_font(o,font,0);lv_obj_set_style_text_color(o,lv_color_hex(c),0);lv_label_set_text(o,s);return o;
}
static void paint_pet(lv_obj_t *pet,int which,int s, bool circle) {
  lv_obj_clean(pet); uint32_t fur=which?0xe2a080:0xe8c8a5, ink=0x263941;
  if(circle && which==page)rect(pet,0,0,96,96,which?orange:mint,48);
  if(circle)rect(pet,2,2,92,92,which?0x44332f:0x203b39,46);
  if(which==0){rect(pet,20,19,12,22,fur);rect(pet,64,19,12,22,fur);rect(pet,20,26,56,49,fur);rect(pet,14,38,68,30,fur);rect(pet,20,26,7,15,0xd98e87);rect(pet,69,26,7,15,0xd98e87);}
  else {rect(pet,26,24,44,9,fur);rect(pet,19,32,58,43,fur);rect(pet,12,39,72,27,fur);for(int x=22;x<78;x+=16)rect(pet,x,75,6,9,fur);}
  int eh=(frame&&s!=1)?3:7; rect(pet,31,46,7,eh,ink);rect(pet,58,46,7,eh,ink);rect(pet,44,58,7,4,ink);
  if(s==1){ // Pet faces the laptop; only the back of the screen is visible.
    rect(pet,24,65,50,24,0x54787b,2);rect(pet,27,68,44,18,0x8ecfc0,1);rect(pet,46,75,6,5,0xe0f4e7);rect(pet,20,89,58,3,0xb4dfd1);
    rect(pet,20,frame?82:78,9,5,fur);rect(pet,67,frame?78:82,9,5,fur);
  } else if(s==0) {rect(pet,40,frame?71:74,17,13,0x8bd3bf,2);rect(pet,57,frame?74:77,5,6,0x8bd3bf);}
  else if(s==2){rect(pet,76,40,4,46,0xad8669);rect(pet,74,frame?14:17,22,22,amber,2);rect(pet,83,frame?18:21,4,10,ink);rect(pet,83,frame?31:34,4,3,ink);}
  else if(s==3){rect(pet,76,24,4,61,0xad8669);rect(pet,80,frame?23:25,frame?15:20,14,mint);}
  else if(s==4){rect(pet,20,frame?13:15,56,14,amber,6);rect(pet,16,frame?25:27,64,5,0xd79f4c);}
  else if(s>=5){rect(pet,20,16,56,17,0x8498bd,8);label(pet,78,frame?6:10,"z",0xc4d4ec);}
}
static void draw_pet(int which) { paint_pet(pets[which],which,states[which],true); }
static void draw_dialog_pet();
static void refresh() {
  if (screen_standby) return;
  for(int i=0;i<2;i++){
    int st=states[i];lv_label_set_text(titles_obj[i],titles[st]);lv_label_set_text(subtitles_obj[i],subtitles[st]);
    lv_label_set_text(badges_obj[i],badges[st]);lv_obj_set_style_text_color(badges_obj[i],lv_color_hex(state_color(st)),0);
    if(i==page)lv_obj_clear_flag(markers[i],LV_OBJ_FLAG_HIDDEN);else lv_obj_add_flag(markers[i],LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_set_style_img_recolor(connection_icon,lv_color_hex(last_rx?mint:gray),0);
  const int values[2]={primary,weekly};
  for(int i=0;i<2;i++){
    int v=values[i];char textbuf[8];
    if(v<0)snprintf(textbuf,sizeof(textbuf),"--");else snprintf(textbuf,sizeof(textbuf),"%d%%",min(100,v));
    lv_label_set_text(quota_number[i],textbuf);
    char resetbuf[28];
    if(quota_reset[i]) { time_t value=(time_t)quota_reset[i]; struct tm t; gmtime_r(&value,&t); snprintf(resetbuf,sizeof(resetbuf),"%02d/%02d %02d:%02d",t.tm_mon+1,t.tm_mday,t.tm_hour,t.tm_min); }
    else snprintf(resetbuf,sizeof(resetbuf),"--/-- --:--");
    lv_label_set_text(quota_time[i],resetbuf);
    if(v<=0)lv_obj_add_flag(quota_fill[i],LV_OBJ_FLAG_HIDDEN);
    else {lv_obj_set_width(quota_fill[i],max(1,min(100,v)*72/100));lv_obj_clear_flag(quota_fill[i],LV_OBJ_FLAG_HIDDEN);}
  }
  char credits[24];
  if(credit_balance==0xffffffff)snprintf(credits,sizeof(credits),"--");
  else if(credit_balance==0xfffffffe)snprintf(credits,sizeof(credits),"无限");
  else snprintf(credits,sizeof(credits),"%lu.%02lu",(unsigned long)(credit_balance/100),(unsigned long)(credit_balance%100));
  lv_label_set_text(credit_number,credits);
  char cards[24];
  if(reset_cards==0xffffffff)snprintf(cards,sizeof(cards),"--");
  else snprintf(cards,sizeof(cards),"%lu 张",(unsigned long)reset_cards);
  lv_label_set_text(cards_number,cards);
  if(voice_status){
    const char *vt[]={"","录音中","传输录音","等待确认","语音不可用"};
    const char *vs[]={"","再按一次结束","请稍候","请在小板确认","检查蓝牙连接"};
    lv_label_set_text(titles_obj[page],vt[voice_status]);lv_label_set_text(subtitles_obj[page],vs[voice_status]);
  }
  if(deskAiVisible()){draw_pet(1);draw_pet(0);}
  else deskRefreshPets();
}
static volatile bool screen_dialog_open=false;
static void select_cb(lv_event_t *event){if(voice_status||screen_dialog_open)return;page=(int)(intptr_t)lv_event_get_user_data(event);refresh();}
static void dialog_on_disconnect();
static void refresh_clock() {
  if (clock_epoch == 0) return;
  const time_t local = static_cast<time_t>(clock_epoch) + (esp_timer_get_time() - clock_sync_us) / 1000000;
  const uint32_t minute = local / 60;
  if (minute == displayed_minute) return;
  struct tm date;
  char text[16];
  if (gmtime_r(&local, &date) && strftime(text, sizeof(text), "%m/%d %H:%M", &date)) {
    lv_label_set_text(clock_label, text);
    deskSetClock(date);
    displayed_minute = minute;
  }
}

static bool wake_screen() {
  screen_last_activity = millis();
  if (!screen_standby) return false;

  setCpuFrequencyMhz(normal_cpu_mhz);
  lv_scr_load(screen);
  screen_standby = false;
  refresh();
  lv_refr_now(nullptr);
  setUpduty(LCD_PWM_MODE_255);
  Serial.println("PET_DISPLAY,ACTIVE");
  return true;
}

static void enter_standby() {
  screen_standby = true;
  setUpduty(12);  // About 5% of the available backlight duty cycle.
  lv_scr_load(standby_screen);
  setCpuFrequencyMhz(80);
  Serial.printf("PET_DISPLAY,STANDBY,%u MHz\n", (unsigned)getCpuFrequencyMhz());
}

static void tick(lv_timer_t *) {
 const uint32_t now = millis();
 if (!screen_standby && voice_status != 1 && voice_status != 2 &&
     now - screen_last_activity >= screen_timeout * 60000UL) {
   enter_standby();
 }

 refresh_clock();
 if (!screen_standby) frame=!frame;
 if(last_rx&&millis()-last_rx>15000){states[0]=states[1]=5;last_rx=0;dialog_on_disconnect();refresh();}
 else if(!screen_standby && screen_dialog_open){draw_dialog_pet();}
 else if(!screen_standby && deskAiVisible()){draw_pet(1);draw_pet(0);}
 deskTick(screen_dialog_open || voice_status, !screen_standby);
}
static lv_obj_t *settings_panel=nullptr,*settings_value=nullptr;
static void settings_adjust(lv_event_t *e){
 int delta=(int)(intptr_t)lv_event_get_user_data(e);
 int value=constrain((int)screen_timeout+delta,1,60);
 screen_timeout=value;screen_preferences.putUInt("minutes",screen_timeout);
 char text[16];snprintf(text,sizeof(text),"%u min",screen_timeout);lv_label_set_text(settings_value,text);
}
static void settings_toggle(lv_event_t *e){
 if(lv_obj_has_flag(settings_panel,LV_OBJ_FLAG_HIDDEN))lv_obj_clear_flag(settings_panel,LV_OBJ_FLAG_HIDDEN);
 else lv_obj_add_flag(settings_panel,LV_OBJ_FLAG_HIDDEN);
}
// One-bit glyph masks drawn at the display’s native pixel size.
static const uint8_t bluetooth_pixels[] = {
    0x08, 0x00,
    0x0c, 0x00,
    0x0a, 0x00,
    0x09, 0x00,
    0x88, 0x80,
    0x49, 0x00,
    0x2a, 0x00,
    0x1c, 0x00,
    0x1c, 0x00,
    0x2a, 0x00,
    0x49, 0x00,
    0x88, 0x80,
    0x09, 0x00,
    0x0a, 0x00,
    0x0c, 0x00,
    0x08, 0x00,
};
static const lv_img_dsc_t bluetooth_glyph = {
    {LV_IMG_CF_ALPHA_1BIT, 0, 0, 10, 16}, sizeof(bluetooth_pixels), bluetooth_pixels
};

static const uint8_t usb_pixels[] = {
    0x02, 0x00,
    0x07, 0x00,
    0x0f, 0x80,
    0x02, 0x00,
    0x02, 0x38,
    0x02, 0x38,
    0x62, 0x10,
    0xe2, 0x10,
    0x62, 0x20,
    0x22, 0x40,
    0x13, 0x80,
    0x0e, 0x00,
    0x02, 0x00,
    0x07, 0x00,
    0x07, 0x00,
    0x02, 0x00,
};
static const lv_img_dsc_t usb_glyph = {
    {LV_IMG_CF_ALPHA_1BIT, 0, 0, 13, 16}, sizeof(usb_pixels), usb_pixels
};

static const uint8_t settings_pixels[] = {
    0x07, 0x80,
    0x04, 0x80,
    0x3c, 0xf0,
    0x60, 0x18,
    0x40, 0x08,
    0xc7, 0x8c,
    0x88, 0x44,
    0x88, 0x44,
    0x88, 0x44,
    0x88, 0x44,
    0xc7, 0x8c,
    0x40, 0x08,
    0x60, 0x18,
    0x3c, 0xf0,
    0x04, 0x80,
    0x07, 0x80,
};
static const lv_img_dsc_t settings_glyph = {
    {LV_IMG_CF_ALPHA_1BIT, 0, 0, 14, 16}, sizeof(settings_pixels), settings_pixels
};

static const uint8_t battery_pixels[] = {
    0x7f, 0xff, 0xc0,
    0xc0, 0x00, 0x60,
    0x80, 0x00, 0x20,
    0x80, 0x00, 0x38,
    0x80, 0x00, 0x38,
    0x80, 0x00, 0x38,
    0x80, 0x00, 0x38,
    0x80, 0x00, 0x38,
    0x80, 0x00, 0x20,
    0xc0, 0x00, 0x60,
    0x7f, 0xff, 0xc0,
};
static const lv_img_dsc_t battery_glyph = {
    {LV_IMG_CF_ALPHA_1BIT, 0, 0, 21, 11}, sizeof(battery_pixels), battery_pixels
};

static lv_obj_t *status_container(lv_obj_t *parent, int width, int height) {
  lv_obj_t *container = lv_obj_create(parent);
  lv_obj_remove_style_all(container);
  lv_obj_set_size(container, width, height);
  lv_obj_clear_flag(container, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
  return container;
}

static lv_obj_t *status_image(lv_obj_t *parent, const lv_img_dsc_t *glyph, uint32_t color) {
  lv_obj_t *icon = lv_img_create(parent);
  lv_img_set_src(icon, glyph);
  lv_obj_set_style_img_recolor(icon, lv_color_hex(color), 0);
  lv_obj_set_style_img_recolor_opa(icon, LV_OPA_COVER, 0);
  return icon;
}

static void status_header_init() {
  const int group_gap = 10;
  lv_obj_t *row = status_container(screen, LV_SIZE_CONTENT, 34);
  lv_obj_align(row, LV_ALIGN_TOP_RIGHT, 0, 0);
  lv_obj_set_style_pad_right(row, 11, 0);
  lv_obj_set_style_pad_column(row, group_gap, 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

  connection_icon = status_image(row, &bluetooth_glyph, gray);

  lv_obj_t *battery_group = status_container(row, LV_SIZE_CONTENT, 34);
  lv_obj_set_style_pad_column(battery_group, 4, 0);
  lv_obj_set_flex_flow(battery_group, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(battery_group, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t *battery_icon = status_container(battery_group, 21, 11);
  status_image(battery_icon, &battery_glyph, mint);
  battery_fill = status_container(battery_icon, 1, 5);
  lv_obj_set_pos(battery_fill, 2, 3);
  lv_obj_set_style_bg_color(battery_fill, lv_color_hex(mint), 0);
  lv_obj_set_style_bg_opa(battery_fill, LV_OPA_COVER, 0);
  lv_obj_add_flag(battery_fill, LV_OBJ_FLAG_HIDDEN);
  battery_label = label(battery_group, 0, 0, "--", mint, &lv_font_montserrat_14);

  lv_obj_t *gear = status_container(row, 14, 34);
  lv_obj_add_flag(gear, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(gear, 9);
  lv_obj_add_event_cb(gear, settings_toggle, LV_EVENT_CLICKED, nullptr);
  lv_obj_center(status_image(gear, &settings_glyph, mint));
}

static void settings_init(){
 settings_panel=lv_obj_create(screen);lv_obj_set_pos(settings_panel,390,36);lv_obj_set_size(settings_panel,242,126);lv_obj_set_style_bg_color(settings_panel,lv_color_hex(0x1d303b),0);lv_obj_set_style_border_color(settings_panel,lv_color_hex(0x49776f),0);lv_obj_set_style_radius(settings_panel,8,0);lv_obj_clear_flag(settings_panel,LV_OBJ_FLAG_SCROLLABLE);lv_obj_add_flag(settings_panel,LV_OBJ_FLAG_HIDDEN);
 lv_obj_set_style_pad_hor(settings_panel,10,0);lv_obj_set_style_pad_ver(settings_panel,8,0);
 label(settings_panel,5,0,"熄屏时间",mint,&pet_text_font);
 settings_value=label(settings_panel,82,32,"",0xf1f3e9,&pet_text_font);char text[16];snprintf(text,sizeof(text),"%u min",screen_timeout);lv_label_set_text(settings_value,text);
 for(int i=0;i<2;i++){
  lv_obj_t *b=lv_btn_create(settings_panel);lv_obj_set_pos(b,i?158:12,23);lv_obj_set_size(b,48,34);lv_obj_set_style_bg_color(b,lv_color_hex(i?mint:0x40525b),0);lv_obj_add_event_cb(b,settings_adjust,LV_EVENT_CLICKED,(void*)(intptr_t)(i?1:-1));
  lv_obj_t *t=lv_label_create(b);lv_label_set_text(t,i?"+":"-");lv_obj_set_style_text_color(t,lv_color_hex(i?0x10252a:0xffffff),0);lv_obj_center(t);
 }
 lv_obj_t *close=lv_btn_create(settings_panel);lv_obj_set_pos(close,196,0);lv_obj_set_size(close,25,25);lv_obj_set_style_pad_all(close,0,0);lv_obj_add_event_cb(close,settings_toggle,LV_EVENT_CLICKED,NULL);lv_obj_t *x=lv_label_create(close);lv_label_set_text(x,"X");lv_obj_center(x);
 deskAddSettings(settings_panel);
}
static void show_ai(bool visible){
 deskSetAiVisible(visible);
 if(visible)lv_obj_clear_flag(ai_panel,LV_OBJ_FLAG_HIDDEN);
 else lv_obj_add_flag(ai_panel,LV_OBJ_FLAG_HIDDEN);
 lv_obj_add_flag(settings_panel,LV_OBJ_FLAG_HIDDEN);
 refresh();
}
static void paint_desk_pet(lv_obj_t *pet,int target){paint_pet(pet,target,states[target],false);}
static void select_desk_pet(int target){if(!voice_status && !screen_dialog_open){page=target;show_ai(true);}}
static void desk_back_cb(lv_event_t *){if(!voice_status && !screen_dialog_open)show_ai(false);}
static void ui_init(){
 screen=lv_scr_act();lv_obj_set_style_bg_color(screen,lv_color_hex(bg),0);lv_obj_clear_flag(screen,LV_OBJ_FLAG_SCROLLABLE);
 ai_panel=lv_obj_create(screen);lv_obj_remove_style_all(ai_panel);lv_obj_set_size(ai_panel,640,172);
 lv_obj_clear_flag(ai_panel,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
 lv_obj_add_flag(ai_panel,LV_OBJ_FLAG_HIDDEN);
 label(ai_panel,14,10,"CLAUDE CODE",orange,&lv_font_montserrat_14);label(ai_panel,246,10,"CODEX",mint,&lv_font_montserrat_14);
 for(int i=0;i<2;i++){
   markers[i]=lv_obj_create(ai_panel);lv_obj_remove_style_all(markers[i]);lv_obj_set_pos(markers[i],i?139:310,15);lv_obj_set_size(markers[i],7,7);lv_obj_set_style_bg_opa(markers[i],LV_OPA_COVER,0);lv_obj_set_style_bg_color(markers[i],lv_color_hex(i?orange:mint),0);lv_obj_set_style_radius(markers[i],4,0);lv_obj_clear_flag(markers[i],LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
 }
 clock_label = label(ai_panel, 350, 0, "--/-- --:--", 0xadbec0, &lv_font_montserrat_14);
 lv_obj_set_width(clock_label, 120);
 lv_obj_set_style_text_align(clock_label, LV_TEXT_ALIGN_CENTER, 0);
 lv_obj_set_y(clock_label, 17 - lv_font_get_line_height(&lv_font_montserrat_14) / 2);
 rect(ai_panel,10,34,620,1,0x344650);rect(ai_panel,230,44,1,112,0x344650);
 for(int i=0;i<2;i++){
   int x=i?8:238;int tx=i?110:340;
   pets[i]=lv_obj_create(ai_panel);lv_obj_remove_style_all(pets[i]);lv_obj_set_pos(pets[i],x,49);lv_obj_set_size(pets[i],96,96);lv_obj_clear_flag(pets[i],LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
   titles_obj[i]=label(ai_panel,tx,55,"",0xf1f3e9);subtitles_obj[i]=label(ai_panel,tx,80,"",0xadbec0,&pet_small_font);
   rect(ai_panel,tx,105,108,22,0x293c3d,11);badges_obj[i]=label(ai_panel,tx+9,109,"",mint,&pet_small_font);
 }
 usage=lv_obj_create(ai_panel);lv_obj_remove_style_all(usage);lv_obj_set_pos(usage,460,43);lv_obj_set_size(usage,175,120);lv_obj_clear_flag(usage,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
 rect(usage,2,0,1,117,0x344650);
 label(usage,14,0,"5小时",0x9aafb4,&pet_small_font);label(usage,14,40,"本周",0x9aafb4,&pet_small_font);
 quota_time[0]=label(usage,65,0,"--/-- --:--",0x9aafb4,&pet_small_font);quota_time[1]=label(usage,65,40,"--/-- --:--",0x9aafb4,&pet_small_font);
 quota_number[0]=label(usage,14,18,"--",mint,&pet_small_font);quota_number[1]=label(usage,14,58,"--",0xdfc988,&pet_small_font);
 for(int i=0;i<2;i++){
   int y=i?64:24;rect(usage,77,y,72,5,0x344751,2);
   quota_fill[i]=lv_obj_create(usage);lv_obj_remove_style_all(quota_fill[i]);lv_obj_set_pos(quota_fill[i],77,y);lv_obj_set_size(quota_fill[i],1,5);lv_obj_set_style_radius(quota_fill[i],2,0);lv_obj_set_style_bg_opa(quota_fill[i],LV_OPA_COVER,0);lv_obj_set_style_bg_color(quota_fill[i],lv_color_hex(i?0xdfc988:mint),0);lv_obj_clear_flag(quota_fill[i],LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
 }
 label(usage,14,80,"余额",0x9aafb4,&pet_small_font);credit_number=label(usage,14,98,"--",mint,&pet_small_font);label(usage,94,80,"重置卡",0x9aafb4,&pet_text_font);cards_number=label(usage,94,98,"--",0xdfc988,&pet_text_font);
 // Touching either pet selects the assistant used by the physical voice button.
 for(int i=0;i<2;i++){
   lv_obj_t *touch=lv_obj_create(ai_panel);lv_obj_remove_style_all(touch);lv_obj_set_pos(touch,i?0:232,38);lv_obj_set_size(touch,225,128);lv_obj_clear_flag(touch,LV_OBJ_FLAG_SCROLLABLE);lv_obj_add_flag(touch,LV_OBJ_FLAG_CLICKABLE);lv_obj_add_event_cb(touch,select_cb,LV_EVENT_CLICKED,(void*)(intptr_t)i);
 }
 lv_obj_t *back=status_container(ai_panel,74,34);lv_obj_set_pos(back,153,0);
 lv_obj_add_flag(back,LV_OBJ_FLAG_CLICKABLE);
 lv_obj_add_event_cb(back, desk_back_cb, LV_EVENT_CLICKED, nullptr);
 label(back,5,9,"< 时钟",0xadbec0,&pet_text_font);
 deskInit(screen, paint_desk_pet, select_desk_pet);
 status_header_init();settings_init();
 standby_screen = lv_obj_create(nullptr);
 lv_obj_remove_style_all(standby_screen);
 lv_obj_set_style_bg_color(standby_screen, lv_color_black(), 0);
 lv_obj_set_style_bg_opa(standby_screen, LV_OPA_COVER, 0);
 lv_obj_clear_flag(standby_screen, LV_OBJ_FLAG_SCROLLABLE);
 deskAddStandbyClock(standby_screen);
 lv_obj_t *standby_power = status_container(standby_screen, 68, 24);
 lv_obj_align(standby_power, LV_ALIGN_TOP_RIGHT, -12, 8);
 lv_obj_align(status_image(standby_power, &battery_glyph, 0xb9c7c0), LV_ALIGN_LEFT_MID, 0, 0);
 standby_battery = label(standby_power, 0, 0, "--", 0xb9c7c0, &lv_font_montserrat_14);
 lv_obj_align(standby_battery, LV_ALIGN_RIGHT_MID, 0, 0);
 refresh();lv_timer_create(tick,500,NULL);
}

#define PET_SERVICE_UUID "1a68756b-f84e-4fc3-bf5b-96bd4c94d001"
#define PET_WRITE_UUID   "1a68756b-f84e-4fc3-bf5b-96bd4c94d002"
#define PET_ACK_UUID     "1a68756b-f84e-4fc3-bf5b-96bd4c94d003"
static BLECharacteristic *ble_ack = nullptr;
static BLECharacteristic *ble_voice = nullptr;
static BLEServer *ble_server = nullptr;
static bool update_values(int a,int b,int p,int w,uint32_t r1,uint32_t r2,uint32_t balance,uint32_t cards,uint32_t local_time,bool is_ble) {
  if(a<0||a>6||b<0||b>6||p < -1||p>100||w < -1||w>100)return false;
  if(!example_lvgl_lock(500))return false;
  if (local_time != 0) {
    const bool new_source = clock_epoch == 0 || clock_from_ble != is_ble;
    clock_epoch = local_time;
    clock_sync_us = esp_timer_get_time();
    clock_from_ble = is_ble;
    refresh_clock();
    if (new_source) Serial.printf("PET_CLOCK,%s,%s\n", is_ble ? "BLE" : "USB", lv_label_get_text(clock_label));
  }
  states[0]=a;states[1]=b;primary=p;weekly=w;quota_reset[0]=r1;quota_reset[1]=r2;credit_balance=balance;reset_cards=cards;last_rx=millis();lv_img_set_src(connection_icon,is_ble?&bluetooth_glyph:&usb_glyph);refresh();example_lvgl_unlock();return true;
}
// Encrypted screen messages are assembled only in order; actions carry the same request ID.
static lv_obj_t *dialog_panel=nullptr,*dialog_text=nullptr,*dialog_heading=nullptr,*dialog_left=nullptr,*dialog_right=nullptr,*dialog_prev=nullptr,*dialog_next=nullptr,*dialog_pager=nullptr,*dialog_pet=nullptr,*dialog_pet_name=nullptr,*dialog_tail=nullptr;
static bool dialog_waiting=false;
static char dialog_buffer[3001];
static uint32_t dialog_id=0;static uint16_t dialog_len=0,dialog_received=0;static uint8_t dialog_mode=0,dialog_target=0;
static void dialog_on_disconnect(){if(dialog_panel){screen_dialog_open=false;lv_obj_add_flag(dialog_panel,LV_OBJ_FLAG_HIDDEN);}}
static uint32_t rd32(const uint8_t *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static void dialog_action(lv_event_t *e){
 if(dialog_waiting)return;
 int side=(int)(intptr_t)lv_event_get_user_data(e);
 if(dialog_mode==5){screen_dialog_open=false;lv_obj_add_flag(dialog_panel,LV_OBJ_FLAG_HIDDEN);refresh();return;}
 uint8_t action=side>=4?side:(dialog_mode==1?(side?1:0):(side?3:2));
 uint8_t plain[5]={(uint8_t)dialog_id,(uint8_t)(dialog_id>>8),(uint8_t)(dialog_id>>16),(uint8_t)(dialog_id>>24),action};
 uint8_t out[34];out[0]=0xb3;esp_fill_random(out+1,12);mbedtls_gcm_context ctx;mbedtls_gcm_init(&ctx);
 bool ok=mbedtls_gcm_setkey(&ctx,MBEDTLS_CIPHER_ID_AES,VOICE_KEY,256)==0 && mbedtls_gcm_crypt_and_tag(&ctx,MBEDTLS_GCM_ENCRYPT,5,out+1,12,out,1,plain,out+13,16,out+18)==0;mbedtls_gcm_free(&ctx);
 if(!ok||!pet_voice_send(out,sizeof(out)))return;
 if(action>=4){dialog_waiting=true;return;}
 if(action==3){
   page=dialog_target;dialog_mode=5;
   lv_label_set_text(dialog_heading,"继续聊");
   lv_obj_clean(dialog_text);
   lv_obj_t *prompt=label(dialog_text,0,0,"按一次按键开始说话，再按一次结束。",0xf1f3e9,&pet_text_font);
   lv_obj_set_width(prompt,lv_pct(100));
   lv_label_set_text(dialog_left,"返回");
   lv_obj_clear_flag(lv_obj_get_parent(dialog_left),LV_OBJ_FLAG_HIDDEN);
   lv_obj_add_flag(lv_obj_get_parent(dialog_right),LV_OBJ_FLAG_HIDDEN);
   lv_obj_add_flag(lv_obj_get_parent(dialog_prev),LV_OBJ_FLAG_HIDDEN);
   lv_obj_add_flag(lv_obj_get_parent(dialog_next),LV_OBJ_FLAG_HIDDEN);
   lv_obj_add_flag(dialog_pager,LV_OBJ_FLAG_HIDDEN);
   return;
 }
 screen_dialog_open=false;lv_obj_add_flag(dialog_panel,LV_OBJ_FLAG_HIDDEN);refresh();
}
static lv_obj_t *dialog_button(int x,int width,const char *text,uint32_t color,int side){
 lv_obj_t *btn=lv_btn_create(dialog_panel);
 lv_obj_set_pos(btn,x,130);
 lv_obj_set_size(btn,width,32);
 lv_obj_set_style_radius(btn,5,0);
 lv_obj_set_style_shadow_width(btn,0,0);
 lv_obj_set_style_bg_color(btn,lv_color_hex(color),0);
 lv_obj_add_event_cb(btn,dialog_action,LV_EVENT_CLICKED,(void*)(intptr_t)side);
 lv_obj_t *txt=label(btn,0,0,text,side==1?0x10252a:0xeaf3ee,&pet_text_font);
 lv_obj_center(txt);
 return txt;
}

static void draw_dialog_pet(){
 if(dialog_pet)paint_pet(dialog_pet,dialog_target,dialog_mode==2?3:dialog_mode==4?1:0,true);
}

static void dialog_init(){
 dialog_panel=lv_obj_create(screen);
 lv_obj_remove_style_all(dialog_panel);
 lv_obj_set_size(dialog_panel,640,172);
 lv_obj_set_style_bg_color(dialog_panel,lv_color_hex(bg),0);
 lv_obj_set_style_bg_opa(dialog_panel,LV_OPA_COVER,0);
 lv_obj_clear_flag(dialog_panel,LV_OBJ_FLAG_SCROLLABLE);
 lv_obj_add_flag(dialog_panel,LV_OBJ_FLAG_HIDDEN);

 dialog_pet=lv_obj_create(dialog_panel);
 lv_obj_remove_style_all(dialog_pet);
 lv_obj_set_pos(dialog_pet,12,34);
 lv_obj_set_size(dialog_pet,96,96);
 lv_obj_clear_flag(dialog_pet,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
 dialog_pet_name=label(dialog_panel,6,137,"",mint,&pet_small_font);
 lv_obj_set_width(dialog_pet_name,108);
 lv_obj_set_style_text_align(dialog_pet_name,LV_TEXT_ALIGN_CENTER,0);

 dialog_heading=label(dialog_panel,132,8,"",mint,&pet_text_font);
 dialog_tail=lv_obj_create(dialog_panel);
 lv_obj_remove_style_all(dialog_tail);
 lv_obj_set_pos(dialog_tail,121,57);
 lv_obj_set_size(dialog_tail,12,12);
 lv_obj_set_style_transform_angle(dialog_tail,450,0);
 lv_obj_set_style_transform_pivot_x(dialog_tail,6,0);
 lv_obj_set_style_transform_pivot_y(dialog_tail,6,0);
 lv_obj_set_style_bg_opa(dialog_tail,LV_OPA_COVER,0);
 lv_obj_clear_flag(dialog_tail,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
 dialog_text=lv_obj_create(dialog_panel);
 lv_obj_set_pos(dialog_text,130,29);
 lv_obj_set_size(dialog_text,496,94);
 lv_obj_set_style_bg_color(dialog_text,lv_color_hex(0x1d303b),0);
 lv_obj_set_style_border_width(dialog_text,1,0);
 lv_obj_set_style_radius(dialog_text,7,0);
 lv_obj_set_style_pad_hor(dialog_text,10,0);
 lv_obj_set_style_pad_ver(dialog_text,6,0);
 lv_obj_set_style_pad_row(dialog_text,2,0);
 lv_obj_set_flex_flow(dialog_text,LV_FLEX_FLOW_COLUMN);
 lv_obj_set_scroll_dir(dialog_text,LV_DIR_VER);
 lv_obj_set_scrollbar_mode(dialog_text,LV_SCROLLBAR_MODE_AUTO);
 dialog_prev=dialog_button(130,35,"<",0x283d49,4);
 dialog_next=dialog_button(216,35,">",0x283d49,5);
 dialog_pager=label(dialog_panel,165,138,"",gray,&pet_small_font);
 lv_obj_set_width(dialog_pager,51);
 lv_obj_set_style_text_align(dialog_pager,LV_TEXT_ALIGN_CENTER,0);
 dialog_left=dialog_button(418,91,"取消",0x304651,0);
 dialog_right=dialog_button(517,109,"发送",mint,1);
}

static void dialog_visibility(lv_obj_t *object,bool visible){
 if(visible)lv_obj_clear_flag(object,LV_OBJ_FLAG_HIDDEN);
 else lv_obj_add_flag(object,LV_OBJ_FLAG_HIDDEN);
}

static void render_dialog(uint8_t mode,uint8_t target){
 const uint32_t accent=target?orange:mint;
 lv_label_set_text(dialog_heading,mode==1?"核对语音":mode==2?"回复":mode==3?"任务未完成":"处理中");
 lv_obj_set_style_text_color(dialog_heading,lv_color_hex(accent),0);
 lv_obj_set_style_bg_color(dialog_tail,lv_color_hex(target?0x7b5547:0x49776f),0);
 lv_obj_set_style_border_color(dialog_text,lv_color_hex(target?0x7b5547:0x49776f),0);
 lv_label_set_text(dialog_pet_name,target?"CLAUDE CODE":"CODEX");
 lv_obj_set_style_text_color(dialog_pet_name,lv_color_hex(accent),0);
 lv_obj_set_style_bg_color(lv_obj_get_parent(dialog_right),lv_color_hex(accent),0);
 draw_dialog_pet();

 unsigned current=1,total=1;
 const char *body=dialog_buffer;
 int consumed=0;
 bool formatted=mode==2 && sscanf(body,"PAGE %u/%u%n",&current,&total,&consumed)==2
                && body[consumed]=='\n';
 if(formatted)body+=consumed+1;
 lv_obj_clean(dialog_text);
 if(formatted){
  char *line=const_cast<char*>(body);
  while(*line){
   char *end=strchr(line,'\n');
   if(end)*end=0;
   const bool tagged=line[0] && line[1]=='|';
   char style=tagged?line[0]:'P';
   uint32_t color=style=='H'?accent:style=='C'?0xf3cc81:style=='Q'?gray:0xf1f3e9;
   lv_obj_t *row=label(dialog_text,0,0,tagged?line+2:line,color,&pet_text_font);
   lv_obj_set_width(row,lv_pct(100));
   lv_obj_set_style_text_line_space(row,2,0);
   if(style=='C'){
    lv_obj_set_style_bg_color(row,lv_color_hex(0x14232e),0);
    lv_obj_set_style_bg_opa(row,LV_OPA_COVER,0);
    lv_obj_set_style_pad_left(row,4,0);
   }
   if(!end)break;
   line=end+1;
  }
 }else{
  lv_obj_t *row=label(dialog_text,0,0,body,0xf1f3e9,&pet_text_font);
  lv_obj_set_width(row,lv_pct(100));
  lv_obj_set_style_text_line_space(row,3,0);
 }
 const bool multiple=formatted && total>1;
 char counter[24];
 snprintf(counter,sizeof(counter),"%u/%u",current,total);
 lv_label_set_text(dialog_pager,counter);
 dialog_visibility(dialog_pager,multiple);
 dialog_visibility(lv_obj_get_parent(dialog_prev),multiple && current>1);
 dialog_visibility(lv_obj_get_parent(dialog_next),multiple && current<total);
 lv_label_set_text(dialog_left,mode==1?"取消":"关闭");
 lv_label_set_text(dialog_right,mode==1?"发送":"继续聊");
 dialog_visibility(lv_obj_get_parent(dialog_left),mode!=4);
 dialog_visibility(lv_obj_get_parent(dialog_right),mode==1||mode==2);
 dialog_waiting=false;
 lv_obj_clear_flag(dialog_panel,LV_OBJ_FLAG_HIDDEN);
 lv_obj_move_foreground(dialog_panel);
 lv_obj_update_layout(dialog_text);
 lv_obj_scroll_to_y(dialog_text,0,LV_ANIM_OFF);
 screen_dialog_open=true;
}
static void receive_dialog(const uint8_t *v,size_t n){
 if(n<39||n>150)return;uint8_t decoded[122];size_t count=n-29;if(count>sizeof(decoded))return;mbedtls_gcm_context ctx;mbedtls_gcm_init(&ctx);
 int result=mbedtls_gcm_setkey(&ctx,MBEDTLS_CIPHER_ID_AES,VOICE_KEY,256);if(!result)result=mbedtls_gcm_auth_decrypt(&ctx,count,v+1,12,v,1,v+n-16,16,v+13,decoded);mbedtls_gcm_free(&ctx);if(result||count<10)return;
 uint8_t mode=decoded[0],target=decoded[5];uint32_t id=rd32(decoded+1);uint16_t off=(uint16_t)decoded[6]|(uint16_t)decoded[7]<<8,total=(uint16_t)decoded[8]|(uint16_t)decoded[9]<<8;size_t part=count-10;
 if((mode!=1&&mode!=2&&mode!=3&&mode!=4)||target>1||total>3000||off+part>total)return;
 if(off==0){dialog_id=id;dialog_len=total;dialog_received=0;dialog_mode=mode;dialog_target=target;}
 if(id!=dialog_id||mode!=dialog_mode||target!=dialog_target||total!=dialog_len||off!=dialog_received)return;
 memcpy(dialog_buffer+off,decoded+10,part);dialog_received+=part;if(dialog_received!=dialog_len)return;dialog_buffer[dialog_len]=0;
 if(!example_lvgl_lock(500))return;
 render_dialog(mode,target);
 example_lvgl_unlock();
}
class PetWriteCallback : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *characteristic) override {
    const size_t length = characteristic->getLength();
    const uint8_t *v = characteristic->getData();
    if (length >= 42 && v[0] == 0xb5) {
      deskReceivePacket(v, length, true);
      return;
    }
    if (length >= 39 && v[0] == 0xb2) {
      receive_dialog(v, length);
      return;
    }
    if (length != 12 && length != 20 && length != 24 && length != 28 && length != 32) return;
    if (memcmp(v, PET_BLE_KEY, 8) != 0) return;
    const int p = v[10] == 255 ? -1 : v[10];
    const int w = v[11] == 255 ? -1 : v[11];
    const uint32_t r1 = length >= 20 ? rd32(v + 12) : 0;
    const uint32_t r2 = length >= 20 ? rd32(v + 16) : 0;
    const uint32_t balance = length >= 24 ? rd32(v + 20) : UINT32_MAX;
    const uint32_t cards = length >= 28 ? rd32(v + 24) : UINT32_MAX;
    const uint32_t local_time = length == 32 ? rd32(v + 28) : 0;
    if (update_values(v[8], v[9], p, w, r1, r2, balance, cards, local_time, true) && ble_ack) {
      const uint8_t ack=1;ble_ack->setValue(&ack,1);ble_ack->notify();
    }
  }
};
static void ble_start(){
 if(!BLEDevice::init(PET_BLE_NAME)){Serial.println("PET_BLE_INIT_FAILED");return;}
 BLEDevice::setMTU(185);BLEServer *server=BLEDevice::createServer();ble_server=server;server->advertiseOnDisconnect(true);
 BLEService *service=server->createService(PET_SERVICE_UUID);
 BLECharacteristic *write=service->createCharacteristic(PET_WRITE_UUID,BLECharacteristic::PROPERTY_WRITE);
 write->setCallbacks(new PetWriteCallback());
 ble_ack=service->createCharacteristic(PET_ACK_UUID,BLECharacteristic::PROPERTY_NOTIFY);
 ble_ack->addDescriptor(new BLE2902());
 ble_voice=service->createCharacteristic("1a68756b-f84e-4fc3-bf5b-96bd4c94d004",BLECharacteristic::PROPERTY_NOTIFY);
 ble_voice->addDescriptor(new BLE2902());service->start();
 BLEAdvertising *adv=BLEDevice::getAdvertising();adv->addServiceUUID(PET_SERVICE_UUID);adv->setScanResponse(true);BLEDevice::startAdvertising();
 Serial.println("PET_BLE_READY");
}
extern "C" bool pet_voice_send(const uint8_t *data,size_t len){
 if(!ble_server||!ble_voice||ble_server->getConnectedCount()==0)return false;
 if(len){ble_voice->setValue((uint8_t*)data,len);ble_voice->notify();}return true;
}
extern "C" int pet_voice_page(void){return page;}
extern "C" bool pet_voice_can_record(void){return !screen_dialog_open || dialog_mode==5;}
extern "C" void pet_voice_status(int status){
 if(example_lvgl_lock(500)){
 voice_status=status;
 if((status==1 || status==4) && !deskAiVisible())show_ai(true);
 if(screen_dialog_open && dialog_mode==5 && status>0){
   lv_obj_clean(dialog_text);
   const char *message=status==1?"录音中，再按一次结束。":status==2?"录音传输中，请稍候。":status==3?"正在识别，请稍候。":"语音不可用，请检查蓝牙连接。";
   lv_obj_t *prompt=label(dialog_text,0,0,message,0xf1f3e9,&pet_text_font);
   lv_obj_set_width(prompt,lv_pct(100));
 }
 refresh();example_lvgl_unlock();}
}
void setup(){normal_cpu_mhz=getCpuFrequencyMhz();screen_preferences.begin("pet-screen",false);screen_timeout=constrain(screen_preferences.getUInt("minutes",10),1U,60U);screen_last_activity=millis();pinMode(EXAMPLE_PIN_NUM_SYS_OUT,INPUT_PULLUP);Serial.begin(115200);analogReadResolution(12);analogSetPinAttenuation(4,ADC_11db);i2c_master_Init();lvgl_port_init();lcd_bl_pwm_bsp_init(LCD_PWM_MODE_255);if(example_lvgl_lock(-1)){ui_init();dialog_init();example_lvgl_unlock();}ble_start();pet_voice_start();}
// Status packets may append reset times, balance, reset cards, and local time.
String serial_line;
bool serial_line_overflow=false;
static void update_battery(){
  static uint32_t last = 0;
  static bool sampled = false, was_standby = false;
  const uint32_t now = millis();
  const bool standby = screen_standby.load();
  if (sampled && was_standby == standby && now - last < (standby ? 60000U : 5000U)) return;
  sampled = true;
  was_standby = standby;
  last = now;
  uint32_t sum=0;for(int i=0;i<8;i++)sum+=analogReadMilliVolts(4);
  int mv=(sum/8)*3;int pct=mv<2500?-1:constrain((mv-3300)*100/900,0,100);
  battery_mv=mv;battery_pct=pct;
  if(example_lvgl_lock(200)){
    char b[8];if(pct<0)snprintf(b,sizeof(b),"--");else snprintf(b,sizeof(b),"%d%%",pct);
    if (strcmp(lv_label_get_text(standby_battery), b) != 0) lv_label_set_text(standby_battery,b);
    lv_label_set_text(battery_label,b);
    if(pct<=0)lv_obj_add_flag(battery_fill,LV_OBJ_FLAG_HIDDEN);else{lv_obj_set_width(battery_fill,max(1,pct*15/100));lv_obj_set_style_bg_color(battery_fill,lv_color_hex(pct<20?red:mint),0);lv_obj_clear_flag(battery_fill,LV_OBJ_FLAG_HIDDEN);}
    example_lvgl_unlock();
  }
}
void loop() {
  if (digitalRead(EXAMPLE_PIN_NUM_SYS_OUT) == LOW) pet_screen_button();
  update_battery();

  while (Serial.available()) {
    const char c = Serial.read();
    if (c == '\n') {
      if (serial_line_overflow) {
        serial_line = "";
        serial_line_overflow = false;
        continue;
      }
      if (serial_line.startsWith("D,")) {
        deskReceiveSerial(serial_line.c_str() + 2);
        serial_line = "";
        continue;
      }
      if (serial_line == "DISPLAY?") {
        if (example_lvgl_lock(200)) {
          Serial.printf("PET_DISPLAY,%s,%u,%u\n", screen_standby ? "STANDBY" : "ACTIVE",
                        (unsigned)getCpuFrequencyMhz(), screen_timeout);
          example_lvgl_unlock();
        }
      }
      if (serial_line == "BAT?") Serial.printf("PET_BAT,%d,%d\n", battery_mv, battery_pct);
      int a, b, p, w;
      unsigned long r1 = 0, r2 = 0, balance = UINT32_MAX, cards = UINT32_MAX, local_time = 0;
      const int fields = sscanf(serial_line.c_str(), "P,%d,%d,%d,%d,%lu,%lu,%lu,%lu,%lu",
          &a, &b, &p, &w, &r1, &r2, &balance, &cards, &local_time);
      if ((fields == 4 || (fields >= 6 && fields <= 9)) &&
          update_values(a, b, p, w, r1, r2, balance, cards, local_time, false)) {
        Serial.println("PET_ACK");
      }
      serial_line = "";
    } else if (c != '\r' && !serial_line_overflow) {
      if (serial_line.length() < 300) serial_line += c;
      else serial_line_overflow = true;
    }
  }
  delay(screen_standby ? 40 : 20);
}
