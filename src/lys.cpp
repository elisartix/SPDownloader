#include "lys.h"

#include <windows.h>
#include <bcrypt.h>

#include "crypto.h"
#include "util.h"

namespace spdl {

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

LysClient::LysClient(LysConfig config, http::HttpOptions httpOptions)
    : config_(std::move(config)), http_(std::move(httpOptions)), udid_(util::uuid4()) {
    crypto::EcdhP256 ecdh;
    Bytes serverKey = crypto::base64Decode(config_.serverPubKeyB64);
    sharedKey_ = ecdh.sharedKeySha256(serverKey);
    clientPub_ = ecdh.publicSpkiBase64();
}

JsonDocument LysClient::request(const std::string& path, const std::string& payloadJson) {
    Bytes iv(12);
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, iv.data(), static_cast<ULONG>(iv.size()),
                                        BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        fail("failed to generate random IV");
    }
    Bytes payload(payloadJson.begin(), payloadJson.end());
    Bytes cipher = crypto::aesGcmEncrypt(sharedKey_, iv, payload);
    Bytes wire = iv;
    wire.insert(wire.end(), cipher.begin(), cipher.end());
    std::string encoded = crypto::base64Encode(wire);

    http::HeaderMap headers;
    headers["Accept"] = "*/*";
    headers["Accept-Encoding"] = "identity";
    headers["Content-Type"] = "application/json; charset=UTF-8";
    headers["Lys-Service"] = config_.service;
    headers["Lys-Client-Pub"] = clientPub_;
    headers["lys-request-base64encoded"] = "true";
    headers["Lys-TraceId"] = util::uuid4();
    headers["sdk-udid"] = udid_;
    headers["User-Agent"] = config_.userAgent;
    headers["Origin"] = config_.baseUrl;

    http::HttpResponse res = http_.post(config_.baseUrl + path, encoded, headers);
    if (res.status != 200) {
        fail("launch API returned HTTP " + std::to_string(res.status) + ": " + res.body.substr(0, 300));
    }

    JsonDocument outer;
    outer.value = json::parse(res.body);
    int64_t code = 0;
    if (const auto* c = outer.value.find("code")) code = c->asInt64(0);
    if (code != 0) {
        const auto* msg = outer.value.find("message");
        std::string message = msg ? msg->asString() : std::string("unknown error");
        fail("launch API error code " + std::to_string(code) + ": " + message);
    }

    const auto* data = outer.value.find("data");
    if (!data) fail("launch API response is missing 'data'");
    if (data->isObject()) {
        return JsonDocument{*data, res.body};
    }
    if (!data->isString()) fail("launch API 'data' is not a string or object");

    Bytes wireOut = crypto::base64Decode(data->asString());
    if (wireOut.size() < 12 + 16) fail("encrypted API response is too short");
    Bytes riv(wireOut.begin(), wireOut.begin() + 12);
    Bytes rct(wireOut.begin() + 12, wireOut.end());
    Bytes plain = crypto::aesGcmDecrypt(sharedKey_, riv, rct);
    std::string text(plain.begin(), plain.end());
    return JsonDocument{json::parse(text), text};
}

JsonDocument LysClient::getGameData(const std::string& appId, const std::string& baseVersion,
                                    const std::string& launchPlatform, const std::string& region,
                                    const std::string& env) {
    std::string body = "{\"appId\":\"" + jsonEscape(appId) + "\",\"baseVersion\":\"" +
                       jsonEscape(baseVersion) + "\",\"clientIp\":\"\"";
    if (!launchPlatform.empty()) body += ",\"launchPlatform\":\"" + jsonEscape(launchPlatform) + "\"";
    if (!region.empty()) body += ",\"region\":\"" + jsonEscape(region) + "\"";
    if (!env.empty()) body += ",\"env\":\"" + jsonEscape(env) + "\"";
    body += "}";
    return request("/api/v2/launch/getGameDataV7", body);
}

} // namespace spdl
