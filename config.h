#pragma once

// ============================================================================
// Centralized Configuration for ESP32 Air-Quality Logger
// Every tunable value (pins, I2C addresses, divider, schedule slots,
// retention/cycle days, shake thresholds, NTP/timezone, OLED model) lives here.
// ============================================================================

// --- Mode & Diagnostics -----------------------------------------------------
#define SERIAL_BAUD_RATE 115200
#define ENABLE_MOCK_SENSORS 0      // Set to 1 to simulate sensors when hardware is disconnected
#define ENABLE_FAKE_CLOCK_TEST 0   // Set to 1 to run the 15-day fake-clock + UNIQUE self-test on boot

// --- Wi-Fi & WebServer ------------------------------------------------------
#define WIFI_CONNECT_TIMEOUT_MS 15000UL
#define WIFI_RETRY_DELAY_MS 500UL
#define WEBSERVER_PORT 80
#define ENABLE_ADMIN_ENDPOINTS 0   // 0 = read-only server (default); 1 = enable admin POSTs with token
#define HTTP_QUERY_DEFAULT_LIMIT 50
#define HTTP_QUERY_MAX_LIMIT 200

// --- Timezone & NTP (Asia/Kolkata = IST UTC+5:30) ---------------------------
#define TZ_INFO "IST-5:30"
#define NTP_SERVER_1 "pool.ntp.org"
#define NTP_SERVER_2 "time.nist.gov"
#define NTP_SYNC_TIMEOUT_MS 15000UL
#define MIN_VALID_EPOCH 1700000000L

// --- I2C Bus ----------------------------------------------------------------
#define I2C_SDA_PIN 21
#define I2C_SCL_PIN 22
#define I2C_CLOCK_HZ 100000UL

// --- OLED 128x64 Monochrome Display (I2C) -----------------------------------
#define OLED_DRIVER_SSD1306 1
#define OLED_DRIVER_SH1106 2
#define OLED_DRIVER OLED_DRIVER_SH1106   // 1.3" SH1106 OLED (use OLED_DRIVER_SSD1306 for 0.96" OLEDs)
#define OLED_I2C_ADDR 0x3C               // 7-bit address (U8g2 receives addr << 1)
#define OLED_ROTATION U8G2_R2            // U8G2_R2 = rotated 180 deg, U8G2_R0 = normal
#define OLED_USE_FULL_BUFFER 1           // 1 = _F_ (1KB RAM), 0 = _1_ page buffer (128B RAM)
#define OLED_REFRESH_MS 500UL
#define OLED_PAGE_SWITCH_MS 3300UL       // 3 pages fit in one 10 s wake-up
#define OLED_SLEEP_TIMEOUT_MS 10000UL    // Auto-sleep OLED after 10 s idle
#define OLED_WAKE_POLL_MS 150UL          // MPU6050 wake-on-shake poll interval

// --- DHT22 Temperature & Humidity -------------------------------------------
#define DHT22_PIN 4
#define DHT22_MAX_RETRIES 5
#define DHT22_RETRY_DELAY_MS 2000UL
#define DHT22_MIN_TEMP_C -40.0f
#define DHT22_MAX_TEMP_C 80.0f
#define DHT22_MIN_HUMIDITY_PCT 0.0f
#define DHT22_MAX_HUMIDITY_PCT 100.0f

// --- MQ-135 Gas Sensor (ADC1 GPIO34 via 5V->3.3V voltage divider) -----------
#define MQ135_ADC_PIN 34  // ADC1 channel (ADC2 is unusable while Wi-Fi is active)
#define MQ135_HEATER_PIN -1  // Optional MOSFET gate GPIO (-1 = always powered)
#define MQ135_DIV_R_TOP_KOHM 10.0f     // Resistor between MQ-135 AO (up to 5V) and GPIO34
#define MQ135_DIV_R_BOTTOM_KOHM 10.0f  // Resistor between GPIO34 and GND (5V * 10/20 = 2.5V)
#define MQ135_SUPPLY_VOLTAGE 5.0f
#define MQ135_SAMPLES_PER_READ 10
#define MQ135_SAMPLE_DELAY_MS 20UL
#define MQ135_RL_KOHM 10.0f
#define MQ135_DEFAULT_R0_KOHM 76.63f
#define MQ135_CURVE_A 116.6020682f
#define MQ135_CURVE_B -2.769034857f
#define MQ135_BASELINE_PPM 420.0f
#define MQ135_ENABLE_ENV_COMP 1
#define MQ135_TEMP_REF_C 20.0f
#define MQ135_HUM_REF_PCT 33.0f
#define MQ135_TEMP_COEFF 0.003f
#define MQ135_HUM_COEFF 0.002f
#define MQ135_MIN_VALID_V 0.05f
#define MQ135_MAX_VALID_V 4.95f
#define MQ135_CAL_SAMPLES 10
#define MQ135_CAL_DELAY_MS 200UL
#define MQ135_WARMUP_MINUTES_BEFORE_SLOT 3
#define MQ135_UNIT_LABEL "estimated CO2-eq ppm, indicative only"

// --- MPU6050 Gyro/Accelerometer (I2C, shake detection ONLY) -----------------
#define MPU6050_I2C_ADDR 0x68
#define MPU6050_RETRY_MS 5000UL  // Retry detection this often if the sensor is missing
#define MPU6050_SAMPLES_PER_READ 5
#define MPU6050_SAMPLE_DELAY_MS 10UL
#define MPU6050_GRAVITY_MPS2 9.80665f
#define SHAKE_ACCEL_DELTA_G_WARNING 0.15f
#define SHAKE_ACCEL_DELTA_G_CRITICAL 0.50f
#define SHAKE_GYRO_DPS_WARNING 25.0f
#define SHAKE_GYRO_DPS_CRITICAL 80.0f
#define ALERT_COOLDOWN_SECONDS 300L

// --- Daily Cron Slots (Asia/Kolkata) ----------------------------------------
#define SLOT_COUNT 3
static const int SLOT_HOURS[SLOT_COUNT] = {7, 14, 20};
static const int SLOT_MINUTES[SLOT_COUNT] = {0, 0, 0};
static const char* const SLOT_LABELS[SLOT_COUNT] = {"07:00", "14:00", "20:00"};
#define LATE_GRACE_SECONDS 60L
#define SCHEDULER_POLL_MS 1000UL

// --- SQLite on LittleFS & 15-Day Cycle --------------------------------------
#define LITTLEFS_MOUNT_POINT "/littlefs"
#define SQLITE_DB_PATH "/littlefs/air_quality.db"
#define EXPORTS_DIR_LFS "/exports"  // Path relative to LittleFS root
#define CYCLE_LENGTH_DAYS 15
#define CYCLE_CHECK_HOUR 2
#define CYCLE_CHECK_MINUTE 0
#define SQLITE_PAGE_SIZE 1024
#define SQLITE_CACHE_KB 16

// --- Mock Baselines (when ENABLE_MOCK_SENSORS == 1) -------------------------
#define MOCK_MQ135_VOLTS 0.85f
#define MOCK_TEMP_C 22.5f
#define MOCK_HUMIDITY_PCT 48.0f
#define MOCK_SHAKE_DELTA_G 0.01f
#define MOCK_GYRO_DPS 0.4f
