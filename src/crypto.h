#pragma once

#include "common.h"

#include <string>

namespace spdl::crypto {

std::string base64Encode(const Bytes& data);
Bytes base64Decode(const std::string& text);

Bytes sha256(const Bytes& data);
Bytes md5(const Bytes& data);
std::string md5HexFile(const std::string& path);

class EcdhP256 {
public:
    EcdhP256();
    ~EcdhP256();
    EcdhP256(const EcdhP256&) = delete;
    EcdhP256& operator=(const EcdhP256&) = delete;

    Bytes publicSpkiDer() const;
    std::string publicSpkiBase64() const;
    Bytes sharedKeySha256(const Bytes& serverSpkiDer) const;

private:
    void* alg_ = nullptr;
    void* key_ = nullptr;
};

Bytes aesGcmEncrypt(const Bytes& key, const Bytes& iv, const Bytes& plaintext);
Bytes aesGcmDecrypt(const Bytes& key, const Bytes& iv, const Bytes& ciphertextAndTag);
Bytes aesCbcDecrypt(const Bytes& key, const Bytes& iv, const Bytes& ciphertext);

} // namespace spdl::crypto
