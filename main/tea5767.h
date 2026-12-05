#pragma once

enum class RadioStatus { scanning, ready, tuned, no_station, unavailable };

enum class MediaPage { menu, fm, music };

struct RadioView {
    MediaPage page = MediaPage::music;
    bool menu_music = true;
    bool music_playing = false;
    int music_volume = 35;
    bool fm_paused = false;
    unsigned music_elapsed = 0;
    unsigned music_total = 0;
    RadioStatus status = RadioStatus::scanning;
    int frequency_tenths = 0;
    int level = 0;
    bool stereo = false;
    int selected_tenths = 0;
};

void radio_task(void *context);
