#include "crypto.h"

#include <windows.h>
#include <bcrypt.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>

namespace spdl::crypto {

namespace {

void check(NTSTATUS st, const char* what) {
    if (!BCRYPT_SUCCESS(st)) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), " (NTSTATUS 0x%08X)", static_cast<unsigned>(st));
        fail(std::string(what) + " failed" + buf);
    }
}

struct AlgHandle {
    BCRYPT_ALG_HANDLE h = nullptr;
    ~AlgHandle() { if (h) BCryptCloseAlgorithmProvider(h, 0); }
};
struct KeyHandle {
    BCRYPT_KEY_HANDLE h = nullptr;
    ~KeyHandle() { if (h) BCryptDestroyKey(h); }
};
struct HashHandle {
    BCRYPT_HASH_HANDLE h = nullptr;
    ~HashHandle() { if (h) BCryptDestroyHash(h); }
};
struct SecretHandle {
    BCRYPT_SECRET_HANDLE h = nullptr;
    ~SecretHandle() { if (h) BCryptDestroySecret(h); }
};

Bytes hashData(LPCWSTR algName, const uint8_t* data, size_t len) {
    AlgHandle alg;
    check(BCryptOpenAlgorithmProvider(&alg.h, algName, nullptr, 0), "BCryptOpenAlgorithmProvider");

    DWORD hashLen = 0, cb = 0;
    check(BCryptGetProperty(alg.h, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cb, 0),
          "BCryptGetProperty(hash length)");

    HashHandle hash;
    check(BCryptCreateHash(alg.h, &hash.h, nullptr, 0, nullptr, 0, 0), "BCryptCreateHash");
    if (len > 0) {
        check(BCryptHashData(hash.h, const_cast<PUCHAR>(data), static_cast<ULONG>(len), 0), "BCryptHashData");
    }
    Bytes out(hashLen);
    check(BCryptFinishHash(hash.h, out.data(), hashLen, 0), "BCryptFinishHash");
    return out;
}

Bytes hashFile(LPCWSTR algName, const std::string& path) {
    AlgHandle alg;
    check(BCryptOpenAlgorithmProvider(&alg.h, algName, nullptr, 0), "BCryptOpenAlgorithmProvider");

    DWORD hashLen = 0, cb = 0;
    check(BCryptGetProperty(alg.h, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cb, 0),
          "BCryptGetProperty(hash length)");

    HashHandle hash;
    check(BCryptCreateHash(alg.h, &hash.h, nullptr, 0, nullptr, 0, 0), "BCryptCreateHash");

    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in) fail("cannot open file for hashing: " + path);
    std::vector<char> buf(1 << 20);
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        std::streamsize n = in.gcount();
        if (n > 0) {
            check(BCryptHashData(hash.h, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(n), 0),
                  "BCryptHashData");
        }
    }
    Bytes out(hashLen);
    check(BCryptFinishHash(hash.h, out.data(), hashLen, 0), "BCryptFinishHash");
    return out;
}

Bytes aesGcmCrypt(bool encrypt, const Bytes& key, const Bytes& iv, const Bytes& input) {
    if (key.size() != 16 && key.size() != 24 && key.size() != 32) fail("invalid AES key length");
    if (iv.size() < 8) fail("invalid GCM nonce");

    AlgHandle alg;
    check(BCryptOpenAlgorithmProvider(&alg.h, BCRYPT_AES_ALGORITHM, nullptr, 0), "BCryptOpenAlgorithmProvider(AES)");
    check(BCryptSetProperty(alg.h, BCRYPT_CHAINING_MODE,
                            reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                            sizeof(BCRYPT_CHAIN_MODE_GCM), 0),
          "BCryptSetProperty(GCM)");

    KeyHandle keyHandle;
    check(BCryptGenerateSymmetricKey(alg.h, &keyHandle.h, nullptr, 0,
                                     const_cast<PUCHAR>(key.data()), static_cast<ULONG>(key.size()), 0),
          "BCryptGenerateSymmetricKey");

    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO auth;
    BCRYPT_INIT_AUTH_MODE_INFO(auth);
    auth.pbNonce = const_cast<PUCHAR>(iv.data());
    auth.cbNonce = static_cast<ULONG>(iv.size());
    auth.pbAuthData = nullptr;
    auth.cbAuthData = 0;
    auth.dwFlags = 0;

    if (encrypt) {
        Bytes cipher(input.size() + 16);
        Bytes tag(16);
        auth.pbTag = tag.data();
        auth.cbTag = static_cast<ULONG>(tag.size());
        ULONG produced = 0;
        check(BCryptEncrypt(keyHandle.h, const_cast<PUCHAR>(input.data()), static_cast<ULONG>(input.size()),
                            &auth, nullptr, 0, cipher.data(), static_cast<ULONG>(cipher.size()), &produced, 0),
              "BCryptEncrypt(GCM)");
        cipher.resize(produced);
        cipher.insert(cipher.end(), tag.begin(), tag.end());
        return cipher;
    }

    if (input.size() < 16) fail("GCM ciphertext too short");
    size_t ctLen = input.size() - 16;
    Bytes tag(input.end() - 16, input.end());
    auth.pbTag = tag.data();
    auth.cbTag = static_cast<ULONG>(tag.size());

    Bytes plain(ctLen);
    ULONG produced = 0;
    check(BCryptDecrypt(keyHandle.h, const_cast<PUCHAR>(input.data()), static_cast<ULONG>(ctLen),
                        &auth, nullptr, 0, plain.data(), static_cast<ULONG>(plain.size()), &produced, 0),
          "BCryptDecrypt(GCM)");
    plain.resize(produced);
    return plain;
}

} // namespace

std::string base64Encode(const Bytes& data) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= data.size()) {
        uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) | data[i + 2];
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);
        out.push_back(tbl[v & 63]);
        i += 3;
    }
    if (i < data.size()) {
        uint32_t v = uint32_t(data[i]) << 16;
        if (i + 1 < data.size()) v |= uint32_t(data[i + 1]) << 8;
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(i + 1 < data.size() ? tbl[(v >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

Bytes base64Decode(const std::string& text) {
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    Bytes out;
    out.reserve(text.size() * 3 / 4);
    int quad[4];
    int qn = 0;
    for (char c : text) {
        if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t') {
            if (c == '=') break;
            continue;
        }
        int v = value(c);
        if (v < 0) fail(std::string("invalid base64 character: ") + c);
        quad[qn++] = v;
        if (qn == 4) {
            uint32_t n = (uint32_t(quad[0]) << 18) | (uint32_t(quad[1]) << 12) |
                         (uint32_t(quad[2]) << 6) | uint32_t(quad[3]);
            out.push_back(static_cast<uint8_t>(n >> 16));
            out.push_back(static_cast<uint8_t>(n >> 8));
            out.push_back(static_cast<uint8_t>(n));
            qn = 0;
        }
    }
    if (qn == 2) {
        uint32_t n = (uint32_t(quad[0]) << 18) | (uint32_t(quad[1]) << 12);
        out.push_back(static_cast<uint8_t>(n >> 16));
    } else if (qn == 3) {
        uint32_t n = (uint32_t(quad[0]) << 18) | (uint32_t(quad[1]) << 12) | (uint32_t(quad[2]) << 6);
        out.push_back(static_cast<uint8_t>(n >> 16));
        out.push_back(static_cast<uint8_t>(n >> 8));
    } else if (qn != 0) {
        fail("invalid base64 length");
    }
    return out;
}

Bytes sha256(const Bytes& data) {
    return hashData(BCRYPT_SHA256_ALGORITHM, data.data(), data.size());
}

Bytes md5(const Bytes& data) {
    return hashData(BCRYPT_MD5_ALGORITHM, data.data(), data.size());
}

std::string md5HexFile(const std::string& path) {
    Bytes h = hashFile(BCRYPT_MD5_ALGORITHM, path);
    static const char* d = "0123456789abcdef";
    std::string out;
    out.reserve(h.size() * 2);
    for (uint8_t b : h) {
        out.push_back(d[b >> 4]);
        out.push_back(d[b & 15]);
    }
    return out;
}

EcdhP256::EcdhP256() {
    BCRYPT_ALG_HANDLE alg = nullptr;
    check(BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDH_P256_ALGORITHM, nullptr, 0),
          "BCryptOpenAlgorithmProvider(ECDH P-256)");
    alg_ = alg;
    BCRYPT_KEY_HANDLE key = nullptr;
    check(BCryptGenerateKeyPair(static_cast<BCRYPT_ALG_HANDLE>(alg_), &key, 256, 0),
          "BCryptGenerateKeyPair");
    key_ = key;
    check(BCryptFinalizeKeyPair(static_cast<BCRYPT_KEY_HANDLE>(key_), 0), "BCryptFinalizeKeyPair");
}

EcdhP256::~EcdhP256() {
    if (key_) {
        BCryptDestroyKey(static_cast<BCRYPT_KEY_HANDLE>(key_));
    }
    if (alg_) {
        BCryptCloseAlgorithmProvider(static_cast<BCRYPT_ALG_HANDLE>(alg_), 0);
    }
}

Bytes EcdhP256::publicSpkiDer() const {
    DWORD cb = 0;
    check(BCryptExportKey(static_cast<BCRYPT_KEY_HANDLE>(key_), nullptr, BCRYPT_ECCPUBLIC_BLOB,
                          nullptr, 0, &cb, 0),
          "BCryptExportKey(size)");
    Bytes blob(cb);
    check(BCryptExportKey(static_cast<BCRYPT_KEY_HANDLE>(key_), nullptr, BCRYPT_ECCPUBLIC_BLOB,
                          blob.data(), cb, &cb, 0),
          "BCryptExportKey");
    blob.resize(cb);
    if (blob.size() < sizeof(BCRYPT_ECCKEY_BLOB)) fail("bad ECC public blob");
    const auto* hdr = reinterpret_cast<const BCRYPT_ECCKEY_BLOB*>(blob.data());
    size_t klen = hdr->cbKey;
    if (blob.size() < sizeof(BCRYPT_ECCKEY_BLOB) + klen * 2) fail("bad ECC public blob length");
    const uint8_t* x = blob.data() + sizeof(BCRYPT_ECCKEY_BLOB);
    const uint8_t* y = x + klen;

    static const uint8_t prefix[26] = {
        0x30,0x59,0x30,0x13,0x06,0x07,0x2A,0x86,0x48,0xCE,0x3D,0x02,0x01,
        0x06,0x08,0x2A,0x86,0x48,0xCE,0x3D,0x03,0x01,0x07,0x03,0x42,0x00
    };
    Bytes der(prefix, prefix + sizeof(prefix));
    der.push_back(0x04);
    der.insert(der.end(), x, x + klen);
    der.insert(der.end(), y, y + klen);
    return der;
}

std::string EcdhP256::publicSpkiBase64() const {
    return base64Encode(publicSpkiDer());
}

Bytes EcdhP256::sharedKeySha256(const Bytes& serverSpkiDer) const {
    static const uint8_t prefix[26] = {
        0x30,0x59,0x30,0x13,0x06,0x07,0x2A,0x86,0x48,0xCE,0x3D,0x02,0x01,
        0x06,0x08,0x2A,0x86,0x48,0xCE,0x3D,0x03,0x01,0x07,0x03,0x42,0x00
    };
    if (serverSpkiDer.size() < sizeof(prefix) + 65) fail("server public key is too short");
    if (std::memcmp(serverSpkiDer.data(), prefix, sizeof(prefix)) != 0) fail("unexpected server public key format");
    const uint8_t* point = serverSpkiDer.data() + sizeof(prefix);
    if (point[0] != 0x04) fail("server public key is not an uncompressed EC point");
    const uint8_t* x = point + 1;
    const uint8_t* y = x + 32;

    BCRYPT_ECCKEY_BLOB hdr{};
    hdr.dwMagic = BCRYPT_ECDH_PUBLIC_P256_MAGIC;
    hdr.cbKey = 32;
    Bytes blob(sizeof(hdr) + 64);
    std::memcpy(blob.data(), &hdr, sizeof(hdr));
    std::memcpy(blob.data() + sizeof(hdr), x, 32);
    std::memcpy(blob.data() + sizeof(hdr) + 32, y, 32);

    BCRYPT_KEY_HANDLE serverKey = nullptr;
    check(BCryptImportKeyPair(static_cast<BCRYPT_ALG_HANDLE>(alg_), nullptr, BCRYPT_ECCPUBLIC_BLOB,
                              &serverKey, blob.data(), static_cast<ULONG>(blob.size()), 0),
          "BCryptImportKeyPair(server)");

    SecretHandle secret;
    check(BCryptSecretAgreement(static_cast<BCRYPT_KEY_HANDLE>(key_), serverKey, &secret.h, 0),
          "BCryptSecretAgreement");
    BCryptDestroyKey(serverKey);

    BCryptBuffer param{};
    static const wchar_t hashAlg[] = L"SHA256";
    param.cbBuffer = static_cast<ULONG>(sizeof(hashAlg));
    param.BufferType = KDF_HASH_ALGORITHM;
    param.pvBuffer = const_cast<wchar_t*>(hashAlg);

    BCryptBufferDesc desc{};
    desc.ulVersion = BCRYPTBUFFER_VERSION;
    desc.cBuffers = 1;
    desc.pBuffers = &param;

    Bytes out(32);
    ULONG produced = 0;
    check(BCryptDeriveKey(secret.h, BCRYPT_KDF_HASH, &desc, out.data(), static_cast<ULONG>(out.size()),
                          &produced, 0),
          "BCryptDeriveKey");
    out.resize(produced);
    return out;
}

Bytes aesGcmEncrypt(const Bytes& key, const Bytes& iv, const Bytes& plaintext) {
    return aesGcmCrypt(true, key, iv, plaintext);
}

Bytes aesGcmDecrypt(const Bytes& key, const Bytes& iv, const Bytes& ciphertextAndTag) {
    return aesGcmCrypt(false, key, iv, ciphertextAndTag);
}

Bytes aesCbcDecrypt(const Bytes& key, const Bytes& iv, const Bytes& ciphertext) {
    if (ciphertext.empty() || ciphertext.size() % 16 != 0) fail("invalid AES-CBC ciphertext length");
    if (iv.size() != 16) fail("invalid AES-CBC IV length");

    AlgHandle alg;
    check(BCryptOpenAlgorithmProvider(&alg.h, BCRYPT_AES_ALGORITHM, nullptr, 0), "BCryptOpenAlgorithmProvider(AES)");
    check(BCryptSetProperty(alg.h, BCRYPT_CHAINING_MODE,
                            reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)),
                            sizeof(BCRYPT_CHAIN_MODE_CBC), 0),
          "BCryptSetProperty(CBC)");

    KeyHandle keyHandle;
    check(BCryptGenerateSymmetricKey(alg.h, &keyHandle.h, nullptr, 0,
                                     const_cast<PUCHAR>(key.data()), static_cast<ULONG>(key.size()), 0),
          "BCryptGenerateSymmetricKey");

    Bytes out(ciphertext.size());
    ULONG produced = 0;
    check(BCryptDecrypt(keyHandle.h, const_cast<PUCHAR>(ciphertext.data()),
                        static_cast<ULONG>(ciphertext.size()), nullptr, const_cast<PUCHAR>(iv.data()),
                        static_cast<ULONG>(iv.size()), out.data(), static_cast<ULONG>(out.size()), &produced, 0),
          "BCryptDecrypt(CBC)");
    out.resize(produced);

    if (out.empty()) fail("empty CBC plaintext");
    uint8_t pad = out.back();
    if (pad == 0 || pad > 16 || pad > out.size()) fail("invalid PKCS7 padding");
    for (size_t i = 0; i < pad; ++i) {
        if (out[out.size() - 1 - i] != pad) fail("invalid PKCS7 padding");
    }
    out.resize(out.size() - pad);
    return out;
}

} // namespace spdl::crypto
