#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include "app_config.h"
#include "location_service.h"

enum NetState : uint8_t {
    NET_IDLE = 0,
    NET_CONNECTING,
    NET_CONNECTED,
    NET_PORTAL_AP
};

class WebPortal {
private:
    WebServer server{80};
    DNSServer dnsServer;
    AppConfig* cfg       = nullptr;
    LocationService* loc = nullptr;

    NetState state          = NET_IDLE;
    uint32_t connectStartMs = 0;
    bool serverStarted      = false;
    bool ntpTriggerPending  = false;
    bool rebootPending      = false;
    uint32_t rebootAtMs     = 0;

    static constexpr const char* AP_SSID = "Sophia-Setup";

    String htmlEscape(const String &in) {
        String out;
        out.reserve(in.length() + 16);
        for (size_t i = 0; i < in.length(); i++) {
            char c = in[i];
            if (c == '&')      out += "&amp;";
            else if (c == '<') out += "&lt;";
            else if (c == '>') out += "&gt;";
            else if (c == '"') out += "&quot;";
            else               out += c;
        }
        return out;
    }

    void setupRoutes() {
        server.on("/", HTTP_GET, [this]() { handleRoot(); });
        server.on("/save", HTTP_POST, [this]() { handleSave(); });
        server.on("/refresh-ip", HTTP_POST, [this]() { handleRefreshIp(); });
        server.onNotFound([this]() {
            if (state == NET_PORTAL_AP) {
                server.sendHeader("Location", "http://192.168.4.1/", true);
                server.send(302, "text/plain", "");
            } else {
                handleRoot();
            }
        });
    }

    void ensureHttpServer() {
        if (!serverStarted) {
            setupRoutes();
            server.begin();
            serverStarted = true;
            Serial.println("[WEB] Servidor HTTP ativo na porta 80.");
        }
    }

    void handleRoot() {
        LocationData curLoc = loc->getCurrent(*cfg);

        String statusBadge = "Conectando...";
        if (state == NET_CONNECTED) statusBadge = "Wi-Fi Conectado (" + WiFi.localIP().toString() + ")";
        else if (state == NET_PORTAL_AP) statusBadge = "Portal Ativo (192.168.4.1)";

        String keyHint = cfg->geminiKey.length() > 8
            ? "Chave salva (deixe vazio para manter)"
            : "Cole sua chave da API Gemini";
        String passHint = cfg->wifiPass.length() > 0
            ? "Senha salva (deixe vazio para manter)"
            : "Senha da rede Wi-Fi";

        String html = F(
            "<!DOCTYPE html><html lang='pt-br'><head>"
            "<meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>Sophia XIAO Round</title>"
            "<style>"
            "body{font-family:system-ui,sans-serif;background:#0b101b;color:#e6eef8;margin:0;padding:16px;}"
            ".card{max-width:460px;margin:0 auto 14px;background:#141d2e;border:1px solid #22324d;border-radius:14px;padding:16px;}"
            "h1{margin:0 0 6px;font-size:1.3rem;color:#38e8ff;}"
            "h2{margin:0 0 10px;font-size:1rem;color:#93c5fd;}"
            ".meta{font-size:0.88rem;color:#9db2ce;line-height:1.5;}"
            "label{display:block;font-size:0.85rem;color:#cbd5e1;margin:10px 0 4px;}"
            "input[type=text],input[type=password],input[type=number]{width:100%;box-sizing:border-box;padding:10px;"
            "border-radius:8px;border:1px solid #33486b;background:#0c1322;color:#fff;font-size:0.95rem;}"
            ".row{display:flex;gap:10px;}.row>div{flex:1;}"
            ".chk{display:flex;align-items:center;gap:8px;margin-top:10px;}"
            "button{width:100%;padding:12px;margin-top:14px;border:0;border-radius:10px;font-size:0.95rem;"
            "font-weight:600;cursor:pointer;background:#06b6d4;color:#06121f;}"
            ".btn2{background:#1e293b;color:#e2e8f0;border:1px solid #33486b;margin-top:8px;}"
            "</style></head><body>"
        );

        html += "<div class='card'><h1>Sophia XIAO Round</h1><div class='meta'>";
        html += "<b>Rede:</b> " + statusBadge + "<br>";
        html += "<b>Local:</b> " + htmlEscape(curLoc.label) + " (" + String(LocationService::sourceName(curLoc.source)) + ")";
        if (curLoc.valid) {
            html += " [" + String(curLoc.lat, 4) + ", " + String(curLoc.lon, 4) + "]";
        }
        html += "<br><b>Chave Gemini:</b> " + String(cfg->geminiKey.length() > 8 ? "Configurada" : "Pendente");
        html += "<br><b>PSRAM Livre:</b> " + String(ESP.getFreePsram() / 1024) + " KB</div></div>";

        html += "<form class='card' method='POST' action='/save'><h2>Wi-Fi e Inteligência</h2>";
        html += "<label>Nome da Rede Wi-Fi (2.4 GHz)</label>";
        html += "<input type='text' name='ssid' value='" + htmlEscape(cfg->wifiSsid) + "' placeholder='Ex: MinhaRede'>";
        html += "<label>Senha do Wi-Fi</label>";
        html += "<input type='password' name='pass' placeholder='" + passHint + "'>";
        html += "<label>Chave da API Gemini</label>";
        html += "<input type='password' name='gkey' placeholder='" + keyHint + "'>";

        html += "<h2 style='margin-top:18px'>Localização e Fuso</h2>";
        html += "<div class='chk'><input type='checkbox' id='ml' name='manloc' value='1'";
        if (cfg->useManualLoc) html += " checked";
        html += "><label for='ml' style='margin:0'>Usar coordenada manual (substitui IP)</label></div>";

        html += "<label>Cidade / Rótulo</label>";
        html += "<input type='text' name='city' value='" + htmlEscape(cfg->cityLabel) + "' placeholder='Ex: Minha Cidade'>";

        html += "<div class='row'><div><label>Latitude</label>";
        html += "<input type='text' name='lat' value='" + String(cfg->manualLat, 5) + "' placeholder='-20.0000'></div>";
        html += "<div><label>Longitude</label>";
        html += "<input type='text' name='lon' value='" + String(cfg->manualLon, 5) + "' placeholder='-50.0000'></div></div>";

        html += "<label>Fuso Horário (UTC, ex: -3 para Brasília)</label>";
        html += "<input type='number' name='tz' min='-12' max='14' value='" + String(cfg->tzOffsetHours) + "'>";

        html += "<button type='submit'>Salvar na Placa e Reiniciar</button></form>";

        if (state == NET_CONNECTED) {
            html += "<form class='card' method='POST' action='/refresh-ip'>";
            html += "<button class='btn2' type='submit'>Atualizar Localização por IP Agora</button></form>";
        }

        html += "</body></html>";
        server.send(200, "text/html", html);
    }

    void handleSave() {
        if (server.hasArg("ssid")) {
            String s = server.arg("ssid");
            s.trim();
            cfg->wifiSsid = s;
        }
        if (server.hasArg("pass") && server.arg("pass").length() > 0) {
            cfg->wifiPass = server.arg("pass");
        }
        if (server.hasArg("gkey") && server.arg("gkey").length() > 0) {
            String k = server.arg("gkey");
            k.trim();
            cfg->geminiKey = k;
        }

        cfg->useManualLoc = server.hasArg("manloc");

        if (server.hasArg("city")) {
            String c = server.arg("city");
            c.trim();
            cfg->cityLabel = c;
        }
        if (server.hasArg("lat")) {
            String latStr = server.arg("lat");
            latStr.replace(",", ".");
            cfg->manualLat = latStr.toFloat();
        }
        if (server.hasArg("lon")) {
            String lonStr = server.arg("lon");
            lonStr.replace(",", ".");
            cfg->manualLon = lonStr.toFloat();
        }
        if (server.hasArg("tz")) {
            cfg->tzOffsetHours = constrain(server.arg("tz").toInt(), -12, 14);
        }

        saveAppConfig(*cfg);
        Serial.println("[CONFIG] Configuracoes salvas na NVS! Reiniciando...");

        server.send(200, "text/html",
            "<!DOCTYPE html><html lang='pt-br'><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<body style='font-family:system-ui;background:#0b101b;color:#38e8ff;text-align:center;padding:40px'>"
            "<h2>Salvo com sucesso!</h2>"
            "<p style='color:#e2e8f0'>A Sophia está reiniciando para aplicar as configurações.<br>"
            "Confira o novo IP na tela <b>CONFIG</b> do display.</p></body></html>");

        rebootPending = true;
        rebootAtMs = millis() + 1500;
    }

    void handleRefreshIp() {
        loc->fetchByIP();
        server.sendHeader("Location", "/", true);
        server.send(302, "text/plain", "");
    }

public:
    void begin(AppConfig &appCfg, LocationService &locSvc) {
        cfg = &appCfg;
        loc = &locSvc;
        connectOrStartPortal();
    }

    void startAP() {
        WiFi.disconnect(true);
        delay(100);
        WiFi.mode(WIFI_AP);
        WiFi.softAP(AP_SSID);
        dnsServer.start(53, "*", WiFi.softAPIP());
        ensureHttpServer();
        state = NET_PORTAL_AP;
        Serial.printf("[PORTAL] Rede '%s' aberta em http://%s\n", AP_SSID, WiFi.softAPIP().toString().c_str());
    }

    void connectOrStartPortal() {
        if (cfg->wifiSsid.length() == 0) {
            Serial.println("[WIFI] Nenhum Wi-Fi salvo. Abrindo portal de configuracao.");
            startAP();
            return;
        }

        dnsServer.stop();
        WiFi.mode(WIFI_STA);
        WiFi.setHostname("sophia-round");
        WiFi.begin(cfg->wifiSsid.c_str(), cfg->wifiPass.c_str());
        connectStartMs = millis();
        state = NET_CONNECTING;
        Serial.printf("[WIFI] Conectando a '%s'...\n", cfg->wifiSsid.c_str());
    }

    void loop() {
        if (rebootPending && millis() >= rebootAtMs) {
            ESP.restart();
        }

        if (state == NET_CONNECTING) {
            if (WiFi.status() == WL_CONNECTED) {
                state = NET_CONNECTED;
                ntpTriggerPending = true;
                ensureHttpServer();
                Serial.printf("[WIFI] Conectado! IP local: http://%s\n", WiFi.localIP().toString().c_str());
            } else if (millis() - connectStartMs > 12000) {
                Serial.println("[WIFI] Nao foi possivel conectar em 12s. Abrindo portal Sophia-Setup.");
                startAP();
            }
        } else if (state == NET_CONNECTED && WiFi.status() != WL_CONNECTED) {
            Serial.println("[WIFI] Conexao perdida. Tentando reconectar...");
            connectOrStartPortal();
        }

        if (state == NET_PORTAL_AP) {
            dnsServer.processNextRequest();
        }

        if (serverStarted) {
            server.handleClient();
        }
    }

    NetState getState() const { return state; }
    bool isConnected() const { return state == NET_CONNECTED; }
    const char* getApName() const { return AP_SSID; }

    String getIpString() const {
        if (state == NET_PORTAL_AP) return WiFi.softAPIP().toString();
        if (state == NET_CONNECTED) return WiFi.localIP().toString();
        return "Conectando...";
    }

    bool consumeNtpTrigger() {
        if (ntpTriggerPending) {
            ntpTriggerPending = false;
            return true;
        }
        return false;
    }
};