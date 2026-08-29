#include "wifi_portal.h"
#include "config.h"
#include "debug_port.h"
#include <DNSServer.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>

namespace {
DNSServer dns;
WebServer web(80);
Preferences prefs;

String htmlEscape(String s){s.replace("&","&amp;");s.replace("<","&lt;");s.replace(">","&gt;");s.replace("\"","&quot;");return s;}
}

bool WifiPortal::connected()const{return WiFi.status()==WL_CONNECTED;}

void WifiPortal::begin(){
  WiFi.persistent(false);WiFi.setSleep(false);prefs.begin("mori-wifi",false);
  uint64_t chip=ESP.getEfuseMac();char suffix[7];snprintf(suffix,sizeof(suffix),"%06X",(uint32_t)chip&0xFFFFFF);
  apName_=String("MIMI-")+suffix;Serial.printf("[wifi] portal init, AP name=%s\n",apName_.c_str());connectSaved();
}

void WifiPortal::connectSaved(){
  String ssid=prefs.getString("ssid","");String pass=prefs.getString("pass","");
  if(!ssid.length()&&String(WIFI_SSID)!="YOUR_WIFI"){ssid=WIFI_SSID;pass=WIFI_PASSWORD;}
  if(!ssid.length()){Serial.println("[wifi] no saved credentials");startPortal();return;}
  Serial.printf("[wifi] connecting to saved SSID '%s'\n",ssid.c_str());
  WiFi.mode(WIFI_STA);WiFi.begin(ssid.c_str(),pass.c_str());connectStartedAt_=millis();
}

String WifiPortal::page(){
  String options;
  int count=WiFi.scanNetworks(false,true);
  for(int i=0;i<count&&i<18;i++){
    String s=htmlEscape(WiFi.SSID(i));options+="<option value=\""+s+"\">"+s+" · "+String(WiFi.RSSI(i))+" dBm</option>";
  }
  return String(F(R"HTML(<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>MIMI 配网</title><style>
*{box-sizing:border-box}body{margin:0;min-height:100vh;display:grid;place-items:center;background:#fff0ba;color:#563d2d;font:15px system-ui,"Microsoft YaHei",sans-serif}.card{width:min(420px,91vw);background:#fff9df;border:2px solid #c98d52;border-radius:28px;padding:28px;box-shadow:0 24px 70px #9b642d33}.cat{font-size:48px;text-align:center}h1{text-align:center;margin:5px 0 4px;font-size:26px}.sub{text-align:center;color:#9b6c4b;margin-bottom:25px}.step{display:flex;gap:10px;align-items:center;margin:12px 0;color:#76533c}.n{display:grid;place-items:center;width:25px;height:25px;border-radius:50%;background:#ef985e;color:white;font-weight:800}label{display:block;margin:17px 0 7px;font-weight:700}select,input{width:100%;border:1px solid #d9b98d;background:#fffdf1;border-radius:13px;padding:14px;color:#493326;font-size:16px;outline:none}input:focus,select:focus{border-color:#e77f50;box-shadow:0 0 0 3px #e77f5022}button{width:100%;margin-top:22px;border:0;border-radius:15px;padding:15px;background:#e98555;color:white;font-weight:800;font-size:16px;box-shadow:0 10px 24px #d2734340}.tip{font-size:12px;color:#a27a5d;margin-top:16px;text-align:center}</style></head><body><form class="card" method="post" action="/save"><div class="cat">🐱</div><h1>让 MIMI 连上 Wi-Fi</h1><div class="sub">连接成功后，小猫会自动回到陪伴界面</div><div class="step"><i class="n">1</i>选择家里的 2.4GHz Wi-Fi</div><div class="step"><i class="n">2</i>输入密码并保存</div><label>Wi-Fi 名称</label><select name="ssid" required><option value="">请选择…</option>)HTML"))+options+F(R"HTML(</select><label>Wi-Fi 密码</label><input name="pass" type="password" maxlength="64" placeholder="请输入密码"><button type="submit">连接并唤醒 MIMI</button><div class="tip">ESP32-S3 仅连接 2.4GHz 网络 · 配置保存在设备本地</div></form></body></html>)HTML");
}

void WifiPortal::startPortal(){
  if(provisioning_)return;provisioning_=true;WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apName_.c_str());delay(120);dns.start(53,"*",WiFi.softAPIP());
  Serial.printf("[wifi] captive portal started: SSID=%s IP=%s\n",apName_.c_str(),WiFi.softAPIP().toString().c_str());
  web.on("/",HTTP_GET,[this](){web.send(200,"text/html; charset=utf-8",page());});
  web.on("/save",HTTP_POST,[this](){
    String ssid=web.arg("ssid"),pass=web.arg("pass");ssid.trim();
    if(!ssid.length()){web.send(400,"text/plain; charset=utf-8","请选择 Wi-Fi");return;}
    prefs.putString("ssid",ssid);prefs.putString("pass",pass);
    Serial.printf("[wifi] credentials saved for SSID '%s'; restarting\n",ssid.c_str());
    web.send(200,"text/html; charset=utf-8","<meta charset=utf-8><style>body{background:#fff0ba;text-align:center;padding-top:25vh;font-family:sans-serif;color:#563d2d}</style><h1>🐾 配置完成</h1><p>MIMI 正在连接，请稍候…</p>");delay(700);ESP.restart();
  });
  auto captive=[this](){web.sendHeader("Location",String("http://")+WiFi.softAPIP().toString(),true);web.send(302,"text/plain","");};
  web.on("/generate_204",HTTP_GET,captive);web.on("/hotspot-detect.html",HTTP_GET,captive);web.on("/ncsi.txt",HTTP_GET,captive);web.onNotFound(captive);web.begin();
}

void WifiPortal::loop(){
  if(provisioning_){dns.processNextRequest();web.handleClient();return;}
  if(connected())return;
  if(connectStartedAt_&&millis()-connectStartedAt_>12000){Serial.printf("[wifi] STA connect timeout, status=%d\n",(int)WiFi.status());startPortal();}
}
