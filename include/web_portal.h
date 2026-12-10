#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ArduinoJson.h>
#include <functional>
#include <math.h>
#include "app_config.h"
#include "location_service.h"
#include "weather_service.h"
#include "radar_service.h"
#include "lora_service.h"
#include "audit_service.h"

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
    AppConfig* cfg           = nullptr;
    LocationService* loc     = nullptr;
    WeatherService* weather  = nullptr;
    RadarService* radar      = nullptr;
    LoraService* lora        = nullptr;
    AuditService* audit      = nullptr;

    std::function<String(const String&)> chatHandler;
    std::function<void()> radarRefreshHandler;
    std::function<bool(const String&, String&)> loraSendHandler;
    std::function<bool(String&)> loraAnnounceHandler;
    std::function<bool()> wifiScanHandler;
    std::function<bool()> bleScanHandler;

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
        server.on("/api/chat", HTTP_POST, [this]() { handleChatApi(); });
        server.on("/api/radar", HTTP_GET, [this]() { handleRadarApi(); });
        server.on("/api/radar/refresh", HTTP_POST, [this]() { handleRadarRefreshApi(); });
        server.on("/api/lora", HTTP_GET, [this]() { handleLoraApi(); });
        server.on("/api/lora/send", HTTP_POST, [this]() { handleLoraSendApi(); });
        server.on("/api/audit", HTTP_GET, [this]() { handleAuditApi(); });
        server.on("/api/audit/wifi", HTTP_POST, [this]() { handleAuditWifiApi(); });
        server.on("/api/audit/ble", HTTP_POST, [this]() { handleAuditBleApi(); });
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

    void handleChatApi() {
        String prompt = server.arg("prompt");
        prompt.trim();

        JsonDocument outDoc;
        if (prompt.length() == 0) {
            outDoc["reply"] = "Digite ou dite uma mensagem para conversar comigo.";
        } else if (chatHandler) {
            outDoc["reply"] = chatHandler(prompt);
        } else {
            outDoc["reply"] = "Assistente ainda nao inicializado.";
        }

        String jsonOut;
        serializeJson(outDoc, jsonOut);
        server.send(200, "application/json; charset=utf-8", jsonOut);
    }

    void handleRadarApi() {
        JsonDocument doc;
        if (radar != nullptr) {
            doc["valid"]    = radar->isValid();
            doc["status"]   = radar->getStatus();
            doc["radiusKm"] = radar->getRadiusKm();
            doc["count"]    = radar->getCount();
            JsonArray arr   = doc["aircraft"].to<JsonArray>();
            for (int i = 0; i < radar->getCount(); i++) {
                const AircraftInfo &ac = radar->getAircraft(i);
                JsonObject obj = arr.add<JsonObject>();
                obj["callsign"]   = ac.callsign;
                obj["distKm"]     = roundf(ac.distKm * 10.0f) / 10.0f;
                obj["bearingDeg"] = (int)roundf(ac.bearingDeg);
                obj["altFt"]      = ac.altFt;
                obj["speedKt"]    = ac.speedKt;
                obj["trackDeg"]   = (int)roundf(ac.trackDeg);
            }
        } else {
            doc["valid"] = false;
            doc["status"] = "Radar nao iniciado";
        }

        String jsonOut;
        serializeJson(doc, jsonOut);
        server.send(200, "application/json; charset=utf-8", jsonOut);
    }

    void handleRadarRefreshApi() {
        if (radarRefreshHandler) {
            radarRefreshHandler();
        }
        handleRadarApi();
    }

    void fillLoraJson(JsonDocument &doc) {
        if (lora == nullptr) {
            doc["ready"] = false;
            doc["status"] = "LoRa nao iniciado";
            return;
        }
        doc["ready"]      = lora->isReady();
        doc["meshMode"]   = lora->isMeshMode();
        doc["nodeId"]     = lora->getNodeIdHex();
        doc["status"]     = lora->getStatus();
        doc["freqMhz"]    = String(lora->getFreqMhz(), 3);
        doc["sf"]         = lora->getSf();
        doc["powerDbm"]   = lora->getPowerDbm();
        doc["nodeName"]   = cfg ? cfg->loraNodeName : "Sophia-01";
        doc["txCount"]    = lora->getTxCount();
        doc["rxCount"]    = lora->getRxCount();
        doc["airRxCount"] = lora->getAirRxCount();
        doc["peerCount"]  = lora->getPeerCount();

        JsonArray arr = doc["messages"].to<JsonArray>();
        for (int i = 0; i < lora->getMessageCount(); i++) {
            const LoraMessage &m = lora->getMessage(i);
            JsonObject o = arr.add<JsonObject>();
            o["tx"]   = m.isTx;
            o["time"] = m.timeStr;
            o["text"] = m.text;
            o["rssi"] = roundf(m.rssi * 10.0f) / 10.0f;
            o["snr"]  = roundf(m.snr * 10.0f) / 10.0f;
        }
    }

    void handleLoraApi() {
        JsonDocument doc;
        fillLoraJson(doc);
        String jsonOut;
        serializeJson(doc, jsonOut);
        server.send(200, "application/json; charset=utf-8", jsonOut);
    }

    void handleLoraSendApi() {
        bool isAnnounce = (server.arg("announce") == "1");
        bool isPing     = (server.arg("ping") == "1");
        String msg      = server.arg("msg");

        String err;
        bool ok = false;

        if (isAnnounce) {
            if (loraAnnounceHandler) ok = loraAnnounceHandler(err);
            else err = "Handler de anuncio indisponivel.";
        } else {
            if (isPing) msg = "[" + cfg->loraNodeName + "] PING";
            if (loraSendHandler) ok = loraSendHandler(msg, err);
            else err = "Handler LoRa indisponivel.";
        }

        JsonDocument doc;
        doc["ok"]    = ok;
        doc["error"] = err;
        fillLoraJson(doc);

        String jsonOut;
        serializeJson(doc, jsonOut);
        server.send(200, "application/json; charset=utf-8", jsonOut);
    }

    void fillAuditJson(JsonDocument &doc) {
        if (audit == nullptr) {
            doc["wifiValid"] = false;
            doc["bleValid"]  = false;
            return;
        }
        doc["wifiValid"]   = audit->hasWifiScan();
        doc["wifiStatus"]  = audit->getWifiStatus();
        doc["wifiCount"]   = audit->getWifiCount();
        doc["openCount"]   = audit->getOpenWifiCount();
        doc["weakCount"]   = audit->getWeakWifiCount();

        JsonArray wArr = doc["wifi"].to<JsonArray>();
        for (int i = 0; i < audit->getWifiCount(); i++) {
            const WifiAuditEntry &w = audit->getWifi(i);
            JsonObject o = wArr.add<JsonObject>();
            o["ssid"]  = w.ssid;
            o["bssid"] = w.bssid;
            o["rssi"]  = w.rssi;
            o["ch"]    = w.channel;
            o["auth"]  = w.auth;
            o["weak"]  = w.isWeak;
        }

        doc["bleValid"]     = audit->hasBleScan();
        doc["bleStatus"]    = audit->getBleStatus();
        doc["bleCount"]     = audit->getBleCount();
        doc["trackerCount"] = audit->getBleTrackerCount();

        JsonArray bArr = doc["ble"].to<JsonArray>();
        for (int i = 0; i < audit->getBleCount(); i++) {
            const BleAuditEntry &b = audit->getBle(i);
            JsonObject o = bArr.add<JsonObject>();
            o["name"]    = b.name;
            o["mac"]     = b.mac;
            o["vendor"]  = b.vendor;
            o["rssi"]    = b.rssi;
            o["tracker"] = b.isTracker;
        }
    }

    void handleAuditApi() {
        JsonDocument doc;
        fillAuditJson(doc);
        String jsonOut;
        serializeJson(doc, jsonOut);
        server.send(200, "application/json; charset=utf-8", jsonOut);
    }

    void handleAuditWifiApi() {
        bool ok = wifiScanHandler ? wifiScanHandler() : false;
        JsonDocument doc;
        doc["ok"] = ok;
        fillAuditJson(doc);
        String jsonOut;
        serializeJson(doc, jsonOut);
        server.send(200, "application/json; charset=utf-8", jsonOut);
    }

    void handleAuditBleApi() {
        bool ok = bleScanHandler ? bleScanHandler() : false;
        JsonDocument doc;
        doc["ok"] = ok;
        fillAuditJson(doc);
        String jsonOut;
        serializeJson(doc, jsonOut);
        server.send(200, "application/json; charset=utf-8", jsonOut);
    }

    void handleRoot() {
        LocationData curLoc = loc->getCurrent(*cfg);

        String statusBadge = "Conectando...";
        if (state == NET_CONNECTED) statusBadge = "Wi-Fi Conectado (" + WiFi.localIP().toString() + ")";
        else if (state == NET_PORTAL_AP) statusBadge = "Portal Off-Grid Ativo (192.168.4.1)";

        String keyHint = cfg->geminiKey.length() > 8
            ? "Chave salva (deixe vazio para manter)"
            : "Cole sua chave da API Gemini";
        String passHint = cfg->wifiPass.length() > 0
            ? "Senha salva (deixe vazio para manter)"
            : "Senha da rede Wi-Fi";

        String html;
        html.reserve(18500);

        html += F(
            "<!DOCTYPE html><html lang='pt-br'><head>"
            "<meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>Sophia XIAO Round</title>"
            "<style>"
            "body{font-family:system-ui,sans-serif;background:#0b101b;color:#e6eef8;margin:0;padding:14px;}"
            ".card{max-width:520px;margin:0 auto 14px;background:#141d2e;border:1px solid #22324d;border-radius:14px;padding:16px;}"
            "h1{margin:0 0 6px;font-size:1.3rem;color:#38e8ff;}"
            "h2{margin:0 0 10px;font-size:1rem;color:#93c5fd;}"
            "h3{margin:12px 0 6px;font-size:0.9rem;color:#cbd5e1;}"
            ".meta{font-size:0.86rem;color:#9db2ce;line-height:1.55;}"
            "label{display:block;font-size:0.84rem;color:#cbd5e1;margin:10px 0 4px;}"
            "input[type=text],input[type=password],input[type=number],textarea,select{width:100%;box-sizing:border-box;padding:10px;"
            "border-radius:8px;border:1px solid #33486b;background:#0c1322;color:#fff;font-size:0.94rem;font-family:inherit;}"
            "input[type=range]{width:100%;accent-color:#06b6d4;}"
            ".row{display:flex;gap:8px;}.row>div{flex:1;}"
            ".chk{display:flex;align-items:center;gap:8px;margin-top:10px;}"
            "button{width:100%;padding:11px;margin-top:10px;border:0;border-radius:10px;font-size:0.92rem;"
            "font-weight:600;cursor:pointer;background:#06b6d4;color:#06121f;}"
            ".btn2{background:#1e293b;color:#e2e8f0;border:1px solid #33486b;margin-top:8px;}"
            ".btnPink{background:#ec4899;color:#fff;}"
            ".btnRed{background:#ef4444;color:#fff;}"
            ".btnMini{padding:7px 6px;font-size:0.78rem;margin-top:6px;background:#1e293b;color:#67e8f9;border:1px solid #33486b;}"
            ".voicebox{margin-top:12px;padding:10px;border-radius:10px;background:#0c1322;border:1px solid #22324d;}"
            "#chatlog,#loralog{min-height:80px;max-height:220px;overflow-y:auto;background:#0c1322;border:1px solid #22324d;"
            "border-radius:10px;padding:10px;margin-bottom:10px;font-size:0.9rem;line-height:1.45;}"
            ".u{color:#93c5fd;margin-bottom:8px;}.s{color:#67e8f9;margin-bottom:10px;}"
            ".ltx{color:#f472b6;margin-bottom:7px;}.lrx{color:#4ade80;margin-bottom:7px;}"
            ".lmeta{font-size:0.76rem;color:#8aa0bc;}"
            ".hint{font-size:0.78rem;color:#8aa0bc;margin-top:6px;line-height:1.4;}"
            ".tblwrap{overflow-x:auto;margin-top:6px;max-height:220px;overflow-y:auto;}"
            "table{width:100%;border-collapse:collapse;font-size:0.81rem;}"
            "th,td{padding:6px 5px;border-bottom:1px solid #22324d;text-align:left;white-space:nowrap;}"
            "th{color:#93c5fd;font-weight:600;position:sticky;top:0;background:#141d2e;}"
            "tr.near td{color:#fde047;font-weight:600;}"
            "tr.warn td{color:#fca5a5;font-weight:600;}"
            "</style></head><body>"
        );

        html += "<div class='card'><h1>Sophia XIAO Round</h1><div class='meta'>";
        html += "<b>Rede:</b> " + statusBadge + "<br>";
        html += "<b>Local:</b> " + htmlEscape(curLoc.label) + " (" + String(LocationService::sourceName(curLoc.source)) + ")";
        if (curLoc.valid) {
            html += " [" + String(curLoc.lat, 4) + ", " + String(curLoc.lon, 4) + "]";
        }
        if (weather != nullptr && weather->getData().valid) {
            const WeatherData &w = weather->getData();
            html += "<br><b>Clima:</b> " + String(w.tempC, 1) + " C (" + String(WeatherService::codeToText(w.code)) +
                    ", Umid " + String(w.humidity) + "%)";
        }
        html += "<br><b>Radar ADS-B:</b> Raio de " + String(cfg->radarRadiusKm) + " km";
        html += "<br><b>Radio:</b> " + String(cfg->loraMeshMode ? "Meshtastic LongFast" : "LoRa Puro") +
                " | " + String(cfg->loraFreqMhz, 3) + " MHz";
        if (lora && lora->isReady()) {
            html += " | ID " + lora->getNodeIdHex();
        }
        html += "<br><b>Gemini:</b> " + String(cfg->geminiKey.length() > 8 ? "Chave OK (" + cfg->geminiModel + ")" : "Chave Pendente");
        html += "</div></div>";

        if (state == NET_CONNECTED) {
            html += F(
                "<div class='card'><h2>Conversar com a Sophia</h2>"
                "<div id='chatlog'><div class='s'><b>Sophia:</b> Ola! Pode digitar ou usar o microfone do teclado do celular para falar comigo.</div></div>"
                "<textarea id='msg' rows='2' placeholder='Escreva ou dite sua pergunta...'></textarea>"
                "<button id='sendBtn' type='button' onclick='sendChat()'>Enviar para a Sophia</button>"
                "<div class='voicebox'>"
                "<div class='chk' style='margin-top:0'><input type='checkbox' id='tts' checked><label for='tts' style='margin:0'>Ler respostas em voz alta</label></div>"
                "<label for='voiceSel'>Voz da Sophia</label>"
                "<select id='voiceSel' onchange='saveVoicePrefs()'><option value=''>Carregando vozes...</option></select>"
                "<div class='row'>"
                "<div><label>Velocidade (<span id='rateVal'>1.00</span>)</label>"
                "<input type='range' id='rateRng' min='0.75' max='1.30' step='0.05' value='1.00' oninput='updateVoiceLabels()' onchange='saveVoicePrefs()'></div>"
                "<div><label>Tom (<span id='pitchVal'>1.00</span>)</label>"
                "<input type='range' id='pitchRng' min='0.75' max='1.30' step='0.05' value='1.00' oninput='updateVoiceLabels()' onchange='saveVoicePrefs()'></div>"
                "</div>"
                "<button class='btn2' type='button' onclick='testVoice()'>Testar Voz</button>"
                "<div class='hint'>Dica: abrir esta pagina no <b>Microsoft Edge</b> geralmente libera vozes neurais mais naturais (ex.: Francisca/Thalita).</div>"
                "</div></div>"

                "<div class='card'><h2>Radar Aeronautico (Todos os Voos)</h2>"
                "<div id='radarMeta' class='meta'>Carregando lista de voos...</div>"
                "<div class='tblwrap'><table><thead><tr>"
                "<th>Voo</th><th>Dist</th><th>Altitude</th><th>Vel</th><th>Dir</th>"
                "</tr></thead><tbody id='radarBody'></tbody></table></div>"
                "<button id='radarBtn' class='btn2' type='button' onclick='loadRadar(true)'>Atualizar Radar Agora</button>"
                "</div>"
            );
        }

        // Bloco LoRa / Meshtastic (disponivel online e off-grid)
        html += F(
            "<div class='card'><h2>Radio Meshtastic / LoRa (Wio-SX1262)</h2>"
            "<div id='loraMeta' class='meta'>Verificando radio SX1262...</div>"
            "<div id='loralog' style='margin-top:8px'></div>"
            "<input type='text' id='loraMsg' maxlength='160' placeholder='Mensagem para o Canal 0 (LongFast)...'>"
            "<div class='row'>"
            "<div><button id='loraSendBtn' class='btnPink' type='button' onclick=\"sendLora('msg')\">Enviar</button></div>"
            "<div><button id='loraPingBtn' class='btn2' style='margin-top:10px' type='button' onclick=\"sendLora('ping')\">PING</button></div>"
            "<div><button id='loraAnnBtn' class='btn2' style='margin-top:10px' type='button' onclick=\"sendLora('announce')\">Anunciar No</button></div>"
            "</div>"
            "<div id='loraFeedback' class='hint'>Meshtastic LongFast: BW 250 kHz | SF11 | CR 4/5 | SW 0x2B | Chave AQ==.</div>"
            "</div>"
        );

        // Bloco Auditoria Passiva Wi-Fi & BLE (disponivel online e off-grid)
        html += F(
            "<div class='card'><h2>Auditoria Wi-Fi e BLE (Passiva)</h2>"
            "<div id='auditMeta' class='meta'>Toque em um dos botoes abaixo para varrer o ambiente 2.4 GHz.</div>"
            "<div class='row'>"
            "<div><button id='scanWifiBtn' class='btnRed' type='button' onclick=\"runAudit('wifi')\">Varrer Wi-Fi</button></div>"
            "<div><button id='scanBleBtn' class='btn2' style='margin-top:10px' type='button' onclick=\"runAudit('ble')\">Varrer BLE (4s)</button></div>"
            "</div>"
            "<h3>Redes Wi-Fi (2.4 GHz)</h3>"
            "<div class='tblwrap'><table><thead><tr>"
            "<th>SSID</th><th>Ch</th><th>Sinal</th><th>Seg</th><th>MAC</th>"
            "</tr></thead><tbody id='wifiAuditBody'></tbody></table></div>"
            "<h3>Dispositivos BLE</h3>"
            "<div class='tblwrap'><table><thead><tr>"
            "<th>Nome</th><th>Fabricante/Tipo</th><th>Sinal</th><th>MAC</th>"
            "</tr></thead><tbody id='bleAuditBody'></tbody></table></div>"
            "<div class='hint'>Modo somente leitura para diagnostico de canais, seguranca Wi-Fi e presenca BLE.</div>"
            "</div>"
        );

        html += "<form class='card' method='POST' action='/save'><h2>Configuracoes</h2>";
        html += "<label>Nome da Rede Wi-Fi (2.4 GHz)</label>";
        html += "<input type='text' name='ssid' value='" + htmlEscape(cfg->wifiSsid) + "'>";
        html += "<label>Senha do Wi-Fi</label>";
        html += "<input type='password' name='pass' placeholder='" + passHint + "'>";
        html += "<label>Chave da API Gemini</label>";
        html += "<input type='password' name='gkey' placeholder='" + keyHint + "'>";
        html += "<label>Modelo Gemini</label>";
        html += "<input type='text' name='gmod' value='" + htmlEscape(cfg->geminiModel) + "'>";

        html += "<h2 style='margin-top:16px'>Localizacao e Radar</h2>";
        html += "<div class='chk'><input type='checkbox' id='ml' name='manloc' value='1'";
        if (cfg->useManualLoc) html += " checked";
        html += "><label for='ml' style='margin:0'>Usar coordenada manual (recomendado em Iturama)</label></div>";

        html += "<label>Cidade / Rotulo</label>";
        html += "<input type='text' name='city' value='" + htmlEscape(cfg->cityLabel) + "'>";

        html += "<div class='row'><div><label>Latitude</label>";
        html += "<input type='text' name='lat' value='" + String(cfg->manualLat, 5) + "'></div>";
        html += "<div><label>Longitude</label>";
        html += "<input type='text' name='lon' value='" + String(cfg->manualLon, 5) + "'></div></div>";

        html += "<div class='row'><div><label>Raio Radar (km)</label>";
        html += "<input type='number' name='rrad' min='25' max='450' value='" + String(cfg->radarRadiusKm) + "'></div>";
        html += "<div><label>Fuso (UTC)</label>";
        html += "<input type='number' name='tz' min='-12' max='14' value='" + String(cfg->tzOffsetHours) + "'></div></div>";

        html += "<h2 style='margin-top:16px'>Parametros Meshtastic / LoRa</h2>";
        html += "<div class='chk'><input type='checkbox' id='lmesh' name='lmesh' value='1'";
        if (cfg->loraMeshMode) html += " checked";
        html += "><label for='lmesh' style='margin:0'>Modo Meshtastic (LongFast - Canal 0 / AQ==)</label></div>";

        html += "<label>Nome deste No (aparece no Cardputer/LILYGO)</label>";
        html += "<input type='text' name='lnode' maxlength='16' value='" + htmlEscape(cfg->loraNodeName) + "'>";

        html += "<label>Atalhos de Frequencia Meshtastic (LongFast):</label>";
        html += "<div class='row'>"
                "<div><button type='button' class='btnMini' onclick=\"setMeshFreq('903.875')\">BR_902 (903.875)</button></div>"
                "<div><button type='button' class='btnMini' onclick=\"setMeshFreq('906.875')\">US (906.875)</button></div>"
                "<div><button type='button' class='btnMini' onclick=\"setMeshFreq('919.875')\">ANZ (919.875)</button></div>"
                "</div>";

        html += "<div class='row'><div><label>Freq (MHz)</label>";
        html += "<input type='text' id='lfreq' name='lfreq' value='" + String(cfg->loraFreqMhz, 3) + "'></div>";
        html += "<div><label>SF (LoRa Puro)</label>";
        html += "<input type='number' name='lsf' min='7' max='12' value='" + String(cfg->loraSf) + "'></div>";
        html += "<div><label>Pot (dBm)</label>";
        html += "<input type='number' name='lpwr' min='2' max='22' value='" + String(cfg->loraPowerDbm) + "'></div></div>";

        html += "<button type='submit'>Salvar na Placa e Reiniciar</button></form>";

        if (state == NET_CONNECTED) {
            html += "<form class='card' method='POST' action='/refresh-ip'>";
            html += "<button class='btn2' type='submit'>Atualizar Localizacao por IP</button></form>";
        }

        // Scripts LoRa + Auditoria (sempre ativos, inclusive em modo Off-Grid AP)
        html += F(
            "<script>"
            "function setMeshFreq(val){"
            "  const f=document.getElementById('lfreq');"
            "  const c=document.getElementById('lmesh');"
            "  if(f) f.value=val;"
            "  if(c) c.checked=true;"
            "}"
            "function renderLora(j){"
            "  const meta=document.getElementById('loraMeta');"
            "  const log=document.getElementById('loralog');"
            "  const ann=document.getElementById('loraAnnBtn');"
            "  if(!meta || !log) return;"
            "  const modeStr=j.meshMode?'MESHTASTIC LongFast':'LORA PURO SF'+j.sf;"
            "  meta.textContent=(j.ready?modeStr:'SX1262 OFF')+' | '+j.freqMhz+' MHz | ID '+j.nodeId+' | TX:'+j.txCount+' RX:'+j.rxCount+' Pkt:'+j.airRxCount+' Nos:'+j.peerCount+' ('+j.status+')';"
            "  if(ann) ann.style.display=j.meshMode?'block':'none';"
            "  log.innerHTML='';"
            "  if(!j.messages || j.messages.length===0){"
            "    const d=document.createElement('div'); d.className='lmeta'; d.textContent='Escutando canal... Envie uma mensagem pelo Cardputer/LILYGO ou clique em Anunciar No.';"
            "    log.appendChild(d); return;"
            "  }"
            "  j.messages.forEach(m=>{"
            "    const d=document.createElement('div'); d.className=m.tx?'ltx':'lrx';"
            "    const head=document.createElement('b'); head.textContent=(m.tx?'[TX ':'[RX ')+m.time+'] ';"
            "    d.appendChild(head);"
            "    d.appendChild(document.createTextNode(m.text));"
            "    if(!m.tx){"
            "      const sp=document.createElement('div'); sp.className='lmeta';"
            "      sp.textContent='RSSI: '+m.rssi+' dBm | SNR: '+m.snr+' dB';"
            "      d.appendChild(sp);"
            "    }"
            "    log.appendChild(d);"
            "  });"
            "}"
            "async function loadLora(){"
            "  try{const r=await fetch('/api/lora'); const j=await r.json(); renderLora(j);}catch(e){}"
            "}"
            "async function sendLora(kind){"
            "  const inp=document.getElementById('loraMsg');"
            "  const fb=document.getElementById('loraFeedback');"
            "  const b1=document.getElementById('loraSendBtn');"
            "  const b2=document.getElementById('loraPingBtn');"
            "  const b3=document.getElementById('loraAnnBtn');"
            "  const txt=inp.value.trim();"
            "  if(kind==='msg' && !txt){fb.textContent='Digite uma mensagem antes de enviar.'; return;}"
            "  b1.disabled=true; b2.disabled=true; if(b3) b3.disabled=true; fb.textContent='Transmitindo via SX1262...';"
            "  try{"
            "    let body;"
            "    if(kind==='ping') body=new URLSearchParams({ping:'1'});"
            "    else if(kind==='announce') body=new URLSearchParams({announce:'1'});"
            "    else body=new URLSearchParams({msg:txt});"
            "    const r=await fetch('/api/lora/send',{method:'POST',body});"
            "    const j=await r.json();"
            "    renderLora(j);"
            "    if(j.ok){if(kind==='msg') inp.value=''; fb.textContent='Pacote transmitido com sucesso!';}"
            "    else{fb.textContent=j.error||'Falha ao transmitir.';}"
            "  }catch(e){fb.textContent='Erro ao comunicar com a placa.';}"
            "  finally{b1.disabled=false; b2.disabled=false; if(b3) b3.disabled=false;}"
            "}"
            "function renderAudit(j){"
            "  const meta=document.getElementById('auditMeta');"
            "  const wb=document.getElementById('wifiAuditBody');"
            "  const bb=document.getElementById('bleAuditBody');"
            "  if(!meta || !wb || !bb) return;"
            "  const wStr=j.wifiValid?(j.wifiCount+' redes ('+j.openCount+' abertas)'):'Wi-Fi: nao varrido';"
            "  const bStr=j.bleValid?(j.bleCount+' BLE ('+j.trackerCount+' tags/beacons)'):'BLE: nao varrido';"
            "  meta.textContent=wStr+' | '+bStr;"
            "  wb.innerHTML='';"
            "  if(!j.wifi || j.wifi.length===0){"
            "    const tr=document.createElement('tr'); const td=document.createElement('td');"
            "    td.colSpan=5; td.style.textAlign='center'; td.style.color='#8aa0bc';"
            "    td.textContent='Nenhuma varredura Wi-Fi carregada.'; tr.appendChild(td); wb.appendChild(tr);"
            "  }else{"
            "    j.wifi.forEach(w=>{"
            "      const tr=document.createElement('tr'); if(w.weak) tr.className='warn';"
            "      [w.ssid, w.ch, w.rssi+' dBm', w.auth, w.bssid].forEach(v=>{"
            "        const td=document.createElement('td'); td.textContent=v; tr.appendChild(td);"
            "      });"
            "      wb.appendChild(tr);"
            "    });"
            "  }"
            "  bb.innerHTML='';"
            "  if(!j.ble || j.ble.length===0){"
            "    const tr=document.createElement('tr'); const td=document.createElement('td');"
            "    td.colSpan=4; td.style.textAlign='center'; td.style.color='#8aa0bc';"
            "    td.textContent='Nenhuma varredura BLE carregada.'; tr.appendChild(td); bb.appendChild(tr);"
            "  }else{"
            "    j.ble.forEach(b=>{"
            "      const tr=document.createElement('tr'); if(b.tracker) tr.className='near';"
            "      [b.name, b.vendor, b.rssi+' dBm', b.mac].forEach(v=>{"
            "        const td=document.createElement('td'); td.textContent=v; tr.appendChild(td);"
            "      });"
            "      bb.appendChild(tr);"
            "    });"
            "  }"
            "}"
            "async function loadAudit(){"
            "  try{const r=await fetch('/api/audit'); const j=await r.json(); renderAudit(j);}catch(e){}"
            "}"
            "async function runAudit(kind){"
            "  const meta=document.getElementById('auditMeta');"
            "  const bw=document.getElementById('scanWifiBtn');"
            "  const bb=document.getElementById('scanBleBtn');"
            "  bw.disabled=true; bb.disabled=true;"
            "  meta.textContent=(kind==='wifi')?'Varrendo redes Wi-Fi 2.4 GHz...':'Varrendo dispositivos BLE (4s)...';"
            "  try{"
            "    const r=await fetch(kind==='wifi'?'/api/audit/wifi':'/api/audit/ble',{method:'POST'});"
            "    const j=await r.json();"
            "    renderAudit(j);"
            "  }catch(e){"
            "    meta.textContent='Erro ao executar varredura. Tente novamente.';"
            "  }finally{"
            "    bw.disabled=false; bb.disabled=false;"
            "  }"
            "}"
            "loadLora();"
            "loadAudit();"
            "setInterval(loadLora,3500);"
            "</script>"
        );

        if (state == NET_CONNECTED) {
            html += F(
                "<script>"
                "let allVoices=[];"
                "function scoreVoice(v){"
                "  const n=(v.name+' '+v.lang).toLowerCase();"
                "  let s=0;"
                "  if(n.includes('pt-br')||n.includes('pt_br')) s+=15;"
                "  if(n.includes('natural')||n.includes('neural')||n.includes('online')) s+=45;"
                "  if(n.includes('francisca')||n.includes('thalita')||n.includes('leila')||n.includes('brenda')) s+=30;"
                "  if(n.includes('google')) s+=25;"
                "  if(n.includes('luciana')||n.includes('fernanda')||n.includes('maria')||n.includes('raquel')) s+=18;"
                "  if(n.includes('antonio')||n.includes('daniel')||n.includes('fabio')) s-=10;"
                "  return s;"
                "}"
                "function updateVoiceLabels(){"
                "  const r=document.getElementById('rateRng');"
                "  const p=document.getElementById('pitchRng');"
                "  if(r) document.getElementById('rateVal').textContent=parseFloat(r.value).toFixed(2);"
                "  if(p) document.getElementById('pitchVal').textContent=parseFloat(p.value).toFixed(2);"
                "}"
                "function saveVoicePrefs(){"
                "  try{"
                "    localStorage.setItem('sophia_voice', document.getElementById('voiceSel').value);"
                "    localStorage.setItem('sophia_rate', document.getElementById('rateRng').value);"
                "    localStorage.setItem('sophia_pitch', document.getElementById('pitchRng').value);"
                "  }catch(e){}"
                "}"
                "function loadVoicePrefs(){"
                "  try{"
                "    const r=localStorage.getItem('sophia_rate');"
                "    const p=localStorage.getItem('sophia_pitch');"
                "    if(r) document.getElementById('rateRng').value=r;"
                "    if(p) document.getElementById('pitchRng').value=p;"
                "  }catch(e){}"
                "  updateVoiceLabels();"
                "}"
                "function populateVoices(){"
                "  const sel=document.getElementById('voiceSel');"
                "  if(!sel || !('speechSynthesis' in window)) return;"
                "  const raw=window.speechSynthesis.getVoices()||[];"
                "  let pt=raw.filter(v=>v.lang && v.lang.toLowerCase().startsWith('pt'));"
                "  if(pt.length===0) pt=raw;"
                "  pt.sort((a,b)=>scoreVoice(b)-scoreVoice(a));"
                "  allVoices=pt;"
                "  sel.innerHTML='';"
                "  if(pt.length===0){"
                "    const o=document.createElement('option'); o.value=''; o.textContent='Voz padrao do sistema'; sel.appendChild(o); return;"
                "  }"
                "  let saved=''; try{saved=localStorage.getItem('sophia_voice')||'';}catch(e){}"
                "  pt.forEach(v=>{"
                "    const o=document.createElement('option');"
                "    o.value=v.name;"
                "    o.textContent=v.name+' ('+v.lang+')';"
                "    if(saved && v.name===saved) o.selected=true;"
                "    sel.appendChild(o);"
                "  });"
                "  if(!saved && sel.options.length>0) sel.selectedIndex=0;"
                "}"
                "function speakPt(txt){"
                "  if(!document.getElementById('tts').checked || !('speechSynthesis' in window)) return;"
                "  window.speechSynthesis.cancel();"
                "  const u=new SpeechSynthesisUtterance(txt);"
                "  u.lang='pt-BR';"
                "  u.rate=parseFloat(document.getElementById('rateRng').value)||1.0;"
                "  u.pitch=parseFloat(document.getElementById('pitchRng').value)||1.0;"
                "  const selName=document.getElementById('voiceSel').value;"
                "  const chosen=allVoices.find(v=>v.name===selName);"
                "  if(chosen){u.voice=chosen; u.lang=chosen.lang||'pt-BR';}"
                "  window.speechSynthesis.speak(u);"
                "}"
                "function testVoice(){"
                "  speakPt('Ola! Eu sou a Sophia, sua assistente pessoal. Esta voz ficou mais agradavel?');"
                "}"
                "if('speechSynthesis' in window){"
                "  loadVoicePrefs();"
                "  populateVoices();"
                "  window.speechSynthesis.onvoiceschanged=populateVoices;"
                "}"
                "async function sendChat(){"
                "  const box=document.getElementById('msg');"
                "  const btn=document.getElementById('sendBtn');"
                "  const log=document.getElementById('chatlog');"
                "  const txt=box.value.trim(); if(!txt) return;"
                "  box.value=''; btn.disabled=true; btn.textContent='Sophia esta pensando...';"
                "  const uDiv=document.createElement('div'); uDiv.className='u'; uDiv.innerHTML='<b>Voce:</b> '; uDiv.appendChild(document.createTextNode(txt)); log.appendChild(uDiv);"
                "  log.scrollTop=log.scrollHeight;"
                "  try{"
                "    const r=await fetch('/api/chat',{method:'POST',body:new URLSearchParams({prompt:txt})});"
                "    const j=await r.json();"
                "    const rep=j.reply||'Sem resposta.';"
                "    const sDiv=document.createElement('div'); sDiv.className='s'; sDiv.innerHTML='<b>Sophia:</b> '; sDiv.appendChild(document.createTextNode(rep)); log.appendChild(sDiv);"
                "    log.scrollTop=log.scrollHeight;"
                "    speakPt(rep);"
                "  }catch(e){"
                "    const eDiv=document.createElement('div'); eDiv.className='s'; eDiv.textContent='Erro ao comunicar com a placa.'; log.appendChild(eDiv);"
                "  }finally{"
                "    btn.disabled=false; btn.textContent='Enviar para a Sophia';"
                "  }"
                "}"
                "function degToDir(d){"
                "  const dirs=['N','NE','L','SE','S','SO','O','NO'];"
                "  return dirs[Math.round(((d%360)/45))%8];"
                "}"
                "async function loadRadar(refresh){"
                "  const st=document.getElementById('radarMeta');"
                "  const tb=document.getElementById('radarBody');"
                "  const btn=document.getElementById('radarBtn');"
                "  if(!tb) return;"
                "  if(refresh){st.textContent='Varrendo ADS-B...'; if(btn) btn.disabled=true;}"
                "  try{"
                "    const r=await fetch(refresh?'/api/radar/refresh':'/api/radar',{method:refresh?'POST':'GET'});"
                "    const j=await r.json();"
                "    st.textContent=j.valid?(j.count+' voos detectados em '+j.radiusKm+' km (destaque: mais proximo)'):('Status: '+(j.status||'Aguardando varredura'));"
                "    tb.innerHTML='';"
                "    if(!j.aircraft || j.aircraft.length===0){"
                "      const tr=document.createElement('tr'); const td=document.createElement('td');"
                "      td.colSpan=5; td.style.textAlign='center'; td.style.color='#8aa0bc';"
                "      td.textContent='Nenhum voo listado ainda. Toque em Atualizar Radar Agora.';"
                "      tr.appendChild(td); tb.appendChild(tr);"
                "      return;"
                "    }"
                "    j.aircraft.forEach((a,idx)=>{"
                "      const tr=document.createElement('tr');"
                "      if(idx===0) tr.className='near';"
                "      const vals=[a.callsign, Math.round(a.distKm)+' km', a.altFt+' ft', a.speedKt+' kt', degToDir(a.bearingDeg)];"
                "      vals.forEach(v=>{const td=document.createElement('td'); td.textContent=v; tr.appendChild(td);});"
                "      tb.appendChild(tr);"
                "    });"
                "  }catch(e){"
                "    st.textContent='Erro ao ler dados do radar na placa.';"
                "  }finally{"
                "    if(btn) btn.disabled=false;"
                "  }"
                "}"
                "loadRadar(false);"
                "setInterval(()=>loadRadar(false),25000);"
                "</script>"
            );
        }

        html += "</body></html>";
        server.send(200, "text/html; charset=utf-8", html);
    }

    void handleSave() {
        if (server.hasArg("ssid")) {
            String s = server.arg("ssid"); s.trim();
            cfg->wifiSsid = s;
        }
        if (server.hasArg("pass") && server.arg("pass").length() > 0) {
            cfg->wifiPass = server.arg("pass");
        }
        if (server.hasArg("gkey") && server.arg("gkey").length() > 0) {
            String k = server.arg("gkey"); k.trim();
            cfg->geminiKey = k;
        }
        if (server.hasArg("gmod") && server.arg("gmod").length() > 0) {
            String m = server.arg("gmod"); m.trim();
            cfg->geminiModel = m;
        }

        cfg->useManualLoc = server.hasArg("manloc");
        cfg->loraMeshMode = server.hasArg("lmesh");

        if (server.hasArg("city")) {
            String c = server.arg("city"); c.trim();
            cfg->cityLabel = c;
        }
        if (server.hasArg("lat")) {
            String latStr = server.arg("lat"); latStr.replace(",", ".");
            cfg->manualLat = latStr.toFloat();
        }
        if (server.hasArg("lon")) {
            String lonStr = server.arg("lon"); lonStr.replace(",", ".");
            cfg->manualLon = lonStr.toFloat();
        }
        if (server.hasArg("rrad")) {
            cfg->radarRadiusKm = constrain(server.arg("rrad").toInt(), 25, 450);
        }
        if (server.hasArg("tz")) {
            cfg->tzOffsetHours = constrain(server.arg("tz").toInt(), -12, 14);
        }
        if (server.hasArg("lnode")) {
            String n = server.arg("lnode"); n.trim();
            if (n.length() > 0) cfg->loraNodeName = n.substring(0, 16);
        }
        if (server.hasArg("lfreq")) {
            String f = server.arg("lfreq"); f.replace(",", ".");
            float fv = f.toFloat();
            if (fv >= 862.0f && fv <= 930.0f) cfg->loraFreqMhz = fv;
        }
        if (server.hasArg("lsf")) {
            cfg->loraSf = constrain(server.arg("lsf").toInt(), 7, 12);
        }
        if (server.hasArg("lpwr")) {
            cfg->loraPowerDbm = constrain(server.arg("lpwr").toInt(), 2, 22);
        }

        saveAppConfig(*cfg);
        Serial.println("[CONFIG] Configuracoes salvas na NVS! Reiniciando...");

        server.send(200, "text/html; charset=utf-8",
            "<!DOCTYPE html><html lang='pt-br'><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<body style='font-family:system-ui;background:#0b101b;color:#38e8ff;text-align:center;padding:40px'>"
            "<h2>Salvo com sucesso!</h2>"
            "<p style='color:#e2e8f0'>A Sophia esta reiniciando para aplicar as configuracoes.</p></body></html>");

        rebootPending = true;
        rebootAtMs = millis() + 1400;
    }

    void handleRefreshIp() {
        loc->fetchByIP();
        server.sendHeader("Location", "/", true);
        server.send(302, "text/plain", "");
    }

public:
    void begin(AppConfig &appCfg,
               LocationService &locSvc,
               WeatherService &weatherSvc,
               RadarService &radarSvc,
               LoraService &loraSvc,
               AuditService &auditSvc,
               std::function<String(const String&)> onChat,
               std::function<void()> onRadarRefresh,
               std::function<bool(const String&, String&)> onLoraSend,
               std::function<bool(String&)> onLoraAnnounce,
               std::function<bool()> onWifiScan,
               std::function<bool()> onBleScan) {
        cfg                 = &appCfg;
        loc                 = &locSvc;
        weather             = &weatherSvc;
        radar               = &radarSvc;
        lora                = &loraSvc;
        audit               = &auditSvc;
        chatHandler         = onChat;
        radarRefreshHandler = onRadarRefresh;
        loraSendHandler     = onLoraSend;
        loraAnnounceHandler = onLoraAnnounce;
        wifiScanHandler     = onWifiScan;
        bleScanHandler      = onBleScan;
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
            startAP();
            return;
        }
        dnsServer.stop();
        WiFi.mode(WIFI_STA);
        WiFi.setHostname("sophia-round");
        WiFi.begin(cfg->wifiSsid.c_str(), cfg->wifiPass.c_str());
        connectStartMs = millis();
        state = NET_CONNECTING;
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
                startAP();
            }
        } else if (state == NET_CONNECTED && WiFi.status() != WL_CONNECTED) {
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