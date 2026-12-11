#pragma once

#include "common.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>

namespace spdl::http {

struct HttpOptions {
    int timeoutSec = 60;
    std::string proxy;
    bool systemProxy = false;
    std::string userAgent = "SPDownloader/1.0";
};

struct HttpResponse {
    int status = 0;
    std::string body;
    std::map<std::string, std::string> headers;
};

struct DownloadResult {
    int status = 0;
    uint64_t bytesWritten = 0;
    bool rangeHonored = true;
    std::string errorBody;
};

using HeaderMap = std::map<std::string, std::string>;
using ProgressFn = std::function<void(uint64_t /*bytes this read*/)>;

class HttpClient {
public:
    explicit HttpClient(HttpOptions options);
    ~HttpClient() = default;

    HttpResponse post(const std::string& url, const std::string& body, const HeaderMap& headers);
    HttpResponse get(const std::string& url, const HeaderMap& headers = {});

    // Streams the response body into `path`. When resumeOffset > 0 a Range
    // request is sent and a 206 response is appended. A 200 response always
    // truncates the destination file.
    DownloadResult downloadToFile(const std::string& url, const std::string& path,
                                  uint64_t resumeOffset, const ProgressFn& onProgress,
                                  const HeaderMap& headers = {});

    // Downloads the inclusive byte range [rangeStart, rangeEnd] into `path`.
    // `resumeBytes` is how much of that range is already present in `path`.
    // If the server ignores Range and replies 200, rangeHonored is false and
    // no data is written.
    DownloadResult downloadRangeToFile(const std::string& url, const std::string& path,
                                       uint64_t rangeStart, uint64_t rangeEnd, uint64_t resumeBytes,
                                       const ProgressFn& onProgress, const HeaderMap& headers = {});

private:
    HttpOptions options_;
};

} // namespace spdl::http
