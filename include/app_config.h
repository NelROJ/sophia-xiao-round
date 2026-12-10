#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <math.h>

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

    // Parametros LoRa / Meshtastic
    bool loraMeshMode   = true;        // true = Meshtastic LongFast (Canal 0), false = LoRa Puro
    String loraNodeName = "Sophia-01";
    float loraFreqMhz   = 903.875f;    // BR_902 Slot 8: 903.875 | US Slot 20: 906.875 | ANZ Slot 20: 919.875
    int loraSf          = 9;           // Usado no modo LoRa Puro (Meshtastic LongFast fixa SF11)
    int loraPowerDbm    = 17;
};

inline void loadAppConfig(AppConfig &cfg) {
    Preferences prefs;
    if (!prefs.begin("sophia", true)) {
        return;
    }
    bool hasMeshKey   = prefs.isKey("lmesh");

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

    cfg.loraMeshMode  = prefs.getBool("lmesh", true);
    cfg.loraNodeName  = prefs.getString("lnode", "Sophia-01");
    cfg.loraFreqMhz   = prefs.getFloat("lfreq", 903.875f);
    cfg.loraSf        = prefs.getInt("lsf", 9);
    cfg.loraPowerDbm  = prefs.getInt("lpwr", 17);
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
    if (cfg.loraNodeName.length() == 0) {
        cfg.loraNodeName = "Sophia-01";
    }
    if (!hasMeshKey && fabsf(cfg.loraFreqMhz - 915.2f) < 0.05f) {
        cfg.loraFreqMhz = 903.875f;
    }
    cfg.radarRadiusKm = constrain(cfg.radarRadiusKm, 25, 450);
    if (cfg.loraFreqMhz < 862.0f || cfg.loraFreqMhz > 930.0f) {
        cfg.loraFreqMhz = cfg.loraMeshMode ? 903.875f : 915.2f;
    }
    cfg.loraSf       = constrain(cfg.loraSf, 7, 12);
    cfg.loraPowerDbm = constrain(cfg.loraPowerDbm, 2, 22);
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

    prefs.putBool("lmesh", cfg.loraMeshMode);
    prefs.putString("lnode", cfg.loraNodeName);
    prefs.putFloat("lfreq", cfg.loraFreqMhz);
    prefs.putInt("lsf", cfg.loraSf);
    prefs.putInt("lpwr", cfg.loraPowerDbm);
    prefs.end();
}