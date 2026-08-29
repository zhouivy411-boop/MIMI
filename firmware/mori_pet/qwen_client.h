#pragma once
#include <Arduino.h>

struct QwenAssessment {
  uint8_t anxietyScore=0;
  uint8_t supervisorLevel=0;
  String reply="我在这里";
  String uiHint="我在这里";
  String petAction="talk";
  String audioUrl;
  String memoryNote;
};

class QwenClient {
 public:
  void beginMemory();
  void clearMemory();
  void dumpMemory() const;
  bool transcribe(const uint8_t* wav,size_t wavBytes,String& transcript,String& emotion);
  bool assess(const String& transcript,const String& emotion,QwenAssessment& result);
  bool synthesize(const String& text,uint8_t anxietyScore,String& audioUrl);
 private:
  String recentMemory_;
  String longTermFacts_;
  void remember(const String& transcript,const QwenAssessment& result);
  void saveMemory();
  bool postJson(const char* url,const uint8_t* body,size_t bodyBytes,String& response,uint32_t timeoutMs);
};
