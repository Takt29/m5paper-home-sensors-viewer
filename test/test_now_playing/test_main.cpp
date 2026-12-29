#include <unity.h>
#include "airplay_codec.h"
#include "now_playing.h"
#include "text_layout.h"
#include <string>
#include <vector>

using airplay::Bytes;
using airplay::ParseStatus;
using airplay::PlistReader;
using airplay::PlistValue;

void setUp() {}
void tearDown() {}

// --- Builders for synthetic MRP messages ---

static std::string varint(uint64_t value) {
    std::string out;
    while (value >= 0x80) {
        out += static_cast<char>(value | 0x80);
        value >>= 7;
    }
    return out + static_cast<char>(value);
}
static std::string num(uint32_t field, uint64_t value) { return varint(field << 3) + varint(value); }
static std::string sub(uint32_t field, const std::string& value) {
    return varint(field << 3 | 2) + varint(value.size()) + value;
}
static std::string framed(uint32_t type, uint32_t field, const std::string& content) {
    const std::string body = num(1, type) + sub(field, content) + sub(85, "ID");
    return varint(body.size()) + body;
}
static std::string path(const std::string& client = "music", const std::string& player = "main") {
    return sub(1, sub(1, "HomePod")) + sub(2, num(1, 44) + sub(2, client)) + sub(3, sub(1, player));
}
static std::string item(const std::string& id, const std::string& title, const std::string& artist,
                        const std::string& album) {
    std::string metadata = sub(1, title) + sub(6, album) + sub(7, artist);
    metadata += varint(39 << 3 | 5) + std::string("\0\0\x80\x3f", 4);          // float playbackRate
    metadata += varint(14 << 3 | 1) + std::string("\0\0\0\0\0\0\x59\x40", 8);  // double duration
    return sub(1, id) + sub(2, metadata);
}
static std::string setState(int state, const std::string& queue, const std::string& where = path()) {
    return framed(MRP_SET_STATE, 9, (queue.empty() ? "" : sub(3, queue)) +
                                        (state < 0 ? "" : num(6, state)) + sub(9, where));
}
static std::string activate(const std::string& client = "music", const std::string& player = "main") {
    return framed(MRP_SET_NOW_PLAYING_CLIENT, 50, sub(1, sub(2, client))) +
           framed(MRP_SET_NOW_PLAYING_PLAYER, 51, sub(1, path(client, player)));
}
static void apply(MrpState& state, const std::string& data) {
    state.handle(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}
static MrpState playingState() {
    MrpState state;
    apply(state, activate() + setState(1, num(1, 0) + sub(2, item("a", "曲A", "歌手", "アルバム"))));
    return state;
}
static NowPlaying song(const char* title) {
    NowPlaying result;
    result.playing = true;
    result.title = title;
    return result;
}

// --- MRP state ---

static void reads_song_from_initial_state() {
    const NowPlaying now = playingState().current();
    TEST_ASSERT_TRUE(now.playing);
    TEST_ASSERT_EQUAL_STRING("曲A", now.title.c_str());
    TEST_ASSERT_EQUAL_STRING("歌手", now.artist.c_str());
    TEST_ASSERT_EQUAL_STRING("アルバム", now.album.c_str());
}

static void track_change_without_state_keeps_playing() {
    MrpState state = playingState();
    apply(state, setState(-1, num(1, 0) + sub(2, item("b", "曲B", "別の歌手", "別のアルバム"))));
    TEST_ASSERT_TRUE(state.current().playing);
    TEST_ASSERT_EQUAL_STRING("曲B", state.current().title.c_str());
}

static void pause_and_resume_keep_the_song() {
    MrpState state = playingState();
    for (int stopped : {0, 2, 3, 4}) {
        apply(state, setState(stopped, ""));
        TEST_ASSERT_FALSE(state.current().playing);
    }
    apply(state, setState(1, ""));
    TEST_ASSERT_TRUE(state.current().playing);
    TEST_ASSERT_EQUAL_STRING("曲A", state.current().title.c_str());
}

static void other_apps_and_players_do_not_replace_the_song() {
    MrpState state = playingState();
    apply(state, setState(0, "", path("music", "MediaRemote-DefaultPlayer")));
    apply(state, setState(1, num(1, 0) + sub(2, item("x", "別アプリ", "", "")), path("other", "main")));
    TEST_ASSERT_EQUAL_STRING("曲A", state.current().title.c_str());
    apply(state, activate("other", "main"));
    TEST_ASSERT_EQUAL_STRING("別アプリ", state.current().title.c_str());
}

static void default_player_is_used_until_one_is_selected() {
    MrpState state;
    apply(state, framed(MRP_SET_NOW_PLAYING_CLIENT, 50, sub(1, sub(2, "music"))));
    apply(state, setState(1, num(1, 0) + sub(2, item("a", "曲A", "", "")),
                          path("music", "MediaRemote-DefaultPlayer")));
    TEST_ASSERT_EQUAL_STRING("曲A", state.current().title.c_str());
}

static void item_update_merges_only_present_fields() {
    MrpState state = playingState();
    const std::string update = sub(1, sub(1, "a") + sub(2, sub(1, "新しい題"))) +
                               sub(1, sub(1, "zzz") + sub(2, sub(1, "無関係"))) + sub(2, path());
    apply(state, framed(MRP_UPDATE_CONTENT_ITEM, 60, update));
    TEST_ASSERT_EQUAL_STRING("新しい題", state.current().title.c_str());
    TEST_ASSERT_EQUAL_STRING("歌手", state.current().artist.c_str());
}

static void queue_location_selects_the_item() {
    MrpState state;
    const std::string items = sub(2, item("a", "曲A", "", "")) + sub(2, item("b", "曲B", "", ""));
    apply(state, activate() + setState(1, num(1, 1) + items));
    TEST_ASSERT_EQUAL_STRING("曲B", state.current().title.c_str());
    apply(state, setState(1, num(1, 9) + items));
    TEST_ASSERT_FALSE(state.current().playing);
}

static void removal_and_missing_title_stop_playback() {
    MrpState state = playingState();
    apply(state, framed(MRP_REMOVE_PLAYER, 58, sub(1, path())));
    TEST_ASSERT_FALSE(state.current().playing);
    state = playingState();
    apply(state, framed(MRP_REMOVE_CLIENT, 57, sub(1, sub(2, "music"))));
    TEST_ASSERT_FALSE(state.current().playing);
    state = playingState();
    apply(state, setState(1, num(1, 0) + sub(2, item("c", "", "歌手", ""))));
    TEST_ASSERT_FALSE(state.current().playing);
}

static void damaged_messages_never_replace_the_song() {
    const std::string good = setState(1, num(1, 0) + sub(2, item("b", "曲B", "歌手", "アルバム")));
    for (size_t size = 0; size < good.size(); ++size) {
        MrpState state = playingState();
        const std::vector<char> cut(good.begin(), good.begin() + size);  // Exact-size heap copy
        state.handle(reinterpret_cast<const uint8_t*>(cut.data()), cut.size());
        TEST_ASSERT_EQUAL_STRING("曲A", state.current().title.c_str());
    }
    for (size_t i = 0; i < good.size(); ++i) {
        for (int value : {0x00, 0x7F, 0x80, 0xFF}) {
            std::string bad = good;
            bad[i] = static_cast<char>(value);
            MrpState state = playingState();
            apply(state, bad);
            state.current();
        }
    }
}

static void outgoing_messages_are_length_prefixed() {
    for (const Bytes& message : {mrpDeviceInfo("M5Paper", "DEV", "MSG"), mrpConnected("MSG"), mrpSubscribe("MSG")}) {
        size_t size = message[0] & 0x7F;
        size_t header = 1;
        if (message[0] & 0x80) size |= static_cast<size_t>(message[header++]) << 7;
        TEST_ASSERT_EQUAL_UINT(message.size() - header, size);
        TEST_ASSERT_EQUAL_HEX8(0x08, message[header]);
    }
    MrpState state;
    const Bytes info = mrpDeviceInfo("M5Paper", "DEV", "MSG");
    state.handle(info.data(), info.size());
    TEST_ASSERT_TRUE(state.deviceInfoReceived());
}

// --- Visibility rules ---

static void view_hides_only_after_the_hold_time() {
    NowPlayingView view;
    const uint32_t start = 0xFFFFFF00u;  // Crosses the millis() wraparound.
    TEST_ASSERT_TRUE(view.update(true, song("曲A"), start));
    TEST_ASSERT_FALSE(view.update(true, song("曲A"), start + 1));
    TEST_ASSERT_FALSE(view.update(true, NowPlaying(), start + 100));
    TEST_ASSERT_FALSE(view.update(true, NowPlaying(), start + 3099));
    TEST_ASSERT_TRUE(view.visible().playing);
    TEST_ASSERT_TRUE(view.update(true, NowPlaying(), start + 3100));
    TEST_ASSERT_FALSE(view.visible().playing);
}

static void view_survives_track_gaps_and_short_disconnects() {
    NowPlayingView view;
    view.update(true, song("曲A"), 0);
    TEST_ASSERT_FALSE(view.update(true, NowPlaying(), 1000));
    TEST_ASSERT_TRUE(view.update(true, song("曲B"), 2000));
    TEST_ASSERT_FALSE(view.update(false, NowPlaying(), 3000));
    TEST_ASSERT_FALSE(view.update(false, NowPlaying(), 32999));
    TEST_ASSERT_FALSE(view.update(true, NowPlaying(), 33000));  // Reconnected, state not received yet
    TEST_ASSERT_FALSE(view.update(true, song("曲B"), 33500));
    TEST_ASSERT_FALSE(view.update(false, NowPlaying(), 40000));
    TEST_ASSERT_TRUE(view.update(false, NowPlaying(), 70000));
}

// --- Codecs ---

static void tlv_joins_fragments_and_rejects_truncation() {
    Bytes value(384);
    for (size_t i = 0; i < value.size(); ++i) value[i] = static_cast<uint8_t>(i);
    Bytes data;
    const uint8_t one = 1;
    airplay::tlvAppend(data, 6, &one, 1);
    airplay::tlvAppend(data, 3, value.data(), value.size());
    Bytes found;
    TEST_ASSERT_TRUE(airplay::tlvFind(data.data(), data.size(), 3, found));
    TEST_ASSERT_TRUE(found == value);
    TEST_ASSERT_FALSE(airplay::tlvFind(data.data(), data.size(), 7, found));
    TEST_ASSERT_FALSE(airplay::tlvFind(data.data(), data.size() - 1, 3, found));
}

static Bytes samplePlist(const Bytes& blob) {
    return airplay::plistEncode(PlistValue::dict()
        .set("isRemoteControlOnly", PlistValue::boolean(true))
        .set("name", PlistValue::string("a string longer than fifteen"))
        .set("params", PlistValue::dict().set("data", PlistValue::bytes(blob)))
        .set("streams", PlistValue::array().add(PlistValue::dict()
            .set("seed", PlistValue::integer(0x7FFFFFFFFFFFFFFFULL))
            .set("dataPort", PlistValue::integer(58513)))));
}

static void plist_round_trip() {
    const Bytes blob(70000, 0xAB);
    const Bytes data = samplePlist(blob);
    PlistReader reader;
    PlistReader::Ref params, value, streams, stream;
    TEST_ASSERT_TRUE(reader.open(data.data(), data.size()));
    TEST_ASSERT_TRUE(reader.dictGet(reader.root(), "params", params));
    TEST_ASSERT_TRUE(reader.dictGet(params, "data", value));
    const uint8_t* bytes = nullptr;
    size_t length = 0;
    TEST_ASSERT_TRUE(reader.getData(value, bytes, length));
    TEST_ASSERT_EQUAL_UINT(blob.size(), length);
    TEST_ASSERT_TRUE(Bytes(bytes, bytes + length) == blob);
    uint64_t number = 0;
    TEST_ASSERT_TRUE(reader.dictGet(reader.root(), "streams", streams));
    TEST_ASSERT_TRUE(reader.arrayGet(streams, 0, stream));
    TEST_ASSERT_FALSE(reader.arrayGet(streams, 1, value));
    TEST_ASSERT_TRUE(reader.dictGet(stream, "dataPort", value) && reader.getInt(value, number));
    TEST_ASSERT_EQUAL_UINT(58513, number);
    TEST_ASSERT_TRUE(reader.dictGet(stream, "seed", value) && reader.getInt(value, number));
    TEST_ASSERT_TRUE(number == 0x7FFFFFFFFFFFFFFFULL);
    TEST_ASSERT_FALSE(reader.dictGet(reader.root(), "absent", value));
}

static void plist_reads_receiver_response() {
    // SETUP response layout used by the HomePod: one-byte offsets and references.
    static const char RESPONSE[] = "bplist00\xd2\x01\x02\x03\x04ZskipRecordYeventPort\t\x11\xe4\x90"
        "\x08\r\x18\"#\0\0\0\0\0\0\x01\x01\0\0\0\0\0\0\0\x05\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0&";
    PlistReader reader;
    PlistReader::Ref value;
    uint64_t port = 0;
    TEST_ASSERT_TRUE(reader.open(reinterpret_cast<const uint8_t*>(RESPONSE), sizeof(RESPONSE) - 1));
    TEST_ASSERT_TRUE(reader.dictGet(reader.root(), "eventPort", value) && reader.getInt(value, port));
    TEST_ASSERT_EQUAL_UINT(0xE490, port);
}

static void damaged_plists_stay_in_bounds() {
    const Bytes good = samplePlist(Bytes(20, 1));
    const auto readAll = [](const Bytes& data) {
        PlistReader reader;
        PlistReader::Ref a, b, c;
        const uint8_t* bytes;
        size_t length;
        uint64_t number;
        if (!reader.open(data.data(), data.size())) return;
        if (reader.dictGet(reader.root(), "params", a) && reader.dictGet(a, "data", b) &&
            reader.getData(b, bytes, length)) {
            TEST_ASSERT_TRUE(bytes >= data.data() && length <= data.size() &&
                             bytes + length <= data.data() + data.size());
        }
        if (reader.dictGet(reader.root(), "streams", a) && reader.arrayGet(a, 0, b) &&
            reader.dictGet(b, "dataPort", c)) reader.getInt(c, number);
    };
    for (size_t size = 0; size < good.size(); ++size) readAll(Bytes(good.begin(), good.begin() + size));
    for (size_t i = 0; i < good.size(); ++i) {
        for (int value : {0x00, 0x0F, 0x7F, 0x80, 0xFF}) {
            Bytes bad = good;
            bad[i] = static_cast<uint8_t>(value);
            readAll(bad);
        }
    }
}

static void http_waits_for_the_whole_message() {
    const std::string text = "RTSP/1.0 200 OK\r\nContent-Length: 4\r\nCSeq: 7\r\n\r\nbodyNEXT";
    const uint8_t* data = reinterpret_cast<const uint8_t*>(text.data());
    airplay::HttpMessage message;
    for (size_t size = 0; size < text.size() - 4; ++size) {
        TEST_ASSERT_TRUE(airplay::httpParse(data, size, 100, message) == ParseStatus::Incomplete);
    }
    TEST_ASSERT_TRUE(airplay::httpParse(data, text.size(), 100, message) == ParseStatus::Complete);
    TEST_ASSERT_EQUAL_INT(200, message.status);
    TEST_ASSERT_EQUAL_UINT(text.size() - 4, message.totalLength);
    TEST_ASSERT_EQUAL_STRING("7", message.header("cseq")->c_str());
    TEST_ASSERT_TRUE(airplay::httpParse(data, text.size(), 3, message) == ParseStatus::Invalid);

    const std::string request = "POST /command RTSP/1.0\r\nCSeq: 1\r\n\r\n";
    TEST_ASSERT_TRUE(airplay::httpParse(reinterpret_cast<const uint8_t*>(request.data()), request.size(),
                                        100, message) == ParseStatus::Complete);
    TEST_ASSERT_EQUAL_INT(0, message.status);
    TEST_ASSERT_EQUAL_UINT(0, message.bodyLength);
}

static void data_frames_split_and_reject_bad_sizes() {
    Bytes data = airplay::dataFrameRequest(0x123456789ULL, Bytes(3, 9));
    const Bytes reply = airplay::dataFrameReply(5);
    data.insert(data.end(), reply.begin(), reply.end());
    airplay::DataFrame frame;
    TEST_ASSERT_TRUE(airplay::dataFrameParse(data.data(), 34, 1000, frame) == ParseStatus::Incomplete);
    TEST_ASSERT_TRUE(airplay::dataFrameParse(data.data(), data.size(), 1000, frame) == ParseStatus::Complete);
    TEST_ASSERT_TRUE(frame.isRequest && frame.sequence == 0x123456789ULL);
    TEST_ASSERT_EQUAL_UINT(3, frame.payloadLength);
    const size_t next = frame.totalLength;
    TEST_ASSERT_TRUE(airplay::dataFrameParse(data.data() + next, data.size() - next, 1000, frame) == ParseStatus::Complete);
    TEST_ASSERT_FALSE(frame.isRequest);
    TEST_ASSERT_TRUE(airplay::dataFrameParse(data.data(), data.size(), 34, frame) == ParseStatus::Invalid);
    data[3] = 31;
    TEST_ASSERT_TRUE(airplay::dataFrameParse(data.data(), data.size(), 1000, frame) == ParseStatus::Invalid);
}

// --- Text ---

static int fakeWidth(const std::string& c) { return c.size() >= 3 ? 20 : 10; }

static void assertLines(const std::vector<std::string>& expected, const std::vector<std::string>& actual) {
    TEST_ASSERT_EQUAL_UINT(expected.size(), actual.size());
    for (size_t i = 0; i < expected.size(); ++i) TEST_ASSERT_EQUAL_STRING(expected[i].c_str(), actual[i].c_str());
}

static void text_wraps_and_truncates_whole_characters() {
    assertLines({"あいう"}, fitText("あいう", 60, 2, fakeWidth));
    assertLines({"あいう", "えお"}, fitText("あいうえお", 60, 2, fakeWidth));
    assertLines({"あいう", "えお…"}, fitText("あいうえおかき", 60, 2, fakeWidth));
    assertLines({"hello", "world"}, fitText("hello world", 80, 2, fakeWidth));
    assertLines({"abcdef", "ghij"}, fitText("abcdefghij", 60, 2, fakeWidth));
    assertLines({"abcd…"}, fitText("abcdefghij", 60, 1, fakeWidth));
    assertLines({}, fitText("", 60, 2, fakeWidth));
}

static void text_lines_do_not_start_or_end_with_the_wrong_mark() {
    assertLines({"あい", "うー"}, fitText("あいうー", 60, 2, fakeWidth));
    assertLines({"あい", "う。」"}, fitText("あいう。」", 60, 2, fakeWidth));
    assertLines({"あい", "「う」"}, fitText("あい「う」", 60, 2, fakeWidth));
    assertLines({"あい", "うっ…"}, fitText("あいうっかり", 60, 2, fakeWidth));
    assertLines({"ーーー", "ー"}, fitText("ーーーー", 60, 2, fakeWidth));  // Nowhere better to break
}

static void text_replaces_undrawable_characters() {
    TEST_ASSERT_EQUAL_STRING("A – B™", textForDisplay("A – B™").c_str());
    TEST_ASSERT_EQUAL_STRING("夏□ x", textForDisplay(" 夏🎆\n\n x ").c_str());
    TEST_ASSERT_EQUAL_STRING("ÄÖÜ Æ ß Lz é Ōs IJ", textForDisplay("ÄÖÜ Æ ß Łż é Ōſ Ĳ").c_str());
    TEST_ASSERT_EQUAL_STRING("e", textForDisplay("e\xCC\x81").c_str());
    TEST_ASSERT_EQUAL_STRING("ab", textForDisplay("a\xFF\xE3\x81" "b").c_str());
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(reads_song_from_initial_state);
    RUN_TEST(track_change_without_state_keeps_playing);
    RUN_TEST(pause_and_resume_keep_the_song);
    RUN_TEST(other_apps_and_players_do_not_replace_the_song);
    RUN_TEST(default_player_is_used_until_one_is_selected);
    RUN_TEST(item_update_merges_only_present_fields);
    RUN_TEST(queue_location_selects_the_item);
    RUN_TEST(removal_and_missing_title_stop_playback);
    RUN_TEST(damaged_messages_never_replace_the_song);
    RUN_TEST(outgoing_messages_are_length_prefixed);
    RUN_TEST(view_hides_only_after_the_hold_time);
    RUN_TEST(view_survives_track_gaps_and_short_disconnects);
    RUN_TEST(tlv_joins_fragments_and_rejects_truncation);
    RUN_TEST(plist_round_trip);
    RUN_TEST(plist_reads_receiver_response);
    RUN_TEST(damaged_plists_stay_in_bounds);
    RUN_TEST(http_waits_for_the_whole_message);
    RUN_TEST(data_frames_split_and_reject_bad_sizes);
    RUN_TEST(text_wraps_and_truncates_whole_characters);
    RUN_TEST(text_lines_do_not_start_or_end_with_the_wrong_mark);
    RUN_TEST(text_replaces_undrawable_characters);
    return UNITY_END();
}
