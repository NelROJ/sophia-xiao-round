#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <time.h>
#include "pins.h"
#include "display_config.h"
#include "app_config.h"
#include "location_service.h"
#include "web_portal.h"

// =========================================================================
// OBJETOS GLOBAIS
// =========================================================================
LGFX tft;
LGFX_Sprite canvas(&tft);

AppConfig appConfig;
LocationService locationService;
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
    MOOD_SLEEPY
};

const char* SCREEN_NAMES[SCREEN_COUNT] = {
    "SOPHIA", "RADAR", "CLIMA", "LORA", "NET/BLE", "CONFIG"
};

// Paleta RGB565
constexpr uint16_t COL_BG      = 0x0841;
constexpr uint16_t COL_CYAN    = 0x07FF;
constexpr uint16_t COL_PINK    = 0xF81F;
constexpr uint16_t COL_GOLD    = 0xFEA0;
constexpr uint16_t COL_BLUE    = 0x3A5F;
constexpr uint16_t COL_GREEN   = 0x07E8;
constexpr uint16_t COL_DIM     = 0x31A6;
constexpr uint16_t COL_WHITE   = 0xFFFF;

AppScreen currentScreen = SCREEN_SOPHIA;
SophiaMood currentMood  = MOOD_CALM;

uint8_t brightnessLevels[3] = {240, 140, 55};
uint8_t brightnessIdx = 0;

// Animação da Sophia
float eyeOffsetX = 0.0f, eyeOffsetY = 0.0f;
float targetEyeX = 0.0f, targetEyeY = 0.0f;
uint32_t nextLookMs     = 0;
uint32_t nextBlinkMs    = 2500;
uint32_t blinkStartMs   = 0;
bool isBlinking         = false;
uint32_t moodResetMs    = 0;
uint32_t lastActivityMs = 0;

// Toque capacitivo
bool touchWasDown     = false;
uint32_t touchDownMs  = 0;
int16_t lastTouchX    = 120;
int16_t lastTouchY    = 120;

// Bateria, RTC e NTP
float batteryVolts    = 0.0f;
int batteryPercent    = 100;
char rtcTimeStr[8]    = "--:--";
uint32_t lastStatusMs = 0;
bool ntpWaiting       = false;

// =========================================================================
// HARDWARE: RTC (PCF8563), BATERIA E TOQUE
// =========================================================================
static uint8_t bcdToDec(uint8_t val) {
    return ((val >> 4) * 10) + (val & 0x0F);
}

static uint8_t decToBcd(uint8_t val) {
    return ((val / 10) << 4) | (val % 10);
}

void writeRTC(const struct tm &t) {
    Wire.beginTransmission(I2C_ADDR_RTC);
    Wire.write(0x02);
    Wire.write(decToBcd(t.tm_sec) & 0x7F); // Limpa bit VL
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

void handleNetworkServices() {
    if (webPortal.consumeNtpTrigger()) {
        // Inicia sincronização NTP não bloqueante
        configTime(appConfig.tzOffsetHours * 3600L, 0, "a.st1.ntp.br", "pool.ntp.org");
        ntpWaiting = true;
        Serial.println("[NTP] Aguardando sincronizacao de horario...");

        // Busca geolocalização por IP caso ainda não tenha sido feita
        if (!locationService.hasIpAttempted()) {
            locationService.fetchByIP();
        }
    }

    if (ntpWaiting) {
        time_t now = time(nullptr);
        if (now > 1700000000L) {
            struct tm tmNow;
            localtime_r(&now, &tmNow);
            writeRTC(tmNow);
            updateRTC();
            ntpWaiting = false;
            Serial.printf("[RTC] Horario atualizado via NTP: %02d:%02d\n", tmNow.tm_hour, tmNow.tm_min);
        }
    }
}

void updateBattery() {
    uint32_t sumMv = 0;
    for (int i = 0; i < 8; i++) {
        sumMv += analogReadMilliVolts(PIN_BAT_ADC);
    }
    batteryVolts = (sumMv / 8.0f) * 2.0f / 1000.0f;
    float pct = (batteryVolts - 3.30f) / (4.20f - 3.30f) * 100.0f;
    batteryPercent = constrain((int)pct, 0, 100);
}

bool readTouch(int16_t &x, int16_t &y) {
    if (digitalRead(PIN_TOUCH_INT) != LOW) {
        return false;
    }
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

        // Topo: alterna brilho
        if (lastTouchY < 60) {
            brightnessIdx = (brightnessIdx + 1) % 3;
            tft.setBrightness(brightnessLevels[brightnessIdx]);
            return;
        }

        // Borda esquerda: tela anterior
        if (lastTouchX < 65) {
            currentScreen = (AppScreen)((currentScreen + SCREEN_COUNT - 1) % SCREEN_COUNT);
            return;
        }

        // Borda direita: próxima tela
        if (lastTouchX > 175) {
            currentScreen = (AppScreen)((currentScreen + 1) % SCREEN_COUNT);
            return;
        }

        // Centro: ação da tela atual
        if (currentScreen == SCREEN_SOPHIA) {
            if (currentMood == MOOD_SLEEPY) {
                currentMood = MOOD_CURIOUS;
                moodResetMs = now + 3000;
            } else {
                currentMood = MOOD_HAPPY;
                moodResetMs = now + 3500;
            }
            targetEyeX = 0;
            targetEyeY = 0;
        } else if (currentScreen == SCREEN_CONFIG) {
            // Força abertura do portal Sophia-Setup sob demanda
            if (webPortal.getState() != NET_PORTAL_AP) {
                webPortal.startAP();
            }
        }
    }
}

// =========================================================================
// MOTOR DE EXPRESSÕES DA SOPHIA
// =========================================================================
uint16_t getMoodColor() {
    switch (currentMood) {
        case MOOD_HAPPY:   return COL_PINK;
        case MOOD_CURIOUS: return COL_GOLD;
        case MOOD_SLEEPY:  return COL_BLUE;
        default:           return COL_CYAN;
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

    if (!isBlinking && now > nextBlinkMs && currentMood != MOOD_HAPPY) {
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

    // Arco de bateria no topo
    int batAngle = map(batteryPercent, 0, 100, 4, 56);
    uint16_t batCol = (batteryPercent > 25) ? accent : TFT_RED;
    canvas.fillArc(120, 120, 114, 118, 270 - batAngle / 2, 270 + batAngle / 2, batCol);

    // Relógio RTC + indicador de rede (verde=Wi-Fi, dourado=Portal AP, cinza=conectando)
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(COL_WHITE, COL_BG);
    canvas.drawString(rtcTimeStr, 120, 24);

    uint16_t netDot = COL_DIM;
    if (webPortal.getState() == NET_CONNECTED)      netDot = COL_GREEN;
    else if (webPortal.getState() == NET_PORTAL_AP) netDot = COL_GOLD;
    canvas.fillCircle(152, 24, 3, netDot);

    // Bolinhas de navegação
    int startX = 120 - ((SCREEN_COUNT - 1) * 10) / 2;
    for (int i = 0; i < SCREEN_COUNT; i++) {
        int px = startX + i * 10;
        canvas.fillCircle(px, 214, (i == currentScreen) ? 3 : 2, (i == currentScreen) ? accent : COL_DIM);
    }

    canvas.setTextColor(accent, COL_BG);
    canvas.drawString(SCREEN_NAMES[currentScreen], 120, 198);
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

    int eyeH = (currentMood == MOOD_SLEEPY) ? 20 : 48;
    int eyeW = 38;
    int yTop = cy - eyeH / 2;

    canvas.fillRoundRect(cx - eyeW / 2, yTop, eyeW, eyeH, 14, accent);

    if (currentMood != MOOD_SLEEPY) {
        int px = cx + (int)(eyeOffsetX * 0.45f);
        int py = cy + (int)(eyeOffsetY * 0.45f);
        canvas.fillCircle(px, py, 11, COL_BG);
        canvas.fillCircle(px - 4, py - 5, 4, COL_WHITE);
        canvas.fillCircle(px + 4, py + 4, 2, COL_WHITE);
    } else {
        canvas.fillRect(cx - 22, yTop - 6, 44, 10, COL_BG);
    }
}

void drawSophiaScreen() {
    uint16_t accent = getMoodColor();
    float breath = sin(millis() * 0.003f) * 3.0f;

    int faceX = 120 + (int)(eyeOffsetX * 0.6f);
    int faceY = 112 + (int)(eyeOffsetY * 0.6f + breath);

    if (currentMood == MOOD_HAPPY) {
        canvas.fillCircle(faceX - 54, faceY + 22, 9, 0x780F);
        canvas.fillCircle(faceX + 54, faceY + 22, 9, 0x780F);
    }

    drawEye(faceX - 38, faceY - 6, accent);
    drawEye(faceX + 38, faceY - 6, accent);

    int mouthY = faceY + 34;
    if (currentMood == MOOD_HAPPY) {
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

void drawRadarPlaceholder() {
    for (int r = 28; r <= 84; r += 28) {
        canvas.drawCircle(120, 120, r, 0x0320);
    }
    canvas.drawLine(36, 120, 204, 120, 0x0320);
    canvas.drawLine(120, 36, 120, 204, 0x0320);

    float angle = (millis() % 3000) * (2.0f * PI / 3000.0f);
    int rx = 120 + (int)(cos(angle) * 82);
    int ry = 120 + (int)(sin(angle) * 82);
    canvas.drawLine(120, 120, rx, ry, COL_GREEN);
    canvas.fillCircle(120, 120, 3, COL_GREEN);

    LocationData loc = locationService.getCurrent(appConfig);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(COL_WHITE, COL_BG);
    if (loc.valid) {
        char coordBuf[28];
        snprintf(coordBuf, sizeof(coordBuf), "%.2f, %.2f", loc.lat, loc.lon);
        canvas.drawString(coordBuf, 120, 168);
    } else {
        canvas.drawString("ADS-B (FASE 3)", 120, 168);
    }
    drawHUD(COL_GREEN);
}

void drawWeatherPlaceholder() {
    LocationData loc = locationService.getCurrent(appConfig);
    canvas.drawCircle(120, 114, 48, COL_GOLD);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(COL_WHITE, COL_BG);
    canvas.drawString("CLIMA", 120, 98);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(COL_GOLD, COL_BG);
    canvas.drawString(loc.valid ? loc.label : "Open-Meteo (F3)", 120, 128);
    drawHUD(COL_GOLD);
}

void drawModulePlaceholder(const char* title, const char* subtitle, uint16_t accent) {
    canvas.drawCircle(120, 114, 46, accent);
    canvas.drawCircle(120, 114, 45, accent);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(COL_WHITE, COL_BG);
    canvas.drawString(title, 120, 104);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(accent, COL_BG);
    canvas.drawString(subtitle, 120, 132);
    drawHUD(accent);
}

void drawConfigScreen() {
    LocationData loc = locationService.getCurrent(appConfig);
    uint16_t accent  = (webPortal.getState() == NET_PORTAL_AP) ? COL_GOLD : COL_CYAN;

    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);

    // Status da rede e IP
    canvas.setTextColor(accent, COL_BG);
    if (webPortal.getState() == NET_PORTAL_AP) {
        canvas.drawString("PORTAL AP ATIVO", 120, 62);
        canvas.setTextColor(COL_WHITE, COL_BG);
        canvas.drawString(webPortal.getApName(), 120, 82);
    } else if (webPortal.isConnected()) {
        canvas.drawString("WI-FI CONECTADO", 120, 62);
        canvas.setTextColor(COL_WHITE, COL_BG);
        canvas.drawString(appConfig.wifiSsid.substring(0, 18), 120, 82);
    } else {
        canvas.drawString("CONECTANDO...", 120, 62);
    }

    canvas.setTextColor(COL_GREEN, COL_BG);
    canvas.drawString(webPortal.getIpString(), 120, 104);

    // Localização e Chave Gemini
    canvas.setTextColor(COL_WHITE, COL_BG);
    String locLine = String(LocationService::sourceName(loc.source)) + ": " + loc.label.substring(0, 13);
    canvas.drawString(locLine, 120, 128);

    bool hasKey = appConfig.geminiKey.length() > 8;
    canvas.setTextColor(hasKey ? COL_GREEN : COL_GOLD, COL_BG);
    canvas.drawString(hasKey ? "Gemini Key: OK" : "Gemini Key: Vazia", 120, 148);

    canvas.setTextColor(COL_DIM, COL_BG);
    canvas.drawString("Toque centro: Abrir AP", 120, 172);

    drawHUD(accent);
}

// =========================================================================
// SETUP & LOOP
// =========================================================================
void setup() {
    Serial.begin(115200);
    delay(600);
    Serial.println("\n=== SOPHIA XIAO ROUND — FASE 2 ===");

    pinMode(PIN_SD_CS, OUTPUT);
    digitalWrite(PIN_SD_CS, HIGH);
    pinMode(PIN_LORA_CS, OUTPUT);
    digitalWrite(PIN_LORA_CS, HIGH);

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
    tft.drawString("SOPHIA F2", 120, 110);
    tft.setFont(&fonts::Font2);
    tft.setTextColor(TFT_WHITE, TFT_NAVY);
    tft.drawString("Carregando rede...", 120, 145);

    canvas.setPsram(true);
    canvas.setColorDepth(16);
    if (canvas.createSprite(240, 240) == nullptr) {
        Serial.println("[ERRO] Falha ao alocar Sprite 240x240!");
        tft.fillScreen(TFT_RED);
        tft.drawString("ERRO SPRITE", 120, 120);
        while (true) { delay(1000); }
    }

    // Carrega configurações da NVS e inicia Wi-Fi / Portal Web
    loadAppConfig(appConfig);
    webPortal.begin(appConfig, locationService);

    updateRTC();
    updateBattery();
    lastActivityMs = millis();
}

void loop() {
    webPortal.loop();
    handleNetworkServices();
    handleTouch();
    updateSophiaAnimation();

    if (millis() - lastStatusMs > 2000) {
        lastStatusMs = millis();
        updateRTC();
        updateBattery();
    }

    canvas.fillSprite(COL_BG);

    switch (currentScreen) {
        case SCREEN_SOPHIA:
            drawSophiaScreen();
            break;
        case SCREEN_RADAR:
            drawRadarPlaceholder();
            break;
        case SCREEN_WEATHER:
            drawWeatherPlaceholder();
            break;
        case SCREEN_LORA:
            drawModulePlaceholder("LORA", "SX1262 (Fase 4)", COL_PINK);
            break;
        case SCREEN_AUDIT:
            drawModulePlaceholder("AUDIT", "Wi-Fi/BLE (Fase 5)", TFT_RED);
            break;
        case SCREEN_CONFIG:
            drawConfigScreen();
            break;
        default:
            break;
    }

    canvas.pushSprite(0, 0);
    delay(16);
}