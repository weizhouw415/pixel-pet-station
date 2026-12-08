#include "audio_capture.h"
#include "src/codec_board/codec_board.h"
#include "src/codec_board/codec_init.h"
#include "src/esp_codec_dev/include/esp_codec_dev.h"
static esp_codec_dev_handle_t record_device;
bool pet_audio_init(void) {
  set_codec_board_type("S3_LCD_3_49");
  codec_init_cfg_t config = {.in_mode=CODEC_I2S_MODE_TDM,.out_mode=CODEC_I2S_MODE_TDM,.in_use_tdm=false,.reuse_dev=false};
  if (init_codec(&config) != 0) return false;
  record_device=get_record_handle();
  if (!record_device) return false;
  if (esp_codec_dev_set_in_gain(record_device,35.0)!=0) return false;
  return pet_audio_resume();
}

bool pet_audio_pause(void) {
  return record_device && esp_codec_dev_close(record_device) == 0;
}

bool pet_audio_resume(void) {
  if (!record_device) return false;
  esp_codec_dev_sample_info_t fs = {.sample_rate=16000,.channel=2,.bits_per_sample=16};
  return esp_codec_dev_open(record_device,&fs)==0;
}
int pet_audio_read(void *buffer,size_t length){return record_device?esp_codec_dev_read(record_device,buffer,(int)length):-1;}
