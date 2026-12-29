#include "sensors.h"
#include "config.h"

#include <DHT.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static DHT g_dht(DHT22_PIN, DHT22);
static float g_r0_kohm = MQ135_DEFAULT_R0_KOHM;
static unsigned long g_boot_ms = 0;
static char g_warmup_slot[16] = "";
static unsigned long g_warmup_start_ms = 0;

static float dividerRatio() {
  return (MQ135_DIV_R_TOP_KOHM + MQ135_DIV_R_BOTTOM_KOHM) / MQ135_DIV_R_BOTTOM_KOHM;
}

static float readAveragedMq135Voltage() {
#if ENABLE_MOCK_SENSORS
  (void)dividerRatio();
  float sum = 0.0f;
  for (int i = 0; i < MQ135_SAMPLES_PER_READ; ++i) {
    sum += MOCK_MQ135_VOLTS;
  }
  return sum / (float)MQ135_SAMPLES_PER_READ;
#else
  double mv_sum = 0.0;
  for (int i = 0; i < MQ135_SAMPLES_PER_READ; ++i) {
    mv_sum += (double)analogReadMilliVolts(MQ135_ADC_PIN);
    if (i + 1 < MQ135_SAMPLES_PER_READ && MQ135_SAMPLE_DELAY_MS > 0) {
      delay(MQ135_SAMPLE_DELAY_MS);
    }
  }
  float adc_volts = (float)((mv_sum / (double)MQ135_SAMPLES_PER_READ) / 1000.0);
  return adc_volts * dividerRatio();
#endif
}

static bool computeMq135Rs(float voltage, float& out_rs_kohm, char* err_buf, size_t err_len) {
  if (voltage < MQ135_MIN_VALID_V || voltage > MQ135_MAX_VALID_V || voltage >= MQ135_SUPPLY_VOLTAGE) {
    snprintf(err_buf, err_len, "MQ-135 voltage %.3fV out of range", voltage);
    return false;
  }
  out_rs_kohm = ((MQ135_SUPPLY_VOLTAGE - voltage) / voltage) * MQ135_RL_KOHM;
  return true;
}

static float compensateRs(float rs_kohm, bool dht_ok, float temp_c, float hum_pct) {
  if (!MQ135_ENABLE_ENV_COMP || !dht_ok) {
    return rs_kohm;
  }
  float temp_factor = 1.0f + MQ135_TEMP_COEFF * (temp_c - MQ135_TEMP_REF_C);
  float hum_factor = 1.0f + MQ135_HUM_COEFF * (hum_pct - MQ135_HUM_REF_PCT);
  float corr = temp_factor * hum_factor;
  if (corr < 0.2f) {
    corr = 0.2f;
  }
  return rs_kohm / corr;
}

static bool readDhtWithRetries(float& out_temp_c, float& out_hum_pct, char* err_buf, size_t err_len) {
#if ENABLE_MOCK_SENSORS
  out_temp_c = MOCK_TEMP_C;
  out_hum_pct = MOCK_HUMIDITY_PCT;
  err_buf[0] = '\0';
  return true;
#else
  for (int attempt = 0; attempt < DHT22_MAX_RETRIES; ++attempt) {
    float t = g_dht.readTemperature();
    float h = g_dht.readHumidity();
    if (!isnan(t) && !isnan(h)) {
      if (t >= DHT22_MIN_TEMP_C && t <= DHT22_MAX_TEMP_C &&
          h >= DHT22_MIN_HUMIDITY_PCT && h <= DHT22_MAX_HUMIDITY_PCT) {
        out_temp_c = t;
        out_hum_pct = h;
        err_buf[0] = '\0';
        return true;
      }
      snprintf(err_buf, err_len, "DHT22 out-of-range T=%.1f H=%.1f", t, h);
    } else {
      snprintf(err_buf, err_len, "DHT22 read returned NaN");
    }
    if (attempt + 1 < DHT22_MAX_RETRIES) {
      delay(DHT22_RETRY_DELAY_MS);
    }
  }
  return false;
#endif
}

void sensorsInit(float initial_r0_kohm) {
  g_boot_ms = millis();
  if (initial_r0_kohm > 0.0f) {
    g_r0_kohm = initial_r0_kohm;
  }
#if !ENABLE_MOCK_SENSORS
  g_dht.begin();
  analogSetAttenuation(ADC_11db);
  pinMode(MQ135_ADC_PIN, INPUT);
  if (MQ135_HEATER_PIN >= 0) {
    pinMode(MQ135_HEATER_PIN, OUTPUT);
    digitalWrite(MQ135_HEATER_PIN, HIGH);
  }
#endif
}

float sensorsGetR0Kohm() {
  return g_r0_kohm;
}

void sensorsSetR0Kohm(float r0_kohm) {
  if (r0_kohm > 0.0f) {
    g_r0_kohm = r0_kohm;
  }
}

void sensorsStartWarmup(const char* slot_label) {
  if (slot_label != nullptr) {
    snprintf(g_warmup_slot, sizeof(g_warmup_slot), "%s", slot_label);
  }
  g_warmup_start_ms = millis();
#if !ENABLE_MOCK_SENSORS
  if (MQ135_HEATER_PIN >= 0) {
    digitalWrite(MQ135_HEATER_PIN, HIGH);
  }
#endif
  // Primer ADC read ahead of the slot minute
  (void)readAveragedMq135Voltage();
}

bool sensorsIsWarmingUpNow() {
  if (g_warmup_start_ms == 0) {
    return false;
  }
  unsigned long req_ms = (unsigned long)MQ135_WARMUP_MINUTES_BEFORE_SLOT * 60000UL;
  return (millis() - g_warmup_start_ms) < req_ms;
}

bool sensorsIsSlotWarmedUp(const char* slot_label) {
#if ENABLE_MOCK_SENSORS
  (void)slot_label;
  return true;
#else
  unsigned long req_ms = (unsigned long)MQ135_WARMUP_MINUTES_BEFORE_SLOT * 60000UL;
  if (slot_label != nullptr && strcmp(g_warmup_slot, slot_label) == 0 && g_warmup_start_ms > 0) {
    return (millis() - g_warmup_start_ms) >= req_ms;
  }
  return (millis() - g_boot_ms) >= req_ms;
#endif
}

bool sensorsReadAll(const char* slot_label, SensorReadings& out) {
  memset(&out, 0, sizeof(out));

  out.dht_ok = readDhtWithRetries(out.temperature_c, out.humidity_pct, out.dht_error, sizeof(out.dht_error));

  float voltage = readAveragedMq135Voltage();
  float rs_raw = 0.0f;
  out.mq135_voltage = voltage;
  out.mq135_r0_kohm = g_r0_kohm;
  out.mq135_warmup_complete = sensorsIsSlotWarmedUp(slot_label);

  if (computeMq135Rs(voltage, rs_raw, out.mq135_error, sizeof(out.mq135_error))) {
    float rs_comp = compensateRs(rs_raw, out.dht_ok, out.temperature_c, out.humidity_pct);
    float ratio = rs_comp / g_r0_kohm;
    float ppm = MQ135_CURVE_A * powf(ratio, MQ135_CURVE_B);
    out.mq135_rs_kohm = rs_comp;
    out.mq135_rs_r0_ratio = ratio;
    out.mq135_estimated_co2_eq_ppm = ppm;
    out.mq135_ok = !isnan(ppm) && !isinf(ppm);
    if (!out.mq135_ok) {
      snprintf(out.mq135_error, sizeof(out.mq135_error), "MQ-135 ppm math overflow");
    }
  } else {
    out.mq135_ok = false;
  }

  return out.dht_ok && out.mq135_ok;
}

bool sensorsCalibrateCleanAir(float& out_new_r0_kohm) {
  float temp_c = 0.0f;
  float hum_pct = 0.0f;
  char dht_err[64] = "";
  bool dht_ok = readDhtWithRetries(temp_c, hum_pct, dht_err, sizeof(dht_err));

  double v_sum = 0.0;
  for (int i = 0; i < MQ135_CAL_SAMPLES; ++i) {
    v_sum += (double)readAveragedMq135Voltage();
    if (i + 1 < MQ135_CAL_SAMPLES && MQ135_CAL_DELAY_MS > 0) {
      delay(MQ135_CAL_DELAY_MS);
    }
  }
  float avg_v = (float)(v_sum / (double)MQ135_CAL_SAMPLES);
  float rs_raw = 0.0f;
  char mq_err[64] = "";
  if (!computeMq135Rs(avg_v, rs_raw, mq_err, sizeof(mq_err))) {
    return false;
  }
  float rs_comp = compensateRs(rs_raw, dht_ok, temp_c, hum_pct);
  float clean_ratio = powf(MQ135_BASELINE_PPM / MQ135_CURVE_A, 1.0f / MQ135_CURVE_B);
  if (clean_ratio <= 0.0f) {
    return false;
  }
  g_r0_kohm = rs_comp / clean_ratio;
  out_new_r0_kohm = g_r0_kohm;
  return true;
}
