#pragma once

#include "common.h"
#include "http.h"
#include "json.h"

#include <string>

namespace spdl {

struct JsonDocument {
    json::Value value;
    std::string raw;
};

struct LysConfig {
    std::string baseUrl = "https://launch-server-ob.silverpalacegame.com";
    std::string service = "launch-server";
    std::string serverPubKeyB64 =
        "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEQ8VBykKJbU402qE1GM6+3Z7D4P+PDhuzi9ibuJzpNXCtsThy+I4c5DQhzA9OkjWq3QU+4TFoXU3f4lluzsACPg==";
    std::string userAgent = "SilverPalaceLauncher/1.2.8.2345";
};

class LysClient {
public:
    LysClient(LysConfig config, http::HttpOptions httpOptions);

    JsonDocument getGameData(const std::string& appId, const std::string& baseVersion,
                             const std::string& launchPlatform, const std::string& region,
                             const std::string& env);
private:
    JsonDocument request(const std::string& path, const std::string& payloadJson);

    LysConfig config_;
    http::HttpClient http_;
    std::string clientPub_;
    Bytes sharedKey_;
    std::string udid_;
};

std::string jsonEscape(const std::string& s);

} // namespace spdl
