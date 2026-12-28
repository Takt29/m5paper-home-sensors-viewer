#include "airplay_crypto.h"

#include <esp_system.h>
#include <mbedtls/bignum.h>
#include <mbedtls/md.h>
#include <mbedtls/sha512.h>
#include <sodium.h>
#include <string.h>
#include <algorithm>

namespace airplay {

static constexpr size_t HASH_SIZE = 64;
static constexpr size_t PRIME_SIZE = 384;
static constexpr size_t FRAME_SIZE = 1024;
static constexpr size_t TAG_SIZE = 16;

// RFC 5054 3072-bit group (generator 5), as required by HAP.
static const char PRIME_HEX[] =
    "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74"
    "020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F1437"
    "4FE1356D6D51C245E485B576625E7EC6F44C42E9A637ED6B0BFF5CB6F406B7ED"
    "EE386BFB5A899FA5AE9F24117C4B1FE649286651ECE45B3DC2007CB8A163BF05"
    "98DA48361C55D39A69163FA8FD24CF5F83655D23DCA3AD961C62F356208552BB"
    "9ED529077096966D670C354E4ABC9804F1746C08CA18217C32905E462E36CE3B"
    "E39E772C180E86039B2783A2EC07A28FB5C55DF06F4C52C9DE2BCBF695581718"
    "3995497CEA956AE515D2261898FA051015728E5A8AAAC42DAD33170D04507A33"
    "A85521ABDF1CBA64ECFB850458DBEF0A8AEA71575D060C7DB3970F85A6E1E4C7"
    "ABF5AE8CDB0933D71E8C94E04A25619DCEE3D2261AD2EE6BF12FFA06D98A0864"
    "D87602733EC86A64521F2B18177B200CBBE117577A615D6C770988C0BAD946E2"
    "08E24FA074E5AB3143DB5BFCE0FD108E4B82D120A93AD2CAFFFFFFFFFFFFFFFF";

namespace {

struct Mpi {
    mbedtls_mpi value;
    Mpi() { mbedtls_mpi_init(&value); }
    ~Mpi() { mbedtls_mpi_free(&value); }
    Mpi(const Mpi&) = delete;
    Mpi& operator=(const Mpi&) = delete;
    operator mbedtls_mpi*() { return &value; }
    bool read(const Bytes& data) { return mbedtls_mpi_read_binary(&value, data.data(), data.size()) == 0; }
    // Without a size, writes the shortest big-endian form.
    Bytes write(size_t size = 0) const {
        Bytes out(size ? size : mbedtls_mpi_size(&value));
        if (mbedtls_mpi_write_binary(&value, out.data(), out.size()) != 0) out.clear();
        return out;
    }
};

Bytes bytesOf(const char* text) { return Bytes(text, text + strlen(text)); }

Bytes hash(std::initializer_list<const Bytes*> parts) {
    Bytes input;
    for (const Bytes* part : parts) input.insert(input.end(), part->begin(), part->end());
    Bytes out(HASH_SIZE);
    if (mbedtls_sha512_ret(input.data(), input.size(), out.data(), 0) != 0) out.clear();
    return out;
}

void counterNonce(uint64_t counter, uint8_t nonce[12]) {
    memset(nonce, 0, 4);
    for (int i = 0; i < 8; ++i) nonce[4 + i] = static_cast<uint8_t>(counter >> (i * 8));
}

}  // namespace

bool TransientPairing::respond(const Bytes& salt, const Bytes& serverPublic) {
    Mpi n, g, a, publicA, publicB, k, u, x, s, t, exponent, squared, reduced;
    Bytes secret(32);
    esp_fill_random(secret.data(), secret.size());
    if (mbedtls_mpi_read_string(n, 16, PRIME_HEX) != 0 || mbedtls_mpi_lset(g, 5) != 0 ||
        !a.read(secret) || !publicB.read(serverPublic)) return false;
    // A public key that is a multiple of N would fix the shared secret.
    if (mbedtls_mpi_mod_mpi(reduced, publicB, n) != 0 ||
        mbedtls_mpi_cmp_int(reduced, 0) == 0 || mbedtls_mpi_cmp_mpi(publicB, n) >= 0) return false;
    if (mbedtls_mpi_exp_mod(publicA, g, a, n, squared) != 0) return false;

    const Bytes prime = n.write();
    const Bytes generator = g.write();
    const Bytes paddedGenerator = g.write(PRIME_SIZE);
    const Bytes paddedA = publicA.write(PRIME_SIZE);
    const Bytes paddedB = publicB.write(PRIME_SIZE);
    const Bytes identity = bytesOf("Pair-Setup");
    const Bytes credentials = bytesOf("Pair-Setup:3939");
    const Bytes credentialsHash = hash({&credentials});
    if (!k.read(hash({&prime, &paddedGenerator})) || !u.read(hash({&paddedA, &paddedB})) ||
        !x.read(hash({&salt, &credentialsHash}))) return false;

    // S = (B - k * g^x) ^ (a + u * x) mod N
    if (mbedtls_mpi_exp_mod(t, g, x, n, squared) != 0 || mbedtls_mpi_mul_mpi(t, t, k) != 0 ||
        mbedtls_mpi_sub_mpi(t, publicB, t) != 0 || mbedtls_mpi_mod_mpi(t, t, n) != 0 ||
        mbedtls_mpi_mul_mpi(exponent, u, x) != 0 ||
        mbedtls_mpi_add_mpi(exponent, exponent, a) != 0 ||
        mbedtls_mpi_exp_mod(s, t, exponent, n, squared) != 0) return false;

    const Bytes shared = s.write();
    sessionKey_ = hash({&shared});
    publicKey_ = publicA.write();
    Bytes group = hash({&prime});
    const Bytes generatorHash = hash({&generator});
    if (sessionKey_.empty() || publicKey_.empty() || group.empty() || generatorHash.empty()) return false;
    for (size_t i = 0; i < group.size(); ++i) group[i] ^= generatorHash[i];
    const Bytes identityHash = hash({&identity});
    const Bytes shortB = publicB.write();
    proof_ = hash({&group, &identityHash, &salt, &publicKey_, &shortB, &sessionKey_});
    expectedServerProof_ = hash({&publicKey_, &proof_, &sessionKey_});
    return !proof_.empty() && !expectedServerProof_.empty();
}

bool TransientPairing::verify(const Bytes& serverProof) const {
    return serverProof.size() == HASH_SIZE && expectedServerProof_.size() == HASH_SIZE &&
           sodium_memcmp(serverProof.data(), expectedServerProof_.data(), HASH_SIZE) == 0;
}

bool TransientPairing::deriveKey(const std::string& salt, const std::string& info, uint8_t key[32]) const {
    // HKDF-SHA512. One block is enough for 32 bytes.
    const mbedtls_md_info_t* sha = mbedtls_md_info_from_type(MBEDTLS_MD_SHA512);
    uint8_t extracted[HASH_SIZE];
    uint8_t expanded[HASH_SIZE];
    const std::string block = info + '\x01';
    if (!sha || sessionKey_.empty() ||
        mbedtls_md_hmac(sha, reinterpret_cast<const uint8_t*>(salt.data()), salt.size(),
                        sessionKey_.data(), sessionKey_.size(), extracted) != 0 ||
        mbedtls_md_hmac(sha, extracted, sizeof(extracted),
                        reinterpret_cast<const uint8_t*>(block.data()), block.size(), expanded) != 0) return false;
    memcpy(key, expanded, 32);
    return true;
}

void FrameCipher::setKeys(const uint8_t sendKey[32], const uint8_t receiveKey[32]) {
    memcpy(sendKey_, sendKey, sizeof(sendKey_));
    memcpy(receiveKey_, receiveKey, sizeof(receiveKey_));
    sendCounter_ = receiveCounter_ = 0;
}

bool FrameCipher::encrypt(const uint8_t* data, size_t length, Bytes& out) {
    size_t offset = 0;
    while (offset < length) {
        const size_t size = std::min(length - offset, FRAME_SIZE);
        const size_t start = out.size();
        out.resize(start + 2 + size + TAG_SIZE);
        uint8_t* frame = out.data() + start;
        frame[0] = static_cast<uint8_t>(size);
        frame[1] = static_cast<uint8_t>(size >> 8);
        uint8_t nonce[12];
        counterNonce(sendCounter_++, nonce);
        if (crypto_aead_chacha20poly1305_ietf_encrypt(frame + 2, nullptr, data + offset, size,
                                                      frame, 2, nullptr, nonce, sendKey_) != 0) return false;
        offset += size;
    }
    return true;
}

bool FrameCipher::decrypt(Bytes& received, Bytes& plain) {
    size_t offset = 0;
    while (received.size() - offset >= 2) {
        const uint8_t* frame = received.data() + offset;
        const size_t size = frame[0] | static_cast<size_t>(frame[1]) << 8;
        if (received.size() - offset < 2 + size + TAG_SIZE) break;
        const size_t start = plain.size();
        plain.resize(start + size);
        uint8_t nonce[12];
        counterNonce(receiveCounter_++, nonce);
        if (crypto_aead_chacha20poly1305_ietf_decrypt(plain.data() + start, nullptr, nullptr,
                                                      frame + 2, size + TAG_SIZE, frame, 2,
                                                      nonce, receiveKey_) != 0) return false;
        offset += 2 + size + TAG_SIZE;
    }
    received.erase(received.begin(), received.begin() + offset);
    return true;
}

}  // namespace airplay
