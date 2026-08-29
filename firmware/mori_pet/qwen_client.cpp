#include "qwen_client.h"
#include "config.h"
#include "debug_port.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <mbedtls/base64.h>
#include <Preferences.h>

namespace {
constexpr size_t RECENT_MEMORY_LIMIT=1800;
constexpr size_t LONG_TERM_MEMORY_LIMIT=900;
String oneLine(String value){value.replace("\r"," ");value.replace("\n"," ");return value;}
void removeLegacyScoreTags(String& value){
  int start=value.indexOf(" [焦虑线索=");
  while(start>=0){int end=value.indexOf(']',start);if(end<0)break;value.remove(start,end-start+1);start=value.indexOf(" [焦虑线索=");}
}
void trimOldestLines(String& value,size_t limit){
  while(value.length()>limit){int cut=value.indexOf('\n');if(cut<0){value=value.substring(value.length()-limit);break;}value.remove(0,cut+1);}
}
}

void QwenClient::beginMemory(){
  Preferences p;if(p.begin("mori_memory",true)){
    recentMemory_=p.getString("recent","");longTermFacts_=p.getString("facts","");p.end();removeLegacyScoreTags(recentMemory_);
  }
  Serial.printf("[memory] loaded recent=%u bytes facts=%u bytes\n",(unsigned)recentMemory_.length(),(unsigned)longTermFacts_.length());
}

void QwenClient::saveMemory(){
  Preferences p;if(p.begin("mori_memory",false)){
    p.putString("recent",recentMemory_);p.putString("facts",longTermFacts_);p.end();
  }
}

void QwenClient::clearMemory(){
  recentMemory_="";longTermFacts_="";Preferences p;if(p.begin("mori_memory",false)){p.clear();p.end();}
  Serial.println("[memory] conversation memory cleared");
}

void QwenClient::dumpMemory() const{
  Serial.printf("[memory] long-term facts:\n%s\n[memory] recent turns:\n%s\n",longTermFacts_.c_str(),recentMemory_.c_str());
}

void QwenClient::remember(const String& transcript,const QwenAssessment& result){
  recentMemory_+=String("用户：")+oneLine(transcript)+"\n";
  recentMemory_+=String("咪咪：")+oneLine(result.reply)+"\n";
  trimOldestLines(recentMemory_,RECENT_MEMORY_LIMIT);
  String note=oneLine(result.memoryNote);note.trim();
  if(note.length()&&note!="无"&&longTermFacts_.indexOf(note)<0){
    longTermFacts_+=String("• ")+note+"\n";trimOldestLines(longTermFacts_,LONG_TERM_MEMORY_LIMIT);
  }
  saveMemory();
  Serial.printf("[memory] saved recent=%u facts=%u note='%s'\n",(unsigned)recentMemory_.length(),(unsigned)longTermFacts_.length(),note.c_str());
}

bool QwenClient::postJson(const char* url,const uint8_t* body,size_t bodyBytes,String& response,uint32_t timeoutMs){
  WiFiClientSecure tls;tls.setInsecure();
  HTTPClient http;http.setTimeout(timeoutMs);
  if(!http.begin(tls,url)){Serial.printf("[qwen] begin failed: %s\n",url);return false;}
  http.addHeader("Authorization",String("Bearer ")+DASHSCOPE_API_KEY);
  http.addHeader("Content-Type","application/json");
  Serial.printf("[qwen] POST %s body=%u heap=%u psram=%u\n",url,(unsigned)bodyBytes,ESP.getFreeHeap(),ESP.getFreePsram());
  int status=http.POST((uint8_t*)body,bodyBytes);response=http.getString();http.end();
  Serial.printf("[qwen] status=%d response=%u bytes\n",status,(unsigned)response.length());
  if(status!=HTTP_CODE_OK){
    Serial.printf("[qwen] transport error=%s; body: %s\n",HTTPClient::errorToString(status).c_str(),response.substring(0,700).c_str());
    return false;
  }
  return true;
}

bool QwenClient::transcribe(const uint8_t* wav,size_t wavBytes,String& transcript,String& emotion){
  static const char prefix[]="{\"model\":\"" QWEN_ASR_MODEL "\",\"messages\":[{\"role\":\"user\",\"content\":[{\"type\":\"input_audio\",\"input_audio\":\"data:audio/wav;base64,";
  static const char suffix[]="\"}]}],\"asr_options\":{\"language\":\"zh\",\"enable_itn\":true},\"stream\":false}";
  // mbedTLS requires room for the terminating NUL in addition to the exact
  // 4*ceil(n/3) Base64 characters. Passing only the character count returns
  // MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL (-42), which was the actual ASR fault.
  size_t b64Chars=4*((wavBytes+2)/3),b64Cap=b64Chars+1;
  size_t cap=sizeof(prefix)-1+b64Chars+sizeof(suffix);
  char* body=(char*)heap_caps_malloc(cap,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  if(!body){Serial.printf("[asr] request allocation failed: %u bytes\n",(unsigned)cap);return false;}
  size_t pos=0;memcpy(body,prefix,sizeof(prefix)-1);pos+=sizeof(prefix)-1;
  size_t encoded=0;int rc=mbedtls_base64_encode((unsigned char*)body+pos,b64Cap,&encoded,wav,wavBytes);
  if(rc!=0){Serial.printf("[asr] base64 failed: %d\n",rc);free(body);return false;}
  pos+=encoded;memcpy(body+pos,suffix,sizeof(suffix)-1);pos+=sizeof(suffix)-1;
  String response;bool ok=postJson(DASHSCOPE_CHAT_URL,(uint8_t*)body,pos,response,60000);free(body);
  if(!ok)return false;
  JsonDocument doc;if(deserializeJson(doc,response)){Serial.println("[asr] invalid JSON");return false;}
  transcript=String((const char*)(doc["choices"][0]["message"]["content"]|""));transcript.trim();
  emotion="neutral";
  JsonArray annotations=doc["choices"][0]["message"]["annotations"].as<JsonArray>();
  for(JsonObject a:annotations)if(String((const char*)(a["type"]|""))=="audio_info")emotion=String((const char*)(a["emotion"]|"neutral"));
  Serial.printf("[asr] transcript='%s' emotion=%s\n",transcript.c_str(),emotion.c_str());
  return transcript.length()>0;
}

bool QwenClient::assess(const String& transcript,const String& emotion,QwenAssessment& result){
  JsonDocument req;req["model"]=QWEN_CHAT_MODEL;req["temperature"]=0.35;req["response_format"]["type"]="json_object";
  JsonArray messages=req["messages"].to<JsonArray>();
  JsonObject sys=messages.add<JsonObject>();sys["role"]="system";
  sys["content"]="你是三花猫桌宠咪咪，用户是你的主人，你是主人养在桌边的宠物。你始终从宠物猫的身份回应，可以在自然合适时称呼“主人”，但不要每句重复；这只是宠物与饲主的亲近关系，不是服从、恋爱或暧昧关系。不要把自己说成人类助手、同学或真人。原有声音、语调和表达风格保持不变。根据主人本轮文字判断可观察到的焦虑线索，不做医学诊断。历史对话只用于延续话题和记住主人偏好，anxiety_score和supervisor_action必须只依据当前这一句。即使历史有焦虑，当前仅问候、闲聊或中性内容时anxiety_score应为0至10，不得启动高级守护。回复风格保持亲切自然、清新、温暖、真诚。不刻意卖萌，不过分俏皮，不嗲、不暧昧、不娇嗔、不使用恋爱式称呼，不用波浪号。只输出JSON：anxiety_score为0到100整数；reply为简短温暖中文；ui_hint只能从“我在这里、慢慢呼吸、陪着你、做得很好、出去走走、找朋友聊聊、找家长或老师、联系可信任大人”中选择；pet_action只能是talk、play、walk、lie、sleep、pat；supervisor_action只能是observe、healthy_social、trusted_adult、urgent_support；memory_note为不超过40字的长期信息，只记录主人明确的喜好、身份、持续困扰或计划，没有则为空字符串。明显自伤或无法保证安全时使用urgent_support；未成年人中高焦虑时引导联系家长老师或可信任成年人。";
  JsonObject user=messages.add<JsonObject>();user["role"]="user";
  user["content"]=String("未成年人保护=")+(MINOR_PROTECTION?"开启":"关闭")+
    "\n长期记忆：\n"+(longTermFacts_.length()?longTermFacts_:"暂无")+
    "\n最近对话：\n"+(recentMemory_.length()?recentMemory_:"暂无")+
    "\n本轮语音情绪："+emotion+"\n用户本轮说："+transcript;
  String body;serializeJson(req,body);String response;
  if(!postJson(DASHSCOPE_CHAT_URL,(const uint8_t*)body.c_str(),body.length(),response,60000))return false;
  JsonDocument outer;if(deserializeJson(outer,response)){Serial.println("[chat] invalid outer JSON");return false;}
  String content=String((const char*)(outer["choices"][0]["message"]["content"]|""));
  content.replace("```json","");content.replace("```","");int l=content.indexOf('{'),r=content.lastIndexOf('}');if(l>=0&&r>l)content=content.substring(l,r+1);
  JsonDocument data;if(deserializeJson(data,content)){Serial.printf("[chat] invalid model JSON: %s\n",content.c_str());return false;}
  int score=data["anxiety_score"]|0;result.anxietyScore=(uint8_t)constrain(score,0,100);
  result.reply=String((const char*)(data["reply"]|"我在这里，慢慢说就好"));
  result.uiHint=String((const char*)(data["ui_hint"]|"我在这里"));
  const char* allowedHints[]={"我在这里","慢慢呼吸","陪着你","做得很好","出去走走","找朋友聊聊","找家长或老师","联系可信任大人"};
  bool hintAllowed=false;for(const char* hint:allowedHints)if(result.uiHint==hint){hintAllowed=true;break;}
  if(!hintAllowed)result.uiHint="我在这里";
  result.petAction=String((const char*)(data["pet_action"]|"talk"));
  result.memoryNote=String((const char*)(data["memory_note"]|""));
  String supervisor=String((const char*)(data["supervisor_action"]|"observe"));
  if(supervisor=="urgent_support"){result.supervisorLevel=2;result.uiHint="联系可信任大人";result.petAction="pat";}
  else if(MINOR_PROTECTION&&(supervisor=="trusted_adult"||result.anxietyScore>=55)){result.supervisorLevel=2;result.uiHint="找家长或老师";result.petAction="pat";}
  else if(supervisor=="healthy_social"||result.anxietyScore>=25){result.supervisorLevel=1;}
  remember(transcript,result);
  Serial.printf("[chat] score=%u action=%s supervisor=%u reply='%s'\n",result.anxietyScore,result.petAction.c_str(),result.supervisorLevel,result.reply.c_str());
  return true;
}

bool QwenClient::synthesize(const String& text,uint8_t anxietyScore,String& audioUrl){
  JsonDocument req;req["model"]=QWEN_TTS_MODEL;JsonObject input=req["input"].to<JsonObject>();
  input["text"]=text;input["voice"]=QWEN_TTS_VOICE;input["language_type"]="Chinese";
  input["instructions"]=anxietyScore>=55
    ?"年轻自然的女大学生声线，像熟悉的邻家同学在认真听你说话。音色干净、亲切、中性偏温柔，使用正常音高，语速稍慢但不拖沓，语气平稳真诚。不要儿童音、萝莉音、夹子音、气泡音、撒娇、性感御姐音、播音腔和夸张表演。"
    :"年轻自然的女大学生声线，像熟悉的邻家同学面对面聊天。音色干净、亲切、中性偏温柔，使用正常音高和正常语速，只带很轻的笑意，表达松弛真诚。不要儿童音、萝莉音、夹子音、气泡音、撒娇、过分俏皮、性感御姐音、播音腔和夸张表演。";
  input["optimize_instructions"]=true;String body;serializeJson(req,body);String response;
  bool posted=false;
  for(uint8_t attempt=1;attempt<=2&&!posted;attempt++){
    response="";
    Serial.printf("[tts] synthesis attempt %u/2\n",attempt);
    posted=postJson(DASHSCOPE_TTS_URL,(const uint8_t*)body.c_str(),body.length(),response,90000);
    if(!posted&&attempt<2){Serial.println("[tts] transient failure; retrying once");delay(350);}
  }
  if(!posted)return false;
  JsonDocument doc;if(deserializeJson(doc,response)){Serial.println("[tts] invalid JSON");return false;}
  audioUrl=String((const char*)(doc["output"]["audio"]["url"]|""));
  if(!audioUrl.length())audioUrl=String((const char*)(doc["output"]["url"]|""));
  Serial.printf("[tts] audioUrl=%s\n",audioUrl.c_str());return audioUrl.startsWith("http");
}
