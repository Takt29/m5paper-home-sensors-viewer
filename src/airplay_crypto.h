#pragma once

#include "airplay_codec.h"
#include <string>

// HAP（HomeKit Accessory Protocol）の一時ペアリングと通信の暗号化。
namespace airplay {

// SRP-6a client side of transient pairing. The PIN is fixed by the protocol.
class TransientPairing {
public:
    // Computes this side's public key and proof from the receiver's salt and public key.
    bool respond(const Bytes& salt, const Bytes& serverPublic);
    bool verify(const Bytes& serverProof) const;
    // Derives one 32-byte channel key from the shared session key.
    bool deriveKey(const std::string& salt, const std::string& info, uint8_t key[32]) const;

    const Bytes& publicKey() const { return publicKey_; }
    const Bytes& proof() const { return proof_; }

private:
    Bytes publicKey_;
    Bytes proof_;
    Bytes expectedServerProof_;
    Bytes sessionKey_;
};

// Encrypts in frames of up to 1024 bytes, each with its own counter nonce and tag.
class FrameCipher {
public:
    void setKeys(const uint8_t sendKey[32], const uint8_t receiveKey[32]);
    bool encrypt(const uint8_t* data, size_t length, Bytes& out);
    // Moves complete frames from received to plain. False means the stream is corrupt.
    bool decrypt(Bytes& received, Bytes& plain);

private:
    uint8_t sendKey_[32];
    uint8_t receiveKey_[32];
    uint64_t sendCounter_ = 0;
    uint64_t receiveCounter_ = 0;
};

}  // namespace airplay
