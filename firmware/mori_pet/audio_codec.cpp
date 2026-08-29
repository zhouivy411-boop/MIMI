#include "audio_codec.h"
#include "config.h"
#include "debug_port.h"
#include "provisioning_prompt.h"
#include <HTTPClient.h>
#include <NetworkClient.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <Wire.h>
#include <driver/i2s.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <string.h>

namespace {
struct I2sPlaybackJob {
  const uint8_t* data;
  size_t bytes;
  volatile bool done;
  esp_err_t result;
  size_t written;
};

void i2sPlaybackTask(void* parameter) {
  I2sPlaybackJob* job=(I2sPlaybackJob*)parameter;
  job->result=i2s_write(I2S_NUM_0,job->data,job->bytes,&job->written,portMAX_DELAY);
  job->done=true;
  vTaskDelete(nullptr);
}
}

bool AudioCodec::writeReg(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(ES8311_ADDR);
  Wire.write(reg); Wire.write(value);
  return Wire.endTransmission() == 0;
}

bool AudioCodec::readReg(uint8_t reg, uint8_t& value) {
  Wire.beginTransmission(ES8311_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)ES8311_ADDR, (uint8_t)1) != 1) return false;
  value = Wire.read();
  return true;
}

bool AudioCodec::initEs8311() {
  // 16 kHz / 16-bit normal I2S / codec slave / MCLK=4.096 MHz. This sequence
  // follows Espressif's ES8311 codec driver. In particular, REG09/0A must be
  // 0x0C for 16-bit I2S; the former 0xFF value kept the DAC path powered down.
  const uint8_t regs[][2] = {
    {0x44,0x08},{0x44,0x08},{0x01,0x30},{0x02,0x00},{0x03,0x10},
    {0x16,0x24},{0x04,0x20},{0x05,0x00},{0x06,0x03},{0x07,0x00},
    {0x08,0xFF},{0x0B,0x00},{0x0C,0x00},{0x10,0x1F},{0x11,0x7F},
    {0x00,0x80},{0x01,0x3F},{0x09,0x0C},{0x0A,0x0C},{0x13,0x10},
    {0x1B,0x0A},{0x1C,0x6A},{0x44,0x58},{0x17,0xBF},{0x0E,0x02},
    {0x12,0x00},{0x14,0x1A},{0x0D,0x01},{0x15,0x40},{0x37,0x08},
    {0x45,0x00},{0x31,0x00},
    // 30 dB analog microphone gain. Espressif's driver maps REG16 values
    // 0..7 to 0..42 dB; the former open-sequence value 0x24 was not a usable
    // final gain setting. 36 dB clipped at +/-32768 in the hardware log.
    {0x16,0x05}
  };
  for (auto& rv : regs) if (!writeReg(rv[0], rv[1])) return false;
  setVolume(78);
  return true;
}

bool AudioCodec::configureI2s() {
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_RX);
  cfg.sample_rate = AUDIO_SAMPLE_RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  // 16 x 256 stereo frames give roughly 256 ms of playback headroom at
  // 16 kHz. This prevents a full 240x240 LCD refresh from starving I2S.
  cfg.dma_buf_count = 16;
  cfg.dma_buf_len = 256;
  cfg.use_apll = true;
  cfg.tx_desc_auto_clear = true;
  cfg.fixed_mclk = AUDIO_SAMPLE_RATE * 256;
  i2s_pin_config_t pins = {};
  pins.mck_io_num = PIN_I2S_MCLK;
  pins.bck_io_num = PIN_I2S_BCLK;
  pins.ws_io_num = PIN_I2S_LRCK;
  pins.data_out_num = PIN_I2S_DOUT;
  pins.data_in_num = PIN_I2S_DIN;
  if (i2s_driver_install(I2S_NUM_0, &cfg, 0, nullptr) != ESP_OK) return false;
  if (i2s_set_pin(I2S_NUM_0, &pins) != ESP_OK) return false;
  i2s_zero_dma_buffer(I2S_NUM_0);
  installed_ = true;
  return true;
}

bool AudioCodec::begin() {
  Wire.begin(PIN_CODEC_SDA, PIN_CODEC_SCL, 400000);
  Wire.beginTransmission(ES8311_ADDR);
  if (Wire.endTransmission() != 0) {
    Serial.println("[audio] ES8311 not found at I2C 0x18");
    return false;
  }
  if (!configureI2s()) return false;
  delay(10);
  if (!initEs8311()) return false;
#if PIN_PA_ENABLE >= 0
  pinMode(PIN_PA_ENABLE, OUTPUT);
  digitalWrite(PIN_PA_ENABLE, PA_ENABLE_LEVEL);
  delay(20);
#endif
  uint8_t reg32=0;
  if (readReg(0x32,reg32)) Serial.printf("[audio] ES8311 ready, DAC volume reg=0x%02X\n",reg32);
  return true;
}

void AudioCodec::setVolume(uint8_t percent) {
  if (percent > 100) percent = 100;
  // ES8311 DAC REG32 increases from -95.5 dB (0x00) to +32 dB (0xFF).
  // The previous inverse mapping put 68% near mute and caused silent startup.
  uint8_t reg = (uint8_t)((uint16_t)percent * 255 / 100);
  writeReg(0x32, reg);
}

void AudioCodec::playBootChime() {
  if (!installed_) return;
  i2s_start(I2S_NUM_0);
  const uint16_t notes[] = {659, 784, 1047};
  int16_t stereo[256 * 2];
  for (uint8_t n=0;n<3;n++) {
    const int samples=AUDIO_SAMPLE_RATE*115/1000;
    int done=0;
    while(done<samples) {
      int count=min(256,samples-done);
      for(int i=0;i<count;i++) {
        float envelope=1.0f-(float)(done+i)/samples;
        int16_t s=(int16_t)(sinf(2.0f*PI*notes[n]*(done+i)/AUDIO_SAMPLE_RATE)*7200*envelope);
        stereo[i*2]=stereo[i*2+1]=s;
      }
      size_t written=0;i2s_write(I2S_NUM_0,stereo,count*4,&written,portMAX_DELAY);done+=count;
    }
    memset(stereo,0,sizeof(stereo));size_t written=0;
    i2s_write(I2S_NUM_0,stereo,sizeof(stereo),&written,portMAX_DELAY);
  }
  i2s_zero_dma_buffer(I2S_NUM_0);
}

void AudioCodec::playProvisioningPrompt(void (*pumpUi)()) {
  if (!installed_) {Serial.println("[audio] provisioning prompt skipped: codec unavailable");return;}
  Serial.printf("[audio] playing offline provisioning prompt: %u samples\n",(unsigned)PROVISIONING_PROMPT_SAMPLES);
  i2s_start(I2S_NUM_0);int16_t stereo[256*2];size_t offset=0;
  while(offset<PROVISIONING_PROMPT_SAMPLES){
    size_t count=min((size_t)256,PROVISIONING_PROMPT_SAMPLES-offset);
    for(size_t i=0;i<count;i++){
      int16_t s=(int16_t)pgm_read_word(PROVISIONING_PROMPT_PCM+offset+i);
      stereo[i*2]=stereo[i*2+1]=s;
    }
    size_t written=0;esp_err_t err=i2s_write(I2S_NUM_0,stereo,count*4,&written,portMAX_DELAY);
    if(err!=ESP_OK){Serial.printf("[audio] prompt I2S write failed: %d\n",(int)err);break;}
    offset+=count;if(pumpUi)pumpUi();
  }
  i2s_zero_dma_buffer(I2S_NUM_0);Serial.println("[audio] provisioning prompt finished");
}

bool AudioCodec::startRecord() {
  if (!installed_) {Serial.println("[audio] record start failed: codec unavailable");return false;}
  i2s_zero_dma_buffer(I2S_NUM_0);
  esp_err_t err=i2s_start(I2S_NUM_0);
  Serial.printf("[audio] record I2S start: %s (%d)\n",err==ESP_OK?"OK":"FAILED",(int)err);
  return err == ESP_OK;
}

size_t AudioCodec::readMono(int16_t* out, size_t maxSamples, float& rms) {
  // A full LCD refresh can take longer than the former 256-frame (16 ms)
  // read. Read up to 64 ms at once so the I2S RX ring is drained faster than
  // real time and speech is not lost while the UI is rendered.
  static int16_t stereo[2048];
  size_t frames = min(maxSamples, (size_t)1024), bytesRead = 0;
  if (i2s_read(I2S_NUM_0, stereo, frames*4, &bytesRead, pdMS_TO_TICKS(30)) != ESP_OK) return 0;
  size_t got = bytesRead / 4;
  double leftEnergy=0,rightEnergy=0;
  for(size_t i=0;i<got;i++){
    leftEnergy+=(double)stereo[i*2]*stereo[i*2];
    rightEnergy+=(double)stereo[i*2+1]*stereo[i*2+1];
  }
  // Select one I2S slot for the whole recording. Selecting the louder sample
  // independently on every frame spliced two waveforms together and reduced
  // speech-recognition accuracy.
  if(adcChannel_<0&&(leftEnergy>1000||rightEnergy>1000)){
    adcChannel_=rightEnergy>leftEnergy?1:0;
    Serial.printf("[audio] ADC slot locked to %s (L=%.0f R=%.0f)\n",adcChannel_?"right":"left",leftEnergy,rightEnergy);
  }
  int channel=adcChannel_<0?0:adcChannel_;double sum=0;
  for(size_t i=0;i<got;i++){
    int16_t s=stereo[i*2+channel];out[i]=s;sum+=(double)s*s;
  }
  rms = got ? fminf(1.0f, sqrt(sum/got)/6500.0f) : 0;
  return got;
}

void AudioCodec::stopRecord() { i2s_zero_dma_buffer(I2S_NUM_0); }

bool AudioCodec::playWavFromUrl(const String& url, void (*pumpUi)(), void (*onPlaybackStart)()) {
  // The transport objects must outlive HTTPClient.  Declaring HTTPClient last
  // makes it destruct first; the previous reverse lifetime left HTTPClient
  // holding a dead lwIP client and could assert in pbuf_free after playback.
  WiFiClient plain;WiFiClientSecure tls;tls.setInsecure();HTTPClient http;
  NetworkClient* client=url.startsWith("https://")?(NetworkClient*)&tls:(NetworkClient*)&plain;
  http.setTimeout(18000);http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setReuse(false);http.useHTTP10(true);
  Serial.printf("[audio] opening TTS WAV: %s\n",url.startsWith("https://")?"HTTPS":"HTTP");
  if (!http.begin(*client,url)) {Serial.println("[audio] HTTP begin failed");return false;}
  int code = http.GET();
  Serial.printf("[audio] TTS GET status=%d length=%d\n",code,http.getSize());
  if (code != HTTP_CODE_OK) { http.end(); return false; }
  NetworkClient* stream = http.getStreamPtr();
  uint8_t riff[12];
  if(stream->readBytes(riff,12)!=12||memcmp(riff,"RIFF",4)||memcmp(riff+8,"WAVE",4)){
    Serial.println("[audio] response is not RIFF/WAVE");http.end();return false;
  }
  uint32_t rate=0,dataBytes=0;uint16_t channels=0,bits=0,format=0;
  while(http.connected()&&!dataBytes){
    uint8_t chunk[8];if(stream->readBytes(chunk,8)!=8)break;
    uint32_t size=(uint32_t)chunk[4]|((uint32_t)chunk[5]<<8)|((uint32_t)chunk[6]<<16)|((uint32_t)chunk[7]<<24);
    if(!memcmp(chunk,"fmt ",4)){
      uint8_t fmt[40]={0};size_t take=min((uint32_t)sizeof(fmt),size);
      if(stream->readBytes(fmt,take)!=take)break;
      format=fmt[0]|(fmt[1]<<8);channels=fmt[2]|(fmt[3]<<8);
      rate=(uint32_t)fmt[4]|((uint32_t)fmt[5]<<8)|((uint32_t)fmt[6]<<16)|((uint32_t)fmt[7]<<24);
      bits=fmt[14]|(fmt[15]<<8);
      for(uint32_t i=take;i<size;i++)if(stream->read()<0)break;
    }else if(!memcmp(chunk,"data",4))dataBytes=size;
    else for(uint32_t i=0;i<size;i++)if(stream->read()<0)break;
    if(size&1&&!dataBytes)stream->read();
  }
  Serial.printf("[audio] WAV format=%u channels=%u rate=%u bits=%u data=%u\n",format,channels,(unsigned)rate,bits,(unsigned)dataBytes);
  if(format!=1||(channels!=1&&channels!=2)||bits!=16||!rate||!dataBytes){http.end();return false;}
  // Download the complete PCM data to PSRAM before starting I2S. Playing
  // directly from stream->available() made every Wi-Fi gap an audible pause.
  // This board has 8 MB PSRAM and Qwen replies are normally only 50-300 KB.
  uint8_t* pcm=(uint8_t*)heap_caps_malloc(dataBytes,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  if(!pcm){Serial.printf("[audio] PCM allocation failed: %u bytes\n",(unsigned)dataBytes);http.end();return false;}
  uint32_t downloaded=0;
  uint32_t idleSince = millis();
  while(http.connected()&&downloaded<dataBytes){
    int available = stream->available();
    if(!available){
      if(millis()-idleSince>5000)break;
      delay(1);if(pumpUi)pumpUi();continue;
    }
    size_t want=min((uint32_t)available,dataBytes-downloaded);
    size_t n=stream->readBytes(pcm+downloaded,want);
    if(n){downloaded+=n;idleSince=millis();}
  }
  bool complete=downloaded==dataBytes;
  Serial.printf("[audio] PCM buffered in PSRAM: %u/%u bytes\n",(unsigned)downloaded,(unsigned)dataBytes);
  http.end();
  if(!complete){free(pcm);return false;}

  // ES8311 stays at 16 kHz. Resample the entire reply first, then let a
  // dedicated producer task continuously feed I2S. The UI may redraw on the
  // other core without ever interrupting the audio producer.
  int16_t* source=(int16_t*)pcm;
  size_t sourceFrames=dataBytes/(channels*2);
  size_t outputCapacity=(size_t)(((uint64_t)sourceFrames*AUDIO_SAMPLE_RATE)/rate)+2;
  int16_t* output=(int16_t*)heap_caps_malloc(outputCapacity*2*sizeof(int16_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  if(!output){Serial.printf("[audio] resample buffer allocation failed: %u bytes\n",(unsigned)(outputCapacity*4));free(pcm);return false;}
  size_t outputFrames=0;
  Serial.printf("[audio] buffered resample %u -> %u Hz\n",(unsigned)rate,(unsigned)AUDIO_SAMPLE_RATE);
  auto sourceSample=[&](size_t i)->int16_t{
    return channels==1?source[i]:(int16_t)(((int32_t)source[i*2]+source[i*2+1])/2);
  };
  // Linear interpolation avoids the rough, granular timbre produced by
  // simply dropping every third 24-kHz sample.
  size_t wantedFrames=(size_t)(((uint64_t)sourceFrames*AUDIO_SAMPLE_RATE)/rate);
  for(size_t o=0;o<wantedFrames&&o<outputCapacity;o++){
    uint64_t position=(uint64_t)o*rate;
    size_t i=(size_t)(position/AUDIO_SAMPLE_RATE);
    uint32_t fraction=(uint32_t)(position%AUDIO_SAMPLE_RATE);
    int16_t a=sourceSample(min(i,sourceFrames-1));
    int16_t b=sourceSample(min(i+1,sourceFrames-1));
    int16_t sample=(int16_t)((int32_t)a+(((int32_t)b-a)*(int32_t)fraction)/(int32_t)AUDIO_SAMPLE_RATE);
    output[o*2]=output[o*2+1]=sample;outputFrames++;
  }
  free(pcm);pcm=nullptr;

  i2s_start(I2S_NUM_0);i2s_zero_dma_buffer(I2S_NUM_0);
  if(onPlaybackStart)onPlaybackStart();
  I2sPlaybackJob job={(const uint8_t*)output,outputFrames*4,false,ESP_FAIL,0};
  BaseType_t taskCreated=xTaskCreatePinnedToCore(i2sPlaybackTask,"mori_audio",4096,&job,3,nullptr,0);
  if(taskCreated==pdPASS){
    while(!job.done){if(pumpUi)pumpUi();delay(2);}
  }else{
    Serial.println("[audio] producer task creation failed; using blocking fallback");
    job.result=i2s_write(I2S_NUM_0,job.data,job.bytes,&job.written,portMAX_DELAY);job.done=true;
  }
  // Arduino-ESP32 3.3.x no longer exposes i2s_wait_tx_done() through the
  // legacy driver header. The ring holds at most 16*256/16000 = 256 ms, so
  // allow 300 ms for the queued tail to reach the speaker before clearing it.
  uint32_t drainUntil=millis()+300;
  while((int32_t)(drainUntil-millis())>0){if(pumpUi)pumpUi();delay(2);}
  i2s_zero_dma_buffer(I2S_NUM_0);
  free(output);
  Serial.printf("[audio] playback %s, sourceFrames=%u outputFrames=%u written=%u/%u\n",
    job.result==ESP_OK&&job.written==job.bytes?"finished":"failed",(unsigned)sourceFrames,
    (unsigned)outputFrames,(unsigned)job.written,(unsigned)job.bytes);
  return job.result==ESP_OK&&job.written==job.bytes;
}
