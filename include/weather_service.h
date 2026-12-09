#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

struct WeatherData {
    float tempC          = 0.0f;
    float feelsC         = 0.0f;
    int humidity         = 0;
    float windKmh        = 0.0f;
    int code             = -1;
    bool valid           = false;
    uint32_t updatedAtMs = 0;
    String statusMsg     = "Aguardando";
};

class WeatherService {
private:
    WeatherData data;

public:
    const WeatherData& getData() const { return data; }

    static const char* codeToText(int code) {
        if (code == 0) return "Ceu limpo";
        if (code <= 2) return "Poucas nuvens";
        if (code == 3) return "Nublado";
        if (code == 45 || code == 48) return "Neblina";
        if (code >= 51 && code <= 57) return "Garoa";
        if (code >= 61 && code <= 67) return "Chuva";
        if (code >= 80 && code <= 82) return "Pancadas";
        if (code >= 95) return "Trovoada";
        return "Variavel";
    }

    bool fetch(float lat, float lon) {
        if (WiFi.status() != WL_CONNECTED) {
            data.statusMsg = "Sem Wi-Fi";
            return false;
        }

        WiFiClientSecure client;
        client.setInsecure();

        HTTPClient http;
        http.useHTTP10(true);
        http.setTimeout(7000);

        char url[220];
        snprintf(url, sizeof(url),
            "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
            "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m"
            "&timezone=auto",
            lat, lon);

        if (!http.begin(client, url)) {
            data.statusMsg = "Erro conexao";
            return false;
        }

        int code = http.GET();
        if (code != HTTP_CODE_OK) {
            Serial.printf("[CLIMA] HTTP %d\n", code);
            data.statusMsg = "HTTP " + String(code);
            http.end();
            return false;
        }

        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, http.getStream());
        http.end();

        if (err) {
            Serial.printf("[CLIMA] Erro JSON: %s\n", err.c_str());
            data.statusMsg = "Erro JSON";
            return false;
        }

        data.tempC       = doc["current"]["temperature_2m"] | 0.0f;
        data.feelsC      = doc["current"]["apparent_temperature"] | 0.0f;
        data.humidity    = doc["current"]["relative_humidity_2m"] | 0;
        data.windKmh     = doc["current"]["wind_speed_10m"] | 0.0f;
        data.code        = doc["current"]["weather_code"] | 0;
        data.valid       = true;
        data.updatedAtMs = millis();
        data.statusMsg   = "OK";

        Serial.printf("[CLIMA] %.1fC, Sens %.1fC, Umid %d%%, Cod %d\n",
                      data.tempC, data.feelsC, data.humidity, data.code);
        return true;
    }
};