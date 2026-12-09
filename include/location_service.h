#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include "app_config.h"

enum LocationSource : uint8_t {
    LOC_NONE = 0,
    LOC_IP,
    LOC_MANUAL,
    LOC_GPS
};

struct LocationData {
    float lat             = 0.0f;
    float lon             = 0.0f;
    String label          = "Sem local";
    LocationSource source = LOC_NONE;
    bool valid            = false;
};

class LocationService {
private:
    LocationData ipLoc;
    LocationData gpsLoc; // Reservado para o futuro módulo ATGM336H via SC16IS750
    bool ipAttempted = false;

public:
    bool hasIpAttempted() const { return ipAttempted; }
    void resetIpAttempt() { ipAttempted = false; }

    // Gancho pronto para integração futura do módulo GNSS
    void updateFromGPS(float lat, float lon, bool fixValid) {
        gpsLoc.lat    = lat;
        gpsLoc.lon    = lon;
        gpsLoc.label  = "GPS Fix";
        gpsLoc.source = LOC_GPS;
        gpsLoc.valid  = fixValid;
    }

    bool fetchByIP() {
        ipAttempted = true;
        if (WiFi.status() != WL_CONNECTED) {
            return false;
        }

        WiFiClient client;
        HTTPClient http;
        http.setTimeout(4000);

        if (!http.begin(client, "http://ip-api.com/json/?fields=status,city,regionName,lat,lon")) {
            return false;
        }

        int code = http.GET();
        if (code != HTTP_CODE_OK) {
            Serial.printf("[LOC] Falha HTTP IP-API: %d\n", code);
            http.end();
            return false;
        }

        String payload = http.getString();
        http.end();

        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, payload);
        if (err) {
            Serial.printf("[LOC] Erro JSON: %s\n", err.c_str());
            return false;
        }

        const char* status = doc["status"] | "fail";
        if (strcmp(status, "success") != 0) {
            return false;
        }

        ipLoc.lat    = doc["lat"] | 0.0f;
        ipLoc.lon    = doc["lon"] | 0.0f;
        String city  = doc["city"] | "IP";
        ipLoc.label  = city;
        ipLoc.source = LOC_IP;
        ipLoc.valid  = true;

        Serial.printf("[LOC] IP OK: %s (%.4f, %.4f)\n", ipLoc.label.c_str(), ipLoc.lat, ipLoc.lon);
        return true;
    }

    // Prioridade: GPS (futuro) -> Manual -> IP
    LocationData getCurrent(const AppConfig &cfg) const {
        if (gpsLoc.valid) {
            return gpsLoc;
        }
        if (cfg.useManualLoc && (cfg.manualLat != 0.0f || cfg.manualLon != 0.0f)) {
            LocationData m;
            m.lat    = cfg.manualLat;
            m.lon    = cfg.manualLon;
            m.label  = cfg.cityLabel.length() > 0 ? cfg.cityLabel : "Manual";
            m.source = LOC_MANUAL;
            m.valid  = true;
            return m;
        }
        if (ipLoc.valid) {
            return ipLoc;
        }
        return LocationData{};
    }

    static const char* sourceName(LocationSource src) {
        switch (src) {
            case LOC_GPS:    return "GPS";
            case LOC_MANUAL: return "MANUAL";
            case LOC_IP:     return "IP";
            default:         return "---";
        }
    }
};