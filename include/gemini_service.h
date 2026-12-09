#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

class GeminiService {
public:
    String ask(const String &apiKey,
               const String &model,
               const String &userPrompt,
               const String &liveContext,
               bool &ok) {
        ok = false;

        if (WiFi.status() != WL_CONNECTED) {
            return "Estou sem conexao Wi-Fi no momento.";
        }
        if (apiKey.length() < 10) {
            return "Salve sua chave da API Gemini nas configuracoes abaixo para conversarmos.";
        }

        WiFiClientSecure client;
        client.setInsecure();

        HTTPClient http;
        http.useHTTP10(true);
        http.setTimeout(18000);

        String url = "https://generativelanguage.googleapis.com/v1beta/models/" +
                     model + ":generateContent?key=" + apiKey;

        if (!http.begin(client, url)) {
            return "Nao consegui iniciar conexao segura com o Gemini.";
        }
        http.addHeader("Content-Type", "application/json");

        String sysPrompt =
            "Voce e Sophia, uma assistente pessoal sabia, prudente, clara e elegante "
            "embarcada em um dispositivo portatil circular. Responda sempre em portugues do Brasil, "
            "de forma natural e objetiva em no maximo 3 frases curtas, sem usar formatacao markdown. "
            "Quando o usuario perguntar sobre hora, clima local ou voos no radar, use os dados ao vivo a seguir: " +
            liveContext;

        JsonDocument req;
        req["system_instruction"]["parts"][0]["text"] = sysPrompt;
        req["contents"][0]["parts"][0]["text"]        = userPrompt;
        req["generationConfig"]["maxOutputTokens"]    = 320;

        String body;
        serializeJson(req, body);

        int code = http.POST(body);
        String respText = http.getString();
        http.end();

        JsonDocument res;
        DeserializationError err = deserializeJson(res, respText);

        if (code != HTTP_CODE_OK) {
            String apiErr = (!err && res["error"]["message"].is<const char*>())
                ? String(res["error"]["message"].as<const char*>())
                : ("Erro HTTP " + String(code));
            Serial.printf("[GEMINI] Falha (%d): %s\n", code, apiErr.c_str());
            return "Erro na API Gemini (" + String(code) + "): " + apiErr;
        }

        if (err) {
            return "Recebi uma resposta invalida da API Gemini.";
        }

        const char* answer = res["candidates"][0]["content"]["parts"][0]["text"] | "";
        if (strlen(answer) == 0) {
            return "O Gemini retornou uma resposta vazia. Tente reformular a pergunta.";
        }

        ok = true;
        String out = String(answer);
        out.trim();
        Serial.printf("[GEMINI] OK (%u chars)\n", (unsigned)out.length());
        return out;
    }
};