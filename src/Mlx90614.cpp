#include "Mlx90614.h"

bool Mlx90614::begin(TwoWire &wire, uint8_t address) {
  wire_ = &wire;
  addr_ = address;
  uint16_t raw = 0;
  return readRaw(kRegTa, raw) == Status::Ok;
}

uint8_t Mlx90614::crc8(const uint8_t *data, size_t len) {
  // SMBus PEC: CRC-8, polynomial x^8 + x^2 + x + 1 (0x07), init 0
  uint8_t crc = 0;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) crc = (crc & 0x80) ? static_cast<uint8_t>((crc << 1) ^ 0x07) : static_cast<uint8_t>(crc << 1);
  }
  return crc;
}

Mlx90614::Status Mlx90614::readRaw(uint8_t command, uint16_t &out) {
  if (wire_ == nullptr) return Status::NotStarted;
  wire_->beginTransmission(addr_);
  wire_->write(command);
  if (wire_->endTransmission(false) != 0) return Status::I2cError;  // repeated start
  const uint8_t n = wire_->requestFrom(addr_, static_cast<uint8_t>(3), static_cast<uint8_t>(true));
  if (n != 3) {
    while (wire_->available()) wire_->read();
    return Status::I2cError;
  }
  const uint8_t lsb = static_cast<uint8_t>(wire_->read());
  const uint8_t msb = static_cast<uint8_t>(wire_->read());
  const uint8_t pec = static_cast<uint8_t>(wire_->read());
  const uint8_t frame[5] = {static_cast<uint8_t>(addr_ << 1), command, static_cast<uint8_t>((addr_ << 1) | 1), lsb, msb};
  if (crc8(frame, sizeof(frame)) != pec) return Status::PecMismatch;
  out = static_cast<uint16_t>((msb << 8) | lsb);
  return Status::Ok;
}

Mlx90614::Status Mlx90614::readTemp(uint8_t reg, float &out) {
  uint16_t raw = 0;
  const Status s = readRaw(reg, raw);
  if (s != Status::Ok) return s;
  if (raw & 0x8000) return Status::ErrorFlag;  // MSB set = measurement error flag
  out = static_cast<float>(raw) * 0.02f - 273.15f;
  return Status::Ok;
}

Mlx90614::Status Mlx90614::readAmbientC(float &out) { return readTemp(kRegTa, out); }
Mlx90614::Status Mlx90614::readObjectC(float &out) { return readTemp(kRegTobj1, out); }

Mlx90614::Status Mlx90614::readId(uint16_t id[4]) {
  for (uint8_t i = 0; i < 4; ++i) {
    const Status s = readRaw(static_cast<uint8_t>(kEepromId0 + i), id[i]);
    if (s != Status::Ok) return s;
  }
  return Status::Ok;
}

const char *Mlx90614::statusName(Status s) {
  switch (s) {
    case Status::Ok: return "ok";
    case Status::I2cError: return "i2c_error";
    case Status::PecMismatch: return "pec_mismatch";
    case Status::ErrorFlag: return "error_flag";
    default: return "not_started";
  }
}
