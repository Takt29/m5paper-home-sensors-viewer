#pragma once

#include "now_playing.h"

// HomePod への常駐接続。HOMEPOD_NAME が未設定なら何もしない。

// Starts the background task. Call once, after Wi-Fi has been started.
void airplayStart();

// Copies the latest state. Returns whether the HomePod is currently connected.
bool airplayGetNowPlaying(NowPlaying& nowPlaying);

#ifdef DEBUG_CONSOLE
void airplayDebugDisconnect();
#endif
