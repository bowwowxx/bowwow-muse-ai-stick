/*
 * Bowwow Aquarium feeding skill (CONFIG_BOWWOW_AQUARIUM): near the tank, hold
 * the StickS3 upright, then pour it like a feed box; the tank drops 12 pellets.
 */
#pragma once

#include <stdbool.h>

/* Once, after the BLE server started (main/app.c). */
void aquarium_service_start(void);
/* ">aqua..." console words; true when handled. */
bool aquarium_console_command(const char *line);
