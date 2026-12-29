#pragma once

#include "now_playing.h"

// 確認用ビルド (m5paper_debug) だけで使うシリアル操作。通常ビルドでは何もしない。
//   s: 直前の画面を書き出す  t: 表示用の曲を順に切り替える  d: HomePodとの接続を切る
//   w: Wi-Fiを切る
#ifdef DEBUG_CONSOLE
void debugConsole(bool& connected, NowPlaying& nowPlaying);
#else
inline void debugConsole(bool&, NowPlaying&) {}
#endif
