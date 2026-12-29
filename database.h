#pragma once

#include <Arduino.h>

struct ReadingRecord {
  bool valid;
  long id;
  char recorded_at[32];
  char recorded_date[12];
  char slot[28];
  bool is_late;
  long recorded_epoch;

  bool has_mq135;
  float mq135_voltage;
  float mq135_rs_kohm;
  float mq135_r0_kohm;
  float mq135_rs_r0_ratio;
  float mq135_estimated_co2_eq_ppm;
  char mq135_unit_label[48];

  bool has_dht22;
  float temperature_c;
  float humidity_pct;

  bool has_mpu6050;
  float accel_x_g;
  float accel_y_g;
  float accel_z_g;
  float gyro_x_dps;
  float gyro_y_dps;
  float gyro_z_dps;
  float shake_delta_g;
  float gyro_magnitude_dps;

  char air_quality_verdict[24];
  char thermal_comfort_status[24];
  bool shake_detected;
  char shake_severity[16];
  char status[16];
  char sensor_errors[192];
};

struct CycleInfo {
  bool valid;
  long cycle_id;
  char started_at[32];
  char started_date[12];
  char ends_at[32];
  char ends_date[12];
  char status[16];
  int cycle_length_days;
  int day_number;
  int days_remaining;
  char next_purge_date[12];
};

struct StandardRow {
  char parameter[36];
  char level[28];
  bool has_min;
  float min_val;
  bool has_max;
  float max_val;
  char unit[44];
  char source_org[24];
  char source_document[128];
  char source_url[96];
};

struct AlertRecord {
  long id;
  char created_at[32];
  long created_epoch;
  char category[24];
  char severity[16];
  char metric[32];
  bool has_value;
  float value;
  bool has_threshold;
  float threshold;
  char message[160];
  bool acknowledged;
};

bool dbInit();
bool dbInitWithPath(const char* db_path);
void dbClose();
void dbSetForceExportFailForTest(bool fail);

bool dbInsertReading(const ReadingRecord& rec, bool& out_duplicate_skipped, long& out_id);
bool dbHasReadingForSlot(const char* recorded_date, const char* slot);
bool dbGetLatestReading(ReadingRecord& out);
int dbGetRecentReadings(ReadingRecord* out_arr, int max_count);
long dbCountReadings();

bool dbInsertAlertWithCooldown(const AlertRecord& alert, long cooldown_seconds, long now_epoch);
int dbGetAlerts(AlertRecord* out_arr, int max_count, bool active_only);
bool dbAcknowledgeAlert(long alert_id);

bool dbGetCalibration(const char* sensor_name, const char* param_name, float& out_value);
bool dbSetCalibration(const char* sensor_name, const char* param_name, float value, const char* unit, const char* updated_at, const char* notes);

int dbGetStandards(const char* parameter_filter, StandardRow* out_arr, int max_count);

bool dbEnsureActiveCycle(long now_epoch, const char* now_iso, const char* today_date, CycleInfo& out);
bool dbGetCycleInfo(long now_epoch, const char* now_iso, const char* today_date, CycleInfo& out);
bool dbExportCurrentCycleCsv(long cycle_id, const char* today_date, char* out_lfs_path, size_t path_len, long& out_row_count);
bool dbCompleteCycleAndPurge(long cycle_id, long now_epoch, const char* now_iso, const char* today_date, char* out_csv_path, size_t csv_path_len, long& out_exported_rows);
