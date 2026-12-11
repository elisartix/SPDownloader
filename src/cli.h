#pragma once

#include "downloader.h"

namespace spdl {

struct Edition {
    std::string id;
    std::string label;
    std::string platform;
    std::string baseVersion;
    std::string note;
};

struct Cli {
    std::string command = "download";
    std::string dataDir;
    std::string outDir = ".";
    int threads = 4;
    int conns = 4;
    int retries = 5;
    int timeout = 60;
    bool verify = true;
    bool force = false;
    bool quiet = false;
    bool jsonOut = false;
    std::string chunks;
    int cdnIndex = -1;
    std::string cdnBase;
    std::string appId = "silver";
    std::string baseVersion = "1.0.0.0";
    std::string platform = "official";
    std::string edition = "official";
    std::string region;
    std::string env;
    std::string manifestPath;
    std::string gameDataPath;
    std::string serverBase;
    std::string service;
    std::string serverKeyB64;
    std::string manifestKeyB64;
    std::string manifestIvB64;
    std::string saveGameData;
    std::string saveManifest;
    std::string mergeOut;
    std::string extractDir;
    std::string sevenZip;
    std::string proxy;
    bool systemProxy = false;
    bool merge = false;
    bool extract = false;
    bool removeParts = false;
    bool platformSet = false;
    bool baseVersionSet = false;
    std::vector<std::string> explicitOptions;
};

struct PackageSource {
    std::string location;
    std::string cdn;
};

struct JobOutput {
    std::function<void(const std::string&)> log;
    std::function<void(const DownloadProgress&)> progress;
    std::function<void(const Manifest&, const std::string&, const PackageSource&)> package;
    std::function<void()> archivePhase;
    const std::atomic<bool>& cancel;
};

const std::vector<Edition>& editions();
int execute(const Cli& cli, const JobOutput* job = nullptr);
int interactive(Cli cli);

} // namespace spdl
