#pragma once
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

enum class PetMode : uint8_t { BOOT,PROVISIONING,OFFLINE,IDLE,LISTENING,THINKING,SPEAKING,SOOTHING,ERROR_MODE };
enum class CatAction : uint8_t { WALK,PLAY,LIE_DOWN,SLEEP,PAT_GLASS,LISTEN,THINK,TALK };

class PetUi {
 public:
  PetUi(Adafruit_ST7789& lcd,GFXcanvas16& canvas):lcd_(lcd),canvas_(canvas){}
  void begin();
  void setMode(PetMode mode);
  void setWifi(bool connected){wifi_=connected;}
  void setAnxiety(uint8_t score){targetScore_=score>100?100:score;}
  void setAudioLevel(float level){audioLevel_=level;}
  void setCaption(const String& text){caption_=text;}
  void setProvisioningName(const String& name){provisioningName_=name;}
  void setSupervisorLevel(uint8_t level){supervisorLevel_=level>2?2:level;}
  void setSceneCue(const String& cue);
  void tick(uint32_t nowMs);
  PetMode mode()const{return mode_;}
  uint8_t anxiety()const{return displayedScore_;}

 private:
  Adafruit_ST7789& lcd_;GFXcanvas16& canvas_;
  PetMode mode_=PetMode::BOOT;CatAction action_=CatAction::WALK;
  bool wifi_=false;uint8_t targetScore_=0,displayedScore_=0,supervisorLevel_=0;float scoreF_=0,audioLevel_=0;
  String caption_="咪咪启动中";
  String provisioningName_,sceneCue_;
  uint32_t lastFrame_=0,bootStartedAt_=0,modeChangedAt_=0,actionChangedAt_=0,cueStartedAt_=0;
  uint32_t ambientEndsAt_=0,nextAmbientAt_=0;float phase_=0;
  uint32_t nextBlinkAt_=0,blinkStartedAt_=0;
  bool blinkActive_=false,doubleBlink_=false;
  // Last fully rendered pose is retained briefly when actions change. This
  // makes pose changes dissolve naturally instead of hard-cutting.
  bool hasRenderedSprite_=false,transitionActive_=false;
  uint8_t renderedFrame_=0,transitionFrame_=0;
  int16_t renderedX_=0,renderedY_=0,transitionX_=0,transitionY_=0;
  uint32_t transitionStartedAt_=0;
  static uint16_t rgb(uint8_t r,uint8_t g,uint8_t b);
  static uint16_t blend(uint16_t a,uint16_t b,float t);
  static float ease(float t);
  void setAction(CatAction action,uint32_t now);
  void chooseAction(uint32_t now);
  void drawBackdrop(float breath);
  void drawSprite(uint8_t frame,int cellX,int cellY);
  void drawSpriteAlpha(uint8_t frame,int cellX,int cellY,uint8_t opacity);
  void drawStatusEffects(uint32_t now,float breath);
  void drawCaption();
  int uiTextWidth(const String& text);
  void drawUiText(const String& text,int x,int y,uint16_t color);
  void drawUiTextCentered(const String& text,int y,uint16_t color);
};
