#include "airplay_client.h"
#include "airplay_crypto.h"
#include "config.h"
#include <Arduino.h>
#include <WiFi.h>
#include <lwip/sockets.h>
#include <mdns.h>
#include <sodium.h>
#include <atomic>
#include <memory>

using namespace airplay;

static SemaphoreHandle_t stateMutex = nullptr;
static NowPlaying sharedNowPlaying;
static bool sharedConnected = false;
static std::atomic<bool> disconnectRequested{false};

static void publish(bool connected, const NowPlaying& nowPlaying) {
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    const bool changed = sharedConnected != connected || sharedNowPlaying != nowPlaying;
    sharedConnected = connected;
    sharedNowPlaying = nowPlaying;
    xSemaphoreGive(stateMutex);
    if (changed) {
        Serial.printf("[AirPlay] %s | %s | %s | %s\n",
                      !connected ? "disconnected" : nowPlaying.playing ? "playing" : "idle",
                      nowPlaying.title.c_str(), nowPlaying.artist.c_str(), nowPlaying.album.c_str());
    }
}

bool airplayGetNowPlaying(NowPlaying& nowPlaying) {
    if (!stateMutex) return false;
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    nowPlaying = sharedNowPlaying;
    const bool connected = sharedConnected;
    xSemaphoreGive(stateMutex);
    return connected;
}

#ifdef DEBUG_CONSOLE
void airplayDebugDisconnect() { disconnectRequested.store(true); }
#endif

#ifdef HOMEPOD_NAME

namespace {

constexpr uint32_t CONNECT_TIMEOUT_MS = 5000;
constexpr uint32_t RESPONSE_TIMEOUT_MS = 10000;
constexpr uint32_t FEEDBACK_INTERVAL_MS = 2000;
constexpr uint32_t RETRY_MIN_MS = 5000;
constexpr uint32_t RETRY_MAX_MS = 60000;
constexpr size_t MAX_MESSAGE = 256 * 1024;
constexpr size_t MAX_BODY = 64 * 1024;

struct Address {
    in_addr_t ip = 0;
    uint16_t port = 0;
};

uint32_t elapsed(uint32_t since) { return static_cast<uint32_t>(millis() - since); }

std::string uuid() {
    uint8_t b[16];
    esp_fill_random(b, sizeof(b));
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    char text[37];
    snprintf(text, sizeof(text), "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return text;
}

// One TCP connection, encrypted once keys are set.
class Channel {
public:
    Channel() = default;
    ~Channel() { if (fd_ >= 0) lwip_close(fd_); }
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    bool connect(in_addr_t ip, uint16_t port) {
        fd_ = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (fd_ < 0) return false;
        lwip_fcntl(fd_, F_SETFL, lwip_fcntl(fd_, F_GETFL, 0) | O_NONBLOCK);
        sockaddr_in address = {};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr.s_addr = ip;
        if (lwip_connect(fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) return true;
        if (errno != EINPROGRESS || !waitWritable(CONNECT_TIMEOUT_MS)) return false;
        int error = 0;
        socklen_t size = sizeof(error);
        return lwip_getsockopt(fd_, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
    }

    bool enableEncryption(const TransientPairing& pairing, const std::string& salt,
                          const char* sendInfo, const char* receiveInfo) {
        uint8_t sendKey[32];
        uint8_t receiveKey[32];
        if (!pairing.deriveKey(salt, sendInfo, sendKey) ||
            !pairing.deriveKey(salt, receiveInfo, receiveKey)) return false;
        cipher_.setKeys(sendKey, receiveKey);
        encrypted_ = true;
        return true;
    }

    bool send(const uint8_t* data, size_t length) {
        Bytes sealed;
        if (encrypted_) {
            if (!cipher_.encrypt(data, length, sealed)) return false;
            data = sealed.data();
            length = sealed.size();
        }
        while (length > 0) {
            const int sent = lwip_send(fd_, data, length, 0);
            if (sent > 0) {
                data += sent;
                length -= sent;
            } else if ((errno != EAGAIN && errno != EWOULDBLOCK) || !waitWritable(CONNECT_TIMEOUT_MS)) {
                return false;
            }
        }
        return true;
    }
    bool send(const Bytes& data) { return send(data.data(), data.size()); }

    // Reads whatever has arrived into plain. False once the connection is unusable.
    bool receive() {
        uint8_t buffer[1024];
        for (;;) {
            const int size = lwip_recv(fd_, buffer, sizeof(buffer), 0);
            if (size == 0) return false;
            if (size < 0) return errno == EAGAIN || errno == EWOULDBLOCK;
            Bytes& target = encrypted_ ? received_ : plain;
            target.insert(target.end(), buffer, buffer + size);
            if (encrypted_ && !cipher_.decrypt(received_, plain)) return false;
            if (plain.size() > MAX_MESSAGE) return false;
        }
    }

    void consume(size_t length) { plain.erase(plain.begin(), plain.begin() + length); }
    int fd() const { return fd_; }

    Bytes plain;  // Received and decrypted, not yet consumed

private:
    bool waitWritable(uint32_t timeoutMs) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd_, &set);
        timeval timeout = {static_cast<time_t>(timeoutMs / 1000),
                           static_cast<suseconds_t>(timeoutMs % 1000 * 1000)};
        return lwip_select(fd_ + 1, nullptr, &set, nullptr, &timeout) == 1;
    }

    int fd_ = -1;
    bool encrypted_ = false;
    FrameCipher cipher_;
    Bytes received_;
};

class Session {
public:
    bool open(const Address& address) {
        ip_ = address.ip;
        const uint32_t startedAt = millis();
        if (!control_.connect(address.ip, address.port)) return fail("connection failed");
        if (!pair()) return fail("pairing failed");
        Serial.printf("[AirPlay] Paired in %lu ms\n", (unsigned long)elapsed(startedAt));

        char url[64];
        snprintf(url, sizeof(url), "rtsp://%s/%lu", WiFi.localIP().toString().c_str(),
                 (unsigned long)esp_random());
        url_ = url;
        if (!openEventChannel()) return fail("event channel setup failed");
        HttpMessage response;
        Bytes body;
        if (!request("RECORD " + url_, Bytes(), response, body)) return fail("RECORD failed");
        if (!openDataChannel()) return fail("data channel setup failed");
        if (!sendMrp(mrpDeviceInfo("M5Paper", uuid(), uuid()))) return fail("introduction failed");
        lastResponseAt_ = lastFeedbackAt_ = millis();
        return true;
    }

    // Handles traffic for a moment. False once the session has ended.
    bool step() {
        fd_set set;
        FD_ZERO(&set);
        int highest = -1;
        for (Channel* channel : {&control_, &events_, &data_}) {
            FD_SET(channel->fd(), &set);
            highest = std::max(highest, channel->fd());
        }
        timeval timeout = {0, 200 * 1000};
        if (lwip_select(highest + 1, &set, nullptr, nullptr, &timeout) < 0) return fail("select failed");
        if (FD_ISSET(control_.fd(), &set) && !control_.receive()) return fail("control channel closed");
        if (FD_ISSET(events_.fd(), &set) && !events_.receive()) return fail("event channel closed");
        if (FD_ISSET(data_.fd(), &set) && !data_.receive()) return fail("data channel closed");
        return handleControl() && handleEvents() && handleData() && keepAlive();
    }

    bool synchronized() const { return subscribed_; }
    NowPlaying nowPlaying() const { return state_.current(); }

private:
    static bool fail(const char* reason) {
        Serial.printf("[AirPlay] %s\n", reason);
        return false;
    }

    bool sendText(Channel& channel, const std::string& head, const Bytes& body) {
        Bytes message(head.begin(), head.end());
        message.insert(message.end(), body.begin(), body.end());
        return channel.send(message);
    }

    bool waitResponse(HttpMessage& response, Bytes& body) {
        const uint32_t startedAt = millis();
        while (elapsed(startedAt) < RESPONSE_TIMEOUT_MS) {
            const ParseStatus status =
                httpParse(control_.plain.data(), control_.plain.size(), MAX_BODY, response);
            if (status == ParseStatus::Invalid) return false;
            if (status == ParseStatus::Complete) {
                body.assign(control_.plain.begin() + response.bodyOffset,
                            control_.plain.begin() + response.totalLength);
                control_.consume(response.totalLength);
                if (response.status == 200) return true;
                Serial.printf("[AirPlay] %s\n", response.startLine.c_str());
                return false;
            }
            fd_set set;
            FD_ZERO(&set);
            FD_SET(control_.fd(), &set);
            timeval timeout = {0, 200 * 1000};
            if (lwip_select(control_.fd() + 1, &set, nullptr, nullptr, &timeout) < 0) return false;
            if (FD_ISSET(control_.fd(), &set) && !control_.receive()) return false;
        }
        return false;
    }

    bool pairRequest(const char* path, const Bytes& body, Bytes& reply) {
        const std::string head = std::string("POST ") + path + " HTTP/1.1\r\n"
            "User-Agent: AirPlay/320.20\r\nConnection: keep-alive\r\nX-Apple-HKP: 4\r\n"
            "Content-Type: application/octet-stream\r\n"
            "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
        HttpMessage response;
        return sendText(control_, head, body) && waitResponse(response, reply);
    }

    bool pair() {
        static const uint8_t METHOD = 0, STATE1 = 1, STATE3 = 3, TRANSIENT = 0x10;
        enum { TLV_METHOD = 0, TLV_SALT = 2, TLV_PUBLIC_KEY = 3, TLV_PROOF = 4, TLV_STATE = 6,
               TLV_ERROR = 7, TLV_FLAGS = 0x13 };
        Bytes request;
        Bytes reply;
        if (!pairRequest("/pair-pin-start", request, reply)) return false;
        tlvAppend(request, TLV_METHOD, &METHOD, 1);
        tlvAppend(request, TLV_STATE, &STATE1, 1);
        tlvAppend(request, TLV_FLAGS, &TRANSIENT, 1);
        if (!pairRequest("/pair-setup", request, reply)) return false;

        Bytes salt, serverPublic, error, serverProof;
        if (tlvFind(reply.data(), reply.size(), TLV_ERROR, error) && !error.empty()) {
            Serial.printf("[AirPlay] Pairing refused: error %u\n", error[0]);
            return false;
        }
        if (!tlvFind(reply.data(), reply.size(), TLV_SALT, salt) ||
            !tlvFind(reply.data(), reply.size(), TLV_PUBLIC_KEY, serverPublic) ||
            !pairing_.respond(salt, serverPublic)) return false;

        request.clear();
        tlvAppend(request, TLV_STATE, &STATE3, 1);
        tlvAppend(request, TLV_PUBLIC_KEY, pairing_.publicKey().data(), pairing_.publicKey().size());
        tlvAppend(request, TLV_PROOF, pairing_.proof().data(), pairing_.proof().size());
        return pairRequest("/pair-setup", request, reply) &&
               tlvFind(reply.data(), reply.size(), TLV_PROOF, serverProof) &&
               pairing_.verify(serverProof) &&
               control_.enableEncryption(pairing_, "Control-Salt", "Control-Write-Encryption-Key",
                                         "Control-Read-Encryption-Key");
    }

    bool sendRequest(const std::string& target, const Bytes& body) {
        std::string head = target + " RTSP/1.0\r\nUser-Agent: AirPlay/550.10\r\nCSeq: " +
                           std::to_string(sequence_++) + "\r\nDACP-ID: " + clientId_ +
                           "\r\nActive-Remote: " + std::to_string(activeRemote_) +
                           "\r\nClient-Instance: " + clientId_ + "\r\n";
        if (!body.empty()) {
            head += "Content-Type: application/x-apple-binary-plist\r\nContent-Length: " +
                    std::to_string(body.size()) + "\r\n";
        }
        return sendText(control_, head + "\r\n", body);
    }

    bool request(const std::string& target, const Bytes& body, HttpMessage& response, Bytes& reply) {
        return sendRequest(target, body) && waitResponse(response, reply);
    }

    bool openEventChannel() {
        const std::string mac = WiFi.macAddress().c_str();
        const PlistValue body = PlistValue::dict()
            .set("isRemoteControlOnly", PlistValue::boolean(true))
            .set("osName", PlistValue::string("iPhone OS"))
            .set("sourceVersion", PlistValue::string("550.10"))
            .set("timingProtocol", PlistValue::string("None"))
            .set("model", PlistValue::string("iPhone10,6"))
            .set("deviceID", PlistValue::string(mac))
            .set("osVersion", PlistValue::string("14.7.1"))
            .set("osBuildVersion", PlistValue::string("18G82"))
            .set("macAddress", PlistValue::string(mac))
            .set("sessionUUID", PlistValue::string(uuid()))
            .set("name", PlistValue::string("M5Paper"));
        HttpMessage response;
        Bytes reply;
        PlistReader reader;
        PlistReader::Ref value;
        uint64_t port = 0;
        if (!request("SETUP " + url_, plistEncode(body), response, reply) ||
            !reader.open(reply.data(), reply.size()) ||
            !reader.dictGet(reader.root(), "eventPort", value) || !reader.getInt(value, port) ||
            port == 0 || port > 65535) return false;
        // Keys are named from the receiver's side on this channel.
        return events_.connect(ip_, static_cast<uint16_t>(port)) &&
               events_.enableEncryption(pairing_, "Events-Salt", "Events-Read-Encryption-Key",
                                        "Events-Write-Encryption-Key");
    }

    bool openDataChannel() {
        uint64_t seed = 0;
        esp_fill_random(&seed, sizeof(seed));
        seed &= INT64_MAX;
        const PlistValue stream = PlistValue::dict()
            .set("controlType", PlistValue::integer(2))
            .set("channelID", PlistValue::string(uuid()))
            .set("seed", PlistValue::integer(seed))
            .set("clientUUID", PlistValue::string(uuid()))
            .set("type", PlistValue::integer(130))
            .set("wantsDedicatedSocket", PlistValue::boolean(true))
            .set("clientTypeUUID", PlistValue::string("1910A70F-DBC0-4242-AF95-115DB30604E1"));
        const PlistValue body = PlistValue::dict().set("streams", PlistValue::array().add(stream));
        HttpMessage response;
        Bytes reply;
        PlistReader reader;
        PlistReader::Ref streams, first, value;
        uint64_t port = 0;
        if (!request("SETUP " + url_, plistEncode(body), response, reply) ||
            !reader.open(reply.data(), reply.size()) ||
            !reader.dictGet(reader.root(), "streams", streams) ||
            !reader.arrayGet(streams, 0, first) || !reader.dictGet(first, "dataPort", value) ||
            !reader.getInt(value, port) || port == 0 || port > 65535) return false;
        char salt[48];
        snprintf(salt, sizeof(salt), "DataStream-Salt%llu", (unsigned long long)seed);
        dataSequence_ = 0x100000000ULL + esp_random();
        return data_.connect(ip_, static_cast<uint16_t>(port)) &&
               data_.enableEncryption(pairing_, salt, "DataStream-Output-Encryption-Key",
                                      "DataStream-Input-Encryption-Key");
    }

    bool sendMrp(const Bytes& message) {
        const PlistValue body = PlistValue::dict().set(
            "params", PlistValue::dict().set("data", PlistValue::bytes(message)));
        return data_.send(dataFrameRequest(dataSequence_, plistEncode(body)));
    }

    bool handleControl() {
        for (;;) {
            HttpMessage response;
            const ParseStatus status =
                httpParse(control_.plain.data(), control_.plain.size(), MAX_BODY, response);
            if (status == ParseStatus::Invalid) return fail("invalid control response");
            if (status == ParseStatus::Incomplete) return true;
            control_.consume(response.totalLength);
            if (response.status != 200) return fail(response.startLine.c_str());
            lastResponseAt_ = millis();
        }
    }

    bool handleEvents() {
        for (;;) {
            HttpMessage message;
            const ParseStatus status =
                httpParse(events_.plain.data(), events_.plain.size(), MAX_BODY, message);
            if (status == ParseStatus::Invalid) return fail("invalid event");
            if (status == ParseStatus::Incomplete) return true;
            events_.consume(message.totalLength);
            if (message.status != 0) continue;
            // The content is not needed, but every request must be acknowledged.
            std::string reply = "RTSP/1.0 200 OK\r\nContent-Length: 0\r\nAudio-Latency: 0\r\n";
            for (const char* name : {"Server", "CSeq"}) {
                if (const std::string* value = message.header(name)) {
                    reply += std::string(name) + ": " + *value + "\r\n";
                }
            }
            if (!sendText(events_, reply + "\r\n", Bytes())) return fail("event reply failed");
        }
    }

    bool handleData() {
        for (;;) {
            DataFrame frame;
            const ParseStatus status =
                dataFrameParse(data_.plain.data(), data_.plain.size(), MAX_MESSAGE, frame);
            if (status == ParseStatus::Invalid) return fail("invalid data frame");
            if (status == ParseStatus::Incomplete) return true;
            PlistReader reader;
            PlistReader::Ref params, value;
            const uint8_t* content = nullptr;
            size_t length = 0;
            if (reader.open(frame.payload, frame.payloadLength) &&
                reader.dictGet(reader.root(), "params", params) &&
                reader.dictGet(params, "data", value) && reader.getData(value, content, length)) {
                state_.handle(content, length);
            }
            const bool reply = frame.isRequest;
            const uint64_t sequence = frame.sequence;
            data_.consume(frame.totalLength);
            if (reply && !data_.send(dataFrameReply(sequence))) return fail("data reply failed");
            if (!subscribed_ && state_.deviceInfoReceived()) {
                if (!sendMrp(mrpConnected(uuid())) || !sendMrp(mrpSubscribe(uuid()))) {
                    return fail("subscription failed");
                }
                subscribed_ = true;
            }
        }
    }

    bool keepAlive() {
        if (elapsed(lastResponseAt_) >= RESPONSE_TIMEOUT_MS) return fail("keep-alive timed out");
        if (elapsed(lastFeedbackAt_) < FEEDBACK_INTERVAL_MS) return true;
        lastFeedbackAt_ = millis();
        return sendRequest("POST /feedback", Bytes()) || fail("keep-alive failed");
    }

    in_addr_t ip_ = 0;
    std::string url_;
    std::string clientId_ = uuid().substr(19, 4) + uuid().substr(24);
    uint32_t activeRemote_ = esp_random();
    uint32_t sequence_ = 0;
    uint64_t dataSequence_ = 0;
    uint32_t lastResponseAt_ = 0;
    uint32_t lastFeedbackAt_ = 0;
    bool subscribed_ = false;
    TransientPairing pairing_;
    Channel control_;
    Channel events_;
    Channel data_;
    MrpState state_;
};

bool ipv4(const mdns_ip_addr_t* address, in_addr_t& ip) {
    for (; address; address = address->next) {
        if (address->addr.type == ESP_IPADDR_TYPE_V4) {
            ip = address->addr.u_addr.ip4.addr;
            return true;
        }
    }
    return false;
}

bool findHomePod(Address& address) {
    mdns_result_t* results = nullptr;
    if (mdns_query_ptr("_airplay", "_tcp", 3000, 16, &results) != ESP_OK) return false;
    bool found = false;
    for (const mdns_result_t* r = results; r && !found; r = r->next) {
        if (!r->instance_name || strcmp(r->instance_name, HOMEPOD_NAME) != 0 || r->port == 0) continue;
        found = ipv4(r->addr, address.ip);
        if (!found && r->hostname) {
            esp_ip4_addr_t ip = {};
            found = mdns_query_a(r->hostname, 2000, &ip) == ESP_OK && ip.addr != 0;
            if (found) address.ip = ip.addr;
        }
        if (found) address.port = r->port;
    }
    mdns_query_results_free(results);
    return found;
}

// Returns whether a session was established, however it ended.
bool runSession(const Address& address) {
    // Too large for the task stack.
    std::unique_ptr<Session> session(new Session());
    if (!session->open(address)) return false;
    bool established = false;
    disconnectRequested.store(false);
    while (session->step()) {
        if (disconnectRequested.exchange(false)) break;
        if (!session->synchronized()) continue;
        if (!established) {
            established = true;
            Serial.printf("[AirPlay] Connected (heap=%u, stack=%u)\n",
                          heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                          uxTaskGetStackHighWaterMark(nullptr));
        }
        publish(true, session->nowPlaying());
    }
    return established;
}

void airplayTask(void*) {
    Address address;
    uint32_t retryMs = RETRY_MIN_MS;
    bool mdnsReady = false;
    for (;;) {
        bool established = false;
        if (WiFi.status() == WL_CONNECTED) {
            if (!mdnsReady) mdnsReady = mdns_init() == ESP_OK;
            // Fall back to the last address when a multicast reply is lost.
            const bool found = mdnsReady && findHomePod(address);
            if (!found) Serial.printf("[AirPlay] \"%s\" not found by mDNS\n", HOMEPOD_NAME);
            if (address.port != 0) established = runSession(address);
        }
        publish(false, NowPlaying());
        retryMs = established ? RETRY_MIN_MS : std::min(retryMs * 2, RETRY_MAX_MS);
        vTaskDelay(pdMS_TO_TICKS(retryMs));
    }
}

}  // namespace

void airplayStart() {
    stateMutex = xSemaphoreCreateMutex();
    if (sodium_init() < 0 || !stateMutex ||
        xTaskCreatePinnedToCore(airplayTask, "airplay", 12288, nullptr, 1, nullptr, 0) != pdPASS) {
        Serial.println("[AirPlay] Failed to start");
    }
}

#else

void airplayStart() { Serial.println("[AirPlay] HOMEPOD_NAME is not set; disabled"); }

#endif
