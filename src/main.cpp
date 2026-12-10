#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <math.h>
#include <time.h>
#include "pins.h"
#include "display_config.h"
#include "app_config.h"
#include "location_service.h"
#include "weather_service.h"
#include "radar_service.h"
#include "gemini_service.h"
#include "lora_service.h"
#include "audit_service.h"
#include "web_portal.h"

// Flag de interrupcao DIO1 do SX1262 (usada por lora_service.h)
volatile bool g_loraDio1Flag = false;

// =========================================================================
// OBJETOS GLOBAIS
// =========================================================================
LGFX tft;
LGFX_Sprite canvas(&tft);

AppConfig appConfig;
LocationService locationService;
WeatherService weatherService;
RadarService radarService;
GeminiService geminiService;
LoraService loraService;
AuditService auditService;
WebPortal webPortal;

// =========================================================================
// ESTADOS E MODOS DO SISTEMA
// =========================================================================
enum AppScreen : uint8_t {
    SCREEN_SOPHIA = 0,
    SCREEN_RADAR,
    SCREEN_WEATHER,
    SCREEN_LORA,
    SCREEN_AUDIT,
    SCREEN_CONFIG,
    SCREEN_COUNT
};

enum SophiaMood : uint8_t {
    MOOD_CALM = 0,
    MOOD_HAPPY,
    MOOD_CURIOUS,
    MOOD_SLEEPY,
    MOOD_THINKING,
    MOOD_SPEAKING
};

const char* SCREEN_NAMES[SCREEN_COUNT] = {
    "SOPHIA", "RADAR", "CLIMA", "LORA", "NET/BLE", "CONFIG"
};

// Paleta RGB565
constexpr uint16_t COL_BG      = 0x0841;
constexpr uint16_t COL_PANEL   = 0x10A3;
constexpr uint16_t COL_CYAN    = 0x07FF;
constexpr uint16_t COL_PINK    = 0xF81F;
constexpr uint16_t COL_GOLD    = 0xFEA0;
constexpr uint16_t COL_BLUE    = 0x3A5F;
constexpr uint16_t COL_GREEN   = 0x07E8;
constexpr uint16_t COL_PURPLE  = 0xB81F;
constexpr uint16_t COL_DIM     = 0x31A6;
constexpr uint16_t COL_MUTED   = 0xB596;
constexpr uint16_t COL_WHITE   = 0xFFFF;

AppScreen currentScreen = SCREEN_SOPHIA;
SophiaMood currentMood  = MOOD_CALM;

uint8_t brightnessLevels[3] = {240, 140, 55};
uint8_t brightnessIdx = 0;

// Animacao da Sophia e resumo da ultima resposta
float eyeOffsetX = 0.0f, eyeOffsetY = 0.0f;
float targetEyeX = 0.0f, targetEyeY = 0.0f;
uint32_t nextLookMs     = 0;
uint32_t nextBlinkMs    = 2500;
uint32_t blinkStartMs   = 0;
bool isBlinking         = false;
uint32_t moodResetMs    = 0;
uint32_t lastActivityMs = 0;
String lastReplyAscii   = "";

// Toque capacitivo
bool touchWasDown     = false;
uint32_t touchDownMs  = 0;
int16_t lastTouchX    = 120;
int16_t lastTouchY    = 120;

// Bateria, RTC, NTP, Clima, Radar, LoRa e Auditoria Wi-Fi/BLE
float batteryVolts        = 0.0f;
int batteryPercent        = 100;
char rtcTimeStr[8]        = "--:--";
uint32_t lastStatusMs     = 0;
bool ntpWaiting           = false;
bool busyFetching         = false;
String busyLabel          = "";
uint32_t lastWeatherTryMs = 0;
uint32_t lastRadarTryMs   = 0;
int selectedAircraftIdx   = 0;
int selectedLoraMsgIdx    = 0;
uint32_t loraFlashUntilMs = 0;
String loraFlashBanner    = "";
bool initialNodeAnnounced = false;
uint32_t bootAtMs         = 0;

uint8_t auditTab          = 0; // 0 = Wi-Fi, 1 = BLE
int selectedWifiIdx       = 0;
int selectedBleIdx        = 0;

// =========================================================================
// UTILITARIOS
// =========================================================================
String stripAccents(const String &in) {
    String out;
    out.reserve(in.length());
    for (size_t i = 0; i < in.length(); i++) {
        uint8_t c = (uint8_t)in[i];
        if (c == 0xC3 && i + 1 < in.length()) {
            uint8_t n = (uint8_t)in[++i];
            if (n >= 0x80 && n <= 0x85) out += 'A';
            else if (n == 0x87) out += 'C';
            else if (n >= 0x88 && n <= 0x8B) out += 'E';
            else if (n >= 0x8C && n <= 0x8F) out += 'I';
            else if (n >= 0x92 && n <= 0x96) out += 'O';
            else if (n >= 0x99 && n <= 0x9C) out += 'U';
            else if (n >= 0xA0 && n <= 0xA5) out += 'a';
            else if (n == 0xA7) out += 'c';
            else if (n >= 0xA8 && n <= 0xAB) out += 'e';
            else if (n >= 0xAC && n <= 0xAF) out += 'i';
            else if (n >= 0xB2 && n <= 0xB6) out += 'o';
            else if (n >= 0xB9 && n <= 0xBC) out += 'u';
        } else if (c >= 32 && c <= 126) {
            out += (char)c;
        } else if (c == '\n' || c == '\r') {
            out += ' ';
        }
    }
    return out;
}

void renderCurrentFrame();

// =========================================================================
// HARDWARE: RTC (PCF8563), BATERIA E TOQUE
// =========================================================================
static uint8_t bcdToDec(uint8_t val) { return ((val >> 4) * 10) + (val & 0x0F); }
static uint8_t decToBcd(uint8_t val) { return ((val / 10) << 4) | (val % 10); }

void writeRTC(const struct tm &t) {
    Wire.beginTransmission(I2C_ADDR_RTC);
    Wire.write(0x02);
    Wire.write(decToBcd(t.tm_sec) & 0x7F);
    Wire.write(decToBcd(t.tm_min) & 0x7F);
    Wire.write(decToBcd(t.tm_hour) & 0x3F);
    Wire.write(decToBcd(t.tm_mday) & 0x3F);
    Wire.write(t.tm_wday & 0x07);
    Wire.write(decToBcd(t.tm_mon + 1) & 0x1F);
    Wire.write(decToBcd((t.tm_year + 1900) % 100));
    Wire.endTransmission();
}

void updateRTC() {
    Wire.beginTransmission(I2C_ADDR_RTC);
    Wire.write(0x02);
    if (Wire.endTransmission(false) != 0) {
        strcpy(rtcTimeStr, "--:--");
        return;
    }
    if (Wire.requestFrom(I2C_ADDR_RTC, (uint8_t)3) == 3) {
        uint8_t sec = Wire.read();
        uint8_t min = bcdToDec(Wire.read() & 0x7F);
        uint8_t hr  = bcdToDec(Wire.read() & 0x3F);
        if ((sec & 0x80) == 0 && hr < 24 && min < 60) {
            snprintf(rtcTimeStr, sizeof(rtcTimeStr), "%02u:%02u", hr, min);
        } else {
            strcpy(rtcTimeStr, "00:00");
        }
    }
}

void updateBattery() {
    uint32_t sumMv = 0;
    for (int i = 0; i < 8; i++) sumMv += analogReadMilliVolts(PIN_BAT_ADC);
    batteryVolts = (sumMv / 8.0f) * 2.0f / 1000.0f;
    float pct = (batteryVolts - 3.30f) / (4.20f - 3.30f) * 100.0f;
    batteryPercent = constrain((int)pct, 0, 100);
}

bool readTouch(int16_t &x, int16_t &y) {
    if (digitalRead(PIN_TOUCH_INT) != LOW) return false;
    uint8_t buf[5] = {0};
    if (Wire.requestFrom(I2C_ADDR_TOUCH, (uint8_t)5) == 5) {
        for (int i = 0; i < 5; i++) buf[i] = Wire.read();
        if (buf[0] == 0x01) {
            x = buf[2];
            y = buf[4];
            return true;
        }
    }
    return false;
}

// =========================================================================
// SERVICOS DE REDE, RADIO E AUDITORIA
// =========================================================================
void triggerWeatherFetch() {
    LocationData loc = locationService.getCurrent(appConfig);
    if (!webPortal.isConnected() || !loc.valid) return;

    busyFetching = true;
    busyLabel = "Atualizando clima...";
    renderCurrentFrame();

    weatherService.fetch(loc.lat, loc.lon);
    lastWeatherTryMs = millis();

    busyFetching = false;
}

void triggerRadarFetch() {
    LocationData loc = locationService.getCurrent(appConfig);
    if (!webPortal.isConnected() || !loc.valid) return;

    busyFetching = true;
    busyLabel = "Varrendo ADS-B...";
    renderCurrentFrame();

    radarService.fetch(loc.lat, loc.lon, appConfig.radarRadiusKm);
    lastRadarTryMs = millis();
    if (selectedAircraftIdx >= radarService.getCount()) {
        selectedAircraftIdx = 0;
    }

    busyFetching = false;
}

bool triggerWifiAuditScan() {
    lastActivityMs = millis();
    busyFetching = true;
    busyLabel = "Varrendo Wi-Fi...";
    renderCurrentFrame();

    bool ok = auditService.scanWifi();
    selectedWifiIdx = 0;

    busyFetching = false;
    renderCurrentFrame();
    return ok;
}

bool triggerBleAuditScan() {
    lastActivityMs = millis();
    busyFetching = true;
    busyLabel = "Varrendo BLE (4s)...";
    renderCurrentFrame();

    bool ok = auditService.scanBle();
    selectedBleIdx = 0;

    busyFetching = false;
    renderCurrentFrame();
    return ok;
}

bool onWebLoraSend(const String &msg, String &errOut) {
    lastActivityMs = millis();
    bool ok = loraService.sendText(msg, rtcTimeStr, errOut);
    if (ok) {
        selectedLoraMsgIdx = 0;
        loraFlashBanner = loraService.isMeshMode() ? "Mesh TX OK!" : "TX enviado!";
        loraFlashUntilMs = millis() + 2200;
    } else {
        loraFlashBanner = "Erro TX LoRa";
        loraFlashUntilMs = millis() + 2500;
    }
    return ok;
}

bool onWebLoraAnnounce(String &errOut) {
    lastActivityMs = millis();
    bool ok = loraService.sendNodeInfo(rtcTimeStr, errOut, true);
    if (ok) {
        selectedLoraMsgIdx = 0;
        loraFlashBanner = "NodeInfo enviado!";
        loraFlashUntilMs = millis() + 2400;
    } else {
        loraFlashBanner = "Erro NodeInfo";
        loraFlashUntilMs = millis() + 2400;
    }
    return ok;
}

void triggerQuickLoraPing() {
    if (!loraService.isReady()) {
        loraFlashBanner = "Reiniciando SX1262...";
        loraFlashUntilMs = millis() + 2000;
        renderCurrentFrame();
        loraService.begin(appConfig.loraMeshMode, appConfig.loraNodeName,
                          appConfig.loraFreqMhz, appConfig.loraSf, appConfig.loraPowerDbm);
        return;
    }

    String pingMsg = "[" + appConfig.loraNodeName + "] PING " + String(rtcTimeStr);
    if (weatherService.getData().valid) {
        pingMsg += " " + String(weatherService.getData().tempC, 0) + "C";
    }

    loraFlashBanner = "Transmitindo PING...";
    loraFlashUntilMs = millis() + 1500;
    renderCurrentFrame();

    String err;
    if (loraService.sendText(pingMsg, rtcTimeStr, err)) {
        selectedLoraMsgIdx = 0;
        loraFlashBanner = "PING enviado!";
        loraFlashUntilMs = millis() + 2200;
    } else {
        loraFlashBanner = "Erro TX LoRa";
        loraFlashUntilMs = millis() + 2500;
    }
}

String buildLiveContext() {
    LocationData loc = locationService.getCurrent(appConfig);
    const WeatherData &w = weatherService.getData();

    String ctx = "Hora local: " + String(rtcTimeStr) + ". ";
    if (loc.valid) {
        ctx += "Localidade: " + loc.label + " (lat " + String(loc.lat, 3) + ", lon " + String(loc.lon, 3) + "). ";
    }
    if (w.valid) {
        ctx += "Clima atual: " + String(w.tempC, 1) + " C, sensacao " + String(w.feelsC, 1) +
               " C, " + String(WeatherService::codeToText(w.code)) +
               ", umidade " + String(w.humidity) + "%, vento " + String(w.windKmh, 0) + " km/h. ";
    }
    if (radarService.isValid()) {
        int n = radarService.getCount();
        ctx += "Radar ADS-B (" + String(radarService.getRadiusKm()) + " km): " + String(n) + " voos";
        int showMax = min(n, 3);
        if (showMax > 0) {
            ctx += " (mais proximos: ";
            for (int i = 0; i < showMax; i++) {
                const AircraftInfo &ac = radarService.getAircraft(i);
                if (i > 0) ctx += "; ";
                ctx += String(ac.callsign) + " a " + String((int)ac.distKm) + " km, " + String(ac.altFt) + " ft";
            }
            ctx += ")";
        }
        ctx += ". ";
    }
    if (loraService.isReady()) {
        ctx += String(loraService.isMeshMode() ? "Meshtastic LongFast" : "LoRa Puro") +
               " em " + String(loraService.getFreqMhz(), 3) + " MHz (ID " + loraService.getNodeIdHex() +
               ", TX " + String(loraService.getTxCount()) + ", RX " + String(loraService.getRxCount()) +
               ", nos conhecidos " + String(loraService.getPeerCount()) + ")";
        LoraMessage lastRx;
        if (loraService.getLastRx(lastRx)) {
            ctx += ", ultima mensagem recebida as " + String(lastRx.timeStr) + ": \"" + lastRx.text + "\"";
        }
        ctx += ". ";
    }
    if (auditService.hasWifiScan()) {
        ctx += "Auditoria Wi-Fi: " + String(auditService.getWifiCount()) + " redes (" +
               String(auditService.getOpenWifiCount()) + " abertas). ";
    }
    if (auditService.hasBleScan()) {
        ctx += "Auditoria BLE: " + String(auditService.getBleCount()) + " dispositivos (" +
               String(auditService.getBleTrackerCount()) + " tags/beacons).";
    }
    return ctx;
}

String onWebChatMessage(const String &prompt) {
    lastActivityMs = millis();
    currentScreen = SCREEN_SOPHIA;
    currentMood = MOOD_THINKING;
    targetEyeX = 0;
    targetEyeY = -4;
    renderCurrentFrame();

    if (!weatherService.getData().valid && webPortal.isConnected()) {
        LocationData loc = locationService.getCurrent(appConfig);
        if (loc.valid) {
            weatherService.fetch(loc.lat, loc.lon);
            lastWeatherTryMs = millis();
        }
    }

    bool ok = false;
    String reply = geminiService.ask(appConfig.geminiKey, appConfig.geminiModel, prompt, buildLiveContext(), ok);

    lastReplyAscii = stripAccents(reply);
    currentMood = ok ? MOOD_SPEAKING : MOOD_CURIOUS;
    moodResetMs = millis() + 10000;
    lastActivityMs = millis();
    renderCurrentFrame();

    return reply;
}

void handleNetworkServices() {
    uint32_t now = millis();

    if (webPortal.consumeNtpTrigger()) {
        configTime(appConfig.tzOffsetHours * 3600L, 0, "a.st1.ntp.br", "pool.ntp.org");
        ntpWaiting = true;
        if (!locationService.hasIpAttempted() && !appConfig.useManualLoc) {
            locationService.fetchByIP();
        }
    }

    if (ntpWaiting) {
        time_t tNow = time(nullptr);
        if (tNow > 1700000000L) {
            struct tm tmNow;
            localtime_r(&tNow, &tmNow);
            writeRTC(tmNow);
            updateRTC();
            ntpWaiting = false;
        }
    }

    if (!webPortal.isConnected()) return;

    bool needWeather = (!weatherService.getData().valid && (lastWeatherTryMs == 0 || now - lastWeatherTryMs > 60000))
                    || (weatherService.getData().valid && now - lastWeatherTryMs > 900000);
    if (needWeather && (currentScreen == SCREEN_WEATHER || lastWeatherTryMs == 0)) {
        triggerWeatherFetch();
    }

    if (currentScreen == SCREEN_RADAR) {
        if (lastRadarTryMs == 0 || now - lastRadarTryMs > 25000) {
            triggerRadarFetch();
        }
    }
}

void handleTouch() {
    int16_t tx = 0, ty = 0;
    bool down = readTouch(tx, ty);
    uint32_t now = millis();

    if (down && !touchWasDown) {
        touchWasDown = true;
        touchDownMs = now;
        lastTouchX = tx;
        lastTouchY = ty;
    } else if (!down && touchWasDown) {
        touchWasDown = false;
        uint32_t dur = now - touchDownMs;
        lastActivityMs = now;

        if (dur < 25) return;

        // Topo (relogio): alterna brilho sem conflitar com as abas da tela NET/BLE
        if (lastTouchY < 54) {
            brightnessIdx = (brightnessIdx + 1) % 3;
            tft.setBrightness(brightnessLevels[brightnessIdx]);
            return;
        }

        // Borda esquerda: tela anterior
        if (lastTouchX < 65) {
            currentScreen = (AppScreen)((currentScreen + SCREEN_COUNT - 1) % SCREEN_COUNT);
            return;
        }

        // Borda direita: proxima tela
        if (lastTouchX > 175) {
            currentScreen = (AppScreen)((currentScreen + 1) % SCREEN_COUNT);
            return;
        }

        // Centro: acao contextual da tela atual
        if (currentScreen == SCREEN_SOPHIA) {
            if (currentMood == MOOD_SPEAKING) {
                currentMood = MOOD_CALM;
                moodResetMs = 0;
            } else if (currentMood == MOOD_SLEEPY) {
                currentMood = MOOD_CURIOUS;
                moodResetMs = now + 3000;
            } else {
                currentMood = MOOD_HAPPY;
                moodResetMs = now + 3500;
            }
            targetEyeX = 0;
            targetEyeY = 0;
        } else if (currentScreen == SCREEN_RADAR) {
            int total = radarService.getCount();
            if (total == 0 || dur >= 700) {
                triggerRadarFetch();
            } else {
                selectedAircraftIdx = (selectedAircraftIdx + 1) % total;
            }
        } else if (currentScreen == SCREEN_WEATHER) {
            triggerWeatherFetch();
        } else if (currentScreen == SCREEN_LORA) {
            int total = loraService.getMessageCount();
            if (dur >= 700) {
                if (total > 1) {
                    selectedLoraMsgIdx = (selectedLoraMsgIdx + 1) % total;
                } else if (loraService.isMeshMode()) {
                    String err;
                    onWebLoraAnnounce(err);
                }
            } else {
                triggerQuickLoraPing();
            }
        } else if (currentScreen == SCREEN_AUDIT) {
            if (dur >= 700) {
                if (auditTab == 0) triggerWifiAuditScan();
                else triggerBleAuditScan();
            } else if (lastTouchY < 82) {
                // Faixa das abas [WI-FI] [BLE]
                auditTab = (lastTouchX < 120) ? 0 : 1;
            } else {
                if (auditTab == 0) {
                    int total = auditService.getWifiCount();
                    if (total == 0) triggerWifiAuditScan();
                    else selectedWifiIdx = (selectedWifiIdx + 1) % total;
                } else {
                    int total = auditService.getBleCount();
                    if (total == 0) triggerBleAuditScan();
                    else selectedBleIdx = (selectedBleIdx + 1) % total;
                }
            }
        } else if (currentScreen == SCREEN_CONFIG) {
            if (webPortal.getState() != NET_PORTAL_AP) {
                webPortal.startAP();
            }
        }
    }
}

// =========================================================================
// MOTOR GRAFICO — HUD, SOPHIA, RADAR, CLIMA, LORA E AUDITORIA NET/BLE
// =========================================================================
uint16_t getMoodColor() {
    switch (currentMood) {
        case MOOD_HAPPY:    return COL_PINK;
        case MOOD_CURIOUS:  return COL_GOLD;
        case MOOD_SLEEPY:   return COL_BLUE;
        case MOOD_THINKING: return COL_PURPLE;
        case MOOD_SPEAKING: return COL_CYAN;
        default:            return COL_CYAN;
    }
}

void updateSophiaAnimation() {
    uint32_t now = millis();

    if (moodResetMs > 0 && now > moodResetMs) {
        currentMood = MOOD_CALM;
        moodResetMs = 0;
    }

    if (currentScreen == SCREEN_SOPHIA && currentMood == MOOD_CALM && (now - lastActivityMs > 45000)) {
        currentMood = MOOD_SLEEPY;
    }

    if (now > nextLookMs) {
        if (currentMood == MOOD_CALM || currentMood == MOOD_CURIOUS) {
            targetEyeX = random(-10, 11);
            targetEyeY = random(-6, 7);
        } else {
            targetEyeX = 0;
            targetEyeY = 2;
        }
        nextLookMs = now + random(1800, 4200);
    }
    eyeOffsetX += (targetEyeX - eyeOffsetX) * 0.14f;
    eyeOffsetY += (targetEyeY - eyeOffsetY) * 0.14f;

    if (!isBlinking && now > nextBlinkMs && currentMood != MOOD_HAPPY && currentMood != MOOD_THINKING) {
        isBlinking = true;
        blinkStartMs = now;
    }
    if (isBlinking && (now - blinkStartMs > 150)) {
        isBlinking = false;
        nextBlinkMs = now + random(2400, 6200);
    }
}

void drawHUD(uint16_t accent) {
    canvas.drawCircle(120, 120, 117, COL_DIM);
    canvas.drawCircle(120, 120, 118, COL_DIM);

    int batAngle = map(batteryPercent, 0, 100, 4, 56);
    uint16_t batCol = (batteryPercent > 25) ? accent : TFT_RED;
    canvas.fillArc(120, 120, 114, 118, 270 - batAngle / 2, 270 + batAngle / 2, batCol);

    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(COL_WHITE, COL_BG);
    canvas.drawString(rtcTimeStr, 120, 24);

    uint16_t netDot = COL_DIM;
    if (webPortal.getState() == NET_CONNECTED)      netDot = COL_GREEN;
    else if (webPortal.getState() == NET_PORTAL_AP) netDot = COL_GOLD;
    canvas.fillCircle(152, 24, 3, netDot);

    uint16_t loraDot = COL_DIM;
    if (loraService.isReady()) {
        loraDot = loraService.isMeshMode() ? COL_CYAN : COL_PINK;
    }
    canvas.fillCircle(88, 24, 3, loraDot);

    int startX = 120 - ((SCREEN_COUNT - 1) * 10) / 2;
    for (int i = 0; i < SCREEN_COUNT; i++) {
        int px = startX + i * 10;
        canvas.fillCircle(px, 214, (i == currentScreen) ? 3 : 2, (i == currentScreen) ? accent : COL_DIM);
    }

    canvas.setTextColor(accent, COL_BG);
    if (currentScreen == SCREEN_LORA && loraService.isMeshMode()) {
        canvas.drawString("MESHTASTIC", 120, 198);
    } else {
        canvas.drawString(SCREEN_NAMES[currentScreen], 120, 198);
    }
}

void drawEye(int cx, int cy, uint16_t accent) {
    if (currentMood == MOOD_HAPPY) {
        canvas.fillArc(cx, cy + 8, 16, 22, 200, 340, accent);
        return;
    }
    if (isBlinking) {
        canvas.fillRoundRect(cx - 22, cy - 2, 44, 5, 2, accent);
        return;
    }

    int eyeH = (currentMood == MOOD_SLEEPY) ? 20 : 46;
    int eyeW = 36;
    int yTop = cy - eyeH / 2;

    canvas.fillRoundRect(cx - eyeW / 2, yTop, eyeW, eyeH, 14, accent);

    if (currentMood != MOOD_SLEEPY) {
        int px = cx + (int)(eyeOffsetX * 0.45f);
        int py = cy + (int)(eyeOffsetY * 0.45f);
        canvas.fillCircle(px, py, 10, COL_BG);
        canvas.fillCircle(px - 4, py - 5, 4, COL_WHITE);
        canvas.fillCircle(px + 4, py + 4, 2, COL_WHITE);
    } else {
        canvas.fillRect(cx - 20, yTop - 6, 40, 10, COL_BG);
    }
}

void drawWrappedSnippet(const String &text, int yStart, uint16_t color, uint16_t bgCol = COL_BG, int maxLines = 3, int maxChars = 22) {
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(color, bgCol);

    int idx = 0;
    for (int line = 0; line < maxLines && idx < (int)text.length(); line++) {
        int end = min((int)text.length(), idx + maxChars);
        if (end < (int)text.length()) {
            int sp = text.lastIndexOf(' ', end);
            if (sp > idx) end = sp;
        }
        String part = text.substring(idx, end);
        part.trim();
        canvas.drawString(part, 120, yStart + line * 16);
        idx = end;
        while (idx < (int)text.length() && text[idx] == ' ') idx++;
    }
}

void drawSophiaScreen() {
    uint16_t accent = getMoodColor();
    float breath = sin(millis() * 0.003f) * 2.5f;

    int faceX = 120 + (int)(eyeOffsetX * 0.5f);
    int faceY = (currentMood == MOOD_SPEAKING) ? 84 : (112 + (int)(eyeOffsetY * 0.5f + breath));

    if (currentMood == MOOD_HAPPY) {
        canvas.fillCircle(faceX - 54, faceY + 22, 9, 0x780F);
        canvas.fillCircle(faceX + 54, faceY + 22, 9, 0x780F);
    }

    drawEye(faceX - 36, faceY - 6, accent);
    drawEye(faceX + 36, faceY - 6, accent);

    int mouthY = faceY + 32;
    if (currentMood == MOOD_THINKING) {
        int dot = (millis() / 250) % 3;
        for (int i = 0; i < 3; i++) {
            canvas.fillCircle(faceX - 16 + i * 16, mouthY, (i == dot) ? 5 : 3, accent);
        }
        canvas.setTextDatum(middle_center);
        canvas.setFont(&fonts::Font2);
        canvas.setTextColor(COL_WHITE, COL_BG);
        canvas.drawString("Pensando...", 120, 174);
    } else if (currentMood == MOOD_SPEAKING) {
        int mouthH = 4 + ((millis() / 110) % 3) * 4;
        canvas.fillRoundRect(faceX - 10, mouthY - mouthH / 2, 20, mouthH, 4, accent);
        drawWrappedSnippet(lastReplyAscii, 134, COL_WHITE);
    } else if (currentMood == MOOD_HAPPY) {
        canvas.fillArc(faceX, mouthY - 8, 13, 18, 25, 155, accent);
    } else if (currentMood == MOOD_CURIOUS) {
        canvas.drawCircle(faceX, mouthY, 7, accent);
        canvas.drawCircle(faceX, mouthY, 6, accent);
    } else if (currentMood == MOOD_SLEEPY) {
        canvas.fillRoundRect(faceX - 8, mouthY, 16, 4, 2, accent);
        int zShift = (millis() / 400) % 3;
        canvas.setFont(&fonts::Font2);
        canvas.setTextColor(COL_BLUE, COL_BG);
        canvas.drawString("z", 172, 74 - zShift * 6);
        canvas.drawString("Z", 184, 62 - zShift * 6);
    } else {
        canvas.fillArc(faceX, mouthY - 12, 13, 16, 45, 135, accent);
    }

    drawHUD(accent);
}

void drawRadarScreen() {
    const int cx = 120;
    const int cy = 114;

    for (int r = 25; r <= 75; r += 25) {
        canvas.drawCircle(cx, cy, r, 0x0320);
    }
    canvas.drawLine(cx - 75, cy, cx + 75, cy, 0x0320);
    canvas.drawLine(cx, cy - 75, cx, cy + 75, 0x0320);

    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font0);
    canvas.setTextColor(0x0540, COL_BG);
    canvas.drawString("N", cx, cy - 68);
    canvas.drawString("O", cx - 68, cy);
    canvas.drawString("L", cx + 68, cy);

    float angle = (millis() % 3200) * (2.0f * PI / 3200.0f);
    int rx = cx + (int)(sinf(angle) * 73);
    int ry = cy - (int)(cosf(angle) * 73);
    canvas.drawLine(cx, cy, rx, ry, 0x05E0);
    canvas.fillCircle(cx, cy, 3, COL_GREEN);

    int n = radarService.getCount();
    if (n > 0 && selectedAircraftIdx >= n) {
        selectedAircraftIdx = 0;
    }
    float maxKm = (float)max(25, radarService.getRadiusKm());

    for (int i = 0; i < n; i++) {
        if (i == selectedAircraftIdx) continue;
        const AircraftInfo &ac = radarService.getAircraft(i);
        float rPx = (ac.distKm / maxKm) * 72.0f;
        float rad = radians(ac.bearingDeg);
        int px = cx + (int)(sinf(rad) * rPx);
        int py = cy - (int)(cosf(rad) * rPx);

        canvas.fillCircle(px, py, 3, COL_CYAN);
        float trk = radians(ac.trackDeg);
        canvas.drawLine(px, py, px + (int)(sinf(trk) * 8), py - (int)(cosf(trk) * 8), COL_CYAN);
    }

    if (n > 0) {
        const AircraftInfo &sel = radarService.getAircraft(selectedAircraftIdx);
        float rPx = (sel.distKm / maxKm) * 72.0f;
        float rad = radians(sel.bearingDeg);
        int px = cx + (int)(sinf(rad) * rPx);
        int py = cy - (int)(cosf(rad) * rPx);

        canvas.fillCircle(px, py, 4, COL_GOLD);
        canvas.drawCircle(px, py, 7, COL_GOLD);
        float trk = radians(sel.trackDeg);
        canvas.drawLine(px, py, px + (int)(sinf(trk) * 10), py - (int)(cosf(trk) * 10), COL_GOLD);
    }

    canvas.setFont(&fonts::Font2);
    if (busyFetching) {
        canvas.fillRoundRect(46, 156, 148, 24, 6, COL_PANEL);
        canvas.setTextColor(COL_GOLD, COL_PANEL);
        canvas.drawString(busyLabel, 120, 168);
    } else if (!radarService.isValid()) {
        canvas.fillRoundRect(42, 156, 156, 24, 6, COL_PANEL);
        canvas.setTextColor(COL_WHITE, COL_PANEL);
        canvas.drawString(radarService.getStatus(), 120, 168);
    } else {
        char topBuf[28];
        if (n > 0) {
            snprintf(topBuf, sizeof(topBuf), "Voo %d/%d | %dkm",
                     selectedAircraftIdx + 1, n, radarService.getRadiusKm());
        } else {
            snprintf(topBuf, sizeof(topBuf), "0 voos | %dkm", radarService.getRadiusKm());
        }
        canvas.setTextColor(COL_GREEN, COL_BG);
        canvas.drawString(topBuf, 120, 52);

        if (n > 0) {
            const AircraftInfo &sel = radarService.getAircraft(selectedAircraftIdx);
            canvas.fillRoundRect(44, 148, 152, 36, 7, COL_PANEL);
            canvas.drawRoundRect(44, 148, 152, 36, 7, 0x04A0);

            char line1[28];
            snprintf(line1, sizeof(line1), "%s  %dkm", sel.callsign, (int)sel.distKm);
            canvas.setTextColor(COL_GOLD, COL_PANEL);
            canvas.drawString(line1, 120, 158);

            char line2[30];
            snprintf(line2, sizeof(line2), "%dft | %dkt", sel.altFt, sel.speedKt);
            canvas.setTextColor(COL_WHITE, COL_PANEL);
            canvas.drawString(line2, 120, 174);
        } else {
            canvas.fillRoundRect(48, 156, 144, 24, 6, COL_PANEL);
            canvas.setTextColor(COL_WHITE, COL_PANEL);
            canvas.drawString("Sem voos no raio", 120, 168);
        }
    }

    drawHUD(COL_GREEN);
}

void drawWeatherIcon(int cx, int cy, int code) {
    if (code == 0) {
        canvas.fillCircle(cx, cy, 13, COL_GOLD);
        for (int a = 0; a < 360; a += 45) {
            float r = radians((float)a);
            canvas.drawLine(cx + (int)(cosf(r) * 16), cy + (int)(sinf(r) * 16),
                            cx + (int)(cosf(r) * 21), cy + (int)(sinf(r) * 21), COL_GOLD);
        }
    } else if (code <= 3) {
        if (code <= 2) canvas.fillCircle(cx - 10, cy - 6, 9, COL_GOLD);
        canvas.fillCircle(cx - 4, cy + 2, 10, COL_WHITE);
        canvas.fillCircle(cx + 8, cy + 3, 9, COL_WHITE);
        canvas.fillRoundRect(cx - 14, cy + 2, 32, 10, 4, COL_WHITE);
    } else {
        canvas.fillCircle(cx - 6, cy - 4, 10, 0xAD55);
        canvas.fillCircle(cx + 6, cy - 3, 9, 0xAD55);
        canvas.fillRoundRect(cx - 16, cy - 4, 32, 10, 4, 0xAD55);
        uint16_t dropCol = (code >= 95) ? COL_GOLD : COL_CYAN;
        canvas.drawLine(cx - 8, cy + 10, cx - 11, cy + 17, dropCol);
        canvas.drawLine(cx,     cy + 10, cx - 3,  cy + 17, dropCol);
        canvas.drawLine(cx + 8, cy + 10, cx + 5,  cy + 17, dropCol);
    }
}

void drawWeatherScreen() {
    LocationData loc = locationService.getCurrent(appConfig);
    const WeatherData &w = weatherService.getData();

    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(COL_GOLD, COL_BG);
    canvas.drawString(stripAccents(loc.label).substring(0, 18), 120, 52);

    if (busyFetching) {
        canvas.setTextColor(COL_WHITE, COL_BG);
        canvas.drawString(busyLabel, 120, 120);
    } else if (!w.valid) {
        canvas.setTextColor(COL_WHITE, COL_BG);
        canvas.drawString(w.statusMsg, 120, 112);
        canvas.setTextColor(COL_DIM, COL_BG);
        canvas.drawString("Toque centro: Atualizar", 120, 140);
    } else {
        drawWeatherIcon(74, 96, w.code);

        char tempStr[12];
        snprintf(tempStr, sizeof(tempStr), "%.1fC", w.tempC);
        canvas.setFont(&fonts::Font4);
        canvas.setTextColor(COL_WHITE, COL_BG);
        canvas.drawString(tempStr, 146, 98);

        canvas.setFont(&fonts::Font2);
        canvas.setTextColor(COL_CYAN, COL_BG);
        canvas.drawString(WeatherService::codeToText(w.code), 120, 134);

        char detStr[32];
        snprintf(detStr, sizeof(detStr), "Sens %.0fC | Umid %d%%", w.feelsC, w.humidity);
        canvas.setTextColor(COL_WHITE, COL_BG);
        canvas.drawString(detStr, 120, 156);

        char windStr[24];
        snprintf(windStr, sizeof(windStr), "Vento %.0f km/h", w.windKmh);
        canvas.setTextColor(COL_DIM, COL_BG);
        canvas.drawString(windStr, 120, 174);
    }

    drawHUD(COL_GOLD);
}

void drawLoraScreen() {
    uint16_t accent = loraService.isMeshMode() ? COL_CYAN : COL_PINK;
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);

    char headBuf[32];
    if (loraService.isMeshMode()) {
        snprintf(headBuf, sizeof(headBuf), "LF %.3fMHz", loraService.getFreqMhz());
    } else {
        snprintf(headBuf, sizeof(headBuf), "%.1fMHz SF%d", loraService.getFreqMhz(), loraService.getSf());
    }
    canvas.setTextColor(accent, COL_BG);
    canvas.drawString(headBuf, 120, 50);

    if (!loraService.isReady()) {
        canvas.fillRoundRect(34, 82, 172, 66, 8, COL_PANEL);
        canvas.drawRoundRect(34, 82, 172, 66, 8, TFT_RED);
        canvas.setTextColor(TFT_RED, COL_PANEL);
        canvas.drawString("SX1262 OFFLINE", 120, 102);
        canvas.setTextColor(COL_WHITE, COL_PANEL);
        canvas.drawString(loraService.getStatus(), 120, 124);
        canvas.setTextColor(COL_DIM, COL_BG);
        canvas.drawString("Toque centro: Tentar", 120, 172);
        drawHUD(TFT_RED);
        return;
    }

    char statBuf[32];
    snprintf(statBuf, sizeof(statBuf), "TX:%lu RX:%lu Pkt:%lu",
             (unsigned long)loraService.getTxCount(),
             (unsigned long)loraService.getRxCount(),
             (unsigned long)loraService.getAirRxCount());
    canvas.setTextColor(COL_GREEN, COL_BG);
    canvas.drawString(statBuf, 120, 68);

    canvas.fillRoundRect(26, 82, 188, 78, 8, COL_PANEL);
    canvas.drawRoundRect(26, 82, 188, 78, 8, accent);

    int total = loraService.getMessageCount();
    if (total > 0) {
        if (selectedLoraMsgIdx >= total) selectedLoraMsgIdx = 0;
        const LoraMessage &m = loraService.getMessage(selectedLoraMsgIdx);

        char tagBuf[32];
        snprintf(tagBuf, sizeof(tagBuf), "%s %d/%d (%s)",
                 m.isTx ? "TX" : "RX", selectedLoraMsgIdx + 1, total, m.timeStr);
        canvas.setTextColor(m.isTx ? COL_PINK : COL_GREEN, COL_PANEL);
        canvas.drawString(tagBuf, 120, 94);

        drawWrappedSnippet(stripAccents(m.text), 112, COL_WHITE, COL_PANEL, 2, 20);

        if (!m.isTx) {
            char sigBuf[32];
            snprintf(sigBuf, sizeof(sigBuf), "RSSI %.0fdBm SNR %.1f", m.rssi, m.snr);
            canvas.setTextColor(COL_GOLD, COL_PANEL);
            canvas.drawString(sigBuf, 120, 148);
        } else {
            canvas.setTextColor(COL_CYAN, COL_PANEL);
            canvas.drawString(loraService.isMeshMode() ? "Canal 0 (LongFast)" : "LoRa Puro TX", 120, 148);
        }
    } else {
        canvas.setTextColor(COL_CYAN, COL_PANEL);
        canvas.drawString(loraService.isMeshMode() ? "Escutando Mesh..." : "Escutando canal...", 120, 108);
        canvas.setTextColor(COL_GOLD, COL_PANEL);
        canvas.drawString("ID " + loraService.getNodeIdHex(), 120, 128);
        canvas.setTextColor(COL_DIM, COL_PANEL);
        canvas.drawString("Nos: " + String(loraService.getPeerCount()), 120, 146);
    }

    if (millis() < loraFlashUntilMs && loraFlashBanner.length() > 0) {
        canvas.setTextColor(COL_GOLD, COL_BG);
        canvas.drawString(loraFlashBanner, 120, 174);
    } else {
        canvas.setTextColor(COL_DIM, COL_BG);
        canvas.drawString("Centro: PING | Seg: Hist", 120, 174);
    }

    drawHUD(accent);
}

void drawAuditScreen() {
    uint16_t accent = (auditTab == 0) ? TFT_RED : COL_BLUE;
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);

    // Resumo no topo (y = 44)
    char topBuf[32];
    if (auditTab == 0) {
        if (auditService.hasWifiScan()) {
            snprintf(topBuf, sizeof(topBuf), "WiFi:%d | Ab:%d",
                     auditService.getWifiCount(), auditService.getOpenWifiCount());
        } else {
            snprintf(topBuf, sizeof(topBuf), "Auditoria Wi-Fi");
        }
    } else {
        if (auditService.hasBleScan()) {
            snprintf(topBuf, sizeof(topBuf), "BLE:%d | Tags:%d",
                     auditService.getBleCount(), auditService.getBleTrackerCount());
        } else {
            snprintf(topBuf, sizeof(topBuf), "Auditoria BLE");
        }
    }
    canvas.setTextColor((auditTab == 0 && auditService.getOpenWifiCount() > 0) ? COL_GOLD : COL_WHITE, COL_BG);
    canvas.drawString(topBuf, 120, 44);

    // Abas tocaveis [WI-FI] [BLE] (y = 57..74, abaixo da faixa de brilho y < 54)
    uint16_t wBg = (auditTab == 0) ? TFT_RED : COL_PANEL;
    uint16_t bBg = (auditTab == 1) ? COL_BLUE : COL_PANEL;
    canvas.fillRoundRect(66, 57, 52, 17, 5, wBg);
    canvas.fillRoundRect(122, 57, 52, 17, 5, bBg);
    canvas.setFont(&fonts::Font0);
    canvas.setTextColor(COL_WHITE, wBg);
    canvas.drawString("WI-FI", 92, 65);
    canvas.setTextColor(COL_WHITE, bBg);
    canvas.drawString("BLE", 148, 65);

    // Estado de varredura em andamento
    if (busyFetching) {
        canvas.fillRoundRect(32, 108, 176, 62, 8, COL_PANEL);
        canvas.drawRoundRect(32, 108, 176, 62, 8, COL_GOLD);
        canvas.setFont(&fonts::Font2);
        canvas.setTextColor(COL_GOLD, COL_PANEL);
        canvas.drawString(busyLabel, 120, 130);
        canvas.setFont(&fonts::Font0);
        canvas.setTextColor(COL_WHITE, COL_PANEL);
        canvas.drawString("Aguarde alguns segundos", 120, 150);
        drawHUD(accent);
        return;
    }

    if (auditTab == 0) {
        // ---- ABA WI-FI ----
        int total = auditService.getWifiCount();
        if (total > 0 && selectedWifiIdx >= total) selectedWifiIdx = 0;

        // Grafico de congestionamento dos canais 1..13 (y = 80..96)
        int selCh = (total > 0) ? auditService.getWifi(selectedWifiIdx).channel : 0;
        int maxCnt = 1;
        for (int ch = 1; ch <= 13; ch++) {
            if (auditService.getChannelCount(ch) > maxCnt) maxCnt = auditService.getChannelCount(ch);
        }
        for (int ch = 1; ch <= 13; ch++) {
            int bx = 44 + (ch - 1) * 12;
            int cnt = auditService.getChannelCount(ch);
            int bh = (cnt > 0) ? max(3, (cnt * 16) / maxCnt) : 2;
            uint16_t bCol = (ch == selCh) ? COL_GOLD : ((cnt >= 3) ? TFT_RED : ((cnt > 0) ? COL_CYAN : COL_DIM));
            canvas.fillRect(bx, 96 - bh, 8, bh, bCol);
        }
        canvas.setFont(&fonts::Font0);
        canvas.setTextColor(COL_MUTED, COL_BG);
        canvas.drawString("1", 48, 101);
        canvas.drawString("6", 108, 101);
        canvas.drawString("11", 168, 101);

        // Cartao ampliado da rede selecionada (y = 108..170, altura 62px)
        canvas.fillRoundRect(28, 108, 184, 62, 8, COL_PANEL);
        canvas.drawRoundRect(28, 108, 184, 62, 8, accent);

        if (total > 0) {
            const WifiAuditEntry &w = auditService.getWifi(selectedWifiIdx);
            canvas.setFont(&fonts::Font2);
            String title = String(selectedWifiIdx + 1) + "/" + String(total) + " " + stripAccents(w.ssid);
            canvas.setTextColor(w.isWeak ? COL_GOLD : COL_WHITE, COL_PANEL);
            canvas.drawString(title.substring(0, 19), 120, 122);

            char det[32];
            snprintf(det, sizeof(det), "Ch%d | %ddBm | %s", w.channel, w.rssi, w.auth);
            canvas.setTextColor(w.isWeak ? TFT_RED : COL_CYAN, COL_PANEL);
            canvas.drawString(det, 120, 141);

            canvas.setFont(&fonts::Font0);
            canvas.setTextColor(COL_MUTED, COL_PANEL);
            canvas.drawString(w.bssid, 120, 159);
        } else {
            canvas.setFont(&fonts::Font2);
            canvas.setTextColor(COL_WHITE, COL_PANEL);
            canvas.drawString("Nenhuma rede lida", 120, 131);
            canvas.setFont(&fonts::Font0);
            canvas.setTextColor(COL_GOLD, COL_PANEL);
            canvas.drawString("Toque centro para varrer", 120, 151);
        }
    } else {
        // ---- ABA BLE ----
        int total = auditService.getBleCount();
        if (total > 0 && selectedBleIdx >= total) selectedBleIdx = 0;

        // Barra de sinal do dispositivo BLE selecionado (y = 83..95)
        canvas.fillRoundRect(44, 83, 152, 12, 4, COL_PANEL);
        if (total > 0) {
            const BleAuditEntry &b = auditService.getBle(selectedBleIdx);
            int pct = constrain(map(b.rssi, -100, -35, 8, 150), 8, 150);
            uint16_t sCol = b.isTracker ? COL_GOLD : ((b.rssi > -65) ? COL_GREEN : COL_CYAN);
            canvas.fillRoundRect(45, 84, pct, 10, 3, sCol);
        }

        // Cartao ampliado do dispositivo selecionado (y = 108..170, altura 62px)
        canvas.fillRoundRect(28, 108, 184, 62, 8, COL_PANEL);
        canvas.drawRoundRect(28, 108, 184, 62, 8, accent);

        if (total > 0) {
            const BleAuditEntry &b = auditService.getBle(selectedBleIdx);
            canvas.setFont(&fonts::Font2);
            String title = String(selectedBleIdx + 1) + "/" + String(total) + " " + stripAccents(b.name);
            canvas.setTextColor(b.isTracker ? COL_GOLD : COL_WHITE, COL_PANEL);
            canvas.drawString(title.substring(0, 19), 120, 122);

            char det[34];
            snprintf(det, sizeof(det), "%s | %ddBm", b.vendor, b.rssi);
            canvas.setTextColor(b.isTracker ? COL_GOLD : COL_CYAN, COL_PANEL);
            canvas.drawString(String(det).substring(0, 21), 120, 141);

            canvas.setFont(&fonts::Font0);
            canvas.setTextColor(COL_MUTED, COL_PANEL);
            canvas.drawString(b.mac, 120, 159);
        } else {
            canvas.setFont(&fonts::Font2);
            canvas.setTextColor(COL_WHITE, COL_PANEL);
            canvas.drawString("Nenhum BLE lido", 120, 131);
            canvas.setFont(&fonts::Font0);
            canvas.setTextColor(COL_GOLD, COL_PANEL);
            canvas.drawString("Toque centro para varrer", 120, 151);
        }
    }

    // Dica inferior compacta com margem limpa entre o cartao (170) e NET/BLE (190)
    canvas.setFont(&fonts::Font0);
    canvas.setTextColor(COL_MUTED, COL_BG);
    canvas.drawString("Toque: Prox | Seg: Scan", 120, 180);

    drawHUD(accent);
}

void drawConfigScreen() {
    LocationData loc = locationService.getCurrent(appConfig);
    uint16_t accent  = (webPortal.getState() == NET_PORTAL_AP) ? COL_GOLD : COL_CYAN;

    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);

    canvas.setTextColor(accent, COL_BG);
    if (webPortal.getState() == NET_PORTAL_AP) {
        canvas.drawString("PORTAL AP ATIVO", 120, 58);
        canvas.setTextColor(COL_WHITE, COL_BG);
        canvas.drawString(webPortal.getApName(), 120, 76);
    } else if (webPortal.isConnected()) {
        canvas.drawString("WI-FI CONECTADO", 120, 58);
        canvas.setTextColor(COL_WHITE, COL_BG);
        canvas.drawString(stripAccents(appConfig.wifiSsid).substring(0, 18), 120, 76);
    } else {
        canvas.drawString("CONECTANDO...", 120, 58);
    }

    canvas.setTextColor(COL_GREEN, COL_BG);
    canvas.drawString(webPortal.getIpString(), 120, 98);

    canvas.setTextColor(COL_WHITE, COL_BG);
    String locLine = String(LocationService::sourceName(loc.source)) + ": " + stripAccents(loc.label).substring(0, 13);
    canvas.drawString(locLine, 120, 120);

    char radLine[28];
    snprintf(radLine, sizeof(radLine), "%s %.3fMHz",
             loraService.isMeshMode() ? "Mesh" : "LoRa",
             loraService.getFreqMhz());
    canvas.drawString(radLine, 120, 138);

    bool hasKey = appConfig.geminiKey.length() > 8;
    canvas.setTextColor(hasKey ? COL_GREEN : COL_GOLD, COL_BG);
    canvas.drawString(hasKey ? "Gemini Key: OK" : "Gemini Key: Vazia", 120, 156);

    canvas.setTextColor(COL_DIM, COL_BG);
    canvas.drawString("Toque centro: Abrir AP", 120, 176);

    drawHUD(accent);
}

void renderCurrentFrame() {
    canvas.fillSprite(COL_BG);

    switch (currentScreen) {
        case SCREEN_SOPHIA:
            drawSophiaScreen();
            break;
        case SCREEN_RADAR:
            drawRadarScreen();
            break;
        case SCREEN_WEATHER:
            drawWeatherScreen();
            break;
        case SCREEN_LORA:
            drawLoraScreen();
            break;
        case SCREEN_AUDIT:
            drawAuditScreen();
            break;
        case SCREEN_CONFIG:
            drawConfigScreen();
            break;
        default:
            break;
    }

    canvas.pushSprite(0, 0);
}

// =========================================================================
// SETUP & LOOP
// =========================================================================
void setup() {
    Serial.begin(115200);
    delay(600);
    Serial.println("\n=== SOPHIA XIAO ROUND — FASE 5 (NET/BLE AUDIT) ===");

    pinMode(PIN_TFT_CS, OUTPUT);  digitalWrite(PIN_TFT_CS, HIGH);
    pinMode(PIN_SD_CS, OUTPUT);   digitalWrite(PIN_SD_CS, HIGH);
    pinMode(PIN_LORA_CS, OUTPUT); digitalWrite(PIN_LORA_CS, HIGH);

    SPI.begin(PIN_SPI_SCK, PIN_SPI_MISO, PIN_SPI_MOSI, -1);

    pinMode(PIN_TOUCH_INT, INPUT_PULLUP);
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
    Wire.setClock(400000);

    tft.init();
    tft.setRotation(0);
    tft.setBrightness(brightnessLevels[brightnessIdx]);

    tft.fillScreen(TFT_NAVY);
    tft.setTextDatum(middle_center);
    tft.setFont(&fonts::Font4);
    tft.setTextColor(TFT_CYAN, TFT_NAVY);
    tft.drawString("SOPHIA F5", 120, 108);
    tft.setFont(&fonts::Font2);
    tft.setTextColor(TFT_WHITE, TFT_NAVY);
    tft.drawString("Mesh + Audit WiFi/BLE", 120, 144);

    canvas.setPsram(true);
    canvas.setColorDepth(16);
    if (canvas.createSprite(240, 240) == nullptr) {
        Serial.println("[ERRO] Falha ao alocar Sprite 240x240!");
        tft.fillScreen(TFT_RED);
        tft.drawString("ERRO SPRITE", 120, 120);
        while (true) { delay(1000); }
    }

    loadAppConfig(appConfig);
    loraService.begin(appConfig.loraMeshMode, appConfig.loraNodeName,
                      appConfig.loraFreqMhz, appConfig.loraSf, appConfig.loraPowerDbm);

    webPortal.begin(
        appConfig,
        locationService,
        weatherService,
        radarService,
        loraService,
        auditService,
        onWebChatMessage,
        triggerRadarFetch,
        onWebLoraSend,
        onWebLoraAnnounce,
        triggerWifiAuditScan,
        triggerBleAuditScan
    );

    updateRTC();
    updateBattery();
    bootAtMs = millis();
    lastActivityMs = bootAtMs;
}

void loop() {
    webPortal.loop();
    handleNetworkServices();

    if (!initialNodeAnnounced && loraService.isReady() && loraService.isMeshMode() && (millis() - bootAtMs > 4000)) {
        initialNodeAnnounced = true;
        String err;
        loraService.sendNodeInfo(rtcTimeStr, err, false);
    }

    if (loraService.loop(rtcTimeStr)) {
        selectedLoraMsgIdx = 0;
        loraFlashBanner = "Nova msg Mesh!";
        loraFlashUntilMs = millis() + 3500;
        lastActivityMs = millis();
        if (currentScreen == SCREEN_SOPHIA && currentMood != MOOD_SPEAKING) {
            currentMood = MOOD_CURIOUS;
            moodResetMs = millis() + 4000;
        }
    }

    handleTouch();
    updateSophiaAnimation();

    if (millis() - lastStatusMs > 2000) {
        lastStatusMs = millis();
        updateRTC();
        updateBattery();
    }

    renderCurrentFrame();
    delay(16);
}