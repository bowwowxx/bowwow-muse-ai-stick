/*
 * The StickS3's BMI270, accelerometer only, on the board's own I2C bus
 * (muse_board_sticks3_i2c_bus()). Opened only while the aquarium is near;
 * closed (suspended, advanced power save) otherwise. Nothing else on the
 * StickS3 uses the chip, so this is its only owner.
 */
#include "aquarium_imu.h"

#include <string.h>

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "aqua.imu";

i2c_master_bus_handle_t muse_board_sticks3_i2c_bus(void);   /* board_m5stack_sticks3.c */

#define REG_CHIP_ID 0x00
#define REG_ACC_X 0x0C
#define REG_INTERNAL_STATUS 0x21
#define REG_ACC_CONF 0x40
#define REG_ACC_RANGE 0x41
#define REG_PWR_CONF 0x7C
#define REG_PWR_CTRL 0x7D
#define REG_CMD 0x7E
#define REG_INIT_CTRL 0x59
#define REG_INIT_ADDR_0 0x5B
#define REG_INIT_DATA 0x5E
#define CHUNK 64
#define CHIP_ID 0x24
#define TIMEOUT_MS 50

static i2c_master_dev_handle_t s_dev;
static bool s_open;
static bool s_loaded;   /* the config file stays until power-off or a soft reset */

static esp_err_t wr(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };
    return i2c_master_transmit(s_dev, b, 2, TIMEOUT_MS);
}

static esp_err_t rd(uint8_t reg, uint8_t *out, size_t n)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, out, n, TIMEOUT_MS);
}

static bool attach(void)
{
    if (s_dev) return true;
    i2c_master_bus_handle_t bus = muse_board_sticks3_i2c_bus();
    if (!bus) return false;
    static const uint8_t addrs[] = { CONFIG_BOWWOW_AQUARIUM_IMU_ADDR, 0x69 };
    for (size_t i = 0; i < sizeof(addrs); i++) {
        if (i && addrs[i] == addrs[0]) continue;
        i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = addrs[i],
            .scl_speed_hz = 400000,
        };
        if (i2c_master_bus_add_device(bus, &cfg, &s_dev) != ESP_OK) continue;
        uint8_t id = 0;
        if (rd(REG_CHIP_ID, &id, 1) == ESP_OK && id == CHIP_ID) {
            ESP_LOGI(TAG, "BMI270 at 0x%02x", addrs[i]);
            return true;
        }
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
    }
    ESP_LOGW(TAG, "no BMI270 answered");
    return false;
}

/* Bosch's start-up: soft reset, power save off, upload the config file, check. */
static bool load_config(void)
{
    if (wr(REG_CMD, 0xB6) != ESP_OK) return false;
    vTaskDelay(pdMS_TO_TICKS(3));
    if (wr(REG_PWR_CONF, 0x00) != ESP_OK) return false;
    vTaskDelay(pdMS_TO_TICKS(1));
    if (wr(REG_INIT_CTRL, 0x00) != ESP_OK) return false;
    uint8_t buf[1 + CHUNK];
    for (size_t at = 0; at < sizeof(aq_bmi270_config); at += CHUNK) {
        uint8_t addr[3] = { REG_INIT_ADDR_0, (uint8_t)((at / 2) & 0x0F), (uint8_t)((at / 2) >> 4) };
        if (i2c_master_transmit(s_dev, addr, sizeof(addr), TIMEOUT_MS) != ESP_OK) return false;
        buf[0] = REG_INIT_DATA;
        memcpy(buf + 1, aq_bmi270_config + at, CHUNK);
        if (i2c_master_transmit(s_dev, buf, sizeof(buf), TIMEOUT_MS) != ESP_OK) return false;
    }
    if (wr(REG_INIT_CTRL, 0x01) != ESP_OK) return false;
    for (int i = 0; i < 15; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
        uint8_t st = 0;
        if (rd(REG_INTERNAL_STATUS, &st, 1) == ESP_OK && (st & 0x0F) == 0x01) return true;
    }
    ESP_LOGW(TAG, "config file not taken (internal status %d)", aq_imu_internal_status());
    return false;
}

bool aq_imu_open(void)
{
    if (s_open) return true;
    if (!attach()) return false;
    if (!s_loaded) {
        int64_t t0 = esp_timer_get_time();
        s_loaded = load_config();
        ESP_LOGI(TAG, "config file %s in %lld ms", s_loaded ? "loaded" : "FAILED",
                 (long long)((esp_timer_get_time() - t0) / 1000));
        if (!s_loaded) return false;
    }
    /* Accelerometer only: on, 100 Hz, normal filter, +/-4 g. */
    esp_err_t err = wr(REG_PWR_CONF, 0x00);   /* advanced power save off */
    vTaskDelay(pdMS_TO_TICKS(2));
    err = err ? err : wr(REG_ACC_CONF, 0xA8);
    err = err ? err : wr(REG_ACC_RANGE, 0x01);   /* +/-4 g: room for shakes */
    err = err ? err : wr(REG_PWR_CTRL, 0x04);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "open: %s", esp_err_to_name(err));
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    s_open = true;
    return true;
}

void aq_imu_close(void)
{
    if (!s_open) return;
    (void)wr(REG_PWR_CTRL, 0x00);
    (void)wr(REG_PWR_CONF, 0x03);   /* advanced power save back on */
    s_open = false;
}

bool aq_imu_read(float out_g[3])
{
    if (!s_open) return false;
    uint8_t b[6];
    if (rd(REG_ACC_X, b, sizeof(b)) != ESP_OK) return false;
    for (int i = 0; i < 3; i++) {
        int16_t raw = (int16_t)(b[2 * i] | b[2 * i + 1] << 8);
        out_g[i] = raw / 8192.0f;   /* +/-4 g */
    }
    return true;
}

int aq_imu_internal_status(void)
{
    uint8_t st = 0;
    return s_dev && rd(REG_INTERNAL_STATUS, &st, 1) == ESP_OK ? st : -1;
}
