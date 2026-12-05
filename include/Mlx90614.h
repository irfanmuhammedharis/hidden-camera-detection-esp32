// Minimal MLX90614 SMBus driver with PEC (CRC-8) verification and bounded
// I2C timeouts. Written instead of using a third-party library so every read
// is integrity-checked: a corrupted or stuck-bus read is rejected rather than
// silently returning a wrong temperature.
#pragma once

#include <Arduino.h>
#include <Wire.h>

class Mlx90614 {
 public:
  enum class Status : uint8_t { Ok = 0, I2cError, PecMismatch, ErrorFlag, NotStarted };

  // RAM / EEPROM addresses (datasheet section 8.4)
  static constexpr uint8_t kRegTa = 0x06;
  static constexpr uint8_t kRegTobj1 = 0x07;
  static constexpr uint8_t kRegTobj2 = 0x08;
  static constexpr uint8_t kEepromConfig1 = 0x25;
  static constexpr uint8_t kEepromId0 = 0x3C;

  bool begin(TwoWire &wire, uint8_t address = 0x5A);
  Status readAmbientC(float &out);
  Status readObjectC(float &out);
  Status readRaw(uint8_t command, uint16_t &out);
  // Reads the 64-bit factory ID (4 EEPROM words); useful to confirm the part.
  Status readId(uint16_t id[4]);
  // Reads EEPROM config register 1 (FOV / dual-zone / filter settings).
  Status readConfig1(uint16_t &out) { return readRaw(kEepromConfig1, out); }

  static uint8_t crc8(const uint8_t *data, size_t len);
  static const char *statusName(Status s);
  uint8_t address() const { return addr_; }

 private:
  Status readTemp(uint8_t reg, float &out);
  TwoWire *wire_ = nullptr;
  uint8_t addr_ = 0x5A;
};
