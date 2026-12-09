#pragma once
#include <Arduino.h>

// =========================================================================
// MAPEAMENTO DE PINOS — XIAO ESP32S3 + Round Display + Wio-SX1262 (B2B)
// =========================================================================

// Round Display (GC9A01 + Backlight + microSD + Bateria)
constexpr int PIN_BAT_ADC   = 1;   // D0 (Chave KE1 em ON)
constexpr int PIN_TFT_CS    = 2;   // D1
constexpr int PIN_SD_CS     = 3;   // D2
constexpr int PIN_TFT_DC    = 4;   // D3
constexpr int PIN_I2C_SDA   = 5;   // D4 (Touch CHSC6X + RTC PCF8563 + futuro SC16IS750)
constexpr int PIN_I2C_SCL   = 6;   // D5
constexpr int PIN_TFT_BL    = 43;  // D6 (Chave KE2 em ON)
constexpr int PIN_TOUCH_INT = 44;  // D7 (Ativo em LOW)

// Barramento SPI compartilhado (Display + microSD + Wio-SX1262)
constexpr int PIN_SPI_SCK   = 7;   // D8
constexpr int PIN_SPI_MISO  = 8;   // D9
constexpr int PIN_SPI_MOSI  = 9;   // D10

// Endereços I2C do Round Display
constexpr uint8_t I2C_ADDR_TOUCH = 0x2E;  // Controlador capacitivo CHSC6X
constexpr uint8_t I2C_ADDR_RTC   = 0x51;  // Relógio PCF8563

// Wio-SX1262 via conector B2B interno do XIAO ESP32S3 (reservado para Fase 4)
constexpr int PIN_LORA_RXEN = 38;
constexpr int PIN_LORA_DIO1 = 39;
constexpr int PIN_LORA_BUSY = 40;
constexpr int PIN_LORA_CS   = 41;
constexpr int PIN_LORA_RST  = 42;