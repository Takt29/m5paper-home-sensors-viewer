#ifdef DEBUG_CONSOLE

#include "debug_console.h"
#include "airplay_client.h"
#include "display.h"
#include <WiFi.h>

struct Sample {
    const char* title;
    const char* artist;
    const char* album;
};

static const Sample SAMPLES[] = {
    {"", "", ""},
    {"とても長い曲名を二行に収めて最後を省略できるか確かめるための曲名です",
     "長いアーティスト名 feat. もう一人の長いアーティスト名",
     "長いアルバム名 (Deluxe Edition) [Original Soundtrack]"},
    {"Supercalifragilistic Expialidocious – Live 🎆", "Beyoncé & The “Quotes”", "gjpqy ÄÖÜ"},
    {"晴れの海、直角と骨。「令和の亀」", "剝・塡・頰・髙﨑 / 你・她", "Łódź – Ōsaka™ ♯♭ ß"},
    {"夜", "", ""},
};

void debugConsole(bool& connected, NowPlaying& nowPlaying) {
    static int sample = -1;  // -1 shows the real state
    const int command = Serial.available() ? Serial.read() : -1;
    if (command == 's') displayDumpFrame();
    if (command == 'd') airplayDebugDisconnect();
    if (command == 'w') WiFi.disconnect();
    if (command == 't') {
        const int count = sizeof(SAMPLES) / sizeof(SAMPLES[0]);
        sample = sample + 1 < count ? sample + 1 : -1;
        Serial.printf("[Debug] Sample %d\n", sample);
    }
    if (sample < 0) return;
    connected = true;
    nowPlaying.title = SAMPLES[sample].title;
    nowPlaying.artist = SAMPLES[sample].artist;
    nowPlaying.album = SAMPLES[sample].album;
    nowPlaying.playing = !nowPlaying.title.empty();
}

#endif
