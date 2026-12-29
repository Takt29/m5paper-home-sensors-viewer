# M5Paper Home Sensors Viewer

M5Paper V1.1 で SwitchBot の温湿度計・CO2 センサーのデータを BLE 経由で受信し、指定地点の天気予報とともに e-ink ディスプレイに表示するファームウェアです。HomePod で音楽を再生している間は、曲名・アーティスト名・アルバム名も表示します。常時 USB 給電で使う前提です。

## 対応デバイス

| デバイス | 表示データ |
|---------|-----------|
| SwitchBot Meter Pro (CO2) | 温度, 湿度, CO2 濃度 |
| SwitchBot 防水温湿度計 (Indoor/Outdoor) | 温度, 湿度 |

## 動作フロー

ディープスリープは使わず、常時動作します。

1. 起動時に WiFi へ接続し、NTP 同期と天気の取得を行う。以後は WiFi 接続を維持し、切断時は自動で再接続する
2. 5 分ごとに BLE スキャン（15 秒間）でセンサーデータと受信タイミングを記録し、画面を更新する
   - NTP と天気は、前回の成功から 1 時間経過後のスキャン前に取得する（失敗時は次の更新で再試行）
   - Bluetooth は内部メモリを多く使うため、スキャン中だけ起動する
3. 並行して HomePod に常時接続し、曲の変更・再生・停止の通知を受けたらすぐに画面を更新する

## セットアップ

### 必要なもの

- M5Paper V1.1
- PlatformIO (VSCode)
- SwitchBot Meter Pro (CO2)
- SwitchBot 防水温湿度計
- HomePod または HomePod mini（曲情報を表示する場合）

### 1. BLE MAC アドレスの確認

SwitchBot アプリで各デバイスの BLE MAC アドレスを確認します:

**SwitchBot アプリ → デバイス選択 → 設定（歯車アイコン）→ デバイス情報 → BLE MAC**

### 2. 設定ファイルの編集

`src/secrets.h.example` をコピーして `src/secrets.h` を作成し、自分の値を記入してください:

```bash
cp src/secrets.h.example src/secrets.h
```

```cpp
#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASS "YOUR_WIFI_PASSWORD"

#define CO2_SENSOR_MAC "xx:xx:xx:xx:xx:xx"      // Meter Pro (CO2) のMAC
#define OUTDOOR_METER_MAC "xx:xx:xx:xx:xx:xx"    // 防水温湿度計のMAC

// 天気の表示地点 (WGS84)。東京の例なので、自分の地点に変更してください。
#define WEATHER_LATITUDE 35.68
#define WEATHER_LONGITUDE 139.76

// 再生中の曲を表示するHomePodの名前（省略すると曲情報は表示しません）
#define HOMEPOD_NAME "リビング"
```

> `src/secrets.h` は `.gitignore` に含まれているため、Git にコミットされません。

天気の緯度・経度を両方設定すると、Open-Meteoにその座標を送信して取得します。未設定・不正な座標の場合は通信せず、天気を `--` 表示にします。APIキーは不要です（個人の非商用利用）。

曲情報を表示するには、「ホーム」アプリの **ホーム設定 → スピーカーとテレビ** でアクセスを「すべての人」または「同じネットワーク上のすべての人」にし、パスワードを設定しないでください。M5Paper と HomePod は同じネットワークに接続します。

### 3. 日本語フォントの書き込み

日本の字形で表示するフォント `data/GenSenRoundedJP-R.ttf` を同梱しています。PlatformIO で SPIFFS にアップロードしてください。初回と、フォントを変更したときに必要です。

```bash
pio run -e m5paper --target uploadfs
```

> **注意**: フォントファイルがない場合はデフォルトフォント（ASCII のみ）で描画されます。

同梱のフォントは、[源泉丸ゴシック](https://github.com/ButTaiwan/gensen-font) v2.100 の `GenSenRounded2JP-R.otf` から、`tools/make_font.py` で作成したものです。M5Paper のメモリに収まるように、日本語とよく使う中国語の漢字・かな・欧文・記号だけを残し、TrueType 形式に変換しています。作り直す場合は次のように実行します。

```bash
pip install fonttools
python tools/make_font.py GenSenRounded2JP-R.otf data/GenSenRoundedJP-R.ttf
```

### 4. ビルド & 書き込み

```bash
pio run --target upload
```

### 5. シリアルモニター（デバッグ用）

```bash
pio device monitor
```

## カスタマイズ

`src/config.h` で以下の設定を変更できます:

| 設定 | デフォルト値 | 説明 |
|------|-------------|------|
| `NTP_SERVER` | `"ntp.nict.jp"` | NTP サーバー |
| `GMT_OFFSET_SEC` | `32400` (9h) | タイムゾーンオフセット (JST) |
| `NTP_SYNC_INTERVAL_SEC` | `3600` | NTP の同期間隔（秒） |
| `NTP_SYNC_TIMEOUT_MS` | `10000` | 今回の NTP 同期完了を待つ最大時間（ミリ秒） |
| `BLE_SCAN_DURATION_SEC` | `15` | BLE スキャン時間（秒） |
| `UPDATE_INTERVAL_SEC` | `300` | センサーと画面の更新間隔（秒） |
| `CO2_GOOD` | `1000` | この値までは「良好」。グラフの点線の位置 |
| `CO2_WARNING` | `1500` | この値までは「注意」。超えると「換気」と表示し、CO2 欄を白黒反転する |

## センサーの表示

- CO2 欄には、現在値・状態（良好 / 注意 / 換気）・傾向・過去 6 時間のグラフを表示します。グラフの点線は `CO2_GOOD`（1000ppm）です。
- 傾向は、直近 10 分の平均を 20〜40 分前の平均と比べ、50ppm 以上の差があれば「上昇中」「下降中」、なければ「横ばい」とします。比べるデータがない間（起動から約 20 分など）は表示しません。
- グラフの縦軸は 400〜1200ppm で、範囲外の値があればそこまで広げます。受信が 30 分を超えて途切れた区間は、線をつなぎません。
- 屋外の「今日 ○〜○°C」は、午前 0 時（日本時間）以降に受信した気温の最低と最高です。予報の値ではありません。
- 30 分間受信できないと値を `--` にし、「14:20から受信なし」のように最後に受信した時刻（前日以前なら日付）を表示します。
- グラフと最高最低はメモリにだけ保存するため、再起動や電源断で消え、そこから記録し直します。

## 再生中の曲の表示

- 再生中は、画面の下半分に屋外の温湿度と天気を横に並べ、その下に曲名（最大 2 行）・アーティスト名・アルバム名を表示します。日付と室内の表示は変わりません。収まらない部分は「…」で省略します。カバー画像と再生時間は表示しません。
- 一時停止・停止から約 3 秒で通常の表示に戻ります。HomePod との接続が切れた場合は、30 秒以内に復帰すれば表示を続けます。
- 残像を消すため、12 回の更新ごとと CO2 欄の白黒反転が切り替わるときは画面全体を、再生の開始・停止時は下半分だけを書き換えます（一瞬、白黒に反転します）。
- フォントにない欧文文字は近い文字に置き換えます（`Ł` → `L` など）。絵文字は `□` になり、ハングルなどは表示できません。

### 取得方法

中継機は使わず、M5Paper が HomePod に直接接続します。mDNS で `HOMEPOD_NAME` の機器を探し、AirPlay 2 のリモコン用接続（HAP の一時ペアリングと ChaCha20-Poly1305 による暗号化）を通じて、MRP（Media Remote Protocol）の再生状態を受け取ります。音声は受信せず、再生の操作もしません。通信の手順は [pyatv](https://github.com/postlund/pyatv) を参考にしています。

Apple が公開していないプロトコルのため、HomePod の OS 更新で取得できなくなる可能性があります。その場合も、センサーと天気の表示は続きます。

## 天気表示

- 天気アイコン・最高最低気温・大きな降水確率は、日本時間の00:00〜20:59に「今日」、21:00〜23:59に「明日」を表示します。切替はその時刻以降の画面更新で反映し、ヘッダーは現在の日付を保ちます。
- 小さい2つの降水確率は、現在時刻を正時に切り下げた時刻から4時間ずつの範囲です。21時は `21-01時` / `01-05時`、23時30分は `23-03時` / `03-07時`。日別の切替に影響されません。「翌」は付けず、午前0時で終わる枠は `20-24時` と表記します。
- 気温は整数に四捨五入します。風速・地点名・時間別の天気・服装や傘の推奨は表示しません。
- 取得できない状態が続き、予報が 2 時間より古くなると、天気欄の右下に「最終更新」を表示します（再生中を除く）。両APIの取得・解析に成功した端末側の時刻で、予報モデルの更新時刻ではありません。
- 2日分の予報をメモリに保存し、画面の更新ごとに保存済みデータから表示を再計算します。再起動や電源断ではキャッシュは失われます。取得失敗時は成功時刻を変更せず、6時間までは保存データを利用します。
- 6時間を超えたデータ、対象日がない項目、欠損を含む4時間枠は `--` になります。未知の天気コードも `--` とします。

### 取得元・計算方法

[Open-Meteo Weather Forecast API](https://open-meteo.com/en/docs) の `/v1/forecast` に、共通で `timezone=Asia/Tokyo` と `forecast_days=2` を指定します。

| 用途 | モデル | 取得項目 |
|------|--------|----------|
| 日別の天気・最高最低気温 | `jma_seamless` | `daily=weather_code,temperature_2m_max,temperature_2m_min` |
| 日別・4時間枠の降水確率 | `best_match` | `daily=precipitation_probability_max`、`hourly=precipitation_probability` |

[JMA Seamless](https://open-meteo.com/en/docs/jma-api) は [気象庁（JMA）](https://www.jma.go.jp/) のMSM/GSMを接続した予報です。天気コードはOpen-Meteoがモデル値から算出したその日の最も厳しい天気であり、気象庁が発表する天気概況そのものではありません。JMAモデルだけでは降水確率を取得できないため、確率にはBest Matchのアンサンブル由来の値を使います。

日別の確率はAPIの日最大値、各4時間枠はその範囲を構成する1時間値4個の最大値です。「期間内に一度でも降る確率」を計算したものではありません。時間別値は表示時刻の直前1時間に0.1mmを超える降水がある確率なので、開始時刻より後・終了時刻以下の4時点を使用します。日付を含む時刻で照合し、日またぎでも重複させません。これらの説明は画面上には注記しません。

HTTPSはESP-IDFに同梱されたルート証明書群で検証します。RTCが未設定の場合はNTP同期後に取得し、証明書検証を無効化するフォールバックは行いません。

### 出典

天気欄の左下（再生中は画面の右下）に **Open-Meteo.com** を表示します。Weather data by [Open-Meteo.com](https://open-meteo.com/)、天気・気温の原データは [JMA](https://www.jma.go.jp/) です。データは [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) に基づき利用します（[Open-Meteoのライセンス](https://open-meteo.com/en/licence)、[気象庁の利用規約](https://www.jma.go.jp/jma/kishou/info/coment.html)）。このアプリは気温の丸め、天気コードのアイコン化、時間別降水確率の4時間ごとの最大値集計を行っています。

## 開発時の検証

```bash
pio test -e native
pio run -e m5paper
```

ネイティブテストは通信・実機なしで、21時と0時の切替、月末・年末、降水確率の時間範囲、JSONの欠損・異常、キャッシュの有効期限を検証します。センサーについては、CO2 の傾向とグラフ、受信の途切れ、最高最低の日付切替を検証します。曲情報については、再生状態の遷移、表示を切り替える条件、壊れた受信データの扱い、文字の折り返しを検証します。M5Paperビルドには `src/secrets.h` が必要です。動作確認だけなら設定例をコピーしたダミー値でビルドできます。書き込みには `--target upload` を明示します。

### 画面の確認

`pio run -e m5paper_debug --target upload` で確認用ファームウェアを書き込むと、シリアルモニターから次の 1 文字を送って操作できます。

| 文字 | 動作 |
|------|------|
| `s` | 直前の画面をランレングス形式で書き出す |
| `t` | 停止中・長い曲名・特殊文字などの見本を順に表示する |
| `v` | 換気が必要・下降中・受信切れ・未受信の測定値の見本を順に表示する |
| `d` | HomePod との接続を切り、再接続を試す |
| `w` | WiFi を切り、再接続を試す |

## トラブルシューティング

### 曲情報が表示されない

- `HOMEPOD_NAME` が「ホーム」アプリの表示名と完全に一致しているか確認してください
- シリアルログの `[AirPlay]` を確認してください。`Connected` に続いて `playing` と曲名が出れば取得できています
- `not found by mDNS` の場合は、同じネットワークにいるか、ルーターがマルチキャスト（mDNS）を遮断していないか確認してください
- `pairing failed` の場合は、「スピーカーとテレビ」のアクセス設定を確認してください

### センサーが検出されない

- SwitchBot アプリで BLE MAC アドレスが正しいか再確認
- MAC アドレスは小文字で入力（例: `a1:b2:c3:d4:e5:f6`）
- M5Paper とセンサーの距離が近いか確認（BLE の到達範囲は約 10m）
- `BLE_SCAN_DURATION_SEC` を長く（60 秒等）してみる

### 日本語が表示されない

- `data/GenSenRoundedJP-R.ttf` があるか確認
- `pio run -e m5paper --target uploadfs` で SPIFFS にアップロード済みか確認

### 時刻がずれる

- WiFi の SSID / パスワードが正しいか確認
- NTP サーバーに到達できるネットワーク環境か確認
- シリアルログの `[NTP] Fresh response received` が今回の同期完了を示します。続く `[NTP] Time` の日時と `[NTP] RTC updated` を確認してください
- `[NTP] No fresh response` または WiFi 接続失敗の場合は RTC を維持し、次の更新時（5 分後）に再試行します

### 天気が表示されない

- `WEATHER_LATITUDE` と `WEATHER_LONGITUDE` の両方を設定してください
- WiFi・NTPの成功を確認し、シリアルログの `[Weather] HTTP` と `[Weather] Forecast updated` を確認してください
- 通信・解析に失敗するとキャッシュを維持して次の更新時に再試行します。6時間以上取得できない場合やAPIが値を返さない場合は `--` を表示します
- 証明書エラーの場合はRTC日時とPlatformIOのESP32フレームワークに含まれるルート証明書を確認してください

## ライセンス

MIT

同梱のフォント（`data/GenSenRoundedJP-R.ttf`）は [SIL Open Font License 1.1](licenses/GenSenRounded-OFL.txt) です。
