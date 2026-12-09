#pragma once
#include <Arduino.h>
#include <Preferences.h>

struct AppConfig {
    String wifiSsid     = "";
    String wifiPass     = "";
    String geminiKey    = "";
    String cityLabel    = "";
    float manualLat     = 0.0f;
    float manualLon     = 0.0f;
    bool useManualLoc   = false;
    int tzOffsetHours   = -3; // Padrão: Brasília (UTC-3)
};

inline void loadAppConfig(AppConfig &cfg) {
    Preferences prefs;
    if (!prefs.begin("sophia", true)) {
        return;
    }
    cfg.wifiSsid      = prefs.getString("ssid", "");
    cfg.wifiPass      = prefs.getString("pass", "");
    cfg.geminiKey     = prefs.getString("gkey", "");
    cfg.cityLabel     = prefs.getString("city", "");
    cfg.manualLat     = prefs.getFloat("lat", 0.0f);
    cfg.manualLon     = prefs.getFloat("lon", 0.0f);
    cfg.useManualLoc  = prefs.getBool("manloc", false);
    cfg.tzOffsetHours = prefs.getInt("tz", -3);
    prefs.end();
}

inline void saveAppConfig(const AppConfig &cfg) {
    Preferences prefs;
    if (!prefs.begin("sophia", false)) {
        return;
    }
    prefs.putString("ssid", cfg.wifiSsid);
    prefs.putString("pass", cfg.wifiPass);
    prefs.putString("gkey", cfg.geminiKey);
    prefs.putString("city", cfg.cityLabel);
    prefs.putFloat("lat", cfg.manualLat);
    prefs.putFloat("lon", cfg.manualLon);
    prefs.putBool("manloc", cfg.useManualLoc);
    prefs.putInt("tz", cfg.tzOffsetHours);
    prefs.end();
}