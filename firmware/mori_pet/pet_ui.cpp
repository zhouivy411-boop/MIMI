#include "pet_ui.h"
#include "cat_sprites.h"
#include "cn_font.h"
#include "config.h"
#include <math.h>

namespace {
constexpr int W=240,H=240;
// Every sprite sheet has a different amount of transparent padding.  These
// offsets put the *feet/body baseline* at y=202 instead of aligning the 200px
// source cells themselves.  Without this, changing action makes the cat jump
// vertically and the rest pose can enter the caption area.
constexpr int WALK_Y=49;   // source bottom ~= 153
constexpr int PLAY_Y=37;   // source bottom ~= 165
constexpr int REST_Y=9;    // source bottom ~= 193
constexpr int PAT_Y=26;    // new 64-frame sheet bottom ~= 176
constexpr uint32_t GREETING_MS=7000;
float clamp01(float v){return v<0?0:(v>1?1:v);}
}
// Deliberately non-uniform timing gives the cat anticipation, weight and rest.
// Movement frames remain reasonably close together; the long durations are on
// calm poses, so the pet feels lazy without turning the whole UI into low FPS.
static const uint16_t PLAY_TIMING[16] PROGMEM={1800,900,675,525,375,330,300,270,750,480,420,390,600,825,1050,1800};
// Use only the crouch-to-rest portion of the rest sheet for an actual lie-down.
// The first five source poses are upright sitting poses; replaying those at
// startup makes the cat appear to fly into the centre of the display.
static const uint16_t LIE_TIMING[6] PROGMEM={1260,980,910,910,980,1400};
static const uint16_t SLEEP_TIMING[6] PROGMEM={1200,750,600,675,900,1800};
static const uint16_t THINK_TIMING[5] PROGMEM={1300,750,600,900,1500};
static uint8_t timedExpandedIndex(uint32_t age,const uint16_t* timing,uint8_t count){
  // Each original pose is followed by a separately drawn anatomical midpoint.
  // Splitting the old hold time keeps the same lazy action duration while
  // doubling visible motion cadence without opacity blending.
  for(uint8_t i=0;i<count;i++){
    uint16_t hold=pgm_read_word(timing+i);
    if(age<hold)return(uint8_t)(i*2+(age>=hold/2));
    age-=hold;
  }
  return(uint8_t)(count*2-1);
}
static uint8_t greetingIndex(uint32_t age){
  // Motion sections now run at roughly 20-22 real drawings/second. The whole
  // greeting is seven seconds, with short natural holds rather than slow frame
  // stepping, so it remains gentle without looking like a slide show.
  if(age<500)return 0;
  if(age<1600)return 1+(uint8_t)(((age-500)*23)/1100);    // 1..23, lift
  if(age<2350)return 24+(uint8_t)(((age-1600)*16)/750);   // 24..39, turn paw
  if(age<3300)return 40;                                   // soft press hold
  if(age<4250)return 41+(uint8_t)(((age-3300)*20)/950);   // 41..60, lower
  if(age<4450)return 61+(uint8_t)(((age-4250)*3)/200);    // 61..63, settle
  return 63;                                              // calm end hold
}
static inline uint16_t blend565Alpha(uint16_t bg,uint16_t fg,uint8_t alpha){
  uint16_t a=(uint16_t)alpha+1,ia=256-a;
  uint16_t r=((((bg>>11)&31)*ia+((fg>>11)&31)*a)>>8);
  uint16_t g=((((bg>>5)&63)*ia+((fg>>5)&63)*a)>>8);
  uint16_t b=(((bg&31)*ia+(fg&31)*a)>>8);
  return(uint16_t)((r<<11)|(g<<5)|b);
}
uint16_t PetUi::rgb(uint8_t r,uint8_t g,uint8_t b){return((r&0xF8)<<8)|((g&0xFC)<<3)|(b>>3);}
uint16_t PetUi::blend(uint16_t a,uint16_t b,float t){t=clamp01(t);int ar=(a>>11)&31,ag=(a>>5)&63,ab=a&31,br=(b>>11)&31,bg=(b>>5)&63,bb=b&31;return((int)(ar+(br-ar)*t)<<11)|((int)(ag+(bg-ag)*t)<<5)|(int)(ab+(bb-ab)*t);}
float PetUi::ease(float t){t=clamp01(t);return t*t*(3-2*t);}

void PetUi::begin(){canvas_.setTextWrap(false);bootStartedAt_=modeChangedAt_=actionChangedAt_=millis();nextAmbientAt_=millis()+3500;nextBlinkAt_=millis()+1800+random(2600);lcd_.fillScreen(rgb(255,240,186));}
void PetUi::setSceneCue(const String& cue){sceneCue_=cue;sceneCue_.toLowerCase();cueStartedAt_=millis();}
void PetUi::setMode(PetMode m){
  if(mode_==m)return;mode_=m;modeChangedAt_=millis();
  switch(m){
    case PetMode::BOOT:caption_="咪咪启动中";break;case PetMode::PROVISIONING:caption_="等待配网";break;case PetMode::OFFLINE:caption_="正在连接网络";break;
    case PetMode::IDLE:caption_="按一下说话";break;case PetMode::LISTENING:caption_="请说话";break;
    case PetMode::THINKING:caption_="咪咪想一想";break;case PetMode::SPEAKING:caption_="咪咪回答";break;
    case PetMode::SOOTHING:caption_="慢慢呼吸";break;case PetMode::ERROR_MODE:caption_="请再试一次";break;
  }
}
void PetUi::setAction(CatAction a,uint32_t now){
  if(action_==a)return;
  if(action_==CatAction::LIE_DOWN&&a!=CatAction::LIE_DOWN){blinkActive_=false;nextBlinkAt_=now+2200+random(4200);}
  if(hasRenderedSprite_){
    transitionFrame_=renderedFrame_;transitionX_=renderedX_;transitionY_=renderedY_;
    transitionStartedAt_=now;transitionActive_=true;
  }
  action_=a;actionChangedAt_=now;
}
void PetUi::chooseAction(uint32_t now){
  // Conversation states keep the same grounded resting artwork.  Listening,
  // thinking and speaking are distinguished by overlays/captions, not by
  // teleporting between unrelated sprite sheets.
  if(mode_==PetMode::LISTENING||mode_==PetMode::THINKING)return setAction(CatAction::LIE_DOWN,now);
  // Exactly one slow greeting after every power-on, independent of whether
  // saved Wi-Fi connects immediately or the captive portal is shown.
  if(now-bootStartedAt_<GREETING_MS)return setAction(CatAction::PAT_GLASS,now);
  if(mode_==PetMode::PROVISIONING){
    return setAction(CatAction::LIE_DOWN,now);
  }

  // Qwen selects a contextual cue for each reply. It plays once, then the cat
  // naturally settles instead of looping forever. Playing is preceded by a
  // short approach so the view never cuts directly from a distant walking cat
  // to the close yarn pose.
  if(sceneCue_.length()){
    uint32_t age=now-cueStartedAt_;
    if(age<30000){
      if(sceneCue_=="play")return setAction(age<10000?CatAction::WALK:(age<24000?CatAction::PLAY:CatAction::LIE_DOWN),now);
      if(sceneCue_=="walk")return setAction(age<24000?CatAction::WALK:CatAction::LIE_DOWN,now);
      if(sceneCue_=="sleep")return setAction(age<6500?CatAction::LIE_DOWN:CatAction::SLEEP,now);
      if(sceneCue_=="lie")return setAction(CatAction::LIE_DOWN,now);
      if(sceneCue_=="pat")return setAction(age<GREETING_MS?CatAction::PAT_GLASS:CatAction::LIE_DOWN,now);
      return setAction(age<12000?CatAction::TALK:CatAction::LIE_DOWN,now);
    }
    sceneCue_="";nextAmbientAt_=now+6000;
  }
  if(mode_==PetMode::SPEAKING)return setAction(CatAction::LIE_DOWN,now);
  if(mode_==PetMode::SOOTHING||displayedScore_>=55){uint32_t age=now-modeChangedAt_;if(age<GREETING_MS)return setAction(CatAction::PAT_GLASS,now);return setAction(age<24000?CatAction::LIE_DOWN:CatAction::SLEEP,now);}

  // Idle is deliberately stable. Walking/playing are now conversation events,
  // not a far-near-far autoplay carousel. Only a subtle rest/sleep change may
  // happen after a long quiet period.
  if(now<ambientEndsAt_)return;
  if(now<nextAmbientAt_){setAction(CatAction::LIE_DOWN,now);return;}
  if(random(100)<24){setAction(CatAction::SLEEP,now);ambientEndsAt_=now+14000;}
  else {setAction(CatAction::LIE_DOWN,now);ambientEndsAt_=now+18000;}
  nextAmbientAt_=ambientEndsAt_+18000+random(18000);
}

void PetUi::drawBackdrop(float breath){
  // 固定暖奶油底色与参考图一致。猫本体完全来自美术帧，不再用几何图形重画。
  float anxious=displayedScore_/100.0f;
  uint16_t base=blend(rgb(255,241,190),rgb(255,225,190),anxious*.22f);
  canvas_.fillScreen(base);
  // extremely restrained paper glow; it does not touch or deform the sprite
  uint16_t halo=blend(base,rgb(255,204,181),(.06f+.08f*breath)*anxious);
  for(int r=74;r>52;r-=4)canvas_.drawCircle(120,126,r,halo);
  canvas_.drawFastHLine(0,203,W,rgb(113,72,39));
  canvas_.drawFastHLine(0,204,W,blend(rgb(113,72,39),base,.52f));
  drawUiText("咪咪",12,7,rgb(91,63,43));
  // Compact always-visible anxiety score. The colour changes gradually with
  // the smoothed score, while the explicit number makes the AI assessment
  // easy to demonstrate during judging.
  {
    uint16_t scoreColor=displayedScore_>=55?rgb(211,92,82):(displayedScore_>=25?rgb(220,151,70):rgb(67,157,125));
    uint16_t chipBg=blend(base,scoreColor,.13f);
    canvas_.fillRoundRect(60,3,88,23,11,chipBg);
    canvas_.drawRoundRect(60,3,88,23,11,scoreColor);
    drawUiText("焦虑",67,6,rgb(91,63,43));
    canvas_.setTextSize(1);canvas_.setTextColor(scoreColor);canvas_.setCursor(112,10);
    canvas_.print((int)displayedScore_);
  }
  drawUiText("守护",158,7,supervisorLevel_>1?rgb(211,92,82):rgb(67,157,125));
  {
    uint16_t c=supervisorLevel_>1?rgb(211,92,82):(supervisorLevel_?rgb(67,157,125):rgb(184,148,100));
    // Small shield: the pet remains the friendly foreground character, while
    // the visible shield represents the human-supervision safety layer.
    canvas_.fillTriangle(198,8,210,8,204,22,c);canvas_.fillRect(198,8,12,6,c);
    canvas_.drawFastVLine(204,10,7,rgb(255,241,190));
  }
  canvas_.fillCircle(225,15,4,wifi_?rgb(70,174,126):rgb(214,91,92));
  if(mode_==PetMode::PROVISIONING){
    // Compact card leaves the correctly grounded greeting animation below it.
    canvas_.fillRoundRect(24,28,192,30,10,rgb(255,229,174));canvas_.drawRoundRect(24,28,192,30,10,rgb(190,133,77));
    drawUiTextCentered("连接手机热点",30,rgb(91,63,43));
    canvas_.setTextSize(1);canvas_.setTextColor(rgb(177,80,55));int w=provisioningName_.length()*6;canvas_.setCursor((240-w)/2,49);canvas_.print(provisioningName_);
  }
}

void PetUi::drawSprite(uint8_t frame,int cellX,int cellY){
  drawSpriteAlpha(frame,cellX,cellY,255);
}

void PetUi::drawSpriteAlpha(uint8_t frame,int cellX,int cellY,uint8_t opacity){
  // Four 32-frame hand-drawn actions plus a dedicated 16-frame blink. Runtime
  // never invents an in-between pose or deforms the source artwork.
  const CatSprite& s=CAT_FRAMES[frame<144?frame:143];
  uint32_t pixel=0;
  uint16_t* dst=canvas_.getBuffer();
  for(uint32_t p=0;p<s.pairCount;p++){
    uint16_t packed=pgm_read_word(s.rle+p),count=packed>>8;
    uint8_t paletteIndex=packed&0xFF;uint16_t color=pgm_read_word(CAT_PALETTE+paletteIndex);
    while(count){
      uint16_t row=pixel/s.width,col=pixel%s.width;
      uint16_t room=s.width-col;uint16_t part=count<room?count:room;
      if(paletteIndex!=0){
        int x=cellX+s.sourceX+col,y=cellY+s.sourceY+row;
        if(opacity==255)canvas_.drawFastHLine(x,y,part,color);
        else if(y>=0&&y<H){
          int from=x<0?-x:0,to=x+part>W?W-x:part;
          for(int i=from;i<to;i++)dst[y*W+x+i]=blend565Alpha(dst[y*W+x+i],color,opacity);
        }
      }
      pixel+=part;count-=part;
    }
  }
}

void PetUi::drawStatusEffects(uint32_t now,float breath){
  if(mode_==PetMode::LISTENING){
    uint16_t c=rgb(76,178,166);int amp=4+(int)(audioLevel_*12);
    for(int i=0;i<7;i++){float q=.5f+.5f*sinf(phase_*3+i*.8f);int h=3+(int)(q*amp);canvas_.fillRoundRect(84+i*12,35-h/2,4,h,2,c);}
  }
  if(mode_==PetMode::THINKING){
    uint16_t c=rgb(194,107,82);for(int i=0;i<3;i++)canvas_.fillCircle(103+i*17,36,2+(int)(2*(.5f+.5f*sinf(phase_*2-i))),c);
  }
  if(mode_==PetMode::SPEAKING){
    uint16_t c=rgb(194,107,82);for(int i=0;i<4;i++){int h=3+(int)(7*(.5f+.5f*sinf(phase_*3+i)));canvas_.fillRoundRect(99+i*13,34-h/2,4,h,2,c);}
  }
  if(action_==CatAction::PAT_GLASS&&mode_!=PetMode::PROVISIONING){
    // Ripple is a UI overlay only; cat artwork itself is never stretched.
    // One soft press during the single seven-second greeting. Do not loop.
    uint32_t local=now-actionChangedAt_;
    if(local>=2350&&local<3300){float r=(local-2350)/950.0f;int cx=77,cy=112;
      uint16_t c=blend(rgb(222,120,102),rgb(255,235,195),r);canvas_.drawCircle(cx,cy,24+(int)(r*20),c);canvas_.drawCircle(cx,cy,31+(int)(r*24),c);}
  }
  if(action_==CatAction::SLEEP){
    int rise=(int)fmodf(phase_*7,23.0f);canvas_.setTextColor(rgb(153,111,84));canvas_.setTextSize(1);canvas_.setCursor(174,82-rise/3);canvas_.print("z");canvas_.setTextSize(2);canvas_.setCursor(188,69-rise/2);canvas_.print("z");
  }
  (void)breath;
}

void PetUi::drawCaption(){
  canvas_.fillRoundRect(24,211,192,25,12,rgb(255,231,176));canvas_.drawRoundRect(24,211,192,25,12,rgb(221,178,120));
  drawUiTextCentered(caption_,216,rgb(93,62,43));
}

static uint16_t nextCodepoint(const String& s,int& i){
  uint8_t c=(uint8_t)s[i++];if(c<0x80)return c;
  if((c&0xE0)==0xC0&&i<s.length()){uint8_t b=s[i++];return((c&0x1F)<<6)|(b&0x3F);}
  if((c&0xF0)==0xE0&&i+1<s.length()){uint8_t b=s[i++],d=s[i++];return((c&0x0F)<<12)|((b&0x3F)<<6)|(d&0x3F);}
  return '?';
}
int PetUi::uiTextWidth(const String& text){int i=0,w=0;while(i<text.length()){uint16_t cp=nextCodepoint(text,i);w+=cp<128?6:17;}return w;}
void PetUi::drawUiText(const String& text,int x,int y,uint16_t color){
  int i=0;while(i<text.length()){
    uint16_t cp=nextCodepoint(text,i);
    if(cp<128){canvas_.setTextSize(1);canvas_.setTextColor(color);canvas_.setCursor(x,y+4);canvas_.write((uint8_t)cp);x+=6;continue;}
    const CnGlyph* found=nullptr;for(uint16_t g=0;g<CN_GLYPH_COUNT;g++)if(pgm_read_word(&CN_GLYPHS[g].codepoint)==cp){found=&CN_GLYPHS[g];break;}
    if(found){for(int row=0;row<16;row++){uint16_t bits=pgm_read_word(&found->rows[row]);for(int col=0;col<16;col++)if(bits&(0x8000>>col))canvas_.drawPixel(x+col,y+row,color);}}
    x+=17;
  }
}
void PetUi::drawUiTextCentered(const String& text,int y,uint16_t color){drawUiText(text,(W-uiTextWidth(text))/2,y,color);}

void PetUi::tick(uint32_t now){
  if(now-lastFrame_<UI_FRAME_MS)return;float dt=lastFrame_?(now-lastFrame_)/1000.0f:(UI_FRAME_MS/1000.0f);lastFrame_=now;phase_+=dt*1.5f;
  scoreF_+=(targetScore_-scoreF_)*fminf(1.0f,dt*2.2f);displayedScore_=(uint8_t)(scoreF_+.5f);chooseAction(now);
  float breath=.5f+.5f*sinf(phase_*(displayedScore_>=55?.58f:.36f));drawBackdrop(breath);
  uint32_t age=now-actionChangedAt_;
  uint8_t frame=84;int x=10,y=REST_Y;
  switch(action_){
    case CatAction::WALK:{
      // 32 real poses form a leisurely 3.2-second gait cycle. Screen-space
      // travel is still interpolated at the independent UI refresh cadence.
      uint32_t walkStep=age/100;frame=walkStep%32;
      if(sceneCue_=="play"){
        // Walk in from the left and stop at the yarn pose location.
        float t=ease(clamp01((now-cueStartedAt_)/10000.0f));
        x=-180+(int)(t*190);y=WALK_Y;
      }else{
        float t=ease(clamp01(age/24000.0f));
        x=-180+(int)(t*418);y=WALK_Y;
      }
      break;
    }
    // These actions are one-shot sequences. Every visible pose is a real
    // generated keyframe; the final drawing is held without looping.
    case CatAction::PLAY:{
      // The final AI-generated midpoint contains a large low transparent crop
      // and drops into the caption.  Finish on the matching clean keyframe.
      uint8_t pi=timedExpandedIndex(age,PLAY_TIMING,16);if(pi==31)pi=30;
      frame=32+pi;x=10;y=PLAY_Y;break;
    }
    case CatAction::LIE_DOWN:{
      // During boot/network setup, do not replay the tall sitting-to-rest
      // morph.  Changing OFFLINE -> IDLE must also keep the same frame; the old
      // mode-dependent choice caused one last unwanted downward movement just
      // after connecting.  Only an explicit conversation cue may play the
      // crouch-to-rest sequence.
      bool startup=(mode_==PetMode::BOOT||mode_==PetMode::PROVISIONING||mode_==PetMode::OFFLINE);
      bool requestedLie=!startup&&(sceneCue_=="lie"||sceneCue_=="sleep");
      frame=requestedLie?(74+timedExpandedIndex(now-cueStartedAt_,LIE_TIMING,6)):84;
      x=10;y=REST_Y;
      if(age>4700){
        if(!blinkActive_&&now>=nextBlinkAt_){blinkActive_=true;blinkStartedAt_=now;doubleBlink_=random(100)<18;}
        if(blinkActive_){
          uint32_t bAge=now-blinkStartedAt_,duration=doubleBlink_?960:480;
          if(bAge>=duration){blinkActive_=false;nextBlinkAt_=now+2600+random(5200);}
          else{
            uint32_t local=doubleBlink_?(bAge%480):bAge;
            // The separate blink sheet was drawn about 10% larger than the
            // resting cat.  Swapping to it made the whole body move once even
            // though its baseline was correct.  Frames 84..94 belong to the
            // same rest artwork and contain a smooth awake -> closed sequence.
            // Play them forward and backward in 20 small steps so only the
            // eyelids/head expression changes and the body never jumps.
            uint8_t step=(uint8_t)((local*20)/480);if(step>19)step=19;
            frame=step<=10?(84+step):(94-(step-10));
            y=REST_Y;
          }
        }
      }
      break;
    }
    case CatAction::SLEEP:{
      // The generated last midpoint (frame 95) has a different composition and
      // would lift the whole cat by about 29 px. Hold the preceding matching
      // keyframe instead, so falling asleep never looks like floating upward.
      uint8_t si=timedExpandedIndex(age,SLEEP_TIMING,6);if(si==11)si=10;
      frame=84+si;x=10;y=REST_Y;break;
    }
    case CatAction::PAT_GLASS:{
      // 64 actual drawings, scheduled with short calm holds but fast pose
      // cadence during motion. No second translucent sprite is rendered.
      frame=96+greetingIndex(age);
      x=10;y=PAT_Y;break;
    }
    case CatAction::LISTEN:frame=96;x=10;y=PAT_Y;break;
    case CatAction::THINK:frame=32+timedExpandedIndex(age,THINK_TIMING,5);x=10;y=PLAY_Y;break;
    case CatAction::TALK:frame=96;x=10;y=PAT_Y;break;
  }
  // Transition through the background instead of drawing two poses together.
  // This removes the double-exposure/ghost image while avoiding a hard cut.
  const uint32_t transitionMs=320;
  uint32_t transitionAge=now-transitionStartedAt_;
  if(transitionActive_&&transitionAge<transitionMs){
    float t=transitionAge/(float)transitionMs;
    if(t<.5f)drawSpriteAlpha(transitionFrame_,transitionX_,transitionY_,(uint8_t)(255*(1.0f-ease(t*2.0f))));
    else drawSpriteAlpha(frame,x,y,(uint8_t)(255*ease((t-.5f)*2.0f)));
  }else{
    transitionActive_=false;drawSprite(frame,x,y);
  }
  renderedFrame_=frame;renderedX_=x;renderedY_=y;hasRenderedSprite_=true;
  drawStatusEffects(now,breath);drawCaption();lcd_.drawRGBBitmap(0,0,canvas_.getBuffer(),W,H);
}
