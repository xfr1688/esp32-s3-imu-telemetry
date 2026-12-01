#pragma once

#include <Arduino.h>

#include "types.h"

enum class ImuBusResult : uint8_t { Ok, Timeout, Nack, BadChipId };

class Bno055Driver {
public:
    bool beginBus();
    bool hardwareReset();
    ImuBusResult readChipId(uint8_t& id);
    ImuBusResult setMode(uint8_t mode);
    ImuBusResult readMode(uint8_t& mode);
    ImuBusResult setPowerMode(uint8_t mode);
    ImuBusResult setUnitConfig(uint8_t unitSel);
    ImuBusResult burstRead(uint8_t startReg, uint8_t* dst, size_t len);
    ImuBusResult readCalibStatus(uint8_t& packed);
    ImuBusResult readCalibration(uint8_t out[22]);
    ImuBusResult writeCalibration(const uint8_t in[22]);
    void recoverBus();
    bool busReady() const { return g_busReady; }

private:
    ImuBusResult readRegs(uint8_t reg, uint8_t* dst, size_t len);
    ImuBusResult writeReg(uint8_t reg, uint8_t value);
    bool g_busReady = false;
};

extern Bno055Driver g_imuDriver;

// BNO055 寄存器
#define BNO055_ADDR 0x28
#define BNO055_CHIP_ID_REG 0x00
#define BNO055_EULER_REG 0x1A
#define BNO055_QUAT_REG 0x20
#define BNO055_LINACC_REG 0x28
#define BNO055_GRAVITY_REG 0x2E
#define BNO055_TEMP_REG 0x34
#define BNO055_CALIB_STAT_REG 0x35
#define BNO055_UNIT_SEL_REG 0x3B
#define BNO055_OPR_MODE_REG 0x3D
#define BNO055_PWR_MODE_REG 0x3E
#define BNO055_CALIB_REG 0x55
#define BNO055_CHIP_ID 0xA0

#define BNO055_OPR_CONFIG 0x00
#define BNO055_OPR_NDOF 0x0C
#define BNO055_OPR_IMU 0x08
#define BNO055_PWR_NORMAL 0x00
#define BNO055_PWR_SUSPEND 0x02