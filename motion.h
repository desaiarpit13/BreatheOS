#pragma once

#include <Arduino.h>

struct MotionReading {
  bool ok;
  float accel_x_g;
  float accel_y_g;
  float accel_z_g;
  float gyro_x_dps;
  float gyro_y_dps;
  float gyro_z_dps;
  float shake_delta_g;
  float gyro_magnitude_dps;
  bool shake_detected;
  char shake_severity[16];  // "none", "warning", "critical", "unknown"
  char error[64];
};

bool motionInit();
bool motionRead(MotionReading& out);
bool motionCheckWakeShake();
