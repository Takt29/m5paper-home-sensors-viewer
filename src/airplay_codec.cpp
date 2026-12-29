#include "airplay_codec.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <algorithm>

namespace airplay {

static void appendBigEndian(Bytes& out, uint64_t value, size_t size) {
    for (size_t i = size; i-- > 0;) out.push_back(static_cast<uint8_t>(value >> (i * 8)));
}

static uint64_t readBigEndian(const uint8_t* data, size_t size) {
    uint64_t value = 0;
    for (size_t i = 0; i < size; ++i) value = (value << 8) | data[i];
    return value;
}

// ---------- TLV8 ----------

void tlvAppend(Bytes& out, uint8_t tag, const uint8_t* value, size_t length) {
    size_t offset = 0;
    do {
        const size_t size = std::min<size_t>(length - offset, 255);
        out.push_back(tag);
        out.push_back(static_cast<uint8_t>(size));
        out.insert(out.end(), value + offset, value + offset + size);
        offset += size;
    } while (offset < length);
}

bool tlvFind(const uint8_t* data, size_t length, uint8_t tag, Bytes& value) {
    value.clear();
    bool found = false;
    size_t offset = 0;
    while (offset < length) {
        if (length - offset < 2) return false;
        const size_t size = data[offset + 1];
        if (size > length - offset - 2) return false;
        if (data[offset] == tag) {
            found = true;
            value.insert(value.end(), data + offset + 2, data + offset + 2 + size);
        }
        offset += 2 + size;
    }
    return found;
}

// ---------- Binary plist ----------

PlistValue PlistValue::boolean(bool value) {
    PlistValue v(Type::Bool);
    v.number = value;
    return v;
}
PlistValue PlistValue::integer(uint64_t value) {
    PlistValue v(Type::Int);
    v.number = value;
    return v;
}
PlistValue PlistValue::string(const std::string& value) {
    PlistValue v(Type::String);
    v.text = value;
    return v;
}
PlistValue PlistValue::bytes(const Bytes& value) {
    PlistValue v(Type::Data);
    v.data = value;
    return v;
}
PlistValue PlistValue::array() { return PlistValue(Type::Array); }
PlistValue PlistValue::dict() { return PlistValue(Type::Dict); }

PlistValue& PlistValue::add(const PlistValue& value) {
    items.push_back(value);
    return *this;
}

PlistValue& PlistValue::set(const std::string& key, const PlistValue& value) {
    keys.push_back(key);
    items.push_back(value);
    return *this;
}

static constexpr size_t REF_SIZE = 2;
static constexpr size_t OFFSET_SIZE = 4;
static constexpr size_t TRAILER_SIZE = 32;

static void appendInteger(Bytes& out, uint64_t value) {
    // Eight-byte integers are signed; smaller ones are unsigned.
    const int power = value <= 0xFF ? 0 : value <= 0xFFFF ? 1 : value <= 0xFFFFFFFFULL ? 2 : 3;
    out.push_back(static_cast<uint8_t>(0x10 | power));
    appendBigEndian(out, value, static_cast<size_t>(1) << power);
}

static void appendMarker(Bytes& out, uint8_t kind, size_t count) {
    if (count < 15) {
        out.push_back(static_cast<uint8_t>(kind | count));
    } else {
        out.push_back(static_cast<uint8_t>(kind | 0x0F));
        appendInteger(out, count);
    }
}

static size_t encodeValue(const PlistValue& value, Bytes& out, std::vector<size_t>& offsets) {
    // Children first: a container can only be written once their indices are known.
    std::vector<size_t> refs;
    for (const std::string& key : value.keys) {
        refs.push_back(encodeValue(PlistValue::string(key), out, offsets));
    }
    for (const PlistValue& item : value.items) refs.push_back(encodeValue(item, out, offsets));

    offsets.push_back(out.size());
    switch (value.type) {
        case PlistValue::Type::Bool: out.push_back(value.number ? 0x09 : 0x08); break;
        case PlistValue::Type::Int: appendInteger(out, value.number); break;
        case PlistValue::Type::String:
            appendMarker(out, 0x50, value.text.size());
            out.insert(out.end(), value.text.begin(), value.text.end());
            break;
        case PlistValue::Type::Data:
            appendMarker(out, 0x40, value.data.size());
            out.insert(out.end(), value.data.begin(), value.data.end());
            break;
        case PlistValue::Type::Array: appendMarker(out, 0xA0, value.items.size()); break;
        case PlistValue::Type::Dict: appendMarker(out, 0xD0, value.items.size()); break;
    }
    for (size_t ref : refs) appendBigEndian(out, ref, REF_SIZE);
    return offsets.size() - 1;
}

Bytes plistEncode(const PlistValue& root) {
    static const char MAGIC[] = "bplist00";
    Bytes out(MAGIC, MAGIC + 8);
    std::vector<size_t> offsets;
    const size_t top = encodeValue(root, out, offsets);
    const size_t table = out.size();
    for (size_t offset : offsets) appendBigEndian(out, offset, OFFSET_SIZE);
    out.insert(out.end(), 6, 0);
    out.push_back(OFFSET_SIZE);
    out.push_back(REF_SIZE);
    appendBigEndian(out, offsets.size(), 8);
    appendBigEndian(out, top, 8);
    appendBigEndian(out, table, 8);
    return out;
}

bool PlistReader::open(const uint8_t* data, size_t length) {
    length_ = 0;
    if (!data || length < 8 + TRAILER_SIZE || memcmp(data, "bplist0", 7) != 0) return false;
    const uint8_t* trailer = data + length - TRAILER_SIZE;
    offsetSize_ = trailer[6];
    refSize_ = trailer[7];
    objects_ = readBigEndian(trailer + 8, 8);
    root_ = readBigEndian(trailer + 16, 8);
    table_ = readBigEndian(trailer + 24, 8);
    const uint64_t end = length - TRAILER_SIZE;
    if (offsetSize_ < 1 || offsetSize_ > 8 || refSize_ < 1 || refSize_ > 8 || table_ < 8 ||
        table_ > end || objects_ > (end - table_) / offsetSize_ || root_ >= objects_) return false;
    data_ = data;
    length_ = static_cast<size_t>(table_);  // Objects may not overlap the offset table.
    return true;
}

bool PlistReader::readUInt(size_t offset, size_t size, uint64_t& value) const {
    if (offset > length_ || size > length_ - offset || size > 8) return false;
    value = readBigEndian(data_ + offset, size);
    return true;
}

bool PlistReader::object(Ref ref, uint8_t& kind, size_t& count, size_t& payload) const {
    if (length_ == 0 || ref >= objects_) return false;
    const uint64_t offset =
        readBigEndian(data_ + table_ + static_cast<size_t>(ref) * offsetSize_, offsetSize_);
    if (offset < 8 || offset >= length_) return false;
    const uint8_t marker = data_[offset];
    kind = marker & 0xF0;
    count = marker & 0x0F;
    payload = static_cast<size_t>(offset) + 1;
    if (count == 0x0F && kind >= 0x40) {  // An integer object holds the real count.
        uint64_t sizeMarker = 0;
        uint64_t extended = 0;
        if (!readUInt(payload, 1, sizeMarker) || (sizeMarker & 0xF0) != 0x10 ||
            (sizeMarker & 0x0F) > 3) return false;
        const size_t size = static_cast<size_t>(1) << (sizeMarker & 0x0F);
        if (!readUInt(payload + 1, size, extended) || extended > length_) return false;
        count = static_cast<size_t>(extended);
        payload += 1 + size;
    }
    return true;
}

bool PlistReader::child(size_t payload, size_t index, Ref& value) const {
    return index <= length_ && readUInt(payload + index * refSize_, refSize_, value);
}

bool PlistReader::dictGet(Ref dict, const char* key, Ref& value) const {
    uint8_t kind;
    size_t count;
    size_t payload;
    if (!object(dict, kind, count, payload) || kind != 0xD0) return false;
    const size_t keyLength = strlen(key);
    for (size_t i = 0; i < count; ++i) {
        Ref keyRef;
        uint8_t keyKind;
        size_t length;
        size_t text;
        if (!child(payload, i, keyRef) || !object(keyRef, keyKind, length, text)) return false;
        if (keyKind != 0x50 || length != keyLength) continue;
        if (text > length_ || length > length_ - text) return false;
        if (memcmp(data_ + text, key, length) == 0) return child(payload, count + i, value);
    }
    return false;
}

bool PlistReader::arrayGet(Ref array, size_t index, Ref& value) const {
    uint8_t kind;
    size_t count;
    size_t payload;
    return object(array, kind, count, payload) && kind == 0xA0 && index < count &&
           child(payload, index, value);
}

bool PlistReader::getInt(Ref ref, uint64_t& value) const {
    uint8_t kind;
    size_t power;
    size_t payload;
    return object(ref, kind, power, payload) && kind == 0x10 && power <= 3 &&
           readUInt(payload, static_cast<size_t>(1) << power, value);
}

bool PlistReader::getData(Ref ref, const uint8_t*& data, size_t& length) const {
    uint8_t kind;
    size_t count;
    size_t payload;
    if (!object(ref, kind, count, payload) || kind != 0x40 || payload > length_ ||
        count > length_ - payload) return false;
    data = data_ + payload;
    length = count;
    return true;
}

// ---------- HTTP / RTSP ----------

const std::string* HttpMessage::header(const char* name) const {
    for (const auto& entry : headers) {
        if (strcasecmp(entry.first.c_str(), name) == 0) return &entry.second;
    }
    return nullptr;
}

static constexpr size_t MAX_HTTP_HEADER = 4096;

ParseStatus httpParse(const uint8_t* data, size_t length, size_t maxBody, HttpMessage& message) {
    static const char END[] = "\r\n\r\n";
    const uint8_t* limit = data + length;
    const uint8_t* end = std::search(data, limit, END, END + 4);
    if (static_cast<size_t>(end - data) > MAX_HTTP_HEADER) return ParseStatus::Invalid;
    if (end == limit) return ParseStatus::Incomplete;

    message = HttpMessage();
    const std::string head(data, end);
    size_t position = 0;
    bool first = true;
    while (position <= head.size()) {
        size_t next = head.find("\r\n", position);
        if (next == std::string::npos) next = head.size();
        const std::string line = head.substr(position, next - position);
        position = next + 2;
        if (first) {
            message.startLine = line;
            first = false;
            continue;
        }
        const size_t colon = line.find(':');
        if (colon == std::string::npos) return ParseStatus::Invalid;
        const size_t value = line.find_first_not_of(' ', colon + 1);
        message.headers.emplace_back(line.substr(0, colon),
                                     value == std::string::npos ? "" : line.substr(value));
    }

    if (message.startLine.compare(0, 5, "HTTP/") == 0 ||
        message.startLine.compare(0, 5, "RTSP/") == 0) {
        const size_t space = message.startLine.find(' ');
        if (space == std::string::npos) return ParseStatus::Invalid;
        message.status = atoi(message.startLine.c_str() + space + 1);
        if (message.status < 100 || message.status > 999) return ParseStatus::Invalid;
    }
    if (const std::string* size = message.header("Content-Length")) {
        if (size->empty() || size->find_first_not_of("0123456789") != std::string::npos ||
            size->size() > 9) return ParseStatus::Invalid;
        message.bodyLength = static_cast<size_t>(strtoul(size->c_str(), nullptr, 10));
    }
    if (message.bodyLength > maxBody) return ParseStatus::Invalid;
    message.bodyOffset = static_cast<size_t>(end - data) + 4;
    message.totalLength = message.bodyOffset + message.bodyLength;
    return length < message.totalLength ? ParseStatus::Incomplete : ParseStatus::Complete;
}

// ---------- Data stream frames ----------

ParseStatus dataFrameParse(const uint8_t* data, size_t length, size_t maxFrame, DataFrame& frame) {
    if (length < DATA_FRAME_HEADER) return ParseStatus::Incomplete;
    const uint64_t size = readBigEndian(data, 4);
    if (size < DATA_FRAME_HEADER || size > maxFrame) return ParseStatus::Invalid;
    if (length < size) return ParseStatus::Incomplete;
    frame.isRequest = memcmp(data + 4, "sync", 4) == 0;
    frame.sequence = readBigEndian(data + 20, 8);
    frame.payload = data + DATA_FRAME_HEADER;
    frame.totalLength = static_cast<size_t>(size);
    frame.payloadLength = frame.totalLength - DATA_FRAME_HEADER;
    return ParseStatus::Complete;
}

static Bytes dataFrame(const char* type, const char* command, uint64_t sequence, size_t payload) {
    Bytes out;
    out.reserve(DATA_FRAME_HEADER + payload);
    appendBigEndian(out, DATA_FRAME_HEADER + payload, 4);
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), 8, 0);
    out.insert(out.end(), command, command + 4);
    appendBigEndian(out, sequence, 8);
    appendBigEndian(out, 0, 4);
    return out;
}

Bytes dataFrameRequest(uint64_t sequence, const Bytes& payload) {
    Bytes out = dataFrame("sync", "comm", sequence, payload.size());
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

Bytes dataFrameReply(uint64_t sequence) { return dataFrame("rply", "\0\0\0\0", sequence, 0); }

}  // namespace airplay
