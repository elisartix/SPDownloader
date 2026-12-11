#pragma once

#include "manifest.h"

#include <cstdint>
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace spdl {

struct DownloadProgress {
    uint64_t done = 0;
    uint64_t total = 0;
    double bytesPerSecond = 0;
    double etaSeconds = 0;
    int completedFiles = 0;
    int totalFiles = 0;
};

struct DownloadOptions {
    std::string outDir = ".";
    int threads = 4;
    int conns = 4;
    int retries = 5;
    int timeoutSec = 60;
    bool verify = true;
    bool force = false;
    bool quiet = false;
    std::string chunkSpec;
    std::vector<std::string> cdnBases;
    std::string proxy;
    bool systemProxy = false;
    std::string userAgent = "SPDownloader/1.0";
    std::function<void(const std::string&)> onLog;
    std::function<void(const DownloadProgress&)> onProgress;
    const std::atomic<bool>* cancel = nullptr;
};

struct DownloadSummary {
    int downloaded = 0;
    int skipped = 0;
    int failed = 0;
    uint64_t bytesDownloaded = 0;
    double seconds = 0.0;
    bool cancelled = false;
};

DownloadSummary downloadChunks(const Manifest& manifest, const DownloadOptions& options);
int verifyChunks(const Manifest& manifest, const DownloadOptions& options);
int mergeChunks(const Manifest& manifest, const DownloadOptions& options,
                const std::string& outputZip, bool removeParts);
int extractArchive(const std::string& firstPart, const std::string& extractDir,
                   const std::string& sevenZip, bool quiet, bool hideConsole = false);

std::string chunkPath(const DownloadOptions& options, const Chunk& chunk);
std::string chunkUrl(const DownloadOptions& options, const Chunk& chunk, int attempt);

} // namespace spdl
