#pragma once
#include <Arduino.h>
#include <Preferences.h>

struct AppConfig {
    String wifiSsid     = "";
    String wifiPass     = "";
    String geminiKey    = "";
    String geminiModel  = "gemini-3.5-flash-lite";
    String cityLabel    = "Iturama";
    float manualLat     = -19.7281f;
    float manualLon     = -50.1956f;
    bool useManualLoc   = true;
    int tzOffsetHours   = -3;
    int radarRadiusKm   = 250;
};

inline void loadAppConfig(AppConfig &cfg) {
    Preferences prefs;
    if (!prefs.begin("sophia", true)) {
        return;
    }
    cfg.wifiSsid      = prefs.getString("ssid", "");
    cfg.wifiPass      = prefs.getString("pass", "");
    cfg.geminiKey     = prefs.getString("gkey", "");
    cfg.geminiModel   = prefs.getString("gmod", "gemini-3.5-flash-lite");
    cfg.cityLabel     = prefs.getString("city", "Iturama");
    cfg.manualLat     = prefs.getFloat("lat", -19.7281f);
    cfg.manualLon     = prefs.getFloat("lon", -50.1956f);
    cfg.useManualLoc  = prefs.getBool("manloc", true);
    cfg.tzOffsetHours = prefs.getInt("tz", -3);
    cfg.radarRadiusKm = prefs.getInt("rrad", 250);
    prefs.end();

    if (cfg.manualLat == 0.0f && cfg.manualLon == 0.0f) {
        cfg.cityLabel    = "Iturama";
        cfg.manualLat    = -19.7281f;
        cfg.manualLon    = -50.1956f;
        cfg.useManualLoc = true;
    }
    if (cfg.geminiModel.length() == 0 || cfg.geminiModel == "gemini-2.5-flash") {
        cfg.geminiModel = "gemini-3.5-flash-lite";
    }
    cfg.radarRadiusKm = constrain(cfg.radarRadiusKm, 25, 450);
}

inline void saveAppConfig(const AppConfig &cfg) {
    Preferences prefs;
    if (!prefs.begin("sophia", false)) {
        return;
    }
    prefs.putString("ssid", cfg.wifiSsid);
    prefs.putString("pass", cfg.wifiPass);
    prefs.putString("gkey", cfg.geminiKey);
    prefs.putString("gmod", cfg.geminiModel);
    prefs.putString("city", cfg.cityLabel);
    prefs.putFloat("lat", cfg.manualLat);
    prefs.putFloat("lon", cfg.manualLon);
    prefs.putBool("manloc", cfg.useManualLoc);
    prefs.putInt("tz", cfg.tzOffsetHours);
    prefs.putInt("rrad", cfg.radarRadiusKm);
    prefs.end();
}