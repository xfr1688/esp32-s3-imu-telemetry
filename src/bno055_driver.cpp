#include "bno055_driver.h"

#include <Wire.h>

#include "app_config.h"
#include "log_hub.h"

Bno055Driver g_imuDriver;

bool Bno055Driver::beginBus() {
    Wire.begin(PIN_IMU_SDA, PIN_IMU_SCL);
    Wire.setClock(IMU_I2C_HZ);
    Wire.setTimeOut(IMU_I2C_TIMEOUT_MS);
    g_busReady = true;
    return true;
}

bool Bno055Driver::hardwareReset() {
    pinMode(PIN_IMU_RST, OUTPUT);
    digitalWrite(PIN_IMU_RST, LOW);
    delay(IMU_RESET_LOW_MS);
    digitalWrite(PIN_IMU_RST, HIGH);
    delay(IMU_BOOT_STABLE_MS);
    return true;
}

ImuBusResult Bno055Driver::readRegs(uint8_t reg, uint8_t* dst, size_t len) {
    if (!g_busReady || dst == nullptr || len == 0) return ImuBusResult::Nack;

    Wire.beginTransmission(BNO055_ADDR);
    Wire.write(reg);
    uint8_t err = Wire.endTransmission(false);
    if (err != 0) {
        return (err == 5) ? ImuBusResult::Timeout : ImuBusResult::Nack;
    }

    size_t got = Wire.requestFrom((uint8_t)BNO055_ADDR, (uint8_t)len);
    if (got != len) {
        return ImuBusResult::Timeout;
    }
    for (size_t i = 0; i < len; ++i) {
        dst[i] = (uint8_t)Wire.read();
    }
    return ImuBusResult::Ok;
}

ImuBusResult Bno055Driver::writeReg(uint8_t reg, uint8_t value) {
    if (!g_busReady) return ImuBusResult::Nack;
    Wire.beginTransmission(BNO055_ADDR);
    Wire.write(reg);
    Wire.write(value);
    uint8_t err = Wire.endTransmission();
    if (err == 0) return ImuBusResult::Ok;
    return (err == 5) ? ImuBusResult::Timeout : ImuBusResult::Nack;
}

ImuBusResult Bno055Driver::readChipId(uint8_t& id) {
    uint8_t v = 0;
    ImuBusResult r = readRegs(BNO055_CHIP_ID_REG, &v, 1);
    if (r != ImuBusResult::Ok) return r;
    id = v;
    return (v == BNO055_CHIP_ID) ? ImuBusResult::Ok : ImuBusResult::BadChipId;
}

ImuBusResult Bno055Driver::setMode(uint8_t mode) {
    return writeReg(BNO055_OPR_MODE_REG, mode);
}

ImuBusResult Bno055Driver::readMode(uint8_t& mode) {
    return readRegs(BNO055_OPR_MODE_REG, &mode, 1);
}

ImuBusResult Bno055Driver::setPowerMode(uint8_t mode) {
    return writeReg(BNO055_PWR_MODE_REG, mode);
}

ImuBusResult Bno055Driver::setUnitConfig(uint8_t unitSel) {
    return writeReg(BNO055_UNIT_SEL_REG, unitSel);
}

ImuBusResult Bno055Driver::burstRead(uint8_t startReg, uint8_t* dst, size_t len) {
    return readRegs(startReg, dst, len);
}

ImuBusResult Bno055Driver::readCalibStatus(uint8_t& packed) {
    return readRegs(BNO055_CALIB_STAT_REG, &packed, 1);
}

ImuBusResult Bno055Driver::readCalibration(uint8_t out[22]) {
    return readRegs(BNO055_CALIB_REG, out, 22);
}

ImuBusResult Bno055Driver::writeCalibration(const uint8_t in[22]) {
    if (!g_busReady) return ImuBusResult::Nack;
    Wire.beginTransmission(BNO055_ADDR);
    Wire.write(BNO055_CALIB_REG);
    for (uint8_t i = 0; i < 22; ++i) {
        Wire.write(in[i]);
    }
    uint8_t err = Wire.endTransmission();
    if (err == 0) return ImuBusResult::Ok;
    return (err == 5) ? ImuBusResult::Timeout : ImuBusResult::Nack;
}

void Bno055Driver::recoverBus() {
    // 9 个 SCL 脉冲释放被从机拉住的 SDA
    Wire.end();
    pinMode(PIN_IMU_SCL, OUTPUT);
    pinMode(PIN_IMU_SDA, INPUT_PULLUP);
    for (uint8_t i = 0; i < 9; ++i) {
        digitalWrite(PIN_IMU_SCL, LOW);
        delayMicroseconds(5);
        digitalWrite(PIN_IMU_SCL, HIGH);
        delayMicroseconds(5);
    }
    Wire.begin(PIN_IMU_SDA, PIN_IMU_SCL);
    Wire.setClock(IMU_I2C_HZ);
    Wire.setTimeOut(IMU_I2C_TIMEOUT_MS);
    g_busReady = true;
    LOG_W("IMU", "i2c bus recovery done");
}