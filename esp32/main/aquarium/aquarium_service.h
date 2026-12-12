/*
 * Bowwow Aquarium feeding skill (CONFIG_BOWWOW_AQUARIUM): tap the talk key to
 * connect to the paired tank, then shake the StickS3; the tank drops 12 pellets.
 */
#pragma once

#include <stdbool.h>

/* Once, after the BLE server started (main/app.c). */
void aquarium_service_start(void);
/* A tap of the talk key (main/voice.c): connect to the tank for a while. */
void aquarium_talk_tap(void);
/* ">aqua..." console words; true when handled. */
bool aquarium_console_command(const char *line);
