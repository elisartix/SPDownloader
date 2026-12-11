#include "http.h"

#include <windows.h>
#include <winhttp.h>

#include <cstdio>
#include <filesystem>
#include <fstream>

namespace spdl::http {

namespace {

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) fail("UTF-8 conversion failed");
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string narrow(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string winError(const char* what) {
    DWORD err = GetLastError();
    wchar_t* msg = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, err, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
                             reinterpret_cast<LPWSTR>(&msg), 0, nullptr);
    std::string text;
    if (n && msg) {
        text = narrow(std::wstring(msg, n));
        LocalFree(msg);
        while (!text.empty() && (text.back() == '\r' || text.back() == '\n')) text.pop_back();
    }
    char code[32];
    std::snprintf(code, sizeof(code), " (error %lu)", static_cast<unsigned long>(err));
    return std::string(what) + " failed" + code + (text.empty() ? "" : ": " + text);
}

[[noreturn]] void failWin(const char* what) { fail(winError(what)); }

struct Handle {
    HINTERNET h = nullptr;
    Handle() = default;
    explicit Handle(HINTERNET v) : h(v) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& o) noexcept : h(o.h) { o.h = nullptr; }
    Handle& operator=(Handle&& o) noexcept {
        if (this != &o) { close(); h = o.h; o.h = nullptr; }
        return *this;
    }
    ~Handle() { close(); }
    void close() {
        if (h) { WinHttpCloseHandle(h); h = nullptr; }
    }
    operator HINTERNET() const { return h; }
};

struct ParsedUrl {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = 443;
    bool secure = true;
};

ParsedUrl parseUrl(const std::string& url) {
    auto schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) fail("invalid URL: " + url);
    std::string scheme = url.substr(0, schemeEnd);
    ParsedUrl out;
    out.secure = (scheme == "https" || scheme == "HTTPS");
    if (scheme != "http" && scheme != "https" && scheme != "HTTP" && scheme != "HTTPS") {
        fail("unsupported URL scheme: " + scheme);
    }
    size_t restStart = schemeEnd + 3;
    size_t slash = url.find('/', restStart);
    std::string authority = url.substr(restStart, slash == std::string::npos ? std::string::npos : slash - restStart);
    std::string path = slash == std::string::npos ? "/" : url.substr(slash);

    std::string host = authority;
    size_t colon = authority.rfind(':');
    if (colon != std::string::npos && authority.find(']') == std::string::npos) {
        bool numeric = colon + 1 < authority.size();
        for (size_t i = colon + 1; i < authority.size() && numeric; ++i) {
            numeric = authority[i] >= '0' && authority[i] <= '9';
        }
        if (numeric) {
            out.port = static_cast<INTERNET_PORT>(std::stoi(authority.substr(colon + 1)));
            host = authority.substr(0, colon);
        }
    }
    if (out.port == 0) out.port = out.secure ? 443 : 80;
    out.host = wide(host);
    out.path = wide(path);
    return out;
}

std::wstring buildHeaderBlock(const HeaderMap& headers) {
    std::wstring out;
    for (const auto& kv : headers) {
        out += wide(kv.first + ": " + kv.second + "\r\n");
    }
    return out;
}

DWORD queryStatusCode(HINTERNET request) {
    DWORD status = 0;
    DWORD len = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX)) {
        failWin("WinHttpQueryHeaders(status)");
    }
    return status;
}

struct Request {
    Handle session;
    Handle connect;
    Handle request;
};

Request openRequest(const HttpOptions& opt, const std::string& url, const std::wstring& method) {
    ParsedUrl parsed = parseUrl(url);
    Request r;

    DWORD accessType = WINHTTP_ACCESS_TYPE_NO_PROXY;
    LPCWSTR proxy = WINHTTP_NO_PROXY_NAME;
    std::wstring proxyStorage;
    if (!opt.proxy.empty()) {
        accessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        proxyStorage = wide(opt.proxy);
        proxy = proxyStorage.c_str();
    } else if (opt.systemProxy) {
#ifdef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
        accessType = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
#else
        accessType = WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
#endif
    }

    std::wstring agent = wide(opt.userAgent);
    r.session = Handle(WinHttpOpen(agent.c_str(), accessType, proxy, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!r.session.h) failWin("WinHttpOpen");

    int timeout = opt.timeoutSec > 0 ? opt.timeoutSec : 60;
    WinHttpSetTimeouts(r.session.h, timeout * 1000, timeout * 1000, timeout * 1000, timeout * 1000);

    r.connect = Handle(WinHttpConnect(r.session.h, parsed.host.c_str(), parsed.port, 0));
    if (!r.connect.h) failWin("WinHttpConnect");

    DWORD flags = parsed.secure ? WINHTTP_FLAG_SECURE : 0;
    r.request = Handle(WinHttpOpenRequest(r.connect.h, method.c_str(), parsed.path.c_str(),
                                          nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!r.request.h) failWin("WinHttpOpenRequest");

    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(r.request.h, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    return r;
}

bool sendRequest(HINTERNET request, const std::string& body, bool hasBody) {
    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            hasBody ? const_cast<char*>(body.data()) : WINHTTP_NO_REQUEST_DATA,
                            hasBody ? static_cast<DWORD>(body.size()) : 0,
                            hasBody ? static_cast<DWORD>(body.size()) : 0, 0)) {
        return false;
    }
    return WinHttpReceiveResponse(request, nullptr) != FALSE;
}

std::string readAll(HINTERNET request) {
    std::string out;
    DWORD available = 0;
    while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
        std::vector<char> buf(available);
        DWORD read = 0;
        if (!WinHttpReadData(request, buf.data(), available, &read)) failWin("WinHttpReadData");
        if (read == 0) break;
        out.append(buf.data(), read);
    }
    return out;
}

} // namespace

HttpClient::HttpClient(HttpOptions options) : options_(std::move(options)) {}

HttpResponse HttpClient::post(const std::string& url, const std::string& body, const HeaderMap& headers) {
    Request r = openRequest(options_, url, L"POST");
    std::wstring block = buildHeaderBlock(headers);
    if (!block.empty()) {
        WinHttpAddRequestHeaders(r.request.h, block.c_str(), static_cast<DWORD>(-1),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    if (!sendRequest(r.request.h, body, true)) failWin("HTTP POST");
    HttpResponse res;
    res.status = static_cast<int>(queryStatusCode(r.request.h));
    res.body = readAll(r.request.h);
    return res;
}

HttpResponse HttpClient::get(const std::string& url, const HeaderMap& headers) {
    Request r = openRequest(options_, url, L"GET");
    std::wstring block = buildHeaderBlock(headers);
    if (!block.empty()) {
        WinHttpAddRequestHeaders(r.request.h, block.c_str(), static_cast<DWORD>(-1),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    if (!sendRequest(r.request.h, {}, false)) failWin("HTTP GET");
    HttpResponse res;
    res.status = static_cast<int>(queryStatusCode(r.request.h));
    res.body = readAll(r.request.h);
    return res;
}

DownloadResult HttpClient::downloadToFile(const std::string& url, const std::string& path,
                                          uint64_t resumeOffset, const ProgressFn& onProgress,
                                          const HeaderMap& headers) {
    Request r = openRequest(options_, url, L"GET");

    HeaderMap all = headers;
    if (resumeOffset > 0) {
        all["Range"] = "bytes=" + std::to_string(resumeOffset) + "-";
    }
    std::wstring block = buildHeaderBlock(all);
    if (!block.empty()) {
        WinHttpAddRequestHeaders(r.request.h, block.c_str(), static_cast<DWORD>(-1),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    if (!sendRequest(r.request.h, {}, false)) failWin("HTTP GET (download)");

    DownloadResult result;
    result.status = static_cast<int>(queryStatusCode(r.request.h));

    if (result.status != 200 && result.status != 206) {
        result.errorBody = readAll(r.request.h).substr(0, 4096);
        return result;
    }

    bool append = (resumeOffset > 0 && result.status == 206);
    std::ofstream out(std::filesystem::u8path(path),
                      std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    if (!out) fail("cannot open output file: " + path);

    DWORD available = 0;
    while (WinHttpQueryDataAvailable(r.request.h, &available) && available > 0) {
        std::vector<char> buf(available);
        DWORD read = 0;
        if (!WinHttpReadData(r.request.h, buf.data(), available, &read)) failWin("WinHttpReadData");
        if (read == 0) break;
        out.write(buf.data(), read);
        if (!out) fail("write failed: " + path);
        result.bytesWritten += read;
        if (onProgress) onProgress(read);
    }
    out.flush();
    return result;
}

DownloadResult HttpClient::downloadRangeToFile(const std::string& url, const std::string& path,
                                               uint64_t rangeStart, uint64_t rangeEnd,
                                               uint64_t resumeBytes, const ProgressFn& onProgress,
                                               const HeaderMap& headers) {
    Request r = openRequest(options_, url, L"GET");

    if (rangeEnd < rangeStart || resumeBytes > (rangeEnd - rangeStart + 1)) {
        DownloadResult result;
        result.status = 416;
        return result;
    }
    uint64_t absStart = rangeStart + resumeBytes;

    HeaderMap all = headers;
    all["Range"] = "bytes=" + std::to_string(absStart) + "-" + std::to_string(rangeEnd);
    std::wstring block = buildHeaderBlock(all);
    if (!block.empty()) {
        WinHttpAddRequestHeaders(r.request.h, block.c_str(), static_cast<DWORD>(-1),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    if (!sendRequest(r.request.h, {}, false)) failWin("HTTP GET (range)");

    DownloadResult result;
    result.status = static_cast<int>(queryStatusCode(r.request.h));
    if (result.status == 200) {
        // The server ignored the Range header. Do not read the full body; the
        // caller will fall back to a normal single-stream download.
        result.rangeHonored = false;
        return result;
    }
    if (result.status != 206) {
        result.errorBody = readAll(r.request.h).substr(0, 4096);
        return result;
    }

    bool append = resumeBytes > 0;
    std::ofstream out(std::filesystem::u8path(path),
                      std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    if (!out) fail("cannot open output file: " + path);

    DWORD available = 0;
    while (WinHttpQueryDataAvailable(r.request.h, &available) && available > 0) {
        std::vector<char> buf(available);
        DWORD read = 0;
        if (!WinHttpReadData(r.request.h, buf.data(), available, &read)) failWin("WinHttpReadData");
        if (read == 0) break;
        out.write(buf.data(), read);
        if (!out) fail("write failed: " + path);
        result.bytesWritten += read;
        if (onProgress) onProgress(read);
    }
    out.flush();
    return result;
}

} // namespace spdl::http
