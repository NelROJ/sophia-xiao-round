#pragma once
#include <Arduino.h>
#include <SPI.h>
#include <RadioLib.h>
#include "mbedtls/aes.h"
#include "pins.h"

extern volatile bool g_loraDio1Flag;

static void IRAM_ATTR onLoraDio1ISR() {
    g_loraDio1Flag = true;
}

struct LoraMessage {
    bool isTx       = false;
    char timeStr[8] = "--:--";
    String text     = "";
    float rssi      = 0.0f;
    float snr       = 0.0f;
};

class LoraService {
public:
    static constexpr int MAX_MESSAGES = 12;
    static constexpr int MAX_PEERS    = 16;
    static constexpr int MAX_SEEN     = 16;

private:
    struct PeerEntry {
        uint32_t nodeNum  = 0;
        char shortName[8] = {0};
        char longName[24] = {0};
    };

    struct SeenPacket {
        uint32_t from = 0;
        uint32_t id   = 0;
    };

    static constexpr uint8_t MESH_SYNC_WORD      = 0x2B;
    static constexpr uint8_t MESH_CH_HASH_LF     = 0x08; // XOR("LongFast") ^ XOR(PSK padrao AQ==)
    static constexpr uint32_t MESH_PORT_TEXT     = 1;
    static constexpr uint32_t MESH_PORT_POSITION = 3;
    static constexpr uint32_t MESH_PORT_NODEINFO = 4;
    static constexpr uint32_t MESH_PORT_ROUTING  = 5;
    static constexpr uint32_t MESH_PORT_TELEM    = 67;

    SPISettings spiSettings{2000000, MSBFIRST, SPI_MODE0};
    Module mod{PIN_LORA_CS, PIN_LORA_DIO1, PIN_LORA_RST, PIN_LORA_BUSY, SPI, spiSettings};
    SX1262 radio{&mod};

    LoraMessage history[MAX_MESSAGES];
    PeerEntry peers[MAX_PEERS];
    SeenPacket seen[MAX_SEEN];

    int msgCount         = 0;
    int peerCount        = 0;
    int seenCursor       = 0;
    uint32_t txCount     = 0;
    uint32_t rxCount     = 0;
    uint32_t airRxCount  = 0;

    bool ready           = false;
    bool meshMode        = true;
    String nodeName      = "Sophia-01";
    uint32_t myNodeNum   = 0x50481A01UL;
    uint32_t pktSeq      = 0;

    float activeFreqMhz  = 906.875f;
    int activeSf         = 11;
    int activePowerDbm   = 17;
    String statusMsg     = "Nao iniciado";

    static uint32_t readLE32(const uint8_t *p) {
        return (uint32_t)p[0] |
               ((uint32_t)p[1] << 8) |
               ((uint32_t)p[2] << 16) |
               ((uint32_t)p[3] << 24);
    }

    static void writeLE32(uint8_t *p, uint32_t v) {
        p[0] = (uint8_t)(v & 0xFF);
        p[1] = (uint8_t)((v >> 8) & 0xFF);
        p[2] = (uint8_t)((v >> 16) & 0xFF);
        p[3] = (uint8_t)((v >> 24) & 0xFF);
    }

    static String formatNodeId(uint32_t num) {
        char buf[12];
        snprintf(buf, sizeof(buf), "!%08lx", (unsigned long)num);
        return String(buf);
    }

    static bool pbWriteVarint(uint8_t *buf, size_t &pos, size_t cap, uint32_t val) {
        do {
            if (pos >= cap) return false;
            uint8_t b = (uint8_t)(val & 0x7F);
            val >>= 7;
            if (val != 0) b |= 0x80;
            buf[pos++] = b;
        } while (val != 0);
        return true;
    }

    static bool pbWriteBytes(uint8_t *buf, size_t &pos, size_t cap, uint32_t field, const uint8_t *data, size_t len) {
        if (!pbWriteVarint(buf, pos, cap, (field << 3) | 2)) return false;
        if (!pbWriteVarint(buf, pos, cap, (uint32_t)len)) return false;
        if (pos + len > cap) return false;
        memcpy(buf + pos, data, len);
        pos += len;
        return true;
    }

    static bool pbWriteString(uint8_t *buf, size_t &pos, size_t cap, uint32_t field, const String &s) {
        return pbWriteBytes(buf, pos, cap, field, (const uint8_t*)s.c_str(), s.length());
    }

    static bool pbReadVarint(const uint8_t *buf, size_t len, size_t &pos, uint64_t &out) {
        out = 0;
        int shift = 0;
        while (pos < len && shift < 64) {
            uint8_t b = buf[pos++];
            out |= (uint64_t)(b & 0x7F) << shift;
            if ((b & 0x80) == 0) return true;
            shift += 7;
        }
        return false;
    }

    static void meshAesCtr(uint32_t fromNode, uint32_t packetId, const uint8_t *inBuf, uint8_t *outBuf, size_t len) {
        // Chave publica padrao do Canal 0 Meshtastic (Base64 "AQ==" -> 0x01)
        static const uint8_t MESH_DEFAULT_PSK[16] = {
            0xd4, 0xf1, 0xbb, 0x3a, 0x20, 0x29, 0x07, 0x59,
            0xf0, 0xbc, 0xff, 0xab, 0xcf, 0x4e, 0x69, 0x01
        };

        uint8_t nonce[16];
        memset(nonce, 0, sizeof(nonce));
        writeLE32(nonce, packetId);
        writeLE32(nonce + 8, fromNode);

        mbedtls_aes_context aes;
        mbedtls_aes_init(&aes);
        mbedtls_aes_setkey_enc(&aes, MESH_DEFAULT_PSK, 128);

        size_t ncOff = 0;
        uint8_t streamBlock[16] = {0};
        mbedtls_aes_crypt_ctr(&aes, len, &ncOff, nonce, streamBlock, inBuf, outBuf);
        mbedtls_aes_free(&aes);
    }

    void pushHistory(const LoraMessage &m) {
        int limit = min(msgCount, MAX_MESSAGES - 1);
        for (int i = limit; i > 0; i--) {
            history[i] = history[i - 1];
        }
        history[0] = m;
        if (msgCount < MAX_MESSAGES) {
            msgCount++;
        }
    }

    bool isDuplicate(uint32_t from, uint32_t id) {
        for (int i = 0; i < MAX_SEEN; i++) {
            if (seen[i].from == from && seen[i].id == id) {
                return true;
            }
        }
        seen[seenCursor].from = from;
        seen[seenCursor].id   = id;
        seenCursor = (seenCursor + 1) % MAX_SEEN;
        return false;
    }

    bool upsertPeer(uint32_t nodeNum, const String &shortN, const String &longN) {
        for (int i = 0; i < peerCount; i++) {
            if (peers[i].nodeNum == nodeNum) {
                if (shortN.length() > 0) {
                    strncpy(peers[i].shortName, shortN.c_str(), sizeof(peers[i].shortName) - 1);
                    peers[i].shortName[sizeof(peers[i].shortName) - 1] = '\0';
                }
                if (longN.length() > 0) {
                    strncpy(peers[i].longName, longN.c_str(), sizeof(peers[i].longName) - 1);
                    peers[i].longName[sizeof(peers[i].longName) - 1] = '\0';
                }
                return false;
            }
        }
        if (peerCount < MAX_PEERS) {
            PeerEntry &p = peers[peerCount++];
            p.nodeNum = nodeNum;
            strncpy(p.shortName, shortN.c_str(), sizeof(p.shortName) - 1);
            p.shortName[sizeof(p.shortName) - 1] = '\0';
            strncpy(p.longName, longN.c_str(), sizeof(p.longName) - 1);
            p.longName[sizeof(p.longName) - 1] = '\0';
            return true;
        }
        return false;
    }

    String resolveSenderLabel(uint32_t nodeNum) const {
        for (int i = 0; i < peerCount; i++) {
            if (peers[i].nodeNum == nodeNum) {
                if (strlen(peers[i].shortName) > 0) return String(peers[i].shortName);
                if (strlen(peers[i].longName) > 0)  return String(peers[i].longName);
            }
        }
        return formatNodeId(nodeNum);
    }

    uint32_t nextPacketId() {
        pktSeq++;
        uint32_t rnd = esp_random() & 0x3FFFFFUL;
        uint32_t id  = ((pktSeq & 0x3FFUL) << 22) | rnd;
        return (id == 0) ? 1UL : id;
    }

    bool decodeDataProtobuf(const uint8_t *buf, size_t len, uint32_t &portnum, const uint8_t *&payload, size_t &payloadLen) {
        portnum    = 0;
        payload    = nullptr;
        payloadLen = 0;

        size_t pos = 0;
        while (pos < len) {
            uint64_t tag = 0;
            if (!pbReadVarint(buf, len, pos, tag)) return false;
            uint32_t field = (uint32_t)(tag >> 3);
            uint32_t wire  = (uint32_t)(tag & 0x07);
            if (field == 0) return false;

            if (wire == 0) {
                uint64_t val = 0;
                if (!pbReadVarint(buf, len, pos, val)) return false;
                if (field == 1) portnum = (uint32_t)val;
            } else if (wire == 2) {
                uint64_t l = 0;
                if (!pbReadVarint(buf, len, pos, l)) return false;
                if (pos + l > len) return false;
                if (field == 2) {
                    payload    = buf + pos;
                    payloadLen = (size_t)l;
                }
                pos += (size_t)l;
            } else if (wire == 5) {
                if (pos + 4 > len) return false;
                pos += 4;
            } else if (wire == 1) {
                if (pos + 8 > len) return false;
                pos += 8;
            } else {
                return false;
            }
        }
        return (portnum > 0 && portnum < 512);
    }

    void decodeUserProtobuf(const uint8_t *buf, size_t len, String &longN, String &shortN) {
        size_t pos = 0;
        while (pos < len) {
            uint64_t tag = 0;
            if (!pbReadVarint(buf, len, pos, tag)) break;
            uint32_t field = (uint32_t)(tag >> 3);
            uint32_t wire  = (uint32_t)(tag & 0x07);

            if (wire == 0) {
                uint64_t v = 0;
                if (!pbReadVarint(buf, len, pos, v)) break;
            } else if (wire == 2) {
                uint64_t l = 0;
                if (!pbReadVarint(buf, len, pos, l)) break;
                if (pos + l > len) break;
                if (field == 2) {
                    longN = "";
                    for (size_t i = 0; i < l && i < 23; i++) longN += (char)buf[pos + i];
                } else if (field == 3) {
                    shortN = "";
                    for (size_t i = 0; i < l && i < 7; i++) shortN += (char)buf[pos + i];
                }
                pos += (size_t)l;
            } else if (wire == 5) {
                if (pos + 4 > len) break;
                pos += 4;
            } else if (wire == 1) {
                if (pos + 8 > len) break;
                pos += 8;
            } else {
                break;
            }
        }
    }

    bool transmitMeshtasticData(uint32_t portnum, const uint8_t *payload, size_t payloadLen, String &errOut) {
        uint8_t plain[236];
        size_t plainLen = 0;

        if (!pbWriteVarint(plain, plainLen, sizeof(plain), (1 << 3) | 0) ||
            !pbWriteVarint(plain, plainLen, sizeof(plain), portnum)) {
            errOut = "Erro ao montar Protobuf (portnum).";
            return false;
        }
        if (!pbWriteBytes(plain, plainLen, sizeof(plain), 2, payload, payloadLen)) {
            errOut = "Mensagem muito longa para pacote Meshtastic.";
            return false;
        }

        uint8_t frame[255];
        if (16 + plainLen > sizeof(frame)) {
            errOut = "Pacote excede limite de 255 bytes.";
            return false;
        }

        uint32_t pktId = nextPacketId();
        writeLE32(frame + 0, 0xFFFFFFFFUL);
        writeLE32(frame + 4, myNodeNum);
        writeLE32(frame + 8, pktId);
        frame[12] = 0x63;
        frame[13] = MESH_CH_HASH_LF;
        frame[14] = 0x00;
        frame[15] = 0x00;

        meshAesCtr(myNodeNum, pktId, plain, frame + 16, plainLen);

        radio.clearPacketReceivedAction();
        g_loraDio1Flag = false;

        int state = radio.transmit(frame, 16 + plainLen);

        g_loraDio1Flag = false;
        radio.setPacketReceivedAction(onLoraDio1ISR);
        radio.startReceive();

        if (state != RADIOLIB_ERR_NONE) {
            errOut = "Falha TX Meshtastic (codigo " + String(state) + ")";
            statusMsg = "Erro TX (" + String(state) + ")";
            Serial.printf("[MESH TX] %s\n", errOut.c_str());
            return false;
        }

        txCount++;
        statusMsg = "Mesh TX OK";
        return true;
    }

    bool handleMeshtasticRx(const uint8_t *raw, size_t len, float rssi, float snr, const char* currentTimeStr) {
        if (len <= 16) {
            return false;
        }

        uint32_t toNode   = readLE32(raw + 0);
        uint32_t fromNode = readLE32(raw + 4);
        uint32_t pktId    = readLE32(raw + 8);
        uint8_t chHash    = raw[13];

        if (fromNode == myNodeNum) {
            return false;
        }
        if (isDuplicate(fromNode, pktId)) {
            return false;
        }

        airRxCount++;

        if (chHash != MESH_CH_HASH_LF) {
            Serial.printf("[MESH RX] Outro canal (hash=0x%02X) de %s | RSSI=%.1f SNR=%.1f\n",
                          chHash, formatNodeId(fromNode).c_str(), rssi, snr);
            statusMsg = "Outro canal";
            return false;
        }

        size_t encLen = len - 16;
        uint8_t plain[240];
        meshAesCtr(fromNode, pktId, raw + 16, plain, encLen);

        uint32_t portnum = 0;
        const uint8_t *payload = nullptr;
        size_t payloadLen = 0;

        if (!decodeDataProtobuf(plain, encLen, portnum, payload, payloadLen)) {
            Serial.printf("[MESH RX] Chave diferente/PKC de %s (to=%s) | RSSI=%.1f\n",
                          formatNodeId(fromNode).c_str(), formatNodeId(toNode).c_str(), rssi);
            statusMsg = "Pkt cifrado";
            return false;
        }

        if (portnum == MESH_PORT_TEXT && payload != nullptr && payloadLen > 0) {
            String txt;
            txt.reserve(payloadLen + 1);
            for (size_t i = 0; i < payloadLen; i++) {
                uint8_t b = payload[i];
                if (b == '\r' || b == '\n' || b == '\t') txt += ' ';
                else if (b >= 32) txt += (char)b;
            }
            txt.trim();
            if (txt.length() == 0) return false;

            String sender = resolveSenderLabel(fromNode);
            LoraMessage msg;
            msg.isTx = false;
            strncpy(msg.timeStr, currentTimeStr, sizeof(msg.timeStr) - 1);
            msg.timeStr[sizeof(msg.timeStr) - 1] = '\0';
            msg.text = "[" + sender + "] " + txt;
            msg.rssi = rssi;
            msg.snr  = snr;

            pushHistory(msg);
            rxCount++;
            statusMsg = "Mesh RX OK";
            Serial.printf("[MESH TEXT] %s: '%s' | RSSI=%.1f dBm | SNR=%.1f dB\n",
                          sender.c_str(), txt.c_str(), rssi, snr);
            return true;
        }

        if (portnum == MESH_PORT_NODEINFO && payload != nullptr && payloadLen > 0) {
            String longN, shortN;
            decodeUserProtobuf(payload, payloadLen, longN, shortN);
            bool isNew = upsertPeer(fromNode, shortN, longN);
            Serial.printf("[MESH NODE] %s -> %s (%s) | RSSI=%.1f SNR=%.1f\n",
                          formatNodeId(fromNode).c_str(), longN.c_str(), shortN.c_str(), rssi, snr);
            statusMsg = "No ouvido";

            if (isNew) {
                LoraMessage msg;
                msg.isTx = false;
                strncpy(msg.timeStr, currentTimeStr, sizeof(msg.timeStr) - 1);
                msg.timeStr[sizeof(msg.timeStr) - 1] = '\0';
                String label = longN.length() > 0 ? longN : formatNodeId(fromNode);
                if (shortN.length() > 0) label += " (" + shortN + ")";
                msg.text = "No descoberto: " + label;
                msg.rssi = rssi;
                msg.snr  = snr;
                pushHistory(msg);
                return true;
            }
            return false;
        }

        Serial.printf("[MESH RX] %s port=%lu (%u B) | RSSI=%.1f SNR=%.1f\n",
                      resolveSenderLabel(fromNode).c_str(), (unsigned long)portnum,
                      (unsigned)payloadLen, rssi, snr);
        statusMsg = "Mesh Pkt #" + String(airRxCount);
        return false;
    }

public:
    bool begin(bool enableMesh, const String &name, float freqMhz, int sf, int powerDbm) {
        ready          = false;
        meshMode       = enableMesh;
        nodeName       = name.length() > 0 ? name : "Sophia-01";
        activeFreqMhz  = freqMhz;
        activeSf       = meshMode ? 11 : constrain(sf, 7, 12);
        activePowerDbm = constrain(powerDbm, 2, 22);
        g_loraDio1Flag = false;

        uint64_t mac = ESP.getEfuseMac();
        myNodeNum = (uint32_t)(((mac >> 16) ^ (mac & 0xFFFFFFFFULL)) & 0xFFFFFFFFUL);
        if (myNodeNum == 0 || myNodeNum == 0xFFFFFFFFUL) {
            myNodeNum = 0x50481A01UL;
        }
        pktSeq = esp_random() & 0x3FFUL;

        radio.setRfSwitchPins(PIN_LORA_RXEN, RADIOLIB_NC);

        float bw       = meshMode ? 250.0f : 125.0f;
        uint8_t cr     = meshMode ? 5 : 7;
        uint8_t sw     = meshMode ? MESH_SYNC_WORD : 0x12;
        uint16_t pream = meshMode ? 16 : 8;

        int state = radio.begin(
            activeFreqMhz,
            bw,
            (uint8_t)activeSf,
            cr,
            sw,
            (int8_t)activePowerDbm,
            pream,
            1.8f,
            false
        );

        if (state != RADIOLIB_ERR_NONE) {
            statusMsg = "Erro SX1262 (" + String(state) + ")";
            Serial.printf("[LORA] Falha ao iniciar: %s\n", statusMsg.c_str());
            return false;
        }

        radio.setDio2AsRfSwitch(true);
        radio.setCurrentLimit(140.0f);
        radio.setRxBoostedGainMode(true);
        radio.setPacketReceivedAction(onLoraDio1ISR);

        state = radio.startReceive();
        if (state != RADIOLIB_ERR_NONE) {
            statusMsg = "Erro RX (" + String(state) + ")";
            Serial.printf("[LORA] Falha ao entrar em RX: %s\n", statusMsg.c_str());
            return false;
        }

        ready = true;
        statusMsg = meshMode ? "Mesh RX OK" : "RX Ativo";
        Serial.printf("[LORA] SX1262 OK! Modo=%s | ID=%s | %.3f MHz | BW=%.0f | SF%d | CR 4/%u | SW=0x%02X | %d dBm\n",
                      meshMode ? "MESHTASTIC(LongFast)" : "LORA_PURO",
                      formatNodeId(myNodeNum).c_str(),
                      activeFreqMhz, bw, activeSf, cr, sw, activePowerDbm);
        return true;
    }

    bool loop(const char* currentTimeStr) {
        if (!ready || !g_loraDio1Flag) {
            return false;
        }
        g_loraDio1Flag = false;

        size_t pktLen = radio.getPacketLength();
        if (pktLen == 0 || pktLen > 255) {
            radio.startReceive();
            return false;
        }

        uint8_t raw[256];
        int state  = radio.readData(raw, pktLen);
        float rssi = radio.getRSSI();
        float snr  = radio.getSNR();

        radio.startReceive();

        if (state == RADIOLIB_ERR_CRC_MISMATCH) {
            Serial.println("[LORA RX] Pacote descartado (CRC invalido).");
            statusMsg = "CRC invalido";
            return false;
        }
        if (state != RADIOLIB_ERR_NONE) {
            Serial.printf("[LORA RX] Erro leitura: %d\n", state);
            return false;
        }

        if (meshMode) {
            return handleMeshtasticRx(raw, pktLen, rssi, snr, currentTimeStr);
        }

        airRxCount++;
        String payload;
        payload.reserve(pktLen + 1);
        for (size_t i = 0; i < pktLen; i++) {
            if (raw[i] >= 32) payload += (char)raw[i];
        }
        payload.trim();
        if (payload.length() == 0) payload = "(pacote vazio)";

        LoraMessage msg;
        msg.isTx = false;
        strncpy(msg.timeStr, currentTimeStr, sizeof(msg.timeStr) - 1);
        msg.timeStr[sizeof(msg.timeStr) - 1] = '\0';
        msg.text = payload;
        msg.rssi = rssi;
        msg.snr  = snr;

        pushHistory(msg);
        rxCount++;
        statusMsg = "RX OK";
        Serial.printf("[LORA RX] '%s' | RSSI=%.1f dBm | SNR=%.1f dB\n", payload.c_str(), rssi, snr);
        return true;
    }

    bool sendText(const String &rawText, const char* currentTimeStr, String &errOut) {
        errOut = "";
        if (!ready) {
            errOut = "Radio LoRa nao inicializado (" + statusMsg + ").";
            return false;
        }

        String text = rawText;
        text.trim();
        if (text.length() == 0) {
            errOut = "Digite uma mensagem para transmitir.";
            return false;
        }
        if (text.length() > 180) {
            text = text.substring(0, 180);
        }

        if (meshMode) {
            if (!transmitMeshtasticData(MESH_PORT_TEXT, (const uint8_t*)text.c_str(), text.length(), errOut)) {
                return false;
            }
        } else {
            radio.clearPacketReceivedAction();
            g_loraDio1Flag = false;

            int state = radio.transmit((uint8_t*)text.c_str(), text.length());

            g_loraDio1Flag = false;
            radio.setPacketReceivedAction(onLoraDio1ISR);
            radio.startReceive();

            if (state != RADIOLIB_ERR_NONE) {
                errOut = "Falha TX LoRa (codigo " + String(state) + ")";
                statusMsg = "Erro TX (" + String(state) + ")";
                return false;
            }
            txCount++;
            statusMsg = "TX OK";
        }

        LoraMessage msg;
        msg.isTx = true;
        strncpy(msg.timeStr, currentTimeStr, sizeof(msg.timeStr) - 1);
        msg.timeStr[sizeof(msg.timeStr) - 1] = '\0';
        msg.text = text;
        msg.rssi = 0.0f;
        msg.snr  = 0.0f;

        pushHistory(msg);
        Serial.printf("[%s TX] Enviado: '%s'\n", meshMode ? "MESH" : "LORA", text.c_str());
        return true;
    }

    bool sendNodeInfo(const char* currentTimeStr, String &errOut, bool logToHistory = true) {
        errOut = "";
        if (!ready) {
            errOut = "Radio SX1262 offline.";
            return false;
        }
        if (!meshMode) {
            errOut = "Anuncio NodeInfo disponivel apenas no modo Meshtastic.";
            return false;
        }

        String shortN = nodeName;
        shortN.toUpperCase();
        if (shortN.length() > 4) shortN = shortN.substring(0, 4);

        uint8_t userPb[96];
        size_t uLen = 0;
        String idStr = formatNodeId(myNodeNum);

        pbWriteString(userPb, uLen, sizeof(userPb), 1, idStr);
        pbWriteString(userPb, uLen, sizeof(userPb), 2, nodeName);
        pbWriteString(userPb, uLen, sizeof(userPb), 3, shortN);
        pbWriteVarint(userPb, uLen, sizeof(userPb), (5 << 3) | 0);
        pbWriteVarint(userPb, uLen, sizeof(userPb), 43);

        if (!transmitMeshtasticData(MESH_PORT_NODEINFO, userPb, uLen, errOut)) {
            return false;
        }

        Serial.printf("[MESH NODEINFO] Anunciado: %s (%s / %s)\n", nodeName.c_str(), shortN.c_str(), idStr.c_str());

        if (logToHistory) {
            LoraMessage msg;
            msg.isTx = true;
            strncpy(msg.timeStr, currentTimeStr, sizeof(msg.timeStr) - 1);
            msg.timeStr[sizeof(msg.timeStr) - 1] = '\0';
            msg.text = "NodeInfo: " + nodeName + " (" + shortN + ")";
            pushHistory(msg);
        }
        return true;
    }

    bool isReady() const { return ready; }
    bool isMeshMode() const { return meshMode; }
    const String& getStatus() const { return statusMsg; }
    float getFreqMhz() const { return activeFreqMhz; }
    int getSf() const { return activeSf; }
    int getPowerDbm() const { return activePowerDbm; }
    String getNodeIdHex() const { return formatNodeId(myNodeNum); }
    uint32_t getTxCount() const { return txCount; }
    uint32_t getRxCount() const { return rxCount; }
    uint32_t getAirRxCount() const { return airRxCount; }
    int getPeerCount() const { return peerCount; }
    int getMessageCount() const { return msgCount; }
    const LoraMessage& getMessage(int idx) const { return history[idx]; }

    bool getLastRx(LoraMessage &out) const {
        for (int i = 0; i < msgCount; i++) {
            if (!history[i].isTx) {
                out = history[i];
                return true;
            }
        }
        return false;
    }
};