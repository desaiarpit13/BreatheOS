#pragma once

#include "database.h"
#include "motion.h"
#include "sensors.h"

struct VerdictInfo {
  char air_quality_verdict[24];
  char thermal_comfort_status[24];
  char temp_status[16];
  char humidity_status[16];
  char dew_point_status[16];
  bool shake_detected;
  char shake_severity[16];
  char status[16];
};

void standardsEvaluate(
    const SensorReadings& sensors,
    const MotionReading& motion,
    const char* now_iso,
    long now_epoch,
    VerdictInfo& out_verdict,
    AlertRecord* out_alerts,
    int max_alerts,
    int& out_alert_count);
