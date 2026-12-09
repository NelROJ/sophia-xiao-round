#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <math.h>

struct AircraftInfo {
    char callsign[10];
    float distKm;
    float bearingDeg;
    int altFt;
    int speedKt;
    float trackDeg;
};

class RadarService {
public:
    static constexpr int MAX_AIRCRAFT = 24;

private:
    AircraftInfo list[MAX_AIRCRAFT];
    int count            = 0;
    int radiusKm         = 250;
    bool hasData         = false;
    uint32_t updatedAtMs = 0;
    String statusMsg     = "Aguardando";
    String lastErr       = "Feed indisponivel";

    bool queryEndpoint(const char* name, const char* url, float myLat, float myLon, int radKm) {
        WiFiClientSecure client;
        client.setInsecure();
        client.setTimeout(10);

        HTTPClient http;
        http.setTimeout(10000);
        http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
        http.setUserAgent("Mozilla/5.0 (ESP32-S3; SophiaRound)");

        if (!http.begin(client, url)) {
            lastErr = "Err begin";
            return false;
        }
        http.addHeader("Accept", "application/json");
        http.addHeader("Accept-Encoding", "identity");

        int code = http.GET();
        if (code != HTTP_CODE_OK) {
            Serial.printf("[RADAR] %s -> HTTP %d\n", name, code);
            lastErr = String(name) + " HTTP " + String(code);
            http.end();
            return false;
        }

        String payload = http.getString();
        http.end();

        if (payload.length() < 10) {
            lastErr = String(name) + " vazio";
            return false;
        }

        // Filtra apenas os campos usados (aceita "ac" ou "aircraft")
        JsonDocument filter;
        const char* keys[2] = { "ac", "aircraft" };
        for (int k = 0; k < 2; k++) {
            JsonObject f = filter[keys[k]].add<JsonObject>();
            f["flight"]   = true;
            f["hex"]      = true;
            f["lat"]      = true;
            f["lon"]      = true;
            f["alt_baro"] = true;
            f["gs"]       = true;
            f["track"]    = true;
        }

        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, payload, DeserializationOption::Filter(filter));
        if (err) {
            Serial.printf("[RADAR] Erro JSON (%s): %s\n", name, err.c_str());
            lastErr = "JSON " + String(err.c_str());
            return false;
        }

        JsonArray acArr = doc["ac"].is<JsonArray>()
            ? doc["ac"].as<JsonArray>()
            : doc["aircraft"].as<JsonArray>();

        count = 0;
        radiusKm = radKm;

        for (JsonObject ac : acArr) {
            if (!ac["lat"].is<float>() || !ac["lon"].is<float>()) {
                continue;
            }
            float acLat = ac["lat"].as<float>();
            float acLon = ac["lon"].as<float>();

            float dLat = radians(acLat - myLat);
            float dLon = radians(acLon - myLon);
            float a = sinf(dLat * 0.5f) * sinf(dLat * 0.5f) +
                      cosf(radians(myLat)) * cosf(radians(acLat)) *
                      sinf(dLon * 0.5f) * sinf(dLon * 0.5f);
            float dist = 6371.0f * 2.0f * atan2f(sqrtf(a), sqrtf(1.0f - a));

            if (dist > (float)radKm) {
                continue;
            }

            float y = sinf(dLon) * cosf(radians(acLat));
            float x = cosf(radians(myLat)) * sinf(radians(acLat)) -
                      sinf(radians(myLat)) * cosf(radians(acLat)) * cosf(dLon);
            float brg = fmodf(degrees(atan2f(y, x)) + 360.0f, 360.0f);

            const char* rawCall = ac["flight"] | "";
            String cs = String(rawCall);
            cs.trim();
            if (cs.length() == 0) {
                cs = String(ac["hex"] | "VOO");
                cs.toUpperCase();
            }

            AircraftInfo item;
            strncpy(item.callsign, cs.c_str(), sizeof(item.callsign) - 1);
            item.callsign[sizeof(item.callsign) - 1] = '\0';
            item.distKm     = dist;
            item.bearingDeg = brg;
            item.altFt      = ac["alt_baro"].is<int>() ? ac["alt_baro"].as<int>() : 0;
            item.speedKt    = ac["gs"].is<float>() ? (int)ac["gs"].as<float>() : 0;
            item.trackDeg   = ac["track"] | 0.0f;

            if (count < MAX_AIRCRAFT) {
                list[count++] = item;
            } else {
                int farthestIdx = 0;
                for (int i = 1; i < MAX_AIRCRAFT; i++) {
                    if (list[i].distKm > list[farthestIdx].distKm) farthestIdx = i;
                }
                if (item.distKm < list[farthestIdx].distKm) {
                    list[farthestIdx] = item;
                }
            }
        }

        for (int i = 0; i < count - 1; i++) {
            for (int j = i + 1; j < count; j++) {
                if (list[j].distKm < list[i].distKm) {
                    AircraftInfo tmp = list[i];
                    list[i] = list[j];
                    list[j] = tmp;
                }
            }
        }

        hasData     = true;
        updatedAtMs = millis();
        statusMsg   = "OK";
        Serial.printf("[RADAR] %d aeronaves em %d km (%s)\n", count, radKm, name);
        return true;
    }

public:
    int getCount() const { return count; }
    int getRadiusKm() const { return radiusKm; }
    bool isValid() const { return hasData; }
    uint32_t getUpdatedAtMs() const { return updatedAtMs; }
    const String& getStatus() const { return statusMsg; }
    const AircraftInfo& getAircraft(int idx) const { return list[idx]; }

    bool fetch(float myLat, float myLon, int radKm) {
        if (WiFi.status() != WL_CONNECTED) {
            statusMsg = "Sem Wi-Fi";
            return false;
        }

        int radiusNm = constrain((int)ceilf(radKm / 1.852f), 10, 250);
        char url[180];

        snprintf(url, sizeof(url), "https://api.airplanes.live/v2/point/%.4f/%.4f/%d", myLat, myLon, radiusNm);
        if (queryEndpoint("AirLive", url, myLat, myLon, radKm)) return true;

        snprintf(url, sizeof(url), "https://api.adsb.lol/v2/point/%.4f/%.4f/%d", myLat, myLon, radiusNm);
        if (queryEndpoint("ADSB.lol", url, myLat, myLon, radKm)) return true;

        snprintf(url, sizeof(url), "https://opendata.adsb.fi/api/v2/lat/%.4f/lon/%.4f/dist/%d", myLat, myLon, radiusNm);
        if (queryEndpoint("ADSB.fi", url, myLat, myLon, radKm)) return true;

        statusMsg = lastErr;
        return false;
    }
};