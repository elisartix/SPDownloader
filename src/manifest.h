#pragma once

#include "common.h"
#include "json.h"
#include "lys.h"

#include <string>
#include <vector>

namespace spdl {

struct Chunk {
    int index = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
    std::string md5;
    std::string fileName;
    std::string url;
};

struct Manifest {
    std::string version;
    int chunkCount = 0;
    std::vector<Chunk> chunks;
};

struct GameData {
    std::string appId;
    std::string region;
    std::string env;
    std::string launchPlatform;
    std::string currentVersion;
    std::string clientVersion;
    std::string manifestFileUrl;
    std::string manifestFileMd5;
    std::string fileListManifestUrl;
    std::string fileListManifestMd5;
    std::vector<std::string> cdnNodes;
    bool openCdnAuth = false;
    bool needUpdateMainPackage = false;
    std::string updateType;
    uint64_t requiredDiskSpace = 0;
};

GameData parseGameData(const json::Value& value);
Manifest parseManifest(const json::Value& value);

JsonDocument decryptManifestDocument(const std::string& raw,
                                     const std::string& keyB64,
                                     const std::string& ivB64);

uint64_t totalSize(const Manifest& manifest);
std::string joinUrl(const std::string& base, const std::string& relative);

} // namespace spdl
