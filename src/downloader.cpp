#include "downloader.h"

#include "crypto.h"
#include "http.h"
#include "util.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;

namespace spdl {

namespace {

std::mutex g_logMutex;

void logLine(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    std::cout << text << "\n";
    std::cout.flush();
}

bool cancelled(const DownloadOptions& opt) {
    return opt.cancel && opt.cancel->load();
}

void report(const DownloadOptions& opt, const std::string& text) {
    if (opt.onLog) opt.onLog(text);
    else if (!opt.quiet) logLine(text);
}

http::ProgressFn cancelCheck(const DownloadOptions& opt) {
    return [&opt](uint64_t) {
        if (cancelled(opt)) fail("Download stopped; partial data preserved");
    };
}

void sleepBackoff(int attempt, const DownloadOptions& opt) {
    int seconds = 1 << std::min(attempt, 4);
    if (seconds > 15) seconds = 15;
    for (int tick = 0; tick < seconds * 10 && !cancelled(opt); ++tick) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

struct Range {
    uint64_t start = 0;
    uint64_t end = 0;
    uint64_t size() const { return end - start + 1; }
};

std::vector<Range> splitRanges(uint64_t size, int conns) {
    if (conns < 1) conns = 1;
    std::vector<Range> out;
    uint64_t base = size / static_cast<uint64_t>(conns);
    uint64_t rem = size % static_cast<uint64_t>(conns);
    uint64_t off = 0;
    for (int i = 0; i < conns; ++i) {
        uint64_t len = base + (static_cast<uint64_t>(i) < rem ? 1 : 0);
        if (len == 0) continue;
        Range r;
        r.start = off;
        r.end = off + len - 1;
        out.push_back(r);
        off += len;
    }
    return out;
}

std::string partPrefix(const std::string& finalPath, int conns) {
    return finalPath + ".c" + std::to_string(std::max(1, conns)) + ".part";
}

// Removes <final>.c*.part* files. If keepPrefix is non-empty, files that
// begin with it are preserved.
void removeParts(const std::string& finalPath, const std::string& keepPrefix) {
    fs::path fp = fs::u8path(finalPath);
    fs::path dir = fp.parent_path();
    if (dir.empty()) dir = fs::u8path(".");
    std::string base = fp.filename().u8string();
    std::error_code ec;
    if (!fs::exists(dir, ec)) return;
    try {
        for (const auto& entry : fs::directory_iterator(dir)) {
            std::string name = entry.path().filename().u8string();
            if (name.rfind(base + ".c", 0) != 0 && name.rfind(base + ".part", 0) != 0) continue;
            std::string full = entry.path().u8string();
            if (!keepPrefix.empty() && full.rfind(keepPrefix, 0) == 0) continue;
            std::error_code rec;
            fs::remove(entry.path(), rec);
        }
    } catch (const std::exception&) {
        // Best effort cleanup only.
    }
}

bool verifyFile(const std::string& path, const Chunk& chunk, bool verify) {
    if (util::fileSize(path) != chunk.size) return false;
    if (!verify) return true;
    return util::toLower(crypto::md5HexFile(path)) == util::toLower(chunk.md5);
}

http::HttpOptions makeHttpOptions(const DownloadOptions& opt) {
    http::HttpOptions h;
    h.timeoutSec = opt.timeoutSec;
    h.proxy = opt.proxy;
    h.systemProxy = opt.systemProxy;
    h.userAgent = opt.userAgent;
    return h;
}

bool singleStreamDownload(const Chunk& chunk, const std::string& path, uint64_t have,
                          const DownloadOptions& opt, int attempt, std::string& err) {
    try {
        http::HttpClient client(makeHttpOptions(opt));
        http::HeaderMap headers;
        headers["Accept-Encoding"] = "identity";
        std::string url = chunkUrl(opt, chunk, attempt);
        if (cancelled(opt)) return false;
        http::DownloadResult res = client.downloadToFile(url, path, have, cancelCheck(opt), headers);
        if (res.status != 200 && res.status != 206) {
            err = "HTTP " + std::to_string(res.status);
            return false;
        }
        if (util::fileSize(path) != chunk.size) {
            err = "incomplete (" + util::humanSize(util::fileSize(path)) + " / " +
                  util::humanSize(chunk.size) + ")";
            return false;
        }
        if (!verifyFile(path, chunk, opt.verify)) {
            util::removeFile(path);
            err = "md5 mismatch";
            return false;
        }
        removeParts(path, "");
        return true;
    } catch (const std::exception& e) {
        err = e.what();
        return false;
    }
}

bool segmentedDownload(const Chunk& chunk, const std::string& path, const DownloadOptions& opt,
                       int attempt, std::string& err) {
    int conns = std::max(1, opt.conns);
    std::vector<Range> ranges = splitRanges(chunk.size, conns);
    if (ranges.size() < 2) return singleStreamDownload(chunk, path, 0, opt, attempt, err);

    std::string prefix = partPrefix(path, conns);
    removeParts(path, prefix);

    std::string url = chunkUrl(opt, chunk, attempt);
    std::atomic<bool> allOk{true};
    std::atomic<bool> rangeNotSupported{false};

    std::vector<std::thread> threads;
    threads.reserve(ranges.size());
    for (size_t i = 0; i < ranges.size(); ++i) {
        threads.emplace_back([&, i]() {
            std::string part = prefix + std::to_string(i);
            uint64_t expected = ranges[i].size();
            uint64_t have = util::fileExists(part) ? util::fileSize(part) : 0;
            if (have > expected) {
                util::removeFile(part);
                have = 0;
            }
            if (have == expected) return;
            try {
                http::HttpClient client(makeHttpOptions(opt));
                if (cancelled(opt)) { allOk = false; return; }
                http::HeaderMap headers;
                headers["Accept-Encoding"] = "identity";
                http::DownloadResult res = client.downloadRangeToFile(url, part, ranges[i].start,
                                                                      ranges[i].end, have, cancelCheck(opt), headers);
                if (!res.rangeHonored) {
                    rangeNotSupported = true;
                    allOk = false;
                    return;
                }
                if (res.status == 416 && util::fileSize(part) == expected) return;
                if (res.status != 206 || util::fileSize(part) != expected) {
                    allOk = false;
                    return;
                }
            } catch (const std::exception& e) {
                if (!cancelled(opt)) report(opt, "[range] " + chunk.fileName + ": " + e.what());
                allOk = false;
            }
        });
    }
    for (auto& t : threads) t.join();

    if (cancelled(opt)) { err = "Stopped"; return false; }

    if (rangeNotSupported) {
        removeParts(path, "");
        err.clear();
        return singleStreamDownload(chunk, path, 0, opt, attempt, err);
    }
    if (!allOk) {
        err = "one or more ranges failed";
        return false;
    }

    std::ofstream out(fs::u8path(path), std::ios::binary | std::ios::trunc);
    if (!out) {
        err = "cannot create " + path;
        return false;
    }
    std::vector<char> buf(8 << 20);
    for (size_t i = 0; i < ranges.size(); ++i) {
        std::string part = prefix + std::to_string(i);
        if (util::fileSize(part) != ranges[i].size()) {
            err = "part size mismatch";
            out.close();
            util::removeFile(path);
            return false;
        }
        std::ifstream in(fs::u8path(part), std::ios::binary);
        if (!in) {
            err = "cannot open part file";
            out.close();
            util::removeFile(path);
            return false;
        }
        while (in) {
            if (cancelled(opt)) {
                out.close();
                util::removeFile(path);
                err = "Stopped";
                return false;
            }
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            std::streamsize n = in.gcount();
            if (n > 0) {
                out.write(buf.data(), n);
                if (!out) {
                    err = "write failed";
                    out.close();
                    util::removeFile(path);
                    return false;
                }
            }
        }
    }
    out.close();
    if (!verifyFile(path, chunk, opt.verify)) {
        util::removeFile(path);
        removeParts(path, "");
        err = "md5 mismatch";
        return false;
    }
    removeParts(path, "");
    return true;
}

enum class ChunkResult { Downloaded, Skipped, Failed };

ChunkResult downloadChunk(const Chunk& chunk, const DownloadOptions& opt, std::string& err) {
    std::string path = chunkPath(opt, chunk);
    if (opt.force) {
        util::removeFile(path);
        removeParts(path, "");
    }

    for (int attempt = 0; attempt <= opt.retries; ++attempt) {
        if (cancelled(opt)) return ChunkResult::Failed;
        uint64_t have = util::fileExists(path) ? util::fileSize(path) : 0;
        if (have > chunk.size) {
            util::removeFile(path);
            have = 0;
        }
        if (have == chunk.size) {
            if (verifyFile(path, chunk, opt.verify)) {
                removeParts(path, "");
                return ChunkResult::Skipped;
            }
            util::removeFile(path);
            have = 0;
        }

        bool ok;
        if (have > 0) {
            ok = singleStreamDownload(chunk, path, have, opt, attempt, err);
        } else if (opt.conns > 1 && chunk.size >= (8ull << 20)) {
            ok = segmentedDownload(chunk, path, opt, attempt, err);
        } else {
            ok = singleStreamDownload(chunk, path, 0, opt, attempt, err);
        }
        if (ok) return ChunkResult::Downloaded;

        if (cancelled(opt)) return ChunkResult::Failed;

        {
            report(opt, "  [retry] " + chunk.fileName + " attempt " + std::to_string(attempt + 1) +
                    ": " + err);
        }
        if (attempt < opt.retries) sleepBackoff(attempt, opt);
    }
    return ChunkResult::Failed;
}

} // namespace

std::string chunkPath(const DownloadOptions& options, const Chunk& chunk) {
    return (fs::u8path(options.outDir) / fs::u8path(chunk.fileName)).u8string();
}

std::string chunkUrl(const DownloadOptions& options, const Chunk& chunk, int attempt) {
    if (chunk.url.rfind("http://", 0) == 0 || chunk.url.rfind("https://", 0) == 0) return chunk.url;
    if (options.cdnBases.empty()) return chunk.url;
    size_t idx = static_cast<size_t>(attempt) % options.cdnBases.size();
    return joinUrl(options.cdnBases[idx], chunk.url);
}

DownloadSummary downloadChunks(const Manifest& manifest, const DownloadOptions& options) {
    util::ensureDir(options.outDir);

    std::vector<bool> selected = util::parseChunkSpec(options.chunkSpec, manifest.chunkCount);
    std::vector<size_t> jobs;
    uint64_t totalBytes = 0;
    for (size_t i = 0; i < manifest.chunks.size(); ++i) {
        const Chunk& c = manifest.chunks[i];
        if (c.index >= 1 && c.index < static_cast<int>(selected.size()) && selected[c.index]) {
            jobs.push_back(i);
            totalBytes += c.size;
        }
    }
    if (jobs.empty()) fail("no chunks selected");

    DownloadSummary summary;
    summary.seconds = 0;
    double start = util::monotonicSeconds();

    std::atomic<size_t> next{0};
    std::atomic<int> downloaded{0};
    std::atomic<int> skipped{0};
    std::atomic<int> failed{0};
    std::atomic<bool> finished{false};

    struct ProgressEntry {
        std::string finalPath;
        std::string partPrefix;
        int conns = 1;
        uint64_t expected = 0;
    };
    std::vector<ProgressEntry> progressEntries;
    progressEntries.reserve(jobs.size());
    for (size_t idx : jobs) {
        const Chunk& c = manifest.chunks[idx];
        std::string p = chunkPath(options, c);
        ProgressEntry e;
        e.finalPath = p;
        e.conns = std::max(1, options.conns);
        e.partPrefix = partPrefix(p, e.conns);
        e.expected = c.size;
        progressEntries.push_back(std::move(e));
    }

    std::thread progressThread;
    if (!options.quiet || options.onProgress) {
        progressThread = std::thread([&]() {
            uint64_t lastDone = 0;
            bool initialSample = true;
            double lastTime = util::monotonicSeconds();
            size_t lastWidth = 0;
            while (true) {
                const bool finalSample = finished.load();
                uint64_t done = 0;
                int complete = 0;
                for (const auto& e : progressEntries) {
                    uint64_t finalSize = util::fileSize(e.finalPath);
                    if (finalSize > e.expected) finalSize = e.expected;
                    uint64_t partSum = 0;
                    if (finalSize < e.expected) {
                        for (int i = 0; i < e.conns; ++i) {
                            partSum += util::fileSize(e.partPrefix + std::to_string(i));
                            if (partSum >= e.expected) {
                                partSum = e.expected;
                                break;
                            }
                        }
                    }
                    uint64_t got = std::max(finalSize, partSum);
                    if (got > e.expected) got = e.expected;
                    done += got;
                    if (finalSize == e.expected) ++complete;
                }
                double now = util::monotonicSeconds();
                double dt = now - lastTime;
                uint64_t delta = done > lastDone ? done - lastDone : 0;
                double speed = !initialSample && dt > 0.001 ? static_cast<double>(delta) / dt : 0.0;
                initialSample = false;
                lastDone = done;
                lastTime = now;
                double ratio = totalBytes ? static_cast<double>(done) / static_cast<double>(totalBytes) : 1.0;
                double eta = speed > 1.0
                                 ? (static_cast<double>(totalBytes) - static_cast<double>(done)) / speed
                                 : 0.0;
                if (options.onProgress) {
                    options.onProgress({done, totalBytes, speed, eta, complete,
                                        static_cast<int>(progressEntries.size())});
                }
                if (finalSample) break;
                char buf[512];
                std::snprintf(buf, sizeof(buf),
                              "  %s  %s / %s  %s/s  ETA %s  files %d/%zu  conns %d",
                              util::formatPercent(ratio).c_str(),
                              util::humanSize(done).c_str(),
                              util::humanSize(totalBytes).c_str(),
                              util::humanSize(static_cast<uint64_t>(speed)).c_str(),
                              util::formatDuration(eta).c_str(),
                              complete, progressEntries.size(), options.conns);
                std::string line(buf);
                std::string pad(lastWidth > line.size() ? lastWidth - line.size() : 0, ' ');
                if (!options.quiet) {
                    std::lock_guard<std::mutex> lock(g_logMutex);
                    std::cerr << '\r' << line << pad << std::flush;
                }
                lastWidth = line.size();
                for (int i = 0; i < 5 && !finished.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
            if (!options.quiet) {
                std::lock_guard<std::mutex> lock(g_logMutex);
                std::cerr << "\r" << std::string(lastWidth, ' ') << "\r" << std::flush;
            }
        });
    }

    int workerCount = std::max(1, options.threads);
    workerCount = std::min<int>(workerCount, static_cast<int>(jobs.size()));
    std::vector<std::thread> workers;
    workers.reserve(workerCount);
    for (int t = 0; t < workerCount; ++t) {
        workers.emplace_back([&]() {
            while (true) {
                if (cancelled(options)) break;
                size_t j = next.fetch_add(1);
                if (j >= jobs.size()) break;
                const Chunk& chunk = manifest.chunks[jobs[j]];
                std::string err;
                try {
                    ChunkResult r = downloadChunk(chunk, options, err);
                    if (r == ChunkResult::Skipped) {
                        ++skipped;
                        report(options, "[skip] " + chunk.fileName + " (MD5 OK)");
                    } else if (r == ChunkResult::Downloaded) {
                        ++downloaded;
                        report(options, "[done] " + chunk.fileName + " (" + util::humanSize(chunk.size) + ")");
                    } else {
                        if (!cancelled(options)) {
                            ++failed;
                            report(options, "[FAIL] " + chunk.fileName + (err.empty() ? "" : ": " + err));
                        }
                    }
                } catch (const std::exception& e) {
                    ++failed;
                    report(options, "[FAIL] " + chunk.fileName + ": " + e.what());
                }
            }
        });
    }
    for (auto& th : workers) th.join();
    finished = true;
    if (progressThread.joinable()) progressThread.join();

    summary.downloaded = downloaded.load();
    summary.skipped = skipped.load();
    summary.failed = failed.load();
    summary.seconds = util::monotonicSeconds() - start;
    summary.bytesDownloaded = totalBytes;
    summary.cancelled = cancelled(options);
    return summary;
}

int verifyChunks(const Manifest& manifest, const DownloadOptions& options) {
    std::vector<bool> selected = util::parseChunkSpec(options.chunkSpec, manifest.chunkCount);
    int bad = 0;
    int checked = 0;
    for (const auto& c : manifest.chunks) {
        if (cancelled(options)) return bad + 1;
        if (c.index < 1 || c.index >= static_cast<int>(selected.size()) || !selected[c.index]) continue;
        ++checked;
        std::string path = chunkPath(options, c);
        if (!util::fileExists(path)) {
            report(options, "[miss] " + c.fileName);
            ++bad;
            continue;
        }
        uint64_t sz = util::fileSize(path);
        if (sz != c.size) {
            report(options, "[size] " + c.fileName + " " + util::humanSize(sz) + " != " + util::humanSize(c.size));
            ++bad;
            continue;
        }
        std::string md5 = crypto::md5HexFile(path);
        if (util::toLower(md5) != util::toLower(c.md5)) {
            report(options, "[md5] " + c.fileName + " " + md5 + " != " + c.md5);
            ++bad;
        } else {
            report(options, "[ok] " + c.fileName);
        }
    }
    report(options, "verified " + std::to_string(checked) + " chunk(s), " + std::to_string(bad) + " problem(s)");
    return bad;
}

int mergeChunks(const Manifest& manifest, const DownloadOptions& options,
                const std::string& outputZip, bool removePartsFlag) {
    if (!options.chunkSpec.empty()) fail("merge requires all chunks; do not use --chunks");
    const auto& chunks = manifest.chunks; // parseManifest sorts chunks by index.
    const auto outputPath = fs::u8path(outputZip);
    const bool outputExists = fs::exists(outputPath);

    for (const auto& c : chunks) {
        std::string p = chunkPath(options, c);
        if (!util::fileExists(p)) fail("missing chunk: " + c.fileName);
        if (util::fileSize(p) != c.size) fail("wrong size for chunk: " + c.fileName);
        if (outputExists && fs::equivalent(outputPath, fs::u8path(p))) fail("merge output is an input chunk");
    }

    std::string parent = fs::path(fs::u8path(outputZip)).parent_path().u8string();
    if (!parent.empty()) util::ensureDir(parent);
    std::ofstream out(outputPath, std::ios::binary | std::ios::trunc);
    if (!out) fail("cannot create output file: " + outputZip);

    std::vector<char> buf(8 << 20);
    uint64_t total = totalSize(manifest);
    uint64_t done = 0;
    for (const auto& c : chunks) {
        std::ifstream in(fs::u8path(chunkPath(options, c)), std::ios::binary);
        if (!in) fail("cannot open chunk: " + c.fileName);
        const auto start = done;
        while (in) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            std::streamsize n = in.gcount();
            if (n > 0) {
                out.write(buf.data(), n);
                if (!out) fail("write failed: " + outputZip);
                done += static_cast<uint64_t>(n);
                if (!options.quiet) {
                    std::cerr << "\r  merging " << util::formatPercent(total ? static_cast<double>(done) / total : 1.0)
                              << "  " << util::humanSize(done) << " / " << util::humanSize(total) << std::flush;
                }
            }
        }
        if (in.bad() || done - start != c.size) fail("read failed: " + c.fileName);
    }
    out.close();
    if (!out) fail("write failed: " + outputZip);
    if (removePartsFlag) {
        for (const auto& c : chunks) util::removeFile(chunkPath(options, c));
    }
    if (!options.quiet) std::cerr << "\n";
    if (options.onLog) options.onLog("merged into " + outputZip);
    else logLine("merged into " + outputZip);
    return 0;
}

int extractArchive(const std::string& firstPart, const std::string& extractDir,
                   const std::string& sevenZip, bool quiet, bool hideConsole) {
    std::wstring exe;
    if (!sevenZip.empty()) {
        exe = fs::u8path(sevenZip).wstring();
    } else {
        wchar_t found[MAX_PATH];
        if (SearchPathW(nullptr, L"7z.exe", nullptr, MAX_PATH, found, nullptr)) {
            exe = found;
        } else {
            const wchar_t* candidates[] = {
                L"C:\\Program Files\\7-Zip\\7z.exe",
                L"C:\\Program Files (x86)\\7-Zip\\7z.exe",
                L"C:\\Program Files\\SilverPalaceLauncherGlobal\\1.2.8.2345\\7z.exe",
            };
            for (const wchar_t* c : candidates) {
                if (GetFileAttributesW(c) != INVALID_FILE_ATTRIBUTES) {
                    exe = c;
                    break;
                }
            }
        }
    }
    if (exe.empty()) fail("7z.exe not found; pass --sevenzip <path>");

    util::ensureDir(extractDir);
    std::wstring cmd = L"\"" + exe + L"\" x \"" + fs::u8path(firstPart).wstring() + L"\" -o\"" +
                       fs::u8path(extractDir).wstring() + L"\" -y";
    if (hideConsole) cmd += L" -bso0 -bse0 -bsp0";
    else if (!quiet) cmd += L" -bsp1";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = cmd;
    DWORD flags = hideConsole ? CREATE_NO_WINDOW : 0;
    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &pi)) {
        fail("failed to start 7z.exe");
    }
    if (!quiet) logLine("extracting with 7z...");
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(code);
}

} // namespace spdl
