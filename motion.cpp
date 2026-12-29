#include "motion.h"
#include "config.h"

#include <Wire.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static bool g_mpu_ready = false;

static void evaluateShakeOnly(MotionReading& out) {
  if (out.shake_delta_g >= SHAKE_ACCEL_DELTA_G_CRITICAL ||
      out.gyro_magnitude_dps >= SHAKE_GYRO_DPS_CRITICAL) {
    out.shake_detected = true;
    snprintf(out.shake_severity, sizeof(out.shake_severity), "critical");
  } else if (out.shake_delta_g >= SHAKE_ACCEL_DELTA_G_WARNING ||
             out.gyro_magnitude_dps >= SHAKE_GYRO_DPS_WARNING) {
    out.shake_detected = true;
    snprintf(out.shake_severity, sizeof(out.shake_severity), "warning");
  } else {
    out.shake_detected = false;
    snprintf(out.shake_severity, sizeof(out.shake_severity), "none");
  }
}

#if !ENABLE_MOCK_SENSORS
// Direct register access: the MPU6050 and MPU6500 share these registers, but the
// Adafruit library only accepts chips that report ID 0x68.
struct MpuSample {
  float ax, ay, az;  // g
  float gx, gy, gz;  // deg/s
};

static bool mpuWrite(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(MPU6050_I2C_ADDR);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

static bool mpuReadBytes(uint8_t reg, uint8_t* buf, uint8_t len) {
  Wire.beginTransmission(MPU6050_I2C_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)MPU6050_I2C_ADDR, len) != len) return false;
  for (uint8_t i = 0; i < len; ++i) buf[i] = (uint8_t)Wire.read();
  return true;
}

static bool mpuReadSample(MpuSample& s) {
  uint8_t b[14];  // accel XYZ, temperature, gyro XYZ (big-endian)
  bool ok = mpuReadBytes(0x3B, b, sizeof(b));
  int16_t v[7] = {0};
  if (ok) {
    for (int i = 0; i < 7; ++i) v[i] = (int16_t)(((uint16_t)b[2 * i] << 8) | b[2 * i + 1]);
    ok = (v[0] != 0 || v[1] != 0 || v[2] != 0);  // all zero = chip lost power and is asleep
  }
  if (!ok) {
    g_mpu_ready = false;  // set it up again on the next retry
    return false;
  }
  s.ax = v[0] / 16384.0f;  // +/-2 g range
  s.ay = v[1] / 16384.0f;
  s.az = v[2] / 16384.0f;
  s.gx = v[4] / 131.0f;  // +/-250 deg/s range
  s.gy = v[5] / 131.0f;
  s.gz = v[6] / 131.0f;
  return true;
}
#endif

bool motionInit() {
#if ENABLE_MOCK_SENSORS
  g_mpu_ready = true;
  return true;
#else
  static bool reported_missing = false;
  uint8_t id = 0;
  bool ok = mpuReadBytes(0x75, &id, 1) && (id == 0x68 || id == 0x70);
  if (ok) {
    ok = mpuWrite(0x6B, 0x80);  // reset
    delay(100);
    ok = ok && mpuWrite(0x6B, 0x01);  // wake up, gyro clock
    ok = ok && mpuWrite(0x1A, 0x04);  // ~20 Hz low-pass filter
    ok = ok && mpuWrite(0x1B, 0x00);  // gyro +/-250 deg/s
    ok = ok && mpuWrite(0x1C, 0x00);  // accel +/-2 g
    if (id == 0x70) ok = ok && mpuWrite(0x1D, 0x04);  // MPU6500 has a separate accel filter
    delay(50);
  }
  g_mpu_ready = ok;
  if (ok) {
    reported_missing = false;
    Serial.printf("[MPU] %s ready: shake the device to wake the display\n", id == 0x70 ? "MPU6500" : "MPU6050");
  } else if (!reported_missing) {
    reported_missing = true;
    Serial.printf("[MPU] Not ready at 0x%02X (ID read: 0x%02X)\n", MPU6050_I2C_ADDR, id);
  }
  return ok;
#endif
}

bool motionRead(MotionReading& out) {
  memset(&out, 0, sizeof(out));

#if ENABLE_MOCK_SENSORS
  out.ok = true;
  out.accel_x_g = 0.0f;
  out.accel_y_g = 0.0f;
  out.accel_z_g = 1.0f + MOCK_SHAKE_DELTA_G;
  out.gyro_x_dps = MOCK_GYRO_DPS;
  out.gyro_y_dps = 0.0f;
  out.gyro_z_dps = 0.0f;
  out.shake_delta_g = MOCK_SHAKE_DELTA_G;
  out.gyro_magnitude_dps = fabsf(MOCK_GYRO_DPS);
  evaluateShakeOnly(out);
  return true;
#else
  if (!g_mpu_ready && !motionInit()) {
    out.ok = false;
    out.shake_detected = false;
    snprintf(out.shake_severity, sizeof(out.shake_severity), "unknown");
    snprintf(out.error, sizeof(out.error), "MPU6050 not detected at 0x%02X", MPU6050_I2C_ADDR);
    return false;
  }

  float sum_ax = 0.0f, sum_ay = 0.0f, sum_az = 0.0f;
  float sum_gx = 0.0f, sum_gy = 0.0f, sum_gz = 0.0f;
  float peak_delta_g = 0.0f;
  float peak_gyro_dps = 0.0f;

  for (int i = 0; i < MPU6050_SAMPLES_PER_READ; ++i) {
    MpuSample s;
    if (!mpuReadSample(s)) {
      out.ok = false;
      out.shake_detected = false;
      snprintf(out.shake_severity, sizeof(out.shake_severity), "unknown");
      snprintf(out.error, sizeof(out.error), "MPU6050 read failed");
      return false;
    }
    float ax = s.ax;
    float ay = s.ay;
    float az = s.az;
    float gx = s.gx;
    float gy = s.gy;
    float gz = s.gz;

    sum_ax += ax;
    sum_ay += ay;
    sum_az += az;
    sum_gx += gx;
    sum_gy += gy;
    sum_gz += gz;

    float accel_mag = sqrtf(ax * ax + ay * ay + az * az);
    float delta_g = fabsf(accel_mag - 1.0f);
    if (delta_g > peak_delta_g) {
      peak_delta_g = delta_g;
    }
    float gyro_mag = sqrtf(gx * gx + gy * gy + gz * gz);
    if (gyro_mag > peak_gyro_dps) {
      peak_gyro_dps = gyro_mag;
    }
    if (i + 1 < MPU6050_SAMPLES_PER_READ && MPU6050_SAMPLE_DELAY_MS > 0) {
      delay(MPU6050_SAMPLE_DELAY_MS);
    }
  }

  float n = (float)MPU6050_SAMPLES_PER_READ;
  out.ok = true;
  out.accel_x_g = sum_ax / n;
  out.accel_y_g = sum_ay / n;
  out.accel_z_g = sum_az / n;
  out.gyro_x_dps = sum_gx / n;
  out.gyro_y_dps = sum_gy / n;
  out.gyro_z_dps = sum_gz / n;
  out.shake_delta_g = peak_delta_g;
  out.gyro_magnitude_dps = peak_gyro_dps;
  evaluateShakeOnly(out);
  return true;
#endif
}

bool motionCheckWakeShake() {
#if ENABLE_MOCK_SENSORS
  return false;
#else
  if (!g_mpu_ready) {
    static unsigned long last_retry_ms = 0;
    if (millis() - last_retry_ms < MPU6050_RETRY_MS) {
      return false;
    }
    last_retry_ms = millis();
    if (!motionInit()) {
      return false;
    }
  }
  MpuSample s;
  if (!mpuReadSample(s)) {
    return false;
  }
  float ax = s.ax;
  float ay = s.ay;
  float az = s.az;
  float accel_mag = sqrtf(ax * ax + ay * ay + az * az);
  float delta_g = fabsf(accel_mag - 1.0f);

  float gx = s.gx;
  float gy = s.gy;
  float gz = s.gz;
  float gyro_mag = sqrtf(gx * gx + gy * gy + gz * gz);

  return (delta_g >= SHAKE_ACCEL_DELTA_G_WARNING) || (gyro_mag >= SHAKE_GYRO_DPS_WARNING);
#endif
}
