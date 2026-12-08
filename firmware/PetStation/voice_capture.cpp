#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <mbedtls/gcm.h>
#include "audio_capture.h"
#include "voice_capture.h"
#include "voice_key.h"
#include "press_toggle.h"
extern "C" bool pet_voice_can_record(void);
extern "C" bool pet_screen_button(void);
extern "C" bool pet_screen_is_standby(void);

static const int index_table[16]={-1,-1,-1,-1,2,4,6,8,-1,-1,-1,-1,2,4,6,8};
static const int step_table[89]={7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767};
struct Adpcm {int predictor=0,index=0;bool half=false;uint8_t nibble=0;};
static void encode_sample(Adpcm &s,int sample,uint8_t *out,size_t &n,size_t maxn){
 int step=step_table[s.index],diff=sample-s.predictor,code=0;if(diff<0){code=8;diff=-diff;}int delta=step>>3;
 if(diff>=step){code|=4;diff-=step;delta+=step;}if(diff>=step/2){code|=2;diff-=step/2;delta+=step/2;}if(diff>=step/4){code|=1;delta+=step/4;}
 s.predictor=constrain(s.predictor+((code&8)?-delta:delta),-32768,32767);s.index=constrain(s.index+index_table[code],0,88);
 if(!s.half){s.nibble=code<<4;s.half=true;}else{if(n<maxn)out[n++]=s.nibble|code;s.half=false;}
}
static void le32(uint8_t *p,uint32_t n){p[0]=n;p[1]=n>>8;p[2]=n>>16;p[3]=n>>24;}
static bool send_packet(mbedtls_gcm_context *ctx,const uint8_t session[8],uint8_t type,uint32_t seq,uint8_t page,const uint8_t *bytes,size_t count){
 uint8_t iv[12],packet[150],aad[6];memcpy(iv,session,8);le32(iv+8,seq);aad[0]=type;le32(aad+1,seq);aad[5]=page;
 uint8_t empty=0;if(!bytes)bytes=&empty;
 memcpy(packet,aad,6);if(mbedtls_gcm_crypt_and_tag(ctx,MBEDTLS_GCM_ENCRYPT,count,iv,sizeof(iv),aad,sizeof(aad),bytes,packet+6,16,packet+6+count)!=0)return false;
 return pet_voice_send(packet,6+count+16);
}
static void task(void*){
 pinMode(0,INPUT_PULLUP);bool armed=false;unsigned long init_start=millis();
 bool paused=false;
 bool initialized=pet_audio_init();Serial.printf("VOICE_DIAG,PREPARE,%s,%u\n",initialized?"READY":"FAILED",(unsigned)(millis()-init_start));
 for(;;){
  if(initialized && !paused && pet_screen_is_standby()) paused=pet_audio_pause();
  if(digitalRead(0)!=LOW){armed=true;vTaskDelay(pdMS_TO_TICKS(20));continue;}
  if(!armed){vTaskDelay(pdMS_TO_TICKS(20));continue;}armed=false;vTaskDelay(pdMS_TO_TICKS(45));if(digitalRead(0)!=LOW)continue;
  if(pet_screen_button()){while(digitalRead(0)==LOW)vTaskDelay(pdMS_TO_TICKS(30));continue;}
  if(!pet_voice_can_record()){while(digitalRead(0)==LOW)vTaskDelay(pdMS_TO_TICKS(30));continue;}
  if(!pet_voice_send(nullptr,0)){Serial.println("VOICE_DIAG,NO_BLE");pet_voice_status(4);while(digitalRead(0)==LOW)vTaskDelay(pdMS_TO_TICKS(30));vTaskDelay(pdMS_TO_TICKS(2500));pet_voice_status(0);continue;}
  Serial.println("VOICE_DIAG,START");pet_voice_status(1);
  if(!initialized){initialized=pet_audio_init();if(!initialized){Serial.println("VOICE_DIAG,INIT_FAILED");pet_voice_status(4);while(digitalRead(0)==LOW)vTaskDelay(pdMS_TO_TICKS(30));vTaskDelay(pdMS_TO_TICKS(2500));pet_voice_status(0);continue;}}
  if(paused){
   if(!pet_audio_resume()){Serial.println("VOICE_DIAG,RESUME_FAILED");pet_voice_status(4);vTaskDelay(pdMS_TO_TICKS(2500));pet_voice_status(0);continue;}
   paused=false;
  }
  uint8_t *encoded=(uint8_t*)heap_caps_malloc(128000,MALLOC_CAP_SPIRAM);if(!encoded){Serial.println("VOICE_DIAG,ALLOC_FAILED");pet_voice_status(4);vTaskDelay(pdMS_TO_TICKS(2500));pet_voice_status(0);continue;}
  int16_t samples[512];Adpcm state;size_t used=0;unsigned long start=millis();int page=pet_voice_page();bool ok=true;uint64_t energy[2]={0,0};uint32_t frames=0;int peak[2]={0,0};
  PressToggle toggle;bool stopped_by_press=false;
  while(millis()-start<30000 && used<127900){
   if(toggle.update(digitalRead(0)==LOW,millis())){stopped_by_press=true;break;}
   int read_result=pet_audio_read(samples,sizeof(samples));if(read_result!=0){Serial.printf("VOICE_DIAG,READ_FAILED,%d\n",read_result);ok=false;break;}
   uint64_t block[2]={0,0};
   for(int i=0;i<256;i++)for(int ch=0;ch<2;ch++){
     int v=abs((int)samples[i*2+ch]);block[ch]+=v;energy[ch]+=v;if(v>peak[ch])peak[ch]=v;
   }
   frames+=256;int selected=(block[1]>block[0]*3/2)?1:0;
   for(int i=0;i<256;i+=2)encode_sample(state,samples[i*2+selected],encoded,used,128000);
  }
  while(digitalRead(0)==LOW)vTaskDelay(pdMS_TO_TICKS(20));
  if(state.half && used<128000)encoded[used++]=state.nibble;
  Serial.printf("VOICE_DIAG,RECORD,%u,%u,LEVEL,%u,%u,PEAK,%d,%d,STOP,%s\n",(unsigned)used,(unsigned)(millis()-start),(unsigned)(frames?energy[0]/frames:0),(unsigned)(frames?energy[1]/frames:0),peak[0],peak[1],stopped_by_press?"PRESS":"LIMIT");if(!ok || used<1000){Serial.println("VOICE_DIAG,TOO_SHORT_OR_READ_FAILED");free(encoded);pet_voice_status(4);vTaskDelay(pdMS_TO_TICKS(2500));pet_voice_status(0);continue;}
  pet_voice_status(2);uint8_t session[8];esp_fill_random(session,sizeof(session));mbedtls_gcm_context ctx;mbedtls_gcm_init(&ctx);
  ok=mbedtls_gcm_setkey(&ctx,MBEDTLS_CIPHER_ID_AES,VOICE_KEY,256)==0;
  uint8_t header[14];header[0]=0xa1;memcpy(header+1,session,8);header[9]=(uint8_t)page;le32(header+10,(uint32_t)used);
  if(ok)ok=pet_voice_send(header,sizeof(header));vTaskDelay(pdMS_TO_TICKS(40));
  uint32_t seq=0;for(size_t off=0;ok && off<used;off+=100,seq++){
   size_t len=min((size_t)100,used-off);ok=send_packet(&ctx,session,0xa2,seq,(uint8_t)page,encoded+off,len);vTaskDelay(pdMS_TO_TICKS(25));
  }
  if(ok)ok=send_packet(&ctx,session,0xa3,seq,(uint8_t)page,nullptr,0);
  Serial.printf("VOICE_DIAG,TRANSFER,%s,%u\n",ok?"SENT":"FAILED",(unsigned)seq);
  mbedtls_gcm_free(&ctx);free(encoded);pet_voice_status(ok?3:4);vTaskDelay(pdMS_TO_TICKS(2000));pet_voice_status(0);
 }
}
void pet_voice_start(void){xTaskCreatePinnedToCore(task,"pet_voice",6144,nullptr,2,nullptr,1);}
