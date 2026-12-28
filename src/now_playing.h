#pragma once

#include <stddef.h>
#include <stdint.h>
#include <map>
#include <string>
#include <vector>

// HomePod の再生状態。MRP（リモコン用の protobuf メッセージ）から組み立てる。
// 通信・Arduino には依存しない。

struct NowPlaying {
    bool playing = false;
    std::string title;
    std::string artist;
    std::string album;

    bool operator==(const NowPlaying& other) const {
        return playing == other.playing && title == other.title && artist == other.artist &&
               album == other.album;
    }
    bool operator!=(const NowPlaying& other) const { return !(*this == other); }
};

enum MrpMessageType : uint32_t {
    MRP_SET_STATE = 4,
    MRP_DEVICE_INFO = 15,
    MRP_CLIENT_UPDATES_CONFIG = 16,
    MRP_SET_CONNECTION_STATE = 38,
    MRP_SET_NOW_PLAYING_CLIENT = 46,
    MRP_SET_NOW_PLAYING_PLAYER = 47,
    MRP_REMOVE_CLIENT = 53,
    MRP_REMOVE_PLAYER = 54,
    MRP_UPDATE_CONTENT_ITEM = 56,
};

// Each encoder returns one length-prefixed message, ready for a data stream frame.
std::vector<uint8_t> mrpDeviceInfo(const std::string& name, const std::string& deviceId,
                                   const std::string& messageId);
std::vector<uint8_t> mrpConnected(const std::string& messageId);
// Subscribes to playback changes only.
std::vector<uint8_t> mrpSubscribe(const std::string& messageId);

class MrpState {
public:
    void reset();
    // Applies every message in one data stream payload. Malformed messages are skipped.
    void handle(const uint8_t* data, size_t length);
    bool deviceInfoReceived() const { return deviceInfoReceived_; }
    NowPlaying current() const;

private:
    struct Item {
        std::string identifier;
        std::string title;
        std::string artist;
        std::string albumArtist;
        std::string album;
    };
    struct Player {
        uint32_t state = 0;
        size_t location = 0;
        std::vector<Item> items;
    };
    struct Client {
        std::string activePlayer;
        std::map<std::string, Player> players;
    };
    struct Path {
        std::string client;
        std::string player;
    };

    void handleMessage(const uint8_t* data, size_t length);
    void handleSetState(const uint8_t* data, size_t length);
    void handleContentItems(const uint8_t* data, size_t length);
    Player* player(const Path& path);
    Client* client(const std::string& bundle);
    static bool parsePath(const uint8_t* data, size_t length, Path& path);
    static bool parseItem(const uint8_t* data, size_t length, Item& item);

    std::map<std::string, Client> clients_;
    std::string activeClient_;
    bool deviceInfoReceived_ = false;
};

enum class PlaybackLink { Disconnected, Idle, Playing };

// Decides what the screen shows, hiding brief gaps between tracks and reconnects.
class NowPlayingView {
public:
    static constexpr uint32_t IDLE_HOLD_MS = 3000;
    static constexpr uint32_t DISCONNECT_HOLD_MS = 30000;

    // Returns true when the visible content changed. nowMs may wrap around.
    bool update(bool connected, const NowPlaying& source, uint32_t nowMs);
    const NowPlaying& visible() const { return visible_; }

private:
    NowPlaying visible_;
    PlaybackLink link_ = PlaybackLink::Disconnected;
    uint32_t linkSince_ = 0;
};
