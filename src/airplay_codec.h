#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

// AirPlay 2 のリモコン接続で使うデータ形式の読み書き。
// 通信・暗号・Arduino には依存しないため、ネイティブテストで検証できる。
namespace airplay {

using Bytes = std::vector<uint8_t>;

// Truncated input is normal while a stream is arriving, so it is not an error.
enum class ParseStatus { Incomplete, Complete, Invalid };

// --- TLV8 (HAP pairing) ---
void tlvAppend(Bytes& out, uint8_t tag, const uint8_t* value, size_t length);
// Joins the fragments of values longer than 255 bytes. False if absent or malformed.
bool tlvFind(const uint8_t* data, size_t length, uint8_t tag, Bytes& value);

// --- Binary property list ---
struct PlistValue {
    enum class Type { Bool, Int, String, Data, Array, Dict };

    Type type;
    uint64_t number;                // Bool, Int (0..INT64_MAX)
    std::string text;               // String (ASCII only)
    Bytes data;                     // Data
    std::vector<std::string> keys;  // Dict
    std::vector<PlistValue> items;  // Array, Dict (same order as keys)

    static PlistValue boolean(bool value);
    static PlistValue integer(uint64_t value);
    static PlistValue string(const std::string& value);
    static PlistValue bytes(const Bytes& value);
    static PlistValue array();
    static PlistValue dict();
    PlistValue& add(const PlistValue& value);                          // Array
    PlistValue& set(const std::string& key, const PlistValue& value);  // Dict

private:
    explicit PlistValue(Type t) : type(t), number(0) {}
};

Bytes plistEncode(const PlistValue& root);

// Bounds-checked view over a received plist. The input must outlive the reader.
class PlistReader {
public:
    using Ref = uint64_t;

    bool open(const uint8_t* data, size_t length);
    Ref root() const { return root_; }
    bool dictGet(Ref dict, const char* key, Ref& value) const;
    bool arrayGet(Ref array, size_t index, Ref& value) const;
    bool getInt(Ref ref, uint64_t& value) const;
    bool getData(Ref ref, const uint8_t*& data, size_t& length) const;

private:
    bool object(Ref ref, uint8_t& kind, size_t& count, size_t& payload) const;
    bool readUInt(size_t offset, size_t size, uint64_t& value) const;
    bool child(size_t payload, size_t index, Ref& value) const;

    const uint8_t* data_ = nullptr;
    size_t length_ = 0;
    size_t offsetSize_ = 0;
    size_t refSize_ = 0;
    uint64_t objects_ = 0;
    uint64_t root_ = 0;
    uint64_t table_ = 0;
};

// --- HTTP/1.1 and RTSP/1.0 messages ---
struct HttpMessage {
    std::string startLine;
    std::vector<std::pair<std::string, std::string>> headers;
    int status = 0;  // 0 for requests
    size_t bodyOffset = 0;
    size_t bodyLength = 0;
    size_t totalLength = 0;

    const std::string* header(const char* name) const;
};

ParseStatus httpParse(const uint8_t* data, size_t length, size_t maxBody, HttpMessage& message);

// --- Data stream frames, which carry the MRP messages ---
constexpr size_t DATA_FRAME_HEADER = 32;

struct DataFrame {
    bool isRequest = false;  // "sync" frames require a reply
    uint64_t sequence = 0;
    const uint8_t* payload = nullptr;
    size_t payloadLength = 0;
    size_t totalLength = 0;
};

ParseStatus dataFrameParse(const uint8_t* data, size_t length, size_t maxFrame, DataFrame& frame);
Bytes dataFrameRequest(uint64_t sequence, const Bytes& payload);
Bytes dataFrameReply(uint64_t sequence);

}  // namespace airplay
