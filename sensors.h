#pragma once

#include <Arduino.h>

struct SensorReadings {
  bool dht_ok;
  float temperature_c;
  float humidity_pct;
  char dht_error[64];

  bool mq135_ok;
  float mq135_voltage;
  float mq135_rs_kohm;
  float mq135_r0_kohm;
  float mq135_rs_r0_ratio;
  float mq135_estimated_co2_eq_ppm;
  bool mq135_warmup_complete;
  char mq135_error[64];
};

void sensorsInit(float initial_r0_kohm);
float sensorsGetR0Kohm();
void sensorsSetR0Kohm(float r0_kohm);

void sensorsStartWarmup(const char* slot_label);
bool sensorsIsWarmingUpNow();
bool sensorsIsSlotWarmedUp(const char* slot_label);

bool sensorsReadAll(const char* slot_label, SensorReadings& out);
bool sensorsCalibrateCleanAir(float& out_new_r0_kohm);
