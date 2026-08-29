#include "config.h"
#include "pet_ui.h"
#include "audio_codec.h"
#include "wifi_portal.h"
#include "qwen_client.h"
#include "debug_port.h"

#include <Adafruit_NeoPixel.h>
#include <Adafruit_ST7789.h>
#include <SPI.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

SPIClass lcdSpi(FSPI);
Adafruit_ST7789 lcd(&lcdSpi, PIN_LCD_CS, PIN_LCD_DC, PIN_LCD_RST);
GFXcanvas16 canvas(240, 240);
PetUi ui(lcd, canvas);
AudioCodec codec;
#if PIN_RGB_LED >= 0
Adafruit_NeoPixel rgbLed(RGB_LED_COUNT, PIN_RGB_LED, NEO_GRB + NEO_KHZ800);
#endif

int16_t* recording = nullptr;
size_t recordedSamples = 0;
size_t maxSamples = AUDIO_SAMPLE_RATE * RECORD_MAX_SECONDS;
bool recordingNow = false;
bool recordingPending = false;
float maxRecordRms = 0;
uint32_t lastAudioDebugAt = 0;
uint32_t recordingStartedAt = 0;
uint32_t lastVoiceAt = 0;
size_t speechStartSample = 0;
size_t lastVoiceSample = 0;
size_t voiceCandidateSamples = 0;
bool speechDetected = false;
uint8_t smoothedAnxiety = 0;
WifiPortal wifiPortal;
QwenClient qwen;
bool ledTaskRunning=false;

void pumpUi() { ui.tick(millis()); }
void playbackStarted(){ui.setMode(PetMode::SPEAKING);ui.setCaption("咪咪回答");pumpUi();}

void writeWavHeader(uint8_t* h, uint32_t samples) {
  uint32_t dataBytes=samples*2, fileBytes=dataBytes+36, rate=AUDIO_SAMPLE_RATE, byteRate=rate*2;
  memcpy(h,"RIFF",4); memcpy(h+4,&fileBytes,4); memcpy(h+8,"WAVEfmt ",8);
  uint32_t fmt=16; uint16_t pcm=1,ch=1,bits=16,align=2;
  memcpy(h+16,&fmt,4); memcpy(h+20,&pcm,2); memcpy(h+22,&ch,2); memcpy(h+24,&rate,4);
  memcpy(h+28,&byteRate,4); memcpy(h+32,&align,2); memcpy(h+34,&bits,2);
  memcpy(h+36,"data",4); memcpy(h+40,&dataBytes,4);
}

bool pressed() { return digitalRead(PIN_TALK_BUTTON)==(BUTTON_ACTIVE_LOW?LOW:HIGH); }

void startRecording() {
  Serial.printf("[button] talk pressed, wifi=%d ip=%s heap=%u psram=%u\n",
    (int)WiFi.status(),WiFi.localIP().toString().c_str(),ESP.getFreeHeap(),ESP.getFreePsram());
  if (!recording) {Serial.println("[record] rejected: PSRAM buffer is null");ui.setCaption("音频未就绪");return;}
  if (WiFi.status()!=WL_CONNECTED) {
    Serial.println("[record] rejected: network is offline; waiting for provisioning");
    ui.setCaption("请先配网");return;
  }
  recordedSamples=0;maxRecordRms=0;lastAudioDebugAt=0;
  recordingStartedAt=millis();lastVoiceAt=0;speechStartSample=0;lastVoiceSample=0;
  voiceCandidateSamples=0;speechDetected=false;
  if(!codec.startRecord()){ui.setCaption("麦克风未就绪");return;}
  recordingNow=true;recordingPending=true;ui.setMode(PetMode::LISTENING);
  ui.setCaption("请说话");
  Serial.printf("[record] tap-to-talk started: rate=%d max=%u samples (%d s)\n",AUDIO_SAMPLE_RATE,(unsigned)maxSamples,RECORD_MAX_SECONDS);
}

void captureAudio() {
  if (!recordingNow) return;
  float rms=0;
  size_t before=recordedSamples;
  size_t n=codec.readMono(recording+before,maxSamples-before,rms);
  recordedSamples+=n;maxRecordRms=max(maxRecordRms,rms);ui.setAudioLevel(rms);
  // Tap once to start.  Do not confuse LISTENING with THINKING: only switch
  // to THINKING after speech has ended and the recording has been closed.
  // Three consecutive loud frames reject the mechanical click of the key.
  const uint32_t ageMs=(uint32_t)(((uint64_t)recordedSamples*1000)/AUDIO_SAMPLE_RATE);
  if(ageMs>80){
    if(!speechDetected){
      if(rms>=0.070f&&n){
        voiceCandidateSamples+=n;
        if(voiceCandidateSamples>=AUDIO_SAMPLE_RATE*9/100){
          speechDetected=true;
          size_t back=(size_t)(AUDIO_SAMPLE_RATE*0.35f)+voiceCandidateSamples;
          speechStartSample=recordedSamples>back?recordedSamples-back:0;
          lastVoiceAt=millis();lastVoiceSample=recordedSamples;
          ui.setCaption("我在听");
          Serial.printf("[vad] speech started at %.2fs\n",speechStartSample/(float)AUDIO_SAMPLE_RATE);
        }
      }else voiceCandidateSamples=voiceCandidateSamples>n?voiceCandidateSamples-n:0;
    }else if(rms>=0.055f){
      lastVoiceAt=millis();lastVoiceSample=recordedSamples;
    }
  }
  if(millis()-lastAudioDebugAt>=500){lastAudioDebugAt=millis();
    int16_t lo=32767,hi=-32768;int64_t sum=0;
    for(size_t i=0;i<n;i++){int16_t s=recording[before+i];lo=min(lo,s);hi=max(hi,s);sum+=s;}
    Serial.printf("[record] samples=%u time=%.2fs chunk=%u rms=%.4f maxRms=%.4f rawMin=%d rawMax=%d dc=%.1f\n",
      (unsigned)recordedSamples,recordedSamples/(float)AUDIO_SAMPLE_RATE,(unsigned)n,rms,maxRecordRms,(int)lo,(int)hi,n?sum/(float)n:0);
  }
  if(speechDetected&&lastVoiceSample&&recordedSamples-lastVoiceSample>=AUDIO_SAMPLE_RATE*115/100){
    recordingNow=false;Serial.println("[vad] 1.15 s silence -> end of speech");
  }else if(!speechDetected&&recordedSamples>=AUDIO_SAMPLE_RATE*5){
    recordingNow=false;Serial.println("[vad] no speech detected in 5 s");
  }else if(recordedSamples>=maxSamples){recordingNow=false;Serial.println("[record] maximum duration reached");}
}

void trimToSpeech() {
  if(!speechDetected||lastVoiceSample<=speechStartSample)return;
  const size_t tail=AUDIO_SAMPLE_RATE*45/100; // retain 450 ms natural tail
  size_t end=min(recordedSamples,lastVoiceSample+tail);
  size_t count=end-speechStartSample;
  if(speechStartSample)memmove(recording,recording+speechStartSample,count*sizeof(int16_t));
  Serial.printf("[vad] trimmed %.2fs -> %.2fs (speech padding included)\n",
    recordedSamples/(float)AUDIO_SAMPLE_RATE,count/(float)AUDIO_SAMPLE_RATE);
  recordedSamples=count;
}

bool uploadAndReply() {
  if(!speechDetected){Serial.println("[direct] cancelled: no reliable speech");ui.setCaption("请再试一次");return false;}
  trimToSpeech();
  Serial.printf("[direct] preparing: samples=%u duration=%.2fs peakRms=%.4f wifi=%d rssi=%d\n",
    (unsigned)recordedSamples,recordedSamples/(float)AUDIO_SAMPLE_RATE,maxRecordRms,(int)WiFi.status(),WiFi.RSSI());
  if(recordedSamples<AUDIO_SAMPLE_RATE/3){Serial.println("[direct] cancelled: recording shorter than 0.33 s");return false;}
  if(maxRecordRms<0.003f)Serial.println("[direct] WARNING: microphone signal is nearly silent");
  if(WiFi.status()!=WL_CONNECTED){Serial.println("[direct] cancelled: Wi-Fi disconnected");return false;}
  size_t bytes=44+recordedSamples*2;
  uint8_t* wav=(uint8_t*)heap_caps_malloc(bytes,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  if(!wav){Serial.printf("[direct] WAV allocation failed: %u bytes\n",(unsigned)bytes);return false;}
  writeWavHeader(wav,recordedSamples);memcpy(wav+44,recording,recordedSamples*2);
  // Keep the front-end emotionally continuous while ASR/chat/TTS run in the
  // background. The pet remains attentive instead of exposing technical
  // stages such as "recognizing" and "model thinking".
  ui.setMode(PetMode::LISTENING);ui.setCaption("我在聆听");ui.setAudioLevel(0.10f);pumpUi();

  String transcript,emotion;
  bool ok=qwen.transcribe(wav,bytes,transcript,emotion);free(wav);
  if(!ok){Serial.println("[direct] Qwen ASR failed or returned no speech");return false;}

  QwenAssessment result;
  if(!qwen.assess(transcript,emotion,result)){Serial.println("[direct] Qwen anxiety/chat request failed");return false;}
  smoothedAnxiety=(uint8_t)(result.anxietyScore*.65f+smoothedAnxiety*.35f+.5f);
  ui.setAnxiety(smoothedAnxiety);ui.setSceneCue(result.petAction);ui.setSupervisorLevel(result.supervisorLevel);
  ui.setMode(PetMode::LISTENING);ui.setCaption("我在聆听");pumpUi();

  if(qwen.synthesize(result.reply,smoothedAnxiety,result.audioUrl)&&result.audioUrl.length()){
    if(!codec.playWavFromUrl(result.audioUrl,pumpUi,playbackStarted))Serial.println("[direct] TTS audio download/playback failed");
  }else Serial.println("[direct] TTS synthesis failed; text reply remains on screen");
  ui.setMode(smoothedAnxiety>=55?PetMode::SOOTHING:PetMode::IDLE);
  return true;
}

void updateLed() {
#if PIN_RGB_LED >= 0
  static uint32_t last=0;uint32_t now=millis();if(now-last<10)return;last=now;
  float t=now*.001f;
  PetMode mode=ui.mode();bool anxious=ui.anxiety()>=55;
  bool cloudListening=mode==PetMode::LISTENING&&!recordingNow;

  // Each state owns a clearly different two-colour palette. A continuous
  // sinusoidal crossfade gives motion without rainbow noise or hard steps.
  float mix=.5f+.5f*sinf(t*2.15f);float breath=.46f+.54f*(.5f+.5f*sinf(t*1.55f));
  float r1=.05f,g1=.82f,b1=.38f,r2=.04f,g2=.52f,b2=.82f; // idle mint -> teal
  if(mode==PetMode::BOOT){
    r1=.66f;g1=.30f;b1=1.00f;r2=.20f;g2=.66f;b2=1.00f;breath=.55f+.45f*(.5f+.5f*sinf(t*1.8f));
  }else if(mode==PetMode::PROVISIONING){
    r1=1.00f;g1=.34f;b1=.03f;r2=1.00f;g2=.78f;b2=.04f;mix=.5f+.5f*sinf(t*2.7f);
  }else if(mode==PetMode::OFFLINE){
    r1=1.00f;g1=.03f;b1=.02f;r2=1.00f;g2=.24f;b2=.02f;breath=.40f+.60f*(.5f+.5f*sinf(t*2.8f));
  }else if(mode==PetMode::ERROR_MODE){
    r1=1.00f;g1=.00f;b1=.00f;r2=1.00f;g2=.34f;b2=.28f;breath=.25f+.75f*(.5f+.5f*sinf(t*4.8f));
  }else if(recordingNow){
    // Recording is unmistakably cyan -> deep blue.
    r1=.00f;g1=1.00f;b1=.92f;r2=.04f;g2=.28f;b2=1.00f;mix=.5f+.5f*sinf(t*3.4f);breath=.58f+.42f*(.5f+.5f*sinf(t*2.7f));
  }else if(cloudListening){
    // Cloud processing / attentive listening is violet -> magenta.
    r1=.34f;g1=.08f;b1=1.00f;r2=1.00f;g2=.05f;b2=.62f;mix=.5f+.5f*sinf(t*3.0f);breath=.52f+.48f*(.5f+.5f*sinf(t*2.2f));
  }else if(mode==PetMode::SPEAKING){
    // Speaking uses a bright royal-blue -> soft white-blue shimmer.
    r1=.03f;g1=.30f;b1=1.00f;r2=.58f;g2=.88f;b2=1.00f;mix=.5f+.5f*sinf(t*4.0f);breath=.68f+.32f*(.5f+.5f*sinf(t*3.4f));
  }else if(anxious||mode==PetMode::SOOTHING){
    // Anxiety soothing is warm amber -> coral and breathes slowly.
    r1=1.00f;g1=.16f;b1=.10f;r2=1.00f;g2=.66f;b2=.04f;mix=.5f+.5f*sinf(t*1.35f);breath=.38f+.62f*(.5f+.5f*sinf(t*1.18f));
  }
  float r=r1+(r2-r1)*mix,g=g1+(g2-g1)*mix,b=b1+(b2-b1)*mix;

  auto gammaChannel=[&](float value)->uint8_t{
    value=constrain(value*breath,0.0f,1.0f);
    return(uint8_t)(powf(value,1.35f)*RGB_LED_BRIGHTNESS+.5f);
  };
  uint8_t tr=gammaChannel(r),tg=gammaChannel(g),tb=gammaChannel(b);
  // Low-pass colour transitions remove visible steps between interaction
  // states and make the LED feel like one continuous breathing surface.
  static float sr=0,sg=0,sb=0;
  sr+=(tr-sr)*.30f;sg+=(tg-sg)*.30f;sb+=(tb-sb)*.30f;
  rgbLed.setPixelColor(0,(uint8_t)sr,(uint8_t)sg,(uint8_t)sb);rgbLed.show();
#endif
}

void ledAnimatorTask(void*){
#if PIN_RGB_LED >= 0
  TickType_t wake=xTaskGetTickCount();
  for(;;){updateLed();vTaskDelayUntil(&wake,pdMS_TO_TICKS(10));}
#else
  vTaskDelete(nullptr);
#endif
}

void serialDemo() {
  if (!Serial.available()) return;
  String s=Serial.readStringUntil('\n'); s.trim();
  if (s=="demo calm") {ui.setAnxiety(18);ui.setMode(PetMode::IDLE);}
  if (s=="demo anxious") {ui.setAnxiety(82);ui.setMode(PetMode::SOOTHING);}
  if (s=="demo listen") ui.setMode(PetMode::LISTENING);
  if (s=="demo think") ui.setMode(PetMode::THINKING);
  if (s=="demo speak") ui.setMode(PetMode::SPEAKING);
  if (s=="memory show") qwen.dumpMemory();
  if (s=="memory clear") qwen.clearMemory();
}

void setup() {
  Serial.begin(115200);
  delay(250);Serial.println("\n[MORI] boot diagnostics starting");pinMode(PIN_TALK_BUTTON,INPUT_PULLUP);
  Serial.printf("[board] talkButton=GPIO%d activeLow=%d RGB=GPIO%d\n",PIN_TALK_BUTTON,BUTTON_ACTIVE_LOW,PIN_RGB_LED);
  lcdSpi.begin(PIN_LCD_SCLK,-1,PIN_LCD_MOSI,PIN_LCD_CS);
  lcd.init(240,240); lcd.setSPISpeed(LCD_SPI_HZ); lcd.setRotation(LCD_ROTATION); lcd.invertDisplay(LCD_INVERT);
  ui.begin(); ui.setMode(PetMode::BOOT);
  qwen.beginMemory();
#if PIN_RGB_LED >= 0
  // RGB values below are already capped by RGB_LED_BRIGHTNESS; do not apply a
  // second global dimmer or the status light becomes almost invisible.
  rgbLed.begin();rgbLed.setBrightness(255);
  // Power-on locator colour: makes it obvious which physical LED is used.
  rgbLed.setPixelColor(0,20,10,32);rgbLed.show();
  ledTaskRunning=xTaskCreatePinnedToCore(ledAnimatorTask,"mori_led",3072,nullptr,2,nullptr,0)==pdPASS;
#endif
  recording=(int16_t*)heap_caps_malloc(maxSamples*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  bool audioReady=codec.begin();
  Serial.printf("[memory] recordingBuffer=%p bytes=%u freeHeap=%u freePsram=%u\n",recording,(unsigned)(maxSamples*2),ESP.getFreeHeap(),ESP.getFreePsram());
  if (!recording || !audioReady) { ui.setMode(PetMode::ERROR_MODE); Serial.printf("[fatal] PSRAM/audio init failed: buffer=%d codec=%d\n",recording!=nullptr,audioReady); }
  else codec.playBootChime();
  wifiPortal.begin();ui.setProvisioningName(wifiPortal.apName());
}

void loop() {
  wifiPortal.loop();bool online=wifiPortal.connected();ui.setWifi(online);
  static bool lastOnline=false;
  if(online&&!lastOnline){Serial.printf("[wifi] connected: SSID=%s IP=%s RSSI=%d; Qwen direct mode enabled\n",WiFi.SSID().c_str(),WiFi.localIP().toString().c_str(),WiFi.RSSI());}
  if(!online&&lastOnline)Serial.println("[wifi] connection lost");
  lastOnline=online;
  static bool provisioningAnnounced=false;
  if(wifiPortal.provisioning()&&!provisioningAnnounced){
    provisioningAnnounced=true;ui.setMode(PetMode::PROVISIONING);
    Serial.printf("[wifi] offline -> provisioning mode; AP=%s IP=%s\n",wifiPortal.apName().c_str(),WiFi.softAPIP().toString().c_str());
    codec.playProvisioningPrompt(pumpUi);
  }
  static bool wasPressed=false; static uint32_t lastButtonEdge=0; bool nowPressed=pressed();
  if(nowPressed&&!wasPressed&&millis()-lastButtonEdge>180){
    lastButtonEdge=millis();
    if(!recordingNow)startRecording();
    else {recordingNow=false;Serial.println("[button] second tap -> manual end of speech");}
  }
  if (recordingNow) captureAudio();
  if (recordingPending&&!recordingNow) {
    Serial.printf("[record] closed; captured %.2fs\n",recordedSamples/(float)AUDIO_SAMPLE_RATE);
    codec.stopRecord();recordingNow=false;recordingPending=false;
    if (!uploadAndReply()){ui.setMode(PetMode::ERROR_MODE);Serial.println("[result] request failed; UI -> retry");}
  }
  wasPressed=nowPressed;
  if (wifiPortal.provisioning()&&!recordingNow&&ui.mode()!=PetMode::ERROR_MODE) ui.setMode(PetMode::PROVISIONING);
  else if (!online&&!recordingNow&&ui.mode()!=PetMode::ERROR_MODE) ui.setMode(PetMode::OFFLINE);
  else if (online&&ui.mode()==PetMode::OFFLINE) ui.setMode(PetMode::IDLE);
  serialDemo();if(!ledTaskRunning)updateLed();pumpUi();delay(1);
}
