#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <NimBLEDevice.h>

struct WifiAuditEntry {
    char ssid[34]  = {0};
    char bssid[18] = {0};
    int rssi       = -100;
    int channel    = 1;
    char auth[10]  = {0};
    bool isOpen    = false;
    bool isWeak    = false;
};

struct BleAuditEntry {
    char name[28]   = {0};
    char mac[18]    = {0};
    char vendor[18] = {0};
    int rssi        = -100;
    bool isTracker  = false;
};

class AuditService {
public:
    static constexpr int MAX_WIFI = 24;
    static constexpr int MAX_BLE  = 24;

private:
    WifiAuditEntry wifiList[MAX_WIFI];
    BleAuditEntry bleList[MAX_BLE];

    int wifiCount       = 0;
    int openWifiCount   = 0;
    int weakWifiCount   = 0;
    int chCounts[15]    = {0}; // indices 1..14
    bool wifiValid      = false;
    uint32_t wifiScanMs = 0;

    int bleCount        = 0;
    int bleTrackerCount = 0;
    bool bleValid       = false;
    bool bleInited      = false;
    uint32_t bleScanMs  = 0;

    String wifiStatus   = "Aguardando";
    String bleStatus    = "Aguardando";

    static const char* authToStr(wifi_auth_mode_t mode, bool &isOpen, bool &isWeak) {
        isOpen = false;
        isWeak = false;
        switch (mode) {
            case WIFI_AUTH_OPEN:            isOpen = true; isWeak = true; return "OPEN";
            case WIFI_AUTH_WEP:             isWeak = true; return "WEP";
            case WIFI_AUTH_WPA_PSK:         return "WPA";
            case WIFI_AUTH_WPA2_PSK:        return "WPA2";
            case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/2";
            case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-E";
            case WIFI_AUTH_WPA3_PSK:        return "WPA3";
            case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/3";
            default:                        return "OUTRA";
        }
    }

    static const char* companyIdToName(uint16_t cid) {
        switch (cid) {
            case 0x004C: return "Apple";
            case 0x0006: return "Microsoft";
            case 0x0075: return "Samsung";
            case 0x00E0: return "Google";
            case 0x038F: return "Xiaomi";
            case 0x0157: return "Huami/Amazfit";
            case 0x02E5: return "Espressif";
            case 0x0059: return "Nordic";
            case 0x0087: return "Garmin";
            case 0x0057: return "Harman/JBL";
            case 0x000F: return "Broadcom";
            case 0x0046: return "MediaTek";
            case 0x0171: return "Amazon";
            case 0x000A: return "Qualcomm";
            case 0x00D2: return "Dialog";
            case 0x000D: return "Texas Inst";
            case 0x001D: return "Qualcomm";
            default:     return "Generico";
        }
    }

public:
    bool scanWifi() {
        // Se estiver somente em modo AP, habilita AP+STA para varrer sem derrubar o portal
        if (WiFi.getMode() == WIFI_AP) {
            WiFi.mode(WIFI_AP_STA);
            delay(80);
        }

        Serial.println("[AUDIT] Iniciando varredura Wi-Fi 2.4 GHz...");
        int found = WiFi.scanNetworks(false, true, false, 150);
        if (found < 0) {
            wifiStatus = "Erro scan (" + String(found) + ")";
            Serial.printf("[AUDIT] Falha Wi-Fi scan: %d\n", found);
            return false;
        }

        wifiCount     = 0;
        openWifiCount = 0;
        weakWifiCount = 0;
        memset(chCounts, 0, sizeof(chCounts));

        for (int i = 0; i < found; i++) {
            int ch = WiFi.channel(i);
            if (ch >= 1 && ch <= 14) {
                chCounts[ch]++;
            }

            bool isOpen = false;
            bool isWeak = false;
            const char* authStr = authToStr(WiFi.encryptionType(i), isOpen, isWeak);
            if (isOpen) openWifiCount++;
            if (isWeak) weakWifiCount++;

            WifiAuditEntry item;
            String s = WiFi.SSID(i);
            s.trim();
            if (s.length() == 0) s = "<Oculta>";
            strncpy(item.ssid, s.c_str(), sizeof(item.ssid) - 1);

            String b = WiFi.BSSIDstr(i);
            b.toUpperCase();
            strncpy(item.bssid, b.c_str(), sizeof(item.bssid) - 1);

            strncpy(item.auth, authStr, sizeof(item.auth) - 1);
            item.rssi    = WiFi.RSSI(i);
            item.channel = ch;
            item.isOpen  = isOpen;
            item.isWeak  = isWeak;

            if (wifiCount < MAX_WIFI) {
                wifiList[wifiCount++] = item;
            } else {
                // Mantem os sinais mais fortes caso haja mais de MAX_WIFI redes
                int worst = 0;
                for (int k = 1; k < MAX_WIFI; k++) {
                    if (wifiList[k].rssi < wifiList[worst].rssi) worst = k;
                }
                if (item.rssi > wifiList[worst].rssi) {
                    wifiList[worst] = item;
                }
            }
        }

        WiFi.scanDelete();

        // Ordena do sinal mais forte para o mais fraco
        for (int i = 0; i < wifiCount - 1; i++) {
            for (int j = i + 1; j < wifiCount; j++) {
                if (wifiList[j].rssi > wifiList[i].rssi) {
                    WifiAuditEntry tmp = wifiList[i];
                    wifiList[i] = wifiList[j];
                    wifiList[j] = tmp;
                }
            }
        }

        wifiValid  = true;
        wifiScanMs = millis();
        wifiStatus = "OK (" + String(wifiCount) + ")";
        Serial.printf("[AUDIT] Wi-Fi: %d redes (abertas: %d, fracas: %d)\n",
                      wifiCount, openWifiCount, weakWifiCount);
        return true;
    }

    bool scanBle() {
        if (!bleInited) {
            NimBLEDevice::init("");
            bleInited = true;
        }

        Serial.println("[AUDIT] Iniciando varredura BLE (4s)...");
        NimBLEScan* pScan = NimBLEDevice::getScan();
        pScan->setActiveScan(true);
        // Janela 60/100 preserva coexistencia com Wi-Fi e Portal Web
        pScan->setInterval(100);
        pScan->setWindow(60);
        pScan->setDuplicateFilter(true);

        NimBLEScanResults results = pScan->start(4, false);
        int found = results.getCount();

        bleCount        = 0;
        bleTrackerCount = 0;

        for (int i = 0; i < found; i++) {
            NimBLEAdvertisedDevice dev = results.getDevice(i);

            BleAuditEntry item;
            String mac = String(dev.getAddress().toString().c_str());
            mac.toUpperCase();
            strncpy(item.mac, mac.c_str(), sizeof(item.mac) - 1);

            String name = dev.haveName() ? String(dev.getName().c_str()) : "";
            name.trim();
            if (name.length() == 0) name = "Sem nome";
            strncpy(item.name, name.c_str(), sizeof(item.name) - 1);

            item.rssi = dev.getRSSI();

            String vendor = "Desconhecido";
            bool tracker  = false;

            if (dev.haveManufacturerData()) {
                std::string mfg = dev.getManufacturerData();
                if (mfg.size() >= 2) {
                    uint16_t cid = (uint8_t)mfg[0] | ((uint16_t)(uint8_t)mfg[1] << 8);
                    vendor = companyIdToName(cid);
                    if (cid == 0x004C && mfg.size() >= 3) {
                        uint8_t appleType = (uint8_t)mfg[2];
                        if (appleType == 0x12) {
                            vendor  = "Apple FindMy";
                            tracker = true;
                        } else if (appleType == 0x07) {
                            vendor = "Apple Audio";
                        } else if (appleType == 0x10) {
                            vendor = "Apple Nearby";
                        }
                    }
                }
            }

            if (dev.haveServiceUUID()) {
                if (dev.isAdvertisingService(NimBLEUUID((uint16_t)0xFEED))) {
                    vendor  = "Tile Tracker";
                    tracker = true;
                } else if (dev.isAdvertisingService(NimBLEUUID((uint16_t)0xFD5A))) {
                    vendor  = "Samsung Tag";
                    tracker = true;
                } else if (dev.isAdvertisingService(NimBLEUUID((uint16_t)0xFE2C))) {
                    if (vendor == "Desconhecido") vendor = "Google FastPair";
                }
            }

            if (tracker) bleTrackerCount++;
            item.isTracker = tracker;
            strncpy(item.vendor, vendor.c_str(), sizeof(item.vendor) - 1);

            if (bleCount < MAX_BLE) {
                bleList[bleCount++] = item;
            } else {
                int worst = 0;
                for (int k = 1; k < MAX_BLE; k++) {
                    if (bleList[k].rssi < bleList[worst].rssi) worst = k;
                }
                if (item.rssi > bleList[worst].rssi) {
                    bleList[worst] = item;
                }
            }
        }

        pScan->clearResults();

        for (int i = 0; i < bleCount - 1; i++) {
            for (int j = i + 1; j < bleCount; j++) {
                if (bleList[j].rssi > bleList[i].rssi) {
                    BleAuditEntry tmp = bleList[i];
                    bleList[i] = bleList[j];
                    bleList[j] = tmp;
                }
            }
        }

        bleValid  = true;
        bleScanMs = millis();
        bleStatus = "OK (" + String(bleCount) + ")";
        Serial.printf("[AUDIT] BLE: %d dispositivos (trackers/beacons: %d)\n",
                      bleCount, bleTrackerCount);
        return true;
    }

    int getWifiCount() const { return wifiCount; }
    int getOpenWifiCount() const { return openWifiCount; }
    int getWeakWifiCount() const { return weakWifiCount; }
    int getChannelCount(int ch) const { return (ch >= 1 && ch <= 14) ? chCounts[ch] : 0; }
    bool hasWifiScan() const { return wifiValid; }
    uint32_t getWifiScanMs() const { return wifiScanMs; }
    const String& getWifiStatus() const { return wifiStatus; }
    const WifiAuditEntry& getWifi(int idx) const { return wifiList[idx]; }

    int getBleCount() const { return bleCount; }
    int getBleTrackerCount() const { return bleTrackerCount; }
    bool hasBleScan() const { return bleValid; }
    uint32_t getBleScanMs() const { return bleScanMs; }
    const String& getBleStatus() const { return bleStatus; }
    const BleAuditEntry& getBle(int idx) const { return bleList[idx]; }
};