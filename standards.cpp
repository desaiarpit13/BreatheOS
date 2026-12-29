#include "standards.h"
#include "config.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static float computeDewPointC(float temp_c, float hum_pct) {
  if (hum_pct <= 0.0f) return NAN;
  float gamma = logf(hum_pct / 100.0f) + (17.625f * temp_c) / (243.04f + temp_c);
  return (243.04f * gamma) / (17.625f - gamma);
}

static void pushAlert(AlertRecord* arr, int max_alerts, int& count,
                      const char* now_iso, long now_epoch,
                      const char* category, const char* severity, const char* metric,
                      bool has_val, float val, bool has_thresh, float thresh,
                      const char* msg) {
  if (arr == nullptr || count >= max_alerts) return;
  AlertRecord& a = arr[count++];
  memset(&a, 0, sizeof(a));
  snprintf(a.created_at, sizeof(a.created_at), "%s", now_iso);
  a.created_epoch = now_epoch;
  snprintf(a.category, sizeof(a.category), "%s", category);
  snprintf(a.severity, sizeof(a.severity), "%s", severity);
  snprintf(a.metric, sizeof(a.metric), "%s", metric);
  a.has_value = has_val;
  a.value = val;
  a.has_threshold = has_thresh;
  a.threshold = thresh;
  snprintf(a.message, sizeof(a.message), "%s", msg);
}

static void evaluateMq135FromDb(const SensorReadings& sensors, const char* now_iso, long now_epoch,
                                VerdictInfo& out, AlertRecord* alerts, int max_alerts, int& alert_count) {
  if (!sensors.mq135_ok) {
    snprintf(out.air_quality_verdict, sizeof(out.air_quality_verdict), "unknown");
    return;
  }

  StandardRow rows[8];
  int n = dbGetStandards("mq135_estimated_co2_eq_ppm", rows, 8);
  bool has_any_verified = false;
  for (int i = 0; i < n; ++i) {
    if (rows[i].has_min || rows[i].has_max) {
      has_any_verified = true;
      break;
    }
  }
  if (!has_any_verified) {
    snprintf(out.air_quality_verdict, sizeof(out.air_quality_verdict), "unverified");
    return;
  }

  float ppm = sensors.mq135_estimated_co2_eq_ppm;
  int matched = -1;
  for (int i = 0; i < n; ++i) {
    if (!rows[i].has_min && !rows[i].has_max) continue;
    bool low_ok = !rows[i].has_min || (ppm >= rows[i].min_val);
    bool high_ok = true;
    if (rows[i].has_max) {
      bool has_higher = false;
      for (int j = 0; j < n; ++j) {
        if (j != i && rows[j].has_min && fabsf(rows[j].min_val - rows[i].max_val) < 0.001f) {
          has_higher = true;
          break;
        }
      }
      high_ok = has_higher ? (ppm < rows[i].max_val) : (ppm <= rows[i].max_val);
    }
    if (low_ok && high_ok) {
      matched = i;
      break;
    }
  }

  if (matched < 0) {
    snprintf(out.air_quality_verdict, sizeof(out.air_quality_verdict), "out_of_range");
    return;
  }

  snprintf(out.air_quality_verdict, sizeof(out.air_quality_verdict), "%s", rows[matched].level);
  if (strcmp(out.air_quality_verdict, "poor") == 0 ||
      strcmp(out.air_quality_verdict, "very_poor") == 0 ||
      strcmp(out.air_quality_verdict, "hazardous") == 0) {
    const char* sev = (strcmp(out.air_quality_verdict, "poor") == 0) ? "warning" : "critical";
    float thresh = rows[matched].has_min ? rows[matched].min_val : rows[matched].max_val;
    bool has_thresh = rows[matched].has_min || rows[matched].has_max;
    char msg[160];
    snprintf(msg, sizeof(msg), "Air quality %s: %.1f %s (%s)",
             out.air_quality_verdict, ppm, MQ135_UNIT_LABEL, rows[matched].source_org);
    pushAlert(alerts, max_alerts, alert_count, now_iso, now_epoch,
              "air_quality", sev, "mq135_estimated_co2_eq_ppm",
              true, ppm, has_thresh, thresh, msg);
  }
}

static void evaluateThermalFromDb(const SensorReadings& sensors, const char* now_iso, long now_epoch,
                                  VerdictInfo& out, AlertRecord* alerts, int max_alerts, int& alert_count) {
  if (!sensors.dht_ok) {
    snprintf(out.thermal_comfort_status, sizeof(out.thermal_comfort_status), "unknown");
    snprintf(out.temp_status, sizeof(out.temp_status), "unknown");
    snprintf(out.humidity_status, sizeof(out.humidity_status), "unknown");
    snprintf(out.dew_point_status, sizeof(out.dew_point_status), "unknown");
    return;
  }

  bool any_breached = false;
  StandardRow rows[6];

  // Temperature
  int tn = dbGetStandards("temperature_c", rows, 6);
  bool t_verified = false;
  bool t_breached = false;
  for (int i = 0; i < tn; ++i) {
    if (!rows[i].has_min && !rows[i].has_max) continue;
    t_verified = true;
    if (rows[i].has_min && sensors.temperature_c < rows[i].min_val) {
      t_breached = true;
      any_breached = true;
      char msg[160];
      snprintf(msg, sizeof(msg), "Temp %.1f C below %.1f C (%s)",
               sensors.temperature_c, rows[i].min_val, rows[i].source_document);
      pushAlert(alerts, max_alerts, alert_count, now_iso, now_epoch,
                "thermal_comfort", "warning", "temperature_c",
                true, sensors.temperature_c, true, rows[i].min_val, msg);
    }
    if (rows[i].has_max && sensors.temperature_c > rows[i].max_val) {
      t_breached = true;
      any_breached = true;
      char msg[160];
      snprintf(msg, sizeof(msg), "Temp %.1f C above %.1f C (%s)",
               sensors.temperature_c, rows[i].max_val, rows[i].source_document);
      pushAlert(alerts, max_alerts, alert_count, now_iso, now_epoch,
                "thermal_comfort", "warning", "temperature_c",
                true, sensors.temperature_c, true, rows[i].max_val, msg);
    }
  }
  snprintf(out.temp_status, sizeof(out.temp_status), "%s",
           !t_verified ? "unverified" : (t_breached ? "warning" : "comfortable"));

  // Humidity
  int hn = dbGetStandards("humidity_pct", rows, 6);
  bool h_verified = false;
  bool h_breached = false;
  for (int i = 0; i < hn; ++i) {
    if (!rows[i].has_min && !rows[i].has_max) continue;
    h_verified = true;
    if (rows[i].has_min && sensors.humidity_pct < rows[i].min_val) {
      h_breached = true;
      any_breached = true;
      char msg[160];
      snprintf(msg, sizeof(msg), "Humidity %.1f%% below %.1f%% (%s)",
               sensors.humidity_pct, rows[i].min_val, rows[i].source_document);
      pushAlert(alerts, max_alerts, alert_count, now_iso, now_epoch,
                "thermal_comfort", "warning", "humidity_pct",
                true, sensors.humidity_pct, true, rows[i].min_val, msg);
    }
    if (rows[i].has_max && sensors.humidity_pct > rows[i].max_val) {
      h_breached = true;
      any_breached = true;
      char msg[160];
      snprintf(msg, sizeof(msg), "Humidity %.1f%% exceeds %.1f%% (%s)",
               sensors.humidity_pct, rows[i].max_val, rows[i].source_document);
      pushAlert(alerts, max_alerts, alert_count, now_iso, now_epoch,
                "thermal_comfort", "warning", "humidity_pct",
                true, sensors.humidity_pct, true, rows[i].max_val, msg);
    }
  }
  snprintf(out.humidity_status, sizeof(out.humidity_status), "%s",
           !h_verified ? "unverified" : (h_breached ? "warning" : "comfortable"));

  // Dew point
  float dp_c = computeDewPointC(sensors.temperature_c, sensors.humidity_pct);
  int dn = dbGetStandards("dew_point_c", rows, 6);
  bool d_verified = false;
  bool d_breached = false;
  if (!isnan(dp_c)) {
    for (int i = 0; i < dn; ++i) {
      if (!rows[i].has_min && !rows[i].has_max) continue;
      d_verified = true;
      if (rows[i].has_max && dp_c > rows[i].max_val) {
        d_breached = true;
        any_breached = true;
        char msg[160];
        snprintf(msg, sizeof(msg), "Dew point %.1f C exceeds %.1f C (%s)",
                 dp_c, rows[i].max_val, rows[i].source_document);
        pushAlert(alerts, max_alerts, alert_count, now_iso, now_epoch,
                  "thermal_comfort", "warning", "dew_point_c",
                  true, dp_c, true, rows[i].max_val, msg);
      }
    }
  }
  snprintf(out.dew_point_status, sizeof(out.dew_point_status), "%s",
           !d_verified ? "unverified" : (d_breached ? "warning" : "comfortable"));

  snprintf(out.thermal_comfort_status, sizeof(out.thermal_comfort_status), "%s",
           any_breached ? "warning" : "comfortable");
}

void standardsEvaluate(
    const SensorReadings& sensors,
    const MotionReading& motion,
    const char* now_iso,
    long now_epoch,
    VerdictInfo& out_verdict,
    AlertRecord* out_alerts,
    int max_alerts,
    int& out_alert_count) {
  memset(&out_verdict, 0, sizeof(out_verdict));
  out_alert_count = 0;

  // Air-quality verdict depends ONLY on MQ-135 (never MPU6050)
  evaluateMq135FromDb(sensors, now_iso, now_epoch, out_verdict, out_alerts, max_alerts, out_alert_count);
  evaluateThermalFromDb(sensors, now_iso, now_epoch, out_verdict, out_alerts, max_alerts, out_alert_count);

  // MPU6050 shake detection is isolated from air-quality verdicts
  out_verdict.shake_detected = motion.ok ? motion.shake_detected : false;
  snprintf(out_verdict.shake_severity, sizeof(out_verdict.shake_severity), "%s",
           motion.ok ? motion.shake_severity : "unknown");
  if (motion.ok && motion.shake_detected) {
    char msg[160];
    snprintf(msg, sizeof(msg), "Shake detected: delta=%.3fg gyro=%.1fdps",
             motion.shake_delta_g, motion.gyro_magnitude_dps);
    pushAlert(out_alerts, max_alerts, out_alert_count, now_iso, now_epoch,
              "shake", motion.shake_severity, "shake_delta_g",
              true, motion.shake_delta_g, true,
              strcmp(motion.shake_severity, "critical") == 0 ? SHAKE_ACCEL_DELTA_G_CRITICAL : SHAKE_ACCEL_DELTA_G_WARNING,
              msg);
  }

  bool any_sensor_error = (!sensors.dht_ok) || (!sensors.mq135_ok) || (!motion.ok);
  snprintf(out_verdict.status, sizeof(out_verdict.status), "%s",
           any_sensor_error ? "sensor_error" : "ok");

  if (!sensors.dht_ok) {
    pushAlert(out_alerts, max_alerts, out_alert_count, now_iso, now_epoch,
              "sensor_fault", "warning", "dht22", false, 0.0f, false, 0.0f,
              sensors.dht_error[0] ? sensors.dht_error : "DHT22 read failed");
  }
  if (!sensors.mq135_ok) {
    pushAlert(out_alerts, max_alerts, out_alert_count, now_iso, now_epoch,
              "sensor_fault", "warning", "mq135", false, 0.0f, false, 0.0f,
              sensors.mq135_error[0] ? sensors.mq135_error : "MQ-135 read failed");
  }
  if (!motion.ok) {
    pushAlert(out_alerts, max_alerts, out_alert_count, now_iso, now_epoch,
              "sensor_fault", "warning", "mpu6050", false, 0.0f, false, 0.0f,
              motion.error[0] ? motion.error : "MPU6050 read failed");
  }
}
