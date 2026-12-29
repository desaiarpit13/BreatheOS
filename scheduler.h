#pragma once

#include "database.h"
#include "standards.h"

struct NextSlotInfo {
  bool valid;
  char slot[12];
  char next_slot_at[32];
  char warmup_at[32];
  int warmup_minutes_before_slot;
};

bool schedulerInit();
void schedulerTick();

bool schedulerIsNtpSynced();
bool schedulerRunSlot(const char* slot_label, bool is_late, ReadingRecord* out_rec = nullptr);
bool schedulerTriggerManualSample(ReadingRecord* out_rec = nullptr);
bool schedulerCalibrateMq135(float& out_new_r0);
bool schedulerCheckAndRotateCycle();
bool schedulerExportCurrentCycleCsv(char* out_lfs_path, size_t path_len, long& out_rows);
void schedulerPrintStatus();
bool schedulerRunSelfTests();

// Direct backend getters for display & webserver (same process, no network)
bool getLatestReading(ReadingRecord& out);
int getRecentReadings(ReadingRecord* out_arr, int max_count);
bool getCycleInfo(CycleInfo& out);
bool getVerdict(VerdictInfo& out);
bool getNextSlot(NextSlotInfo& out);
