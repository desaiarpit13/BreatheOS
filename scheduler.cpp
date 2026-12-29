#include "scheduler.h"
#include "config.h"
#include "motion.h"
#include "sensors.h"

#include <LittleFS.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static bool g_ntp_synced = false;
static char g_last_warmup_key[SLOT_COUNT][24];
static char g_last_slot_key[SLOT_COUNT][24];
static char g_last_cycle_check_date[12] = "";
static unsigned long g_last_poll_ms = 0;

static ReadingRecord g_cached_latest;
static VerdictInfo g_cached_verdict;
static bool g_has_cached = false;

static bool getCurrentLocalTime(long& out_epoch, char* out_iso, size_t iso_len, char* out_date, size_t date_len, struct tm& out_tm) {
  time_t now = time(nullptr);
  if (now < MIN_VALID_EPOCH) {
    return false;
  }
  localtime_r(&now, &out_tm);
  out_epoch = (long)now;
  strftime(out_iso, iso_len, "%Y-%m-%dT%H:%M:%S+05:30", &out_tm);
  strftime(out_date, date_len, "%Y-%m-%d", &out_tm);
  return true;
}

static void formatErrors(const SensorReadings& s, const MotionReading& m, char* buf, size_t len) {
  buf[0] = '\0';
  size_t pos = 0;
  if (!s.dht_ok && pos < len) {
    pos += snprintf(buf + pos, len - pos, "dht22:%s;", s.dht_error);
  }
  if (!s.mq135_ok && pos < len) {
    pos += snprintf(buf + pos, len - pos, "mq135:%s;", s.mq135_error);
  }
  if (!m.ok && pos < len) {
    snprintf(buf + pos, len - pos, "mpu6050:%s;", m.error);
  }
}

static void syncNtpAtBoot() {
  configTzTime(TZ_INFO, NTP_SERVER_1, NTP_SERVER_2);
  unsigned long start_ms = millis();
  struct tm tm_val;
  while ((millis() - start_ms) < NTP_SYNC_TIMEOUT_MS) {
    if (getLocalTime(&tm_val, 200) && time(nullptr) >= MIN_VALID_EPOCH) {
      g_ntp_synced = true;
      char iso[32];
      strftime(iso, sizeof(iso), "%Y-%m-%dT%H:%M:%S+05:30", &tm_val);
      Serial.printf("[NTP] Synced IST time: %s\n", iso);
      return;
    }
    delay(250);
  }
  g_ntp_synced = false;
  Serial.println("[NTP] WARNING: Clock sync timed out; scheduled slots wait for NTP.");
}

bool schedulerIsNtpSynced() {
  if (!g_ntp_synced && time(nullptr) >= MIN_VALID_EPOCH) {
    g_ntp_synced = true;
  }
  return g_ntp_synced;
}

bool schedulerRunSlot(const char* slot_label, bool is_late, ReadingRecord* out_rec) {
  long now_epoch = 0;
  char now_iso[32];
  char today_date[12];
  struct tm tm_now;
  if (!getCurrentLocalTime(now_epoch, now_iso, sizeof(now_iso), today_date, sizeof(today_date), tm_now)) {
    Serial.println("[SCHED] Cannot run slot: NTP time unavailable");
    return false;
  }

  SensorReadings s;
  MotionReading m;
  sensorsReadAll(slot_label, s);
  motionRead(m);

  VerdictInfo verdict;
  AlertRecord alerts[8];
  int alert_count = 0;
  standardsEvaluate(s, m, now_iso, now_epoch, verdict, alerts, 8, alert_count);

  ReadingRecord rec;
  memset(&rec, 0, sizeof(rec));
  rec.valid = true;
  snprintf(rec.recorded_at, sizeof(rec.recorded_at), "%s", now_iso);
  snprintf(rec.recorded_date, sizeof(rec.recorded_date), "%s", today_date);
  snprintf(rec.slot, sizeof(rec.slot), "%s", slot_label);
  rec.is_late = is_late;
  rec.recorded_epoch = now_epoch;

  rec.has_mq135 = s.mq135_ok;
  rec.mq135_voltage = s.mq135_voltage;
  rec.mq135_rs_kohm = s.mq135_rs_kohm;
  rec.mq135_r0_kohm = s.mq135_r0_kohm;
  rec.mq135_rs_r0_ratio = s.mq135_rs_r0_ratio;
  rec.mq135_estimated_co2_eq_ppm = s.mq135_estimated_co2_eq_ppm;
  snprintf(rec.mq135_unit_label, sizeof(rec.mq135_unit_label), "%s", MQ135_UNIT_LABEL);

  rec.has_dht22 = s.dht_ok;
  rec.temperature_c = s.temperature_c;
  rec.humidity_pct = s.humidity_pct;

  rec.has_mpu6050 = m.ok;
  rec.accel_x_g = m.accel_x_g;
  rec.accel_y_g = m.accel_y_g;
  rec.accel_z_g = m.accel_z_g;
  rec.gyro_x_dps = m.gyro_x_dps;
  rec.gyro_y_dps = m.gyro_y_dps;
  rec.gyro_z_dps = m.gyro_z_dps;
  rec.shake_delta_g = m.shake_delta_g;
  rec.gyro_magnitude_dps = m.gyro_magnitude_dps;

  snprintf(rec.air_quality_verdict, sizeof(rec.air_quality_verdict), "%s", verdict.air_quality_verdict);
  snprintf(rec.thermal_comfort_status, sizeof(rec.thermal_comfort_status), "%s", verdict.thermal_comfort_status);
  rec.shake_detected = verdict.shake_detected;
  snprintf(rec.shake_severity, sizeof(rec.shake_severity), "%s", verdict.shake_severity);
  snprintf(rec.status, sizeof(rec.status), "%s", verdict.status);
  formatErrors(s, m, rec.sensor_errors, sizeof(rec.sensor_errors));

  bool dup_skipped = false;
  long row_id = -1;
  if (!dbInsertReading(rec, dup_skipped, row_id)) {
    Serial.println("[SCHED] DB insert failed");
    return false;
  }

  if (!dup_skipped) {
    rec.id = row_id;
    for (int i = 0; i < alert_count; ++i) {
      dbInsertAlertWithCooldown(alerts[i], ALERT_COOLDOWN_SECONDS, now_epoch);
    }
    g_cached_latest = rec;
    g_cached_verdict = verdict;
    g_has_cached = true;
  }

  if (out_rec != nullptr) {
    *out_rec = rec;
  }
  return true;
}

bool schedulerTriggerManualSample(ReadingRecord* out_rec) {
  long now_epoch = 0;
  char now_iso[32];
  char today_date[12];
  struct tm tm_now;
  if (!getCurrentLocalTime(now_epoch, now_iso, sizeof(now_iso), today_date, sizeof(today_date), tm_now)) {
    return false;
  }
  char manual_slot[28];
  snprintf(manual_slot, sizeof(manual_slot), "manual_%02d%02d%02d",
           tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
  return schedulerRunSlot(manual_slot, false, out_rec);
}

bool schedulerCalibrateMq135(float& out_new_r0) {
  if (!sensorsCalibrateCleanAir(out_new_r0)) {
    return false;
  }
  long now_epoch = 0;
  char now_iso[32] = "1970-01-01T00:00:00+05:30";
  char today_date[12];
  struct tm tm_now;
  getCurrentLocalTime(now_epoch, now_iso, sizeof(now_iso), today_date, sizeof(today_date), tm_now);
  return dbSetCalibration("mq135", "r0_kohm", out_new_r0, "kOhm (baseline for " MQ135_UNIT_LABEL ")", now_iso, "clean air calibration");
}

bool schedulerCheckAndRotateCycle() {
  long now_epoch = 0;
  char now_iso[32];
  char today_date[12];
  struct tm tm_now;
  if (!getCurrentLocalTime(now_epoch, now_iso, sizeof(now_iso), today_date, sizeof(today_date), tm_now)) {
    return false;
  }

  CycleInfo info;
  if (!dbGetCycleInfo(now_epoch, now_iso, today_date, info)) {
    return false;
  }

  if (strcmp(today_date, info.next_purge_date) < 0) {
    return false;  // Days 1-14: keep data
  }

  char csv_path[64];
  long exported = 0;
  if (dbCompleteCycleAndPurge(info.cycle_id, now_epoch, now_iso, today_date, csv_path, sizeof(csv_path), exported)) {
    Serial.printf("[CYCLE] Day 15 rollover OK: exported %ld rows to %s, wiped & VACUUMed\n", exported, csv_path);
    g_has_cached = false;
    return true;
  }
  Serial.println("[CYCLE] ERROR: Day 15 export/verify failed; data preserved");
  return false;
}

static void runBootCatchup() {
  long now_epoch = 0;
  char now_iso[32];
  char today_date[12];
  struct tm tm_now;
  if (!getCurrentLocalTime(now_epoch, now_iso, sizeof(now_iso), today_date, sizeof(today_date), tm_now)) {
    return;
  }

  for (int i = 0; i < SLOT_COUNT; ++i) {
    struct tm slot_tm = tm_now;
    slot_tm.tm_hour = SLOT_HOURS[i];
    slot_tm.tm_min = SLOT_MINUTES[i];
    slot_tm.tm_sec = 0;
    time_t slot_epoch = mktime(&slot_tm);

    if ((long)now_epoch > (long)slot_epoch + LATE_GRACE_SECONDS) {
      if (!dbHasReadingForSlot(today_date, SLOT_LABELS[i])) {
        Serial.printf("[BOOT] Catching up missed slot %s as late reading\n", SLOT_LABELS[i]);
        sensorsStartWarmup(SLOT_LABELS[i]);
        schedulerRunSlot(SLOT_LABELS[i], true, nullptr);
      }
    }
  }
}

bool schedulerInit() {
  for (int i = 0; i < SLOT_COUNT; ++i) {
    g_last_warmup_key[i][0] = '\0';
    g_last_slot_key[i][0] = '\0';
  }
  memset(&g_cached_latest, 0, sizeof(g_cached_latest));
  memset(&g_cached_verdict, 0, sizeof(g_cached_verdict));

  if (!dbInit()) {
    return false;
  }

  float stored_r0 = MQ135_DEFAULT_R0_KOHM;
  if (dbGetCalibration("mq135", "r0_kohm", stored_r0)) {
    Serial.printf("[CAL] Loaded R0=%.4f kOhm from SQLite\n", stored_r0);
  }
  sensorsInit(stored_r0);
  motionInit();

  syncNtpAtBoot();
  if (schedulerIsNtpSynced()) {
    schedulerCheckAndRotateCycle();
    runBootCatchup();
  }
#if ENABLE_FAKE_CLOCK_TEST
  schedulerRunSelfTests();
#endif
  dbGetLatestReading(g_cached_latest);
  g_has_cached = g_cached_latest.valid;
  if (g_has_cached) {
    snprintf(g_cached_verdict.air_quality_verdict, sizeof(g_cached_verdict.air_quality_verdict), "%s", g_cached_latest.air_quality_verdict);
    snprintf(g_cached_verdict.thermal_comfort_status, sizeof(g_cached_verdict.thermal_comfort_status), "%s", g_cached_latest.thermal_comfort_status);
    g_cached_verdict.shake_detected = g_cached_latest.shake_detected;
    snprintf(g_cached_verdict.shake_severity, sizeof(g_cached_verdict.shake_severity), "%s", g_cached_latest.shake_severity);
    snprintf(g_cached_verdict.status, sizeof(g_cached_verdict.status), "%s", g_cached_latest.status);
  }
  return true;
}

void schedulerTick() {
  unsigned long now_ms = millis();
  if ((now_ms - g_last_poll_ms) < SCHEDULER_POLL_MS) {
    return;
  }
  g_last_poll_ms = now_ms;

  long now_epoch = 0;
  char now_iso[32];
  char today_date[12];
  struct tm tm_now;
  if (!getCurrentLocalTime(now_epoch, now_iso, sizeof(now_iso), today_date, sizeof(today_date), tm_now)) {
    return;
  }

  for (int i = 0; i < SLOT_COUNT; ++i) {
    int slot_total_min = SLOT_HOURS[i] * 60 + SLOT_MINUTES[i];
    int warmup_total_min = slot_total_min - MQ135_WARMUP_MINUTES_BEFORE_SLOT;
    if (warmup_total_min < 0) warmup_total_min += 1440;
    int w_hour = warmup_total_min / 60;
    int w_min = warmup_total_min % 60;

    if (tm_now.tm_hour == w_hour && tm_now.tm_min == w_min) {
      char key[24];
      snprintf(key, sizeof(key), "%s_%s", today_date, SLOT_LABELS[i]);
      if (strcmp(g_last_warmup_key[i], key) != 0) {
        snprintf(g_last_warmup_key[i], sizeof(g_last_warmup_key[i]), "%s", key);
        sensorsStartWarmup(SLOT_LABELS[i]);
      }
    }

    if (tm_now.tm_hour == SLOT_HOURS[i] && tm_now.tm_min == SLOT_MINUTES[i]) {
      char key[24];
      snprintf(key, sizeof(key), "%s_%s", today_date, SLOT_LABELS[i]);
      if (strcmp(g_last_slot_key[i], key) != 0) {
        snprintf(g_last_slot_key[i], sizeof(g_last_slot_key[i]), "%s", key);
        schedulerRunSlot(SLOT_LABELS[i], false, nullptr);
      }
    }
  }

  if (tm_now.tm_hour == CYCLE_CHECK_HOUR && tm_now.tm_min == CYCLE_CHECK_MINUTE) {
    if (strcmp(g_last_cycle_check_date, today_date) != 0) {
      snprintf(g_last_cycle_check_date, sizeof(g_last_cycle_check_date), "%s", today_date);
      schedulerCheckAndRotateCycle();
    }
  }
}

bool getLatestReading(ReadingRecord& out) {
  if (g_has_cached && g_cached_latest.valid) {
    out = g_cached_latest;
    return true;
  }
  return dbGetLatestReading(out);
}

int getRecentReadings(ReadingRecord* out_arr, int max_count) {
  return dbGetRecentReadings(out_arr, max_count);
}

bool schedulerExportCurrentCycleCsv(char* out_lfs_path, size_t path_len, long& out_rows) {
  CycleInfo cycle;
  if (!getCycleInfo(cycle)) {
    return false;
  }
  long now_epoch = 0;
  char now_iso[32];
  char today_date[12];
  struct tm tm_now;
  if (!getCurrentLocalTime(now_epoch, now_iso, sizeof(now_iso), today_date, sizeof(today_date), tm_now)) {
    return false;
  }
  return dbExportCurrentCycleCsv(cycle.cycle_id, today_date, out_lfs_path, path_len, out_rows);
}

void schedulerPrintStatus() {
  ReadingRecord latest;
  bool has_latest = getLatestReading(latest);
  CycleInfo cycle;
  bool has_cycle = getCycleInfo(cycle);
  long rows = dbCountReadings();

  Serial.println("--- SYSTEM STATUS ---");
  Serial.printf("time_valid: %s\n", schedulerIsNtpSynced() ? "true" : "false");
  Serial.printf("db_rows: %ld\n", rows);
  if (has_cycle) {
    Serial.printf("cycle: id=%ld day=%d/%d remaining=%d next_purge=%s\n",
                  cycle.cycle_id, cycle.day_number, cycle.cycle_length_days,
                  cycle.days_remaining, cycle.next_purge_date);
  } else {
    Serial.println("cycle: unavailable (NO TIME)");
  }
  if (has_latest) {
    Serial.printf("last_reading: at=%s slot=%s late=%s co2eq=%.2f (%s) T=%.2fC RH=%.1f%% verdict=%s status=%s\n",
                  latest.recorded_at, latest.slot, latest.is_late ? "true" : "false",
                  latest.mq135_estimated_co2_eq_ppm, latest.mq135_unit_label,
                  latest.temperature_c, latest.humidity_pct,
                  latest.air_quality_verdict, latest.status);
  } else {
    Serial.println("last_reading: NO DATA YET");
  }
  Serial.printf("free_heap_bytes: %u\n", (unsigned int)ESP.getFreeHeap());
  Serial.println("---------------------");
}

static ReadingRecord makeFakeReading(long epoch, const char* iso, const char* date_str, const char* slot_str) {
  ReadingRecord r;
  memset(&r, 0, sizeof(r));
  r.valid = true;
  snprintf(r.recorded_at, sizeof(r.recorded_at), "%s", iso);
  snprintf(r.recorded_date, sizeof(r.recorded_date), "%s", date_str);
  snprintf(r.slot, sizeof(r.slot), "%s", slot_str);
  r.is_late = false;
  r.recorded_epoch = epoch;
  r.has_mq135 = true;
  r.mq135_voltage = 0.85f;
  r.mq135_rs_kohm = 48.8f;
  r.mq135_r0_kohm = 76.63f;
  r.mq135_rs_r0_ratio = 0.637f;
  r.mq135_estimated_co2_eq_ppm = 490.0f;
  snprintf(r.mq135_unit_label, sizeof(r.mq135_unit_label), "%s", MQ135_UNIT_LABEL);
  r.has_dht22 = true;
  r.temperature_c = 22.5f;
  r.humidity_pct = 48.0f;
  r.has_mpu6050 = true;
  r.accel_z_g = 1.0f;
  r.shake_delta_g = 0.01f;
  r.gyro_magnitude_dps = 0.3f;
  snprintf(r.air_quality_verdict, sizeof(r.air_quality_verdict), "good");
  snprintf(r.thermal_comfort_status, sizeof(r.thermal_comfort_status), "comfortable");
  r.shake_detected = false;
  snprintf(r.shake_severity, sizeof(r.shake_severity), "none");
  snprintf(r.status, sizeof(r.status), "ok");
  return r;
}

bool schedulerRunSelfTests() {
  Serial.println("=== RUNNING ESP32 SELF-TESTS (FAKE CLOCK 15-DAY + UNIQUE) ===");
  bool all_ok = true;

  if (LittleFS.exists("/self_test.db")) {
    LittleFS.remove("/self_test.db");
  }
  if (!dbInitWithPath("/littlefs/self_test.db")) {
    Serial.println("[TEST] FAIL: could not open /littlefs/self_test.db");
    dbInit();
    return false;
  }

  // Base day 1: 2026-11-01 00:00:00 IST (1793471400)
  const long day1_midnight = 1793471400L;
  CycleInfo cycle;
  char day1_iso[32] = "2026-11-01T00:00:00+05:30";
  char day1_date[12] = "2026-11-01";
  dbEnsureActiveCycle(day1_midnight, day1_iso, day1_date, cycle);

  // Test 1: UNIQUE(recorded_date, slot) rejects duplicate insert
  ReadingRecord r1 = makeFakeReading(day1_midnight + 7 * 3600L, "2026-11-01T07:00:00+05:30", "2026-11-01", "07:00");
  bool dup1 = false, dup2 = false;
  long id1 = -1, id2 = -1;
  bool ok1 = dbInsertReading(r1, dup1, id1);
  bool ok2 = dbInsertReading(r1, dup2, id2);
  bool unique_pass = ok1 && !dup1 && ok2 && dup2 && (dbCountReadings() == 1);
  Serial.printf("[TEST] UNIQUE(recorded_date, slot) duplicate rejection: %s\n", unique_pass ? "PASS" : "FAIL");
  all_ok = all_ok && unique_pass;

  // Test 2: Insert remaining readings for days 1..15 (total 15 * 3 = 45 readings)
  for (int day = 0; day < CYCLE_LENGTH_DAYS; ++day) {
    long day_base = day1_midnight + (long)day * 86400L;
    struct tm tm_d;
    time_t t_d = (time_t)(day_base + 43200L);
    localtime_r(&t_d, &tm_d);
    char d_str[12];
    strftime(d_str, sizeof(d_str), "%Y-%m-%d", &tm_d);

    for (int s = 0; s < SLOT_COUNT; ++s) {
      if (day == 0 && s == 0) continue;  // already inserted in UNIQUE test
      long slot_epoch = day_base + (long)SLOT_HOURS[s] * 3600L + (long)SLOT_MINUTES[s] * 60L;
      char iso[32];
      snprintf(iso, sizeof(iso), "%sT%s:00+05:30", d_str, SLOT_LABELS[s]);
      ReadingRecord rec = makeFakeReading(slot_epoch, iso, d_str, SLOT_LABELS[s]);
      bool dup = false;
      long rid = -1;
      dbInsertReading(rec, dup, rid);
    }

    // Check Day 14 (index 13): must keep data (42 readings so far)
    if (day == CYCLE_LENGTH_DAYS - 2) {
      long count_d14 = dbCountReadings();
      CycleInfo info14;
      char d14_iso[32];
      snprintf(d14_iso, sizeof(d14_iso), "%sT21:00:00+05:30", d_str);
      dbGetCycleInfo(day_base + 21 * 3600L, d14_iso, d_str, info14);
      bool d14_pass = (count_d14 == (long)(14 * SLOT_COUNT)) &&
                      (info14.day_number == 14) &&
                      (strcmp(d_str, info14.next_purge_date) < 0);
      Serial.printf("[TEST] Day 14 keeps data (rows=%ld, day=%d): %s\n",
                    count_d14, info14.day_number, d14_pass ? "PASS" : "FAIL");
      all_ok = all_ok && d14_pass;
    }
  }

  long count_45 = dbCountReadings();
  bool count45_pass = (count_45 == 45);
  Serial.printf("[TEST] 15-day simulation inserted 45 readings (rows=%ld): %s\n",
                count_45, count45_pass ? "PASS" : "FAIL");
  all_ok = all_ok && count45_pass;

  // Test 3: Export failure must NEVER delete readings
  char day15_date[12] = "2026-11-15";
  char day15_iso[32] = "2026-11-15T20:05:00+05:30";
  long day15_epoch = day1_midnight + 14L * 86400L + 20L * 3600L + 300L;
  char csv_path[64] = "";
  long exported_rows = 0;

  dbSetForceExportFailForTest(true);
  bool failed_purge = dbCompleteCycleAndPurge(cycle.cycle_id, day15_epoch, day15_iso, day15_date,
                                              csv_path, sizeof(csv_path), exported_rows);
  dbSetForceExportFailForTest(false);
  bool fail_safe_pass = (!failed_purge) && (dbCountReadings() == 45);
  Serial.printf("[TEST] Export failure preserves all 45 readings: %s\n", fail_safe_pass ? "PASS" : "FAIL");
  all_ok = all_ok && fail_safe_pass;

  // Test 4: Day 15 exports CSV, verifies row count == 45, wipes DB, and starts new cycle
  bool ok_purge = dbCompleteCycleAndPurge(cycle.cycle_id, day15_epoch, day15_iso, day15_date,
                                          csv_path, sizeof(csv_path), exported_rows);
  CycleInfo new_cycle;
  dbGetCycleInfo(day15_epoch, day15_iso, day15_date, new_cycle);
  bool d15_pass = ok_purge && (exported_rows == 45) && (dbCountReadings() == 0) &&
                  LittleFS.exists(csv_path) && (new_cycle.cycle_id != cycle.cycle_id);
  Serial.printf("[TEST] Day 15 export (%ld rows -> %s), wipe & new cycle: %s\n",
                exported_rows, csv_path, d15_pass ? "PASS" : "FAIL");
  all_ok = all_ok && d15_pass;

  // Clean up isolated test artifacts and restore primary database
  dbClose();
  if (csv_path[0] != '\0' && LittleFS.exists(csv_path)) {
    LittleFS.remove(csv_path);
  }
  if (LittleFS.exists("/self_test.db")) {
    LittleFS.remove("/self_test.db");
  }
  dbInit();
  Serial.printf("=== SELF-TEST SUMMARY: %s ===\n", all_ok ? "PASS" : "FAIL");
  return all_ok;
}

bool getCycleInfo(CycleInfo& out) {
  long now_epoch = 0;
  char now_iso[32];
  char today_date[12];
  struct tm tm_now;
  if (!getCurrentLocalTime(now_epoch, now_iso, sizeof(now_iso), today_date, sizeof(today_date), tm_now)) {
    memset(&out, 0, sizeof(out));
    return false;
  }
  return dbGetCycleInfo(now_epoch, now_iso, today_date, out);
}

bool getVerdict(VerdictInfo& out) {
  if (g_has_cached) {
    out = g_cached_verdict;
    return true;
  }
  ReadingRecord latest;
  if (!getLatestReading(latest)) {
    memset(&out, 0, sizeof(out));
    snprintf(out.air_quality_verdict, sizeof(out.air_quality_verdict), "unknown");
    snprintf(out.thermal_comfort_status, sizeof(out.thermal_comfort_status), "unknown");
    snprintf(out.shake_severity, sizeof(out.shake_severity), "unknown");
    snprintf(out.status, sizeof(out.status), "no_data");
    return false;
  }
  snprintf(out.air_quality_verdict, sizeof(out.air_quality_verdict), "%s", latest.air_quality_verdict);
  snprintf(out.thermal_comfort_status, sizeof(out.thermal_comfort_status), "%s", latest.thermal_comfort_status);
  out.shake_detected = latest.shake_detected;
  snprintf(out.shake_severity, sizeof(out.shake_severity), "%s", latest.shake_severity);
  snprintf(out.status, sizeof(out.status), "%s", latest.status);
  return true;
}

bool getNextSlot(NextSlotInfo& out) {
  memset(&out, 0, sizeof(out));
  long now_epoch = 0;
  char now_iso[32];
  char today_date[12];
  struct tm tm_now;
  if (!getCurrentLocalTime(now_epoch, now_iso, sizeof(now_iso), today_date, sizeof(today_date), tm_now)) {
    return false;
  }

  time_t best_epoch = 0;
  int best_idx = 0;
  for (int day_off = 0; day_off <= 1; ++day_off) {
    for (int i = 0; i < SLOT_COUNT; ++i) {
      struct tm cand = tm_now;
      cand.tm_mday += day_off;
      cand.tm_hour = SLOT_HOURS[i];
      cand.tm_min = SLOT_MINUTES[i];
      cand.tm_sec = 0;
      time_t cand_epoch = mktime(&cand);
      if (cand_epoch > (time_t)now_epoch && (best_epoch == 0 || cand_epoch < best_epoch)) {
        best_epoch = cand_epoch;
        best_idx = i;
      }
    }
  }

  if (best_epoch == 0) return false;

  struct tm slot_tm;
  localtime_r(&best_epoch, &slot_tm);
  strftime(out.next_slot_at, sizeof(out.next_slot_at), "%Y-%m-%dT%H:%M:%S+05:30", &slot_tm);

  time_t warmup_epoch = best_epoch - (time_t)MQ135_WARMUP_MINUTES_BEFORE_SLOT * 60;
  struct tm warmup_tm;
  localtime_r(&warmup_epoch, &warmup_tm);
  strftime(out.warmup_at, sizeof(out.warmup_at), "%Y-%m-%dT%H:%M:%S+05:30", &warmup_tm);

  snprintf(out.slot, sizeof(out.slot), "%s", SLOT_LABELS[best_idx]);
  out.warmup_minutes_before_slot = MQ135_WARMUP_MINUTES_BEFORE_SLOT;
  out.valid = true;
  return true;
}
