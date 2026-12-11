#pragma once
#include <windows.h>
/* cdaudio.c: the game's MCI "cdaudio" device, playing music\trackNN.ogg */
void cdaudio_install(HMODULE game, const char *game_dir, int volume);
void cdaudio_set_volume(int percent);
