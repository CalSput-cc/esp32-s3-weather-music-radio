#pragma once

void fm_audio_task(void *);
void request_fm_audio(bool enabled);
void set_music_playing(bool enabled);
void set_music_volume(int percent);
bool music_is_playing();
unsigned music_elapsed();
unsigned music_duration();
