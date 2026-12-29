#pragma once

#include "display.h"

// 確認用ビルド (m5paper_debug) だけで使うシリアル操作。通常ビルドでは何もしない。
//   s: 直前の画面を書き出す  t: 表示用の曲を順に切り替える  v: 表示用の測定値を順に切り替える
//   d: HomePodとの接続を切る  w: Wi-Fiを切る
#ifdef DEBUG_CONSOLE
// Returns true when the screen must be redrawn.
bool debugConsole(bool& connected, NowPlaying& nowPlaying);
// Replaces the measured values while a sample is selected.
void debugScreen(ScreenData& screen, time_t now);
#else
inline bool debugConsole(bool&, NowPlaying&) { return false; }
inline void debugScreen(ScreenData&, time_t) {}
#endif
