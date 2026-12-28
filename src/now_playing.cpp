#include "now_playing.h"

namespace {

// Limits keep a misbehaving peer from exhausting memory.
constexpr size_t MAX_CLIENTS = 16;
constexpr size_t MAX_PLAYERS = 16;
constexpr size_t MAX_ITEMS = 32;
constexpr size_t MAX_TEXT = 512;

constexpr uint32_t STATE_PLAYING = 1;
constexpr uint32_t STATE_SEEKING = 5;
const char DEFAULT_PLAYER[] = "MediaRemote-DefaultPlayer";

enum WireType { VARINT = 0, FIXED64 = 1, BYTES = 2, FIXED32 = 5 };

struct Field {
    uint32_t number;
    uint32_t wire;
    uint64_t value;       // VARINT
    const uint8_t* data;  // BYTES
    size_t length;

    std::string text() const {
        size_t size = length;
        if (size > MAX_TEXT) {
            size = MAX_TEXT;
            while (size > 0 && (data[size] & 0xC0) == 0x80) --size;  // Keep UTF-8 whole.
        }
        return std::string(reinterpret_cast<const char*>(data), size);
    }
};

bool readVarint(const uint8_t*& cursor, const uint8_t* end, uint64_t& value) {
    value = 0;
    for (int shift = 0; shift < 64 && cursor < end; shift += 7) {
        const uint8_t byte = *cursor++;
        value |= static_cast<uint64_t>(byte & 0x7F) << shift;
        if (!(byte & 0x80)) return true;
    }
    return false;
}

class Reader {
public:
    Reader(const uint8_t* data, size_t length) : cursor_(data), end_(data + length) {}

    // Stops at the end or on malformed input; ok() tells which.
    bool next(Field& field) {
        if (cursor_ >= end_) return false;
        ok_ = read(field);
        return ok_;
    }
    bool ok() const { return ok_; }

private:
    bool read(Field& field) {
        uint64_t tag;
        if (!readVarint(cursor_, end_, tag) || (tag >> 3) == 0 || (tag >> 3) > 0x1FFFFFFF) return false;
        field = Field();
        field.number = static_cast<uint32_t>(tag >> 3);
        field.wire = static_cast<uint32_t>(tag & 7);
        const size_t remaining = static_cast<size_t>(end_ - cursor_);
        switch (field.wire) {
            case VARINT: return readVarint(cursor_, end_, field.value);
            case FIXED64: return skip(8, remaining);
            case FIXED32: return skip(4, remaining);
            case BYTES: {
                uint64_t size;
                if (!readVarint(cursor_, end_, size) ||
                    size > static_cast<uint64_t>(end_ - cursor_)) return false;
                field.data = cursor_;
                field.length = static_cast<size_t>(size);
                cursor_ += field.length;
                return true;
            }
            default: return false;
        }
    }
    bool skip(size_t size, size_t remaining) {
        if (size > remaining) return false;
        cursor_ += size;
        return true;
    }

    const uint8_t* cursor_;
    const uint8_t* end_;
    bool ok_ = true;
};

class Writer {
public:
    Writer& number(uint32_t field, uint64_t value) {
        varint(static_cast<uint64_t>(field) << 3 | VARINT);
        varint(value);
        return *this;
    }
    Writer& bytes(uint32_t field, const uint8_t* data, size_t length) {
        varint(static_cast<uint64_t>(field) << 3 | BYTES);
        varint(length);
        out.insert(out.end(), data, data + length);
        return *this;
    }
    Writer& text(uint32_t field, const std::string& value) {
        return bytes(field, reinterpret_cast<const uint8_t*>(value.data()), value.size());
    }
    void varint(uint64_t value) {
        while (value >= 0x80) {
            out.push_back(static_cast<uint8_t>(value | 0x80));
            value >>= 7;
        }
        out.push_back(static_cast<uint8_t>(value));
    }

    std::vector<uint8_t> out;
};

// Extension field of ProtocolMessage that carries each message's content.
constexpr uint32_t FIELD_SET_STATE = 9;
constexpr uint32_t FIELD_DEVICE_INFO = 20;
constexpr uint32_t FIELD_CLIENT_UPDATES_CONFIG = 21;
constexpr uint32_t FIELD_SET_CONNECTION_STATE = 42;
constexpr uint32_t FIELD_SET_NOW_PLAYING_CLIENT = 50;
constexpr uint32_t FIELD_SET_NOW_PLAYING_PLAYER = 51;
constexpr uint32_t FIELD_REMOVE_CLIENT = 57;
constexpr uint32_t FIELD_REMOVE_PLAYER = 58;
constexpr uint32_t FIELD_UPDATE_CONTENT_ITEM = 60;

uint32_t contentField(uint32_t type) {
    switch (type) {
        case MRP_SET_STATE: return FIELD_SET_STATE;
        case MRP_DEVICE_INFO: return FIELD_DEVICE_INFO;
        case MRP_SET_NOW_PLAYING_CLIENT: return FIELD_SET_NOW_PLAYING_CLIENT;
        case MRP_SET_NOW_PLAYING_PLAYER: return FIELD_SET_NOW_PLAYING_PLAYER;
        case MRP_REMOVE_CLIENT: return FIELD_REMOVE_CLIENT;
        case MRP_REMOVE_PLAYER: return FIELD_REMOVE_PLAYER;
        case MRP_UPDATE_CONTENT_ITEM: return FIELD_UPDATE_CONTENT_ITEM;
        default: return 0;
    }
}

std::vector<uint8_t> message(uint32_t type, uint32_t field, const Writer& content,
                             const std::string& id) {
    Writer body;
    body.number(1, type).text(2, id).number(4, 0);
    body.bytes(field, content.out.data(), content.out.size());
    body.text(85, id);
    Writer framed;
    framed.varint(body.out.size());
    framed.out.insert(framed.out.end(), body.out.begin(), body.out.end());
    return framed.out;
}

// Finds one length-delimited field in a message; false if absent or malformed.
bool findBytes(const uint8_t* data, size_t length, uint32_t number, Field& found) {
    Reader reader(data, length);
    Field field;
    bool exists = false;
    while (reader.next(field)) {
        if (field.number == number && field.wire == BYTES) {
            found = field;
            exists = true;
        }
    }
    return exists && reader.ok();
}

bool findText(const uint8_t* data, size_t length, uint32_t number, std::string& text) {
    Field field;
    if (!findBytes(data, length, number, field)) return false;
    text = field.text();
    return true;
}

}  // namespace

std::vector<uint8_t> mrpDeviceInfo(const std::string& name, const std::string& deviceId,
                                   const std::string& messageId) {
    // The receiver ignores clients that do not introduce themselves as a remote app.
    Writer info;
    info.text(1, deviceId).text(2, name).text(3, "iPhone").text(4, "18G82");
    info.text(5, "com.apple.TVRemote").text(6, "344.28");
    info.number(7, 1).number(8, 108).number(9, 1).number(10, 1);
    info.text(12, "com.apple.TVMusic").number(13, 1).number(14, 1).number(15, 1).number(17, 2);
    info.number(21, 1).number(22, 1);
    return message(MRP_DEVICE_INFO, FIELD_DEVICE_INFO, info, messageId);
}

std::vector<uint8_t> mrpConnected(const std::string& messageId) {
    Writer state;
    state.number(1, 2);
    return message(MRP_SET_CONNECTION_STATE, FIELD_SET_CONNECTION_STATE, state, messageId);
}

std::vector<uint8_t> mrpSubscribe(const std::string& messageId) {
    // Without artwork updates (1) the HomePod sends no playback state at all. No image
    // arrives unless one is requested, so enabling them costs nothing.
    Writer config;
    config.number(1, 1).number(2, 1).number(3, 0).number(4, 0).number(5, 0);
    return message(MRP_CLIENT_UPDATES_CONFIG, FIELD_CLIENT_UPDATES_CONFIG, config, messageId);
}

void MrpState::reset() {
    clients_.clear();
    activeClient_.clear();
    deviceInfoReceived_ = false;
}

void MrpState::handle(const uint8_t* data, size_t length) {
    const uint8_t* cursor = data;
    const uint8_t* end = data + length;
    while (cursor < end) {
        // A message starts with field 1 (0x08), which is too short to be a length
        // prefix, so it marks a single message sent without one.
        if (*cursor == 0x08) {
            handleMessage(cursor, static_cast<size_t>(end - cursor));
            return;
        }
        uint64_t size;
        if (!readVarint(cursor, end, size) || size > static_cast<uint64_t>(end - cursor)) return;
        handleMessage(cursor, static_cast<size_t>(size));
        cursor += size;
    }
}

void MrpState::handleMessage(const uint8_t* data, size_t length) {
    Reader reader(data, length);
    Field field;
    uint32_t type = 0;
    while (reader.next(field)) {
        if (field.number == 1 && field.wire == VARINT) type = static_cast<uint32_t>(field.value);
    }
    if (!reader.ok()) return;
    const uint32_t number = contentField(type);
    Field content;
    if (number == 0 || !findBytes(data, length, number, content)) return;

    switch (type) {
        case MRP_DEVICE_INFO: deviceInfoReceived_ = true; break;
        case MRP_SET_STATE: handleSetState(content.data, content.length); break;
        case MRP_UPDATE_CONTENT_ITEM: handleContentItems(content.data, content.length); break;
        case MRP_SET_NOW_PLAYING_CLIENT:
        case MRP_REMOVE_CLIENT: {
            Field path;
            std::string bundle;
            if (findBytes(content.data, content.length, 1, path)) {
                findText(path.data, path.length, 2, bundle);
            }
            if (type == MRP_SET_NOW_PLAYING_CLIENT) {
                activeClient_ = bundle;  // Empty when nothing is playing any more.
            } else {
                clients_.erase(bundle);
                if (activeClient_ == bundle) activeClient_.clear();
            }
            break;
        }
        case MRP_SET_NOW_PLAYING_PLAYER:
        case MRP_REMOVE_PLAYER: {
            Field pathField;
            Path path;
            if (!findBytes(content.data, content.length, 1, pathField) ||
                !parsePath(pathField.data, pathField.length, path)) break;
            Client* owner = client(path.client);
            if (!owner) break;
            if (type == MRP_SET_NOW_PLAYING_PLAYER) {
                owner->activePlayer = path.player;
            } else {
                owner->players.erase(path.player);
                if (owner->activePlayer == path.player) owner->activePlayer.clear();
            }
            break;
        }
        default: break;
    }
}

bool MrpState::parsePath(const uint8_t* data, size_t length, Path& path) {
    Field field;
    if (!findBytes(data, length, 2, field) ||
        !findText(field.data, field.length, 2, path.client)) return false;
    if (findBytes(data, length, 3, field)) findText(field.data, field.length, 1, path.player);
    return true;
}

// Only the fields present in the message are overwritten, so this also merges updates.
bool MrpState::parseItem(const uint8_t* data, size_t length, Item& item) {
    findText(data, length, 1, item.identifier);
    Field metadata;
    if (!findBytes(data, length, 2, metadata)) return true;
    Reader reader(metadata.data, metadata.length);
    Field field;
    Item updated = item;
    while (reader.next(field)) {
        if (field.wire != BYTES) continue;
        switch (field.number) {
            case 1: updated.title = field.text(); break;
            case 6: updated.album = field.text(); break;
            case 7: updated.artist = field.text(); break;
            case 8: updated.albumArtist = field.text(); break;
            default: break;
        }
    }
    if (!reader.ok()) return false;
    item = updated;
    return true;
}

MrpState::Client* MrpState::client(const std::string& bundle) {
    const auto found = clients_.find(bundle);
    if (found != clients_.end()) return &found->second;
    if (clients_.size() >= MAX_CLIENTS) return nullptr;
    return &clients_[bundle];
}

MrpState::Player* MrpState::player(const Path& path) {
    Client* owner = client(path.client);
    if (!owner) return nullptr;
    const auto found = owner->players.find(path.player);
    if (found != owner->players.end()) return &found->second;
    if (owner->players.size() >= MAX_PLAYERS) return nullptr;
    return &owner->players[path.player];
}

void MrpState::handleSetState(const uint8_t* data, size_t length) {
    Field field;
    Path path;
    if (!findBytes(data, length, 9, field) || !parsePath(field.data, field.length, path)) return;
    Player* target = player(path);
    if (!target) return;

    Reader reader(data, length);
    while (reader.next(field)) {
        if (field.number == 6 && field.wire == VARINT) {
            target->state = static_cast<uint32_t>(field.value);
        } else if (field.number == 3 && field.wire == BYTES) {
            Reader queue(field.data, field.length);
            Field entry;
            std::vector<Item> items;
            size_t location = 0;
            while (queue.next(entry)) {
                if (entry.number == 1 && entry.wire == VARINT) {
                    location = static_cast<size_t>(entry.value);
                } else if (entry.number == 2 && entry.wire == BYTES && items.size() < MAX_ITEMS) {
                    Item item;
                    if (parseItem(entry.data, entry.length, item)) items.push_back(item);
                }
            }
            if (queue.ok()) {
                target->items.swap(items);
                target->location = location;
            }
        }
    }
}

void MrpState::handleContentItems(const uint8_t* data, size_t length) {
    Field field;
    Path path;
    if (!findBytes(data, length, 2, field) || !parsePath(field.data, field.length, path)) return;
    Player* target = player(path);
    if (!target) return;

    Reader reader(data, length);
    while (reader.next(field)) {
        if (field.number != 1 || field.wire != BYTES) continue;
        std::string identifier;
        if (!findText(field.data, field.length, 1, identifier)) continue;
        for (Item& item : target->items) {
            if (item.identifier == identifier) parseItem(field.data, field.length, item);
        }
    }
}

NowPlaying MrpState::current() const {
    NowPlaying result;
    const auto owner = clients_.find(activeClient_);
    if (activeClient_.empty() || owner == clients_.end()) return result;
    const std::string& active = owner->second.activePlayer;
    const auto found = owner->second.players.find(active.empty() ? DEFAULT_PLAYER : active);
    if (found == owner->second.players.end()) return result;
    const Player& current = found->second;
    if (current.location >= current.items.size()) return result;

    const Item& item = current.items[current.location];
    result.title = item.title;
    result.artist = item.artist.empty() ? item.albumArtist : item.artist;
    result.album = item.album;
    result.playing = !item.title.empty() &&
                     (current.state == STATE_PLAYING || current.state == STATE_SEEKING);
    return result;
}

bool NowPlayingView::update(bool connected, const NowPlaying& source, uint32_t nowMs) {
    const PlaybackLink link = !connected ? PlaybackLink::Disconnected
                              : source.playing ? PlaybackLink::Playing : PlaybackLink::Idle;
    if (link != link_) {
        link_ = link;
        linkSince_ = nowMs;
    }
    NowPlaying next = visible_;
    if (link == PlaybackLink::Playing) {
        next = source;
    } else {
        const uint32_t hold = link == PlaybackLink::Idle ? IDLE_HOLD_MS : DISCONNECT_HOLD_MS;
        if (static_cast<uint32_t>(nowMs - linkSince_) >= hold) next = NowPlaying();
    }
    if (next == visible_) return false;
    visible_ = next;
    return true;
}
