#include "database.h"
#include "config.h"

#include <LittleFS.h>
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static sqlite3* g_db = nullptr;
static bool g_force_export_fail = false;

void dbSetForceExportFailForTest(bool fail) {
  g_force_export_fail = fail;
}

static bool execSql(const char* sql) {
  if (g_db == nullptr) return false;
  char* err = nullptr;
  int rc = sqlite3_exec(g_db, sql, nullptr, nullptr, &err);
  if (rc != SQLITE_OK) {
    Serial.printf("[DB] SQL error (%d): %s\n", rc, err ? err : "unknown");
    if (err) sqlite3_free(err);
    return false;
  }
  return true;
}

static void bindNullableDouble(sqlite3_stmt* stmt, int idx, bool has_val, float val) {
  if (has_val) {
    sqlite3_bind_double(stmt, idx, (double)val);
  } else {
    sqlite3_bind_null(stmt, idx);
  }
}

static void copyColText(sqlite3_stmt* stmt, int col, char* dst, size_t dst_len) {
  const unsigned char* txt = sqlite3_column_text(stmt, col);
  if (txt != nullptr) {
    snprintf(dst, dst_len, "%s", (const char*)txt);
  } else if (dst_len > 0) {
    dst[0] = '\0';
  }
}

static void readRowToReading(sqlite3_stmt* stmt, ReadingRecord& out) {
  memset(&out, 0, sizeof(out));
  out.valid = true;
  out.id = (long)sqlite3_column_int64(stmt, 0);
  copyColText(stmt, 1, out.recorded_at, sizeof(out.recorded_at));
  copyColText(stmt, 2, out.recorded_date, sizeof(out.recorded_date));
  copyColText(stmt, 3, out.slot, sizeof(out.slot));
  out.is_late = sqlite3_column_int(stmt, 4) != 0;
  out.recorded_epoch = (long)sqlite3_column_int64(stmt, 5);

  out.has_mq135 = sqlite3_column_type(stmt, 6) != SQLITE_NULL;
  if (out.has_mq135) {
    out.mq135_voltage = (float)sqlite3_column_double(stmt, 6);
    out.mq135_rs_kohm = (float)sqlite3_column_double(stmt, 7);
    out.mq135_r0_kohm = (float)sqlite3_column_double(stmt, 8);
    out.mq135_rs_r0_ratio = (float)sqlite3_column_double(stmt, 9);
    out.mq135_estimated_co2_eq_ppm = (float)sqlite3_column_double(stmt, 10);
  }
  copyColText(stmt, 11, out.mq135_unit_label, sizeof(out.mq135_unit_label));

  out.has_dht22 = sqlite3_column_type(stmt, 12) != SQLITE_NULL;
  if (out.has_dht22) {
    out.temperature_c = (float)sqlite3_column_double(stmt, 12);
    out.humidity_pct = (float)sqlite3_column_double(stmt, 13);
  }

  out.has_mpu6050 = sqlite3_column_type(stmt, 14) != SQLITE_NULL;
  if (out.has_mpu6050) {
    out.accel_x_g = (float)sqlite3_column_double(stmt, 14);
    out.accel_y_g = (float)sqlite3_column_double(stmt, 15);
    out.accel_z_g = (float)sqlite3_column_double(stmt, 16);
    out.gyro_x_dps = (float)sqlite3_column_double(stmt, 17);
    out.gyro_y_dps = (float)sqlite3_column_double(stmt, 18);
    out.gyro_z_dps = (float)sqlite3_column_double(stmt, 19);
    out.shake_delta_g = (float)sqlite3_column_double(stmt, 20);
    out.gyro_magnitude_dps = (float)sqlite3_column_double(stmt, 21);
  }

  copyColText(stmt, 22, out.air_quality_verdict, sizeof(out.air_quality_verdict));
  copyColText(stmt, 23, out.thermal_comfort_status, sizeof(out.thermal_comfort_status));
  out.shake_detected = sqlite3_column_int(stmt, 24) != 0;
  copyColText(stmt, 25, out.shake_severity, sizeof(out.shake_severity));
  copyColText(stmt, 26, out.status, sizeof(out.status));
  copyColText(stmt, 27, out.sensor_errors, sizeof(out.sensor_errors));
}

static void seedStandards() {
  const char* seed_sql =
      "INSERT OR IGNORE INTO standards (parameter, level, min, max, unit, source_org, source_document, source_url) VALUES "
      "('mq135_estimated_co2_eq_ppm','good',0.0,1000.0,'" MQ135_UNIT_LABEL "','UBA','UBA / AIR (2008): < 1000 ppm hygienisch unbedenklich','https://www.umweltbundesamt.de'),"
      "('mq135_estimated_co2_eq_ppm','moderate',1000.0,2000.0,'" MQ135_UNIT_LABEL "','UBA','UBA / AIR (2008): 1000-2000 ppm hygienisch auffaellig','https://www.umweltbundesamt.de'),"
      "('mq135_estimated_co2_eq_ppm','poor',2000.0,NULL,'" MQ135_UNIT_LABEL "','UBA','UBA / AIR (2008): > 2000 ppm hygienisch inakzeptabel','https://www.umweltbundesamt.de'),"
      "('mq135_estimated_co2_eq_ppm','hazardous',NULL,NULL,'" MQ135_UNIT_LABEL "','UBA / CEN','No toxicological hazardous CO2 limit in UBA (2008) or CEN EN 16798-1','https://www.umweltbundesamt.de'),"
      "('co2_above_outdoor_ppm','category_1',0.0,550.0,'ppm above outdoor','CEN','CEN EN 16798-1 Annex B Table B.9 Category I','https://www.epb.center/standards/en-16798-1/'),"
      "('co2_above_outdoor_ppm','category_2',550.0,800.0,'ppm above outdoor','CEN','CEN EN 16798-1 Annex B Table B.9 Category II','https://www.epb.center/standards/en-16798-1/'),"
      "('co2_above_outdoor_ppm','category_3',800.0,1350.0,'ppm above outdoor','CEN','CEN EN 16798-1 Annex B Table B.9 Category III','https://www.epb.center/standards/en-16798-1/'),"
      "('co2_above_outdoor_ppm','category_4',1350.0,NULL,'ppm above outdoor','CEN','CEN EN 16798-1 Annex B Table B.9 Category IV','https://www.epb.center/standards/en-16798-1/'),"
      "('temperature_c','cold_minimum',18.0,NULL,'C','WHO','WHO Housing and health guidelines (2018)','https://www.who.int/publications/i/item/9789241550376'),"
      "('temperature_c','thermal_comfort_range',NULL,NULL,'C','ASHRAE','ASHRAE Standard 55 (depends on clo/met)','https://www.ashrae.org'),"
      "('humidity_pct','overnight_unoccupied_max',NULL,65.0,'%','ASHRAE','ASHRAE Standard 62.1 (Section 5.10 exception)','https://www.ashrae.org'),"
      "('humidity_pct','thermal_comfort_min',NULL,NULL,'%','ASHRAE','ASHRAE Standard 55 (no lower humidity limit)','https://www.ashrae.org'),"
      "('dew_point_c','mechanically_cooled_max',NULL,15.0,'C','ASHRAE','ASHRAE Standard 62.1 (Section 5.10)','https://www.ashrae.org'),"
      "('dew_point_c','graphical_comfort_max',NULL,16.8,'C','ASHRAE','ASHRAE Standard 55','https://www.ashrae.org'),"
      "('co_mg_m3','aqg_24h_max',NULL,4.0,'mg/m3','WHO','WHO global air quality guidelines (2021)','https://www.who.int/publications/i/item/9789240034228'),"
      "('no2_ug_m3','aqg_24h_max',NULL,25.0,'ug/m3','WHO','WHO global air quality guidelines (2021)','https://www.who.int/publications/i/item/9789240034228'),"
      "('pm25_ug_m3','aqg_24h_max',NULL,15.0,'ug/m3','WHO','WHO global air quality guidelines (2021)','https://www.who.int/publications/i/item/9789240034228');";
  execSql(seed_sql);
}

bool dbInit() {
  return dbInitWithPath(SQLITE_DB_PATH);
}

bool dbInitWithPath(const char* db_path) {
  dbClose();
  if (!LittleFS.begin(true, LITTLEFS_MOUNT_POINT)) {
    Serial.println("[DB] LittleFS mount failed");
    return false;
  }
  if (!LittleFS.exists(EXPORTS_DIR_LFS)) {
    LittleFS.mkdir(EXPORTS_DIR_LFS);
  }

  sqlite3_initialize();
  int rc = sqlite3_open(db_path, &g_db);
  if (rc != SQLITE_OK) {
    Serial.printf("[DB] sqlite3_open failed: %s\n", g_db ? sqlite3_errmsg(g_db) : "oom");
    return false;
  }

  char pragma_buf[64];
  snprintf(pragma_buf, sizeof(pragma_buf), "PRAGMA page_size = %d;", SQLITE_PAGE_SIZE);
  execSql(pragma_buf);
  snprintf(pragma_buf, sizeof(pragma_buf), "PRAGMA cache_size = -%d;", SQLITE_CACHE_KB);
  execSql(pragma_buf);
  execSql("PRAGMA journal_mode = MEMORY;");
  execSql("PRAGMA temp_store = MEMORY;");
  execSql("PRAGMA synchronous = NORMAL;");

  const char* ddl_readings =
      "CREATE TABLE IF NOT EXISTS readings ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "recorded_at TEXT NOT NULL,"
      "recorded_date TEXT NOT NULL,"
      "slot TEXT NOT NULL,"
      "is_late INTEGER NOT NULL DEFAULT 0,"
      "recorded_epoch INTEGER NOT NULL,"
      "mq135_voltage REAL,"
      "mq135_rs_kohm REAL,"
      "mq135_r0_kohm REAL,"
      "mq135_rs_r0_ratio REAL,"
      "mq135_estimated_co2_eq_ppm REAL,"
      "mq135_unit_label TEXT NOT NULL,"
      "temperature_c REAL,"
      "humidity_pct REAL,"
      "accel_x_g REAL,"
      "accel_y_g REAL,"
      "accel_z_g REAL,"
      "gyro_x_dps REAL,"
      "gyro_y_dps REAL,"
      "gyro_z_dps REAL,"
      "shake_delta_g REAL,"
      "gyro_magnitude_dps REAL,"
      "air_quality_verdict TEXT NOT NULL,"
      "thermal_comfort_status TEXT NOT NULL,"
      "shake_detected INTEGER NOT NULL DEFAULT 0,"
      "shake_severity TEXT NOT NULL,"
      "status TEXT NOT NULL DEFAULT 'ok',"
      "sensor_errors TEXT NOT NULL DEFAULT '',"
      "UNIQUE(recorded_date, slot)"
      ");"
      "CREATE INDEX IF NOT EXISTS idx_readings_epoch ON readings(recorded_epoch);"
      "CREATE INDEX IF NOT EXISTS idx_readings_date ON readings(recorded_date);";

  const char* ddl_cycles =
      "CREATE TABLE IF NOT EXISTS cycles ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "started_at TEXT NOT NULL,"
      "started_date TEXT NOT NULL,"
      "started_epoch INTEGER NOT NULL,"
      "ends_at TEXT NOT NULL,"
      "ends_date TEXT NOT NULL,"
      "ends_epoch INTEGER NOT NULL,"
      "status TEXT NOT NULL,"
      "exported_csv_path TEXT,"
      "exported_row_count INTEGER,"
      "completed_at TEXT"
      ");";

  const char* ddl_standards =
      "CREATE TABLE IF NOT EXISTS standards ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "parameter TEXT NOT NULL,"
      "level TEXT NOT NULL,"
      "min REAL,"
      "max REAL,"
      "unit TEXT NOT NULL,"
      "source_org TEXT NOT NULL,"
      "source_document TEXT NOT NULL,"
      "source_url TEXT NOT NULL,"
      "UNIQUE(parameter, level)"
      ");";

  const char* ddl_alerts =
      "CREATE TABLE IF NOT EXISTS alerts ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "created_at TEXT NOT NULL,"
      "created_epoch INTEGER NOT NULL,"
      "category TEXT NOT NULL,"
      "severity TEXT NOT NULL,"
      "metric TEXT NOT NULL,"
      "value REAL,"
      "threshold REAL,"
      "message TEXT NOT NULL,"
      "acknowledged INTEGER NOT NULL DEFAULT 0"
      ");"
      "CREATE INDEX IF NOT EXISTS idx_alerts_epoch ON alerts(created_epoch);";

  const char* ddl_cal =
      "CREATE TABLE IF NOT EXISTS calibration ("
      "sensor_name TEXT NOT NULL,"
      "param_name TEXT NOT NULL,"
      "param_value REAL NOT NULL,"
      "unit TEXT NOT NULL,"
      "updated_at TEXT NOT NULL,"
      "notes TEXT NOT NULL DEFAULT '',"
      "PRIMARY KEY (sensor_name, param_name)"
      ");";

  if (!execSql(ddl_readings) || !execSql(ddl_cycles) || !execSql(ddl_standards) ||
      !execSql(ddl_alerts) || !execSql(ddl_cal)) {
    return false;
  }

  seedStandards();
  return true;
}

void dbClose() {
  if (g_db != nullptr) {
    sqlite3_close(g_db);
    g_db = nullptr;
  }
}

bool dbInsertReading(const ReadingRecord& rec, bool& out_duplicate_skipped, long& out_id) {
  out_duplicate_skipped = false;
  out_id = -1;
  if (g_db == nullptr) return false;

  const char* sql =
      "INSERT INTO readings ("
      "recorded_at, recorded_date, slot, is_late, recorded_epoch,"
      "mq135_voltage, mq135_rs_kohm, mq135_r0_kohm, mq135_rs_r0_ratio, mq135_estimated_co2_eq_ppm, mq135_unit_label,"
      "temperature_c, humidity_pct,"
      "accel_x_g, accel_y_g, accel_z_g, gyro_x_dps, gyro_y_dps, gyro_z_dps, shake_delta_g, gyro_magnitude_dps,"
      "air_quality_verdict, thermal_comfort_status, shake_detected, shake_severity, status, sensor_errors"
      ") VALUES (?,?,?,?,?, ?,?,?,?,?,?, ?,?, ?,?,?,?,?,?,?,?, ?,?,?,?,?,?) "
      "ON CONFLICT(recorded_date, slot) DO NOTHING;";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  sqlite3_bind_text(stmt, 1, rec.recorded_at, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 2, rec.recorded_date, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 3, rec.slot, -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(stmt, 4, rec.is_late ? 1 : 0);
  sqlite3_bind_int64(stmt, 5, (sqlite3_int64)rec.recorded_epoch);

  bindNullableDouble(stmt, 6, rec.has_mq135, rec.mq135_voltage);
  bindNullableDouble(stmt, 7, rec.has_mq135, rec.mq135_rs_kohm);
  bindNullableDouble(stmt, 8, rec.has_mq135, rec.mq135_r0_kohm);
  bindNullableDouble(stmt, 9, rec.has_mq135, rec.mq135_rs_r0_ratio);
  bindNullableDouble(stmt, 10, rec.has_mq135, rec.mq135_estimated_co2_eq_ppm);
  sqlite3_bind_text(stmt, 11, rec.mq135_unit_label, -1, SQLITE_TRANSIENT);

  bindNullableDouble(stmt, 12, rec.has_dht22, rec.temperature_c);
  bindNullableDouble(stmt, 13, rec.has_dht22, rec.humidity_pct);

  bindNullableDouble(stmt, 14, rec.has_mpu6050, rec.accel_x_g);
  bindNullableDouble(stmt, 15, rec.has_mpu6050, rec.accel_y_g);
  bindNullableDouble(stmt, 16, rec.has_mpu6050, rec.accel_z_g);
  bindNullableDouble(stmt, 17, rec.has_mpu6050, rec.gyro_x_dps);
  bindNullableDouble(stmt, 18, rec.has_mpu6050, rec.gyro_y_dps);
  bindNullableDouble(stmt, 19, rec.has_mpu6050, rec.gyro_z_dps);
  bindNullableDouble(stmt, 20, rec.has_mpu6050, rec.shake_delta_g);
  bindNullableDouble(stmt, 21, rec.has_mpu6050, rec.gyro_magnitude_dps);

  sqlite3_bind_text(stmt, 22, rec.air_quality_verdict, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 23, rec.thermal_comfort_status, -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(stmt, 24, rec.shake_detected ? 1 : 0);
  sqlite3_bind_text(stmt, 25, rec.shake_severity, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 26, rec.status, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 27, rec.sensor_errors, -1, SQLITE_TRANSIENT);

  int rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  if (rc != SQLITE_DONE) {
    return false;
  }

  if (sqlite3_changes(g_db) == 0) {
    out_duplicate_skipped = true;
  } else {
    out_id = (long)sqlite3_last_insert_rowid(g_db);
  }
  return true;
}

bool dbHasReadingForSlot(const char* recorded_date, const char* slot) {
  if (g_db == nullptr) return false;
  sqlite3_stmt* stmt = nullptr;
  const char* sql = "SELECT 1 FROM readings WHERE recorded_date = ? AND slot = ? LIMIT 1;";
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
  sqlite3_bind_text(stmt, 1, recorded_date, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 2, slot, -1, SQLITE_TRANSIENT);
  bool exists = (sqlite3_step(stmt) == SQLITE_ROW);
  sqlite3_finalize(stmt);
  return exists;
}

bool dbGetLatestReading(ReadingRecord& out) {
  memset(&out, 0, sizeof(out));
  if (g_db == nullptr) return false;
  const char* sql =
      "SELECT id, recorded_at, recorded_date, slot, is_late, recorded_epoch,"
      "mq135_voltage, mq135_rs_kohm, mq135_r0_kohm, mq135_rs_r0_ratio, mq135_estimated_co2_eq_ppm, mq135_unit_label,"
      "temperature_c, humidity_pct,"
      "accel_x_g, accel_y_g, accel_z_g, gyro_x_dps, gyro_y_dps, gyro_z_dps, shake_delta_g, gyro_magnitude_dps,"
      "air_quality_verdict, thermal_comfort_status, shake_detected, shake_severity, status, sensor_errors "
      "FROM readings ORDER BY recorded_epoch DESC, id DESC LIMIT 1;";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
  bool found = false;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    readRowToReading(stmt, out);
    found = true;
  }
  sqlite3_finalize(stmt);
  return found;
}

int dbGetRecentReadings(ReadingRecord* out_arr, int max_count) {
  if (g_db == nullptr || out_arr == nullptr || max_count <= 0) return 0;
  const char* sql =
      "SELECT id, recorded_at, recorded_date, slot, is_late, recorded_epoch,"
      "mq135_voltage, mq135_rs_kohm, mq135_r0_kohm, mq135_rs_r0_ratio, mq135_estimated_co2_eq_ppm, mq135_unit_label,"
      "temperature_c, humidity_pct,"
      "accel_x_g, accel_y_g, accel_z_g, gyro_x_dps, gyro_y_dps, gyro_z_dps, shake_delta_g, gyro_magnitude_dps,"
      "air_quality_verdict, thermal_comfort_status, shake_detected, shake_severity, status, sensor_errors "
      "FROM readings ORDER BY recorded_epoch DESC, id DESC LIMIT ?;";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
  sqlite3_bind_int(stmt, 1, max_count);
  int count = 0;
  while (count < max_count && sqlite3_step(stmt) == SQLITE_ROW) {
    readRowToReading(stmt, out_arr[count]);
    count++;
  }
  sqlite3_finalize(stmt);
  return count;
}

long dbCountReadings() {
  if (g_db == nullptr) return 0;
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(g_db, "SELECT COUNT(*) FROM readings;", -1, &stmt, nullptr) != SQLITE_OK) {
    return 0;
  }
  long cnt = 0;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    cnt = (long)sqlite3_column_int64(stmt, 0);
  }
  sqlite3_finalize(stmt);
  return cnt;
}

bool dbInsertAlertWithCooldown(const AlertRecord& alert, long cooldown_seconds, long now_epoch) {
  if (g_db == nullptr) return false;
  if (cooldown_seconds > 0) {
    const char* check_sql =
        "SELECT id FROM alerts WHERE category = ? AND metric = ? AND severity = ? "
        "AND created_epoch >= ? LIMIT 1;";
    sqlite3_stmt* chk = nullptr;
    if (sqlite3_prepare_v2(g_db, check_sql, -1, &chk, nullptr) == SQLITE_OK) {
      sqlite3_bind_text(chk, 1, alert.category, -1, SQLITE_TRANSIENT);
      sqlite3_bind_text(chk, 2, alert.metric, -1, SQLITE_TRANSIENT);
      sqlite3_bind_text(chk, 3, alert.severity, -1, SQLITE_TRANSIENT);
      sqlite3_bind_int64(chk, 4, (sqlite3_int64)(now_epoch - cooldown_seconds));
      bool suppressed = (sqlite3_step(chk) == SQLITE_ROW);
      sqlite3_finalize(chk);
      if (suppressed) return true;
    }
  }

  const char* ins_sql =
      "INSERT INTO alerts (created_at, created_epoch, category, severity, metric, value, threshold, message, acknowledged) "
      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, 0);";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(g_db, ins_sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
  sqlite3_bind_text(stmt, 1, alert.created_at, -1, SQLITE_TRANSIENT);
  sqlite3_bind_int64(stmt, 2, (sqlite3_int64)alert.created_epoch);
  sqlite3_bind_text(stmt, 3, alert.category, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 4, alert.severity, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 5, alert.metric, -1, SQLITE_TRANSIENT);
  bindNullableDouble(stmt, 6, alert.has_value, alert.value);
  bindNullableDouble(stmt, 7, alert.has_threshold, alert.threshold);
  sqlite3_bind_text(stmt, 8, alert.message, -1, SQLITE_TRANSIENT);
  bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
  sqlite3_finalize(stmt);
  return ok;
}

int dbGetAlerts(AlertRecord* out_arr, int max_count, bool active_only) {
  if (g_db == nullptr || out_arr == nullptr || max_count <= 0) return 0;
  const char* sql = active_only
                        ? "SELECT id, created_at, created_epoch, category, severity, metric, value, threshold, message, acknowledged FROM alerts WHERE acknowledged = 0 ORDER BY created_epoch DESC, id DESC LIMIT ?;"
                        : "SELECT id, created_at, created_epoch, category, severity, metric, value, threshold, message, acknowledged FROM alerts ORDER BY created_epoch DESC, id DESC LIMIT ?;";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
  sqlite3_bind_int(stmt, 1, max_count);
  int count = 0;
  while (count < max_count && sqlite3_step(stmt) == SQLITE_ROW) {
    AlertRecord& a = out_arr[count];
    memset(&a, 0, sizeof(a));
    a.id = (long)sqlite3_column_int64(stmt, 0);
    copyColText(stmt, 1, a.created_at, sizeof(a.created_at));
    a.created_epoch = (long)sqlite3_column_int64(stmt, 2);
    copyColText(stmt, 3, a.category, sizeof(a.category));
    copyColText(stmt, 4, a.severity, sizeof(a.severity));
    copyColText(stmt, 5, a.metric, sizeof(a.metric));
    a.has_value = sqlite3_column_type(stmt, 6) != SQLITE_NULL;
    if (a.has_value) a.value = (float)sqlite3_column_double(stmt, 6);
    a.has_threshold = sqlite3_column_type(stmt, 7) != SQLITE_NULL;
    if (a.has_threshold) a.threshold = (float)sqlite3_column_double(stmt, 7);
    copyColText(stmt, 8, a.message, sizeof(a.message));
    a.acknowledged = sqlite3_column_int(stmt, 9) != 0;
    count++;
  }
  sqlite3_finalize(stmt);
  return count;
}

bool dbAcknowledgeAlert(long alert_id) {
  if (g_db == nullptr) return false;
  sqlite3_stmt* stmt = nullptr;
  const char* sql = "UPDATE alerts SET acknowledged = 1 WHERE id = ? AND acknowledged = 0;";
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
  sqlite3_bind_int64(stmt, 1, (sqlite3_int64)alert_id);
  bool ok = (sqlite3_step(stmt) == SQLITE_DONE) && (sqlite3_changes(g_db) > 0);
  sqlite3_finalize(stmt);
  return ok;
}

bool dbGetCalibration(const char* sensor_name, const char* param_name, float& out_value) {
  if (g_db == nullptr) return false;
  sqlite3_stmt* stmt = nullptr;
  const char* sql = "SELECT param_value FROM calibration WHERE sensor_name = ? AND param_name = ? LIMIT 1;";
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
  sqlite3_bind_text(stmt, 1, sensor_name, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 2, param_name, -1, SQLITE_TRANSIENT);
  bool found = false;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    out_value = (float)sqlite3_column_double(stmt, 0);
    found = true;
  }
  sqlite3_finalize(stmt);
  return found;
}

bool dbSetCalibration(const char* sensor_name, const char* param_name, float value,
                      const char* unit, const char* updated_at, const char* notes) {
  if (g_db == nullptr) return false;
  const char* sql =
      "INSERT INTO calibration (sensor_name, param_name, param_value, unit, updated_at, notes) "
      "VALUES (?, ?, ?, ?, ?, ?) "
      "ON CONFLICT(sensor_name, param_name) DO UPDATE SET "
      "param_value = excluded.param_value, unit = excluded.unit, "
      "updated_at = excluded.updated_at, notes = excluded.notes;";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
  sqlite3_bind_text(stmt, 1, sensor_name, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 2, param_name, -1, SQLITE_TRANSIENT);
  sqlite3_bind_double(stmt, 3, (double)value);
  sqlite3_bind_text(stmt, 4, unit, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 5, updated_at, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 6, notes ? notes : "", -1, SQLITE_TRANSIENT);
  bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
  sqlite3_finalize(stmt);
  return ok;
}

int dbGetStandards(const char* parameter_filter, StandardRow* out_arr, int max_count) {
  if (g_db == nullptr || out_arr == nullptr || max_count <= 0) return 0;
  const char* sql = (parameter_filter != nullptr && parameter_filter[0] != '\0')
                        ? "SELECT parameter, level, min, max, unit, source_org, source_document, source_url FROM standards WHERE parameter = ? ORDER BY id ASC LIMIT ?;"
                        : "SELECT parameter, level, min, max, unit, source_org, source_document, source_url FROM standards ORDER BY id ASC LIMIT ?;";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

  if (parameter_filter != nullptr && parameter_filter[0] != '\0') {
    sqlite3_bind_text(stmt, 1, parameter_filter, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, max_count);
  } else {
    sqlite3_bind_int(stmt, 1, max_count);
  }

  int count = 0;
  while (count < max_count && sqlite3_step(stmt) == SQLITE_ROW) {
    StandardRow& row = out_arr[count];
    memset(&row, 0, sizeof(row));
    copyColText(stmt, 0, row.parameter, sizeof(row.parameter));
    copyColText(stmt, 1, row.level, sizeof(row.level));
    row.has_min = sqlite3_column_type(stmt, 2) != SQLITE_NULL;
    if (row.has_min) row.min_val = (float)sqlite3_column_double(stmt, 2);
    row.has_max = sqlite3_column_type(stmt, 3) != SQLITE_NULL;
    if (row.has_max) row.max_val = (float)sqlite3_column_double(stmt, 3);
    copyColText(stmt, 4, row.unit, sizeof(row.unit));
    copyColText(stmt, 5, row.source_org, sizeof(row.source_org));
    copyColText(stmt, 6, row.source_document, sizeof(row.source_document));
    copyColText(stmt, 7, row.source_url, sizeof(row.source_url));
    count++;
  }
  sqlite3_finalize(stmt);
  return count;
}

static void formatDateOffset(long base_epoch, int delta_days, char* out_iso, size_t iso_len, char* out_date, size_t date_len) {
  time_t t = (time_t)(base_epoch + (long)delta_days * 86400L);
  struct tm tm_val;
  localtime_r(&t, &tm_val);
  strftime(out_iso, iso_len, "%Y-%m-%dT%H:%M:%S+05:30", &tm_val);
  strftime(out_date, date_len, "%Y-%m-%d", &tm_val);
}

static int dateDiffDays(const char* start_yyyy_mm_dd, const char* current_yyyy_mm_dd) {
  struct tm tm_s = {};
  struct tm tm_c = {};
  if (sscanf(start_yyyy_mm_dd, "%d-%d-%d", &tm_s.tm_year, &tm_s.tm_mon, &tm_s.tm_mday) != 3 ||
      sscanf(current_yyyy_mm_dd, "%d-%d-%d", &tm_c.tm_year, &tm_c.tm_mon, &tm_c.tm_mday) != 3) {
    return 0;
  }
  tm_s.tm_year -= 1900;
  tm_s.tm_mon -= 1;
  tm_s.tm_hour = 12;
  tm_c.tm_year -= 1900;
  tm_c.tm_mon -= 1;
  tm_c.tm_hour = 12;
  time_t ts = mktime(&tm_s);
  time_t tc = mktime(&tm_c);
  if (ts == (time_t)-1 || tc == (time_t)-1) return 0;
  long diff = (long)difftime(tc, ts) / 86400L;
  return diff > 0 ? (int)diff : 0;
}

bool dbEnsureActiveCycle(long now_epoch, const char* now_iso, const char* today_date, CycleInfo& out) {
  memset(&out, 0, sizeof(out));
  if (g_db == nullptr) return false;

  sqlite3_stmt* stmt = nullptr;
  const char* sel_sql =
      "SELECT id, started_at, started_date, ends_at, ends_date, status "
      "FROM cycles WHERE status = 'active' ORDER BY id DESC LIMIT 1;";
  if (sqlite3_prepare_v2(g_db, sel_sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
  bool found = (sqlite3_step(stmt) == SQLITE_ROW);
  if (found) {
    out.valid = true;
    out.cycle_id = (long)sqlite3_column_int64(stmt, 0);
    copyColText(stmt, 1, out.started_at, sizeof(out.started_at));
    copyColText(stmt, 2, out.started_date, sizeof(out.started_date));
    copyColText(stmt, 3, out.ends_at, sizeof(out.ends_at));
    copyColText(stmt, 4, out.ends_date, sizeof(out.ends_date));
    copyColText(stmt, 5, out.status, sizeof(out.status));
  }
  sqlite3_finalize(stmt);

  if (!found) {
    char ends_iso[32];
    char ends_date[12];
    formatDateOffset(now_epoch, CYCLE_LENGTH_DAYS - 1, ends_iso, sizeof(ends_iso), ends_date, sizeof(ends_date));
    long ends_epoch = now_epoch + (long)(CYCLE_LENGTH_DAYS - 1) * 86400L;

    const char* ins_sql =
        "INSERT INTO cycles (started_at, started_date, started_epoch, ends_at, ends_date, ends_epoch, status) "
        "VALUES (?, ?, ?, ?, ?, ?, 'active');";
    sqlite3_stmt* ins = nullptr;
    if (sqlite3_prepare_v2(g_db, ins_sql, -1, &ins, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(ins, 1, now_iso, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(ins, 2, today_date, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(ins, 3, (sqlite3_int64)now_epoch);
    sqlite3_bind_text(ins, 4, ends_iso, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(ins, 5, ends_date, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(ins, 6, (sqlite3_int64)ends_epoch);
    bool ok = (sqlite3_step(ins) == SQLITE_DONE);
    sqlite3_finalize(ins);
    if (!ok) return false;

    out.valid = true;
    out.cycle_id = (long)sqlite3_last_insert_rowid(g_db);
    snprintf(out.started_at, sizeof(out.started_at), "%s", now_iso);
    snprintf(out.started_date, sizeof(out.started_date), "%s", today_date);
    snprintf(out.ends_at, sizeof(out.ends_at), "%s", ends_iso);
    snprintf(out.ends_date, sizeof(out.ends_date), "%s", ends_date);
    snprintf(out.status, sizeof(out.status), "active");
  }

  out.cycle_length_days = CYCLE_LENGTH_DAYS;
  int elapsed = dateDiffDays(out.started_date, today_date);
  out.day_number = elapsed + 1;
  if (out.day_number > CYCLE_LENGTH_DAYS) out.day_number = CYCLE_LENGTH_DAYS;
  out.days_remaining = CYCLE_LENGTH_DAYS - out.day_number;
  if (out.days_remaining < 0) out.days_remaining = 0;
  snprintf(out.next_purge_date, sizeof(out.next_purge_date), "%s", out.ends_date);
  return true;
}

bool dbGetCycleInfo(long now_epoch, const char* now_iso, const char* today_date, CycleInfo& out) {
  return dbEnsureActiveCycle(now_epoch, now_iso, today_date, out);
}

static bool exportAllReadingsToCsv(const char* lfs_path, long& out_db_count, long& out_csv_count) {
  if (g_force_export_fail) {
    Serial.println("[DB] Simulated export failure active; aborting CSV export");
    return false;
  }
  out_db_count = dbCountReadings();
  out_csv_count = 0;

  File f = LittleFS.open(lfs_path, "w");
  if (!f) {
    Serial.printf("[DB] Failed to open CSV for write: %s\n", lfs_path);
    return false;
  }

  f.println("id,recorded_at,recorded_date,slot,is_late,recorded_epoch,mq135_voltage,mq135_rs_kohm,mq135_r0_kohm,mq135_rs_r0_ratio,mq135_estimated_co2_eq_ppm,mq135_unit_label,temperature_c,humidity_pct,shake_delta_g,gyro_magnitude_dps,air_quality_verdict,thermal_comfort_status,shake_detected,shake_severity,status,sensor_errors");

  const char* sql =
      "SELECT id, recorded_at, recorded_date, slot, is_late, recorded_epoch,"
      "mq135_voltage, mq135_rs_kohm, mq135_r0_kohm, mq135_rs_r0_ratio, mq135_estimated_co2_eq_ppm, mq135_unit_label,"
      "temperature_c, humidity_pct,"
      "accel_x_g, accel_y_g, accel_z_g, gyro_x_dps, gyro_y_dps, gyro_z_dps, shake_delta_g, gyro_magnitude_dps,"
      "air_quality_verdict, thermal_comfort_status, shake_detected, shake_severity, status, sensor_errors "
      "FROM readings ORDER BY recorded_epoch ASC, id ASC;";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    f.close();
    return false;
  }

  char line[512];
  ReadingRecord r;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    readRowToReading(stmt, r);
    snprintf(
        line, sizeof(line),
        "%ld,%s,%s,%s,%d,%ld,%.4f,%.4f,%.4f,%.4f,%.2f,\"%s\",%.2f,%.2f,%.4f,%.3f,%s,%s,%d,%s,%s,\"%s\"",
        r.id, r.recorded_at, r.recorded_date, r.slot, r.is_late ? 1 : 0, r.recorded_epoch,
        r.has_mq135 ? r.mq135_voltage : 0.0f,
        r.has_mq135 ? r.mq135_rs_kohm : 0.0f,
        r.has_mq135 ? r.mq135_r0_kohm : 0.0f,
        r.has_mq135 ? r.mq135_rs_r0_ratio : 0.0f,
        r.has_mq135 ? r.mq135_estimated_co2_eq_ppm : 0.0f,
        r.mq135_unit_label,
        r.has_dht22 ? r.temperature_c : 0.0f,
        r.has_dht22 ? r.humidity_pct : 0.0f,
        r.has_mpu6050 ? r.shake_delta_g : 0.0f,
        r.has_mpu6050 ? r.gyro_magnitude_dps : 0.0f,
        r.air_quality_verdict, r.thermal_comfort_status,
        r.shake_detected ? 1 : 0, r.shake_severity, r.status, r.sensor_errors);
    f.println(line);
  }
  sqlite3_finalize(stmt);
  f.flush();
  f.close();

  // Re-open CSV and verify exact row count matches DB before deleting anything
  File verify = LittleFS.open(lfs_path, "r");
  if (!verify) {
    Serial.printf("[DB] Failed to reopen CSV for verification: %s\n", lfs_path);
    return false;
  }
  bool header_skipped = false;
  while (verify.available()) {
    String row_str = verify.readStringUntil('\n');
    row_str.trim();
    if (row_str.length() == 0) continue;
    if (!header_skipped) {
      header_skipped = true;
      continue;
    }
    out_csv_count++;
  }
  verify.close();

  if (out_csv_count != out_db_count) {
    Serial.printf("[DB] CSV verification mismatch: csv=%ld db=%ld; aborting delete\n",
                  out_csv_count, out_db_count);
    return false;
  }
  return true;
}

bool dbExportCurrentCycleCsv(long cycle_id, const char* today_date, char* out_lfs_path, size_t path_len, long& out_row_count) {
  if (g_db == nullptr) return false;
  snprintf(out_lfs_path, path_len, "%s/cycle_%ld_%s.csv", EXPORTS_DIR_LFS, cycle_id, today_date);
  long db_count = 0;
  long csv_count = 0;
  if (!exportAllReadingsToCsv(out_lfs_path, db_count, csv_count)) {
    return false;
  }
  out_row_count = csv_count;
  return true;
}

bool dbCompleteCycleAndPurge(long cycle_id, long now_epoch, const char* now_iso, const char* today_date,
                             char* out_csv_path, size_t csv_path_len, long& out_exported_rows) {
  if (g_db == nullptr) return false;
  snprintf(out_csv_path, csv_path_len, "%s/cycle_%ld_%s.csv", EXPORTS_DIR_LFS, cycle_id, today_date);

  long db_count = 0;
  long csv_count = 0;
  if (!exportAllReadingsToCsv(out_csv_path, db_count, csv_count)) {
    return false;  // Never delete readings if export or verification failed
  }

  if (!execSql("DELETE FROM readings;")) {
    return false;
  }
  execSql("VACUUM;");

  const char* upd_sql =
      "UPDATE cycles SET status = 'completed', exported_csv_path = ?, "
      "exported_row_count = ?, completed_at = ? WHERE id = ?;";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(g_db, upd_sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
  sqlite3_bind_text(stmt, 1, out_csv_path, -1, SQLITE_TRANSIENT);
  sqlite3_bind_int64(stmt, 2, (sqlite3_int64)csv_count);
  sqlite3_bind_text(stmt, 3, now_iso, -1, SQLITE_TRANSIENT);
  sqlite3_bind_int64(stmt, 4, (sqlite3_int64)cycle_id);
  bool upd_ok = (sqlite3_step(stmt) == SQLITE_DONE);
  sqlite3_finalize(stmt);
  if (!upd_ok) return false;

  out_exported_rows = csv_count;
  CycleInfo next_cycle;
  return dbEnsureActiveCycle(now_epoch, now_iso, today_date, next_cycle);
}
