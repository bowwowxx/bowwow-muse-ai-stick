#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Bosch's BMI270 configuration file (aquarium_bmi270_config.c). */
extern const uint8_t aq_bmi270_config[8192];

/* The BMI270 accelerometer; call from the aquarium task only. */
bool aq_imu_open(void);
void aq_imu_close(void);
/* One sample in g, in the chip's axes. */
bool aq_imu_read(float out_g[3]);
/* INTERNAL_STATUS for diagnostics, -1 if unreadable. */
int aq_imu_internal_status(void);
