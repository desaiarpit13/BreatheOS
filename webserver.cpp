#include "webserver.h"
#include "config.h"
#include "database.h"
#include "scheduler.h"
#include "secrets.h"
#include "sensors.h"

#include <LittleFS.h>
#include <WebServer.h>
#include <WiFi.h>
#include <stdio.h>
#include <string.h>

static WebServer g_server(WEBSERVER_PORT);

static void sendJson(int code, const char* body) {
  g_server.send(code, "application/json", body);
}

static void formatReadingJson(const ReadingRecord& r, char* buf, size_t len) {
  snprintf(
      buf, len,
      "{\"id\":%ld,\"recorded_at\":\"%s\",\"recorded_date\":\"%s\",\"slot\":\"%s\","
      "\"is_late\":%s,\"recorded_epoch\":%ld,"
      "\"mq135_voltage\":%.4f,\"mq135_rs_kohm\":%.4f,\"mq135_r0_kohm\":%.4f,"
      "\"mq135_rs_r0_ratio\":%.4f,\"mq135_estimated_co2_eq_ppm\":%.2f,"
      "\"mq135_unit_label\":\"%s\","
      "\"temperature_c\":%.2f,\"humidity_pct\":%.2f,"
      "\"shake_delta_g\":%.4f,\"gyro_magnitude_dps\":%.3f,"
      "\"air_quality_verdict\":\"%s\",\"thermal_comfort_status\":\"%s\","
      "\"shake_detected\":%s,\"shake_severity\":\"%s\","
      "\"status\":\"%s\",\"sensor_errors\":\"%s\"}",
      r.id, r.recorded_at, r.recorded_date, r.slot,
      r.is_late ? "true" : "false", r.recorded_epoch,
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
      r.shake_detected ? "true" : "false", r.shake_severity,
      r.status, r.sensor_errors);
}

static void handleHealth() {
  char buf[384];
  snprintf(
      buf, sizeof(buf),
      "{\"status\":\"ok\",\"platform\":\"esp32\",\"timezone\":\"Asia/Kolkata\","
      "\"ntp_synced\":%s,\"mock_sensors\":%s,\"mq135_unit_label\":\"%s\","
      "\"mq135_r0_kohm\":%.4f,\"readings_count\":%ld,\"free_heap_bytes\":%u}",
      schedulerIsNtpSynced() ? "true" : "false",
      ENABLE_MOCK_SENSORS ? "true" : "false",
      MQ135_UNIT_LABEL,
      sensorsGetR0Kohm(),
      dbCountReadings(),
      (unsigned int)ESP.getFreeHeap());
  sendJson(200, buf);
}

static void handleLatestReading() {
  ReadingRecord r;
  if (!getLatestReading(r)) {
    sendJson(404, "{\"detail\":\"No sensor readings recorded yet\"}");
    return;
  }
  char buf[1024];
  formatReadingJson(r, buf, sizeof(buf));
  sendJson(200, buf);
}

static void handleCycle() {
  CycleInfo c;
  if (!getCycleInfo(c)) {
    sendJson(503, "{\"detail\":\"Cycle info unavailable until NTP syncs\"}");
    return;
  }
  char buf[320];
  snprintf(
      buf, sizeof(buf),
      "{\"cycle_id\":%ld,\"started_at\":\"%s\",\"ends_at\":\"%s\",\"status\":\"%s\","
      "\"cycle_length_days\":%d,\"day_number\":%d,\"days_remaining\":%d,\"next_purge_date\":\"%s\"}",
      c.cycle_id, c.started_at, c.ends_at, c.status,
      c.cycle_length_days, c.day_number, c.days_remaining, c.next_purge_date);
  sendJson(200, buf);
}

static void handleNextSlot() {
  NextSlotInfo ns;
  if (!getNextSlot(ns)) {
    sendJson(503, "{\"detail\":\"Next slot unavailable until NTP syncs\"}");
    return;
  }
  char buf[256];
  snprintf(
      buf, sizeof(buf),
      "{\"slot\":\"%s\",\"next_slot_at\":\"%s\",\"warmup_at\":\"%s\","
      "\"warmup_minutes_before_slot\":%d,\"timezone\":\"Asia/Kolkata\"}",
      ns.slot, ns.next_slot_at, ns.warmup_at, ns.warmup_minutes_before_slot);
  sendJson(200, buf);
}

static void handleStandards() {
  StandardRow rows[20];
  int count = dbGetStandards("", rows, 20);
  g_server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  g_server.send(200, "application/json", "");

  char hdr[48];
  snprintf(hdr, sizeof(hdr), "{\"count\":%d,\"items\":[", count);
  g_server.sendContent(hdr);

  char item[420];
  char min_buf[24];
  char max_buf[24];
  for (int i = 0; i < count; ++i) {
    if (rows[i].has_min) snprintf(min_buf, sizeof(min_buf), "%.2f", rows[i].min_val);
    else snprintf(min_buf, sizeof(min_buf), "null");
    if (rows[i].has_max) snprintf(max_buf, sizeof(max_buf), "%.2f", rows[i].max_val);
    else snprintf(max_buf, sizeof(max_buf), "null");

    snprintf(
        item, sizeof(item),
        "%s{\"parameter\":\"%s\",\"level\":\"%s\",\"min\":%s,\"max\":%s,"
        "\"unit\":\"%s\",\"source_org\":\"%s\",\"source_document\":\"%s\",\"source_url\":\"%s\"}",
        (i > 0) ? "," : "",
        rows[i].parameter, rows[i].level, min_buf, max_buf,
        rows[i].unit, rows[i].source_org, rows[i].source_document, rows[i].source_url);
    g_server.sendContent(item);
  }
  g_server.sendContent("]}");
  g_server.sendContent("");
}

static void handleAlerts() {
  bool active_only = g_server.hasArg("active_only") && g_server.arg("active_only") == "true";
  AlertRecord alerts[20];
  int count = dbGetAlerts(alerts, 20, active_only);

  g_server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  g_server.send(200, "application/json", "");
  char hdr[32];
  snprintf(hdr, sizeof(hdr), "{\"count\":%d,\"items\":[", count);
  g_server.sendContent(hdr);

  char item[360];
  for (int i = 0; i < count; ++i) {
    snprintf(
        item, sizeof(item),
        "%s{\"id\":%ld,\"created_at\":\"%s\",\"category\":\"%s\",\"severity\":\"%s\","
        "\"metric\":\"%s\",\"message\":\"%s\",\"acknowledged\":%s}",
        (i > 0) ? "," : "",
        alerts[i].id, alerts[i].created_at, alerts[i].category, alerts[i].severity,
        alerts[i].metric, alerts[i].message, alerts[i].acknowledged ? "true" : "false");
    g_server.sendContent(item);
  }
  g_server.sendContent("]}");
  g_server.sendContent("");
}

static void handleExportCsv() {
  char lfs_path[64] = "";
  long rows = 0;
  if (!schedulerExportCurrentCycleCsv(lfs_path, sizeof(lfs_path), rows)) {
    sendJson(503, "{\"detail\":\"CSV export failed or NTP not synced\"}");
    return;
  }
  File csv_file = LittleFS.open(lfs_path, "r");
  if (!csv_file) {
    sendJson(500, "{\"detail\":\"Exported CSV file missing on LittleFS\"}");
    return;
  }
  const char* basename = strrchr(lfs_path, '/');
  basename = basename ? (basename + 1) : "cycle.csv";
  char disp[96];
  snprintf(disp, sizeof(disp), "attachment; filename=\"%s\"", basename);
  g_server.sendHeader("Content-Disposition", disp);
  g_server.streamFile(csv_file, "text/csv");
  csv_file.close();
}

#if ENABLE_ADMIN_ENDPOINTS
static bool checkAdminAuth() {
  if (g_server.hasHeader("X-Admin-Token") && g_server.header("X-Admin-Token") == ADMIN_API_TOKEN) {
    return true;
  }
  if (g_server.hasHeader("Authorization")) {
    String expected = String("Bearer ") + ADMIN_API_TOKEN;
    if (g_server.header("Authorization") == expected) {
      return true;
    }
  }
  sendJson(401, "{\"detail\":\"Unauthorized: valid admin token required\"}");
  return false;
}

static void handleAckAlert() {
  if (!checkAdminAuth()) return;
  if (!g_server.hasArg("id")) {
    sendJson(400, "{\"detail\":\"Missing id query parameter\"}");
    return;
  }
  long alert_id = g_server.arg("id").toInt();
  if (!dbAcknowledgeAlert(alert_id)) {
    sendJson(404, "{\"detail\":\"Alert not found or already acknowledged\"}");
    return;
  }
  char buf[64];
  snprintf(buf, sizeof(buf), "{\"alert_id\":%ld,\"acknowledged\":true}", alert_id);
  sendJson(200, buf);
}

static void handleSampleNow() {
  if (!checkAdminAuth()) return;
  ReadingRecord rec;
  if (!schedulerTriggerManualSample(&rec)) {
    sendJson(503, "{\"detail\":\"Sampling failed or NTP not synced\"}");
    return;
  }
  char buf[768];
  formatReadingJson(rec, buf, sizeof(buf));
  sendJson(200, buf);
}

static void handleCalibrateMq135() {
  if (!checkAdminAuth()) return;
  float new_r0 = 0.0f;
  if (!schedulerCalibrateMq135(new_r0)) {
    sendJson(500, "{\"detail\":\"MQ-135 clean-air calibration failed\"}");
    return;
  }
  char buf[192];
  snprintf(buf, sizeof(buf),
           "{\"sensor\":\"mq135\",\"param\":\"r0_kohm\",\"value\":%.4f,\"baseline_label\":\"%s\"}",
           new_r0, MQ135_UNIT_LABEL);
  sendJson(200, buf);
}
#endif

void webserverInit() {
  g_server.on("/health", HTTP_GET, handleHealth);
  g_server.on("/readings/latest", HTTP_GET, handleLatestReading);
  g_server.on("/cycle", HTTP_GET, handleCycle);
  g_server.on("/next-slot", HTTP_GET, handleNextSlot);
  g_server.on("/standards", HTTP_GET, handleStandards);
  g_server.on("/alerts", HTTP_GET, handleAlerts);
  g_server.on("/export", HTTP_GET, handleExportCsv);

#if ENABLE_ADMIN_ENDPOINTS
  const char* auth_headers[] = {"Authorization", "X-Admin-Token"};
  g_server.collectHeaders(auth_headers, 2);
  g_server.on("/alerts/ack", HTTP_POST, handleAckAlert);
  g_server.on("/sample-now", HTTP_POST, handleSampleNow);
  g_server.on("/calibrate/mq135", HTTP_POST, handleCalibrateMq135);
#endif

  g_server.begin();
  Serial.printf("[HTTP] WebServer listening on port %d (admin_endpoints=%d)\n",
                WEBSERVER_PORT, ENABLE_ADMIN_ENDPOINTS);
}

void webserverTick() {
  g_server.handleClient();
}
