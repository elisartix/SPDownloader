#include "util.h"

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace spdl::util {

fs::path appDataDirectory() {
    PWSTR local = nullptr;
    auto hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local);
    auto directory = SUCCEEDED(hr) ? fs::path(local) : fs::current_path();
    CoTaskMemFree(local);
    return directory / L"SPDownloader";
}

std::string humanSize(uint64_t bytes) {
    static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double v = static_cast<double>(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 4) {
        v /= 1024.0;
        ++u;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), (u == 0 ? "%.0f %s" : "%.2f %s"), v, units[u]);
    return buf;
}

std::string formatDuration(double seconds) {
    if (seconds < 0 || seconds > 359999) seconds = 0;
    uint64_t s = static_cast<uint64_t>(seconds + 0.5);
    uint64_t h = s / 3600;
    uint64_t m = (s % 3600) / 60;
    uint64_t sec = s % 60;
    char buf[64];
    if (h > 0) std::snprintf(buf, sizeof(buf), "%llu:%02llu:%02llu",
                             (unsigned long long)h, (unsigned long long)m, (unsigned long long)sec);
    else std::snprintf(buf, sizeof(buf), "%02llu:%02llu",
                       (unsigned long long)m, (unsigned long long)sec);
    return buf;
}

std::string formatPercent(double ratio) {
    if (ratio < 0) ratio = 0;
    if (ratio > 1) ratio = 1;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f%%", ratio * 100.0);
    return buf;
}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

std::string trim(std::string s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::vector<std::string> split(const std::string& s, char delim) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == delim) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(cur);
    return out;
}

std::string joinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    char last = a.back();
    if (last == '/' || last == '\\') return a + b;
    return a + "/" + b;
}

uint64_t nowMs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}

double monotonicSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string uuid4() {
    uint8_t b[16]{};
    if (BCryptGenRandom(nullptr, b, sizeof(b), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        uint64_t t = nowMs();
        for (int i = 0; i < 16; ++i) b[i] = static_cast<uint8_t>((t >> ((i % 8) * 8)) ^ (i * 37));
    }
    b[6] = static_cast<uint8_t>((b[6] & 0x0F) | 0x40);
    b[8] = static_cast<uint8_t>((b[8] & 0x3F) | 0x80);
    char out[37];
    std::snprintf(out, sizeof(out),
        "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
        b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return out;
}

bool fileExists(const std::string& path) {
    std::error_code ec;
    return fs::exists(fs::u8path(path), ec);
}

uint64_t fileSize(const std::string& path) {
    std::error_code ec;
    auto n = fs::file_size(fs::u8path(path), ec);
    return ec ? 0 : static_cast<uint64_t>(n);
}

uint64_t freeSpace(const std::string& path) {
    std::error_code ec;
    fs::path p = fs::absolute(fs::u8path(path), ec);
    if (ec) p = fs::u8path(".");
    while (!p.empty() && !fs::exists(p, ec)) p = p.parent_path();
    if (p.empty()) p = fs::u8path(".");
    std::wstring w = p.wstring();
    ULARGE_INTEGER avail{};
    if (!GetDiskFreeSpaceExW(w.c_str(), &avail, nullptr, nullptr)) return 0;
    return static_cast<uint64_t>(avail.QuadPart);
}

void ensureDir(const std::string& path) {
    std::error_code ec;
    fs::create_directories(fs::u8path(path), ec);
    if (ec) fail("cannot create directory: " + path + " (" + ec.message() + ")");
}

void removeFile(const std::string& path) {
    std::error_code ec;
    fs::remove(fs::u8path(path), ec);
}

std::string readFile(const std::string& path) {
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in) fail("cannot open file: " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void writeFile(const std::string& path, const std::string& data) {
    std::ofstream out(fs::u8path(path), std::ios::binary | std::ios::trunc);
    if (!out) fail("cannot write file: " + path);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out) fail("write failed: " + path);
}

std::string hex(const uint8_t* data, size_t size) {
    static const char* d = "0123456789abcdef";
    std::string out;
    out.resize(size * 2 + 1);
    for (size_t i = 0; i < size; ++i) {
        out[i * 2] = d[data[i] >> 4];
        out[i * 2 + 1] = d[data[i] & 15];
    }
    out.resize(size * 2);
    return out;
}

Bytes unhex(const std::string& s) {
    if (s.size() % 2) fail("odd hex length");
    auto val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    Bytes out;
    out.reserve(s.size() / 2);
    for (size_t i = 0; i < s.size(); i += 2) {
        int a = val(s[i]), b = val(s[i + 1]);
        if (a < 0 || b < 0) fail("invalid hex");
        out.push_back(static_cast<uint8_t>((a << 4) | b));
    }
    return out;
}

std::vector<bool> parseChunkSpec(const std::string& spec, int maxChunk) {
    std::vector<bool> sel(static_cast<size_t>(maxChunk) + 1, false);
    if (spec.empty()) {
        for (int i = 1; i <= maxChunk; ++i) sel[i] = true;
        return sel;
    }
    for (auto part : split(spec, ',')) {
        part = trim(part);
        if (part.empty()) continue;
        auto dash = part.find('-');
        int a, b;
        if (dash == std::string::npos) {
            a = b = std::stoi(part);
        } else {
            a = std::stoi(part.substr(0, dash));
            b = std::stoi(part.substr(dash + 1));
        }
        if (a > b) std::swap(a, b);
        a = std::max(1, a);
        b = std::min(maxChunk, b);
        for (int i = a; i <= b; ++i) sel[i] = true;
    }
    return sel;
}

} // namespace spdl::util
