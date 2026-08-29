#pragma once
#include <Arduino.h>

class WifiPortal {
 public:
  void begin();
  void loop();
  bool connected() const;
  bool provisioning() const{return provisioning_;}
  const String& apName() const{return apName_;}
 private:
  bool provisioning_=false;
  uint32_t connectStartedAt_=0;
  String apName_;
  void connectSaved();
  void startPortal();
  String page();
};

