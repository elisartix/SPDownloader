#include "cli.h"
#include "common.h"
#include "crypto.h"
#include "downloader.h"
#include "http.h"
#include "json.h"
#include "lys.h"
#include "manifest.h"
#include "tui_console.h"
#include "util.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace spdl {

const std::vector<Edition>& editions() {
    static const std::vector<Edition> list = {
        {"official", "Official / Global", "official", "1.0.0.0", ""},
        {"epic", "Epic Games", "epic", "1.0.0.0", ""},
        {"he", "HE / XQ", "he", "1.0.59.0", "requires auth / may be unavailable"},
    };
    return list;
}

const Edition* findEdition(const std::string& id) {
    for (const auto& e : editions()) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

void printUsage() {
    std::cout <<
        "SPDownloader - Silver Palace package downloader\n"
        "\n"
        "Usage: SPDownloader [command] [options]\n"
        "       SPDownloader            (no arguments: terminal dashboard)\n"
        "\n"
        "Commands:\n"
        "  menu       Open the terminal dashboard\n"
        "  download   Fetch game data + manifest and download chunks\n"
        "  info       Fetch game data + manifest and print details only\n"
        "  verify     Verify downloaded chunks against the manifest MD5 values\n"
        "  merge      Concatenate chunks into one .zip (7z can also read .001 directly)\n"
        "  extract    Extract the split archive with 7z\n"
        "  versions   List the edition presets\n"
        "  help       Show this help\n"
        "\n"
        "General options:\n"
        "  --data-dir <dir>       Dashboard catalog/settings directory\n"
        "  --out <dir>            Output directory (default .)\n"
        "  --edition <name>       Edition preset: official | epic | he\n"
        "  --threads <n>          Parallel chunks (default 4)\n"
        "  --conns <n>            Connections per chunk (default 4)\n"
        "  --retries <n>          Retries per chunk (default 5)\n"
        "  --timeout <sec>        Network timeout (default 60)\n"
        "  --chunks <spec>        Only selected chunks, e.g. 1-5,9,20-42\n"
        "  --no-verify            Skip MD5 verification (faster, less safe)\n"
        "  --force                Re-download chunks even if they exist\n"
        "  --quiet                Less output\n"
        "  --json                 Machine-readable info output\n"
        "  --cdn <index>          Use mainPackageCdnNodes[index]\n"
        "  --cdn-base <url>       Override CDN base URL\n"
        "\n"
        "API options:\n"
        "  --app-id <id>          Default: silver\n"
        "  --base-version <v>     Report this installed version to the API\n"
        "  --platform <p>         Override the edition platform\n"
        "  --region <r>           Optional region override\n"
        "  --env <e>              Optional env override\n"
        "  --server <url>         Launch server base URL\n"
        "  --service <name>       LYS service name (default launch-server)\n"
        "  --server-key <b64>     LYS server P-256 SPKI public key (base64)\n"
        "  --game-data <file>     Use a saved getGameDataV7 JSON instead of calling the API\n"
        "  --manifest <file|url>  Use a saved encrypted/plain manifest instead of the API\n"
        "  --manifest-key <b64>   Local key for encrypted manifests\n"
        "  --manifest-iv <b64>    Local IV for encrypted manifests\n"
        "  --save-game-data <f>   Save the decrypted game data JSON\n"
        "  --save-manifest <f>    Save the decrypted manifest JSON\n"
        "\n"
        "Archive options:\n"
        "  --merge                After download, merge chunks into one zip\n"
        "  --merge-out <file>     Merge output path\n"
        "  --extract              After download, extract with 7z\n"
        "  --extract-dir <dir>    Extraction directory (default <out>/extracted)\n"
        "  --sevenzip <path>      Path to 7z.exe\n"
        "  --remove-parts         Delete chunks after a successful merge\n"
        "\n"
        "Network options:\n"
        "  --proxy <url>          Use an explicit HTTP proxy\n"
        "  --system-proxy         Use the system proxy configuration\n"
        "\n"
        "Examples:\n"
        "  SPDownloader\n"
        "  SPDownloader info --edition he\n"
        "  SPDownloader download --out \"D:\\SilverPalace\" --threads 8 --conns 4\n"
        "  SPDownloader download --chunks 22-42 --out \"D:\\SilverPalace\"\n"
        "  SPDownloader verify --out \"D:\\SilverPalace\"\n"
        "  SPDownloader extract --out \"D:\\SilverPalace\"\n";
}

bool isCommand(const std::string& s) {
    return s == "menu" || s == "download" || s == "info" || s == "verify" || s == "merge" ||
           s == "extract" || s == "versions" || s == "help" || s == "--help" || s == "-h";
}

Cli parseArgs(const std::vector<std::string>& argv) {
    Cli c;
    const size_t argc = argv.size();
    if (argc <= 1) {
        c.command = "menu";
        return c;
    }
    size_t i = 1;
    if (isCommand(argv[i])) {
        c.command = argv[i];
        if (c.command == "--help" || c.command == "-h") c.command = "help";
        ++i;
    }
    auto need = [&](const char* name) -> std::string {
        if (i + 1 >= argc) spdl::fail(std::string("missing value for ") + name);
        return argv[++i];
    };
    for (; i < argc; ++i) {
        std::string arg = argv[i];
        std::string key = arg;
        std::string val;
        bool hasVal = false;
        auto eq = arg.find('=');
        if (eq != std::string::npos) {
            key = arg.substr(0, eq);
            val = arg.substr(eq + 1);
            hasVal = true;
        }
        auto value = [&]() -> std::string { return hasVal ? val : need(key.c_str()); };
        c.explicitOptions.push_back(key);

        if (key == "--data-dir") c.dataDir = value();
        else if (key == "--out") c.outDir = value();
        else if (key == "--edition") c.edition = value();
        else if (key == "--threads") c.threads = std::stoi(value());
        else if (key == "--conns") c.conns = std::stoi(value());
        else if (key == "--retries") c.retries = std::stoi(value());
        else if (key == "--timeout") c.timeout = std::stoi(value());
        else if (key == "--no-verify") c.verify = false;
        else if (key == "--force") c.force = true;
        else if (key == "--quiet") c.quiet = true;
        else if (key == "--json") c.jsonOut = true;
        else if (key == "--chunks") c.chunks = value();
        else if (key == "--cdn") c.cdnIndex = std::stoi(value());
        else if (key == "--cdn-base") c.cdnBase = value();
        else if (key == "--app-id") c.appId = value();
        else if (key == "--base-version") { c.baseVersion = value(); c.baseVersionSet = true; }
        else if (key == "--platform") { c.platform = value(); c.platformSet = true; }
        else if (key == "--region") c.region = value();
        else if (key == "--env") c.env = value();
        else if (key == "--server") c.serverBase = value();
        else if (key == "--service") c.service = value();
        else if (key == "--server-key") c.serverKeyB64 = value();
        else if (key == "--manifest-key") c.manifestKeyB64 = value();
        else if (key == "--manifest-iv") c.manifestIvB64 = value();
        else if (key == "--game-data") c.gameDataPath = value();
        else if (key == "--manifest") c.manifestPath = value();
        else if (key == "--save-game-data") c.saveGameData = value();
        else if (key == "--save-manifest") c.saveManifest = value();
        else if (key == "--merge") c.merge = true;
        else if (key == "--merge-out") c.mergeOut = value();
        else if (key == "--extract") c.extract = true;
        else if (key == "--extract-dir") c.extractDir = value();
        else if (key == "--sevenzip") c.sevenZip = value();
        else if (key == "--remove-parts") c.removeParts = true;
        else if (key == "--proxy") c.proxy = value();
        else if (key == "--system-proxy") c.systemProxy = true;
        else if (key == "--help" || key == "-h") c.command = "help";
        else spdl::fail("unknown option: " + arg);
    }

    if (argc > 1 && c.command == "download" && !c.dataDir.empty() && !isCommand(argv[1])) c.command = "menu";
    const Edition* e = findEdition(c.edition);
    if (!e) spdl::fail("unknown edition: " + c.edition + " (use: official, epic, he)");
    if (!c.platformSet) c.platform = e->platform;
    if (!c.baseVersionSet) c.baseVersion = e->baseVersion;
    return c;
}

std::string jsonString(const std::string& s) {
    return "\"" + spdl::jsonEscape(s) + "\"";
}

bool isUrl(const std::string& s) {
    return s.rfind("http://", 0) == 0 || s.rfind("https://", 0) == 0;
}

std::string firstChunkPath(const Manifest& manifest, const DownloadOptions& opt) {
    return spdl::chunkPath(opt, manifest.chunks.front());
}

std::string mergePath(const Cli& cli, const Manifest& manifest) {
    if (!cli.mergeOut.empty()) return cli.mergeOut;
    constexpr std::string_view invalid = "\\/:*?\"<>|";
    auto version = manifest.version;
    for (char& ch : version) {
        if (static_cast<unsigned char>(ch) < 32 || invalid.find(ch) != std::string_view::npos) ch = '_';
    }
    return (fs::u8path(cli.outDir) / fs::u8path("full_package_" + version + ".zip")).u8string();
}

void loadManifestCredentials(Cli& cli) {
    const auto directory = cli.dataDir.empty() ? util::appDataDirectory() : fs::absolute(fs::u8path(cli.dataDir));
    const auto path = directory / L"manifest-crypto.ini";
    auto read = [&](const wchar_t* name) {
        wchar_t value[256]{};
        auto size = GetPrivateProfileStringW(L"manifest", name, L"", value,
                                             static_cast<DWORD>(std::size(value)), path.c_str());
        return tui::utf8(std::wstring_view(value, size));
    };
    if (cli.manifestKeyB64.empty()) cli.manifestKeyB64 = read(L"key");
    if (cli.manifestIvB64.empty()) cli.manifestIvB64 = read(L"iv");
}

std::string editionLabel(const Cli& c) {
    for (const auto& e : editions()) {
        if (e.platform == c.platform) {
            return e.label + " (" + c.baseVersion + ")";
        }
    }
    return "Custom (platform=" + c.platform + ", version=" + c.baseVersion + ")";
}

int execute(const Cli& cli, const JobOutput* job) {
    auto warn = [&](const std::string& message) {
        if (job) job->log(message);
        else std::cerr << "warning: " << message << "\n";
    };
    auto cancelled = [&] { return job && job->cancel.load(); };
    auto beginArchive = [&] {
        if (job) job->archivePhase();
        return !cancelled();
    };

    spdl::http::HttpOptions httpOpts;
    httpOpts.timeoutSec = cli.timeout;
    httpOpts.proxy = cli.proxy;
    httpOpts.systemProxy = cli.systemProxy;
    httpOpts.userAgent = "SPDownloader/1.2";

    spdl::LysConfig lysConfig;
    if (!cli.serverBase.empty()) lysConfig.baseUrl = cli.serverBase;
    if (!cli.service.empty()) lysConfig.service = cli.service;
    if (!cli.serverKeyB64.empty()) lysConfig.serverPubKeyB64 = cli.serverKeyB64;

    GameData gameData;
    if (!cli.gameDataPath.empty()) {
        std::string text = spdl::util::readFile(cli.gameDataPath);
        gameData = spdl::parseGameData(spdl::json::parse(text));
    } else if (cli.manifestPath.empty() || !cli.saveGameData.empty() ||
               (cli.cdnBase.empty() && cli.cdnIndex >= 0)) {
        spdl::LysClient client(lysConfig, httpOpts);
        spdl::JsonDocument doc = client.getGameData(cli.appId, cli.baseVersion, cli.platform,
                                                    cli.region, cli.env);
        gameData = spdl::parseGameData(doc.value);
        if (!cli.saveGameData.empty()) {
            spdl::util::writeFile(cli.saveGameData, doc.raw);
        }
    }

    if (cancelled()) return 130;
    std::vector<std::string> cdnBases;
    if (!cli.cdnBase.empty()) {
        cdnBases.push_back(cli.cdnBase);
    } else if (cli.cdnIndex >= 0) {
        if (static_cast<size_t>(cli.cdnIndex) >= gameData.cdnNodes.size()) {
            spdl::fail("--cdn index is out of range");
        }
        cdnBases.push_back(gameData.cdnNodes[static_cast<size_t>(cli.cdnIndex)]);
    } else {
        cdnBases = gameData.cdnNodes;
    }
    if (cdnBases.empty()) cdnBases.push_back("https://sppkgprod.silverpalacegame.com/");
    if (job && gameData.openCdnAuth && cli.manifestPath.empty()) {
        spdl::fail("Сервер требует подписанные CDN-ссылки. Выберите другой канал или локальный манифест.");
    }
    if (gameData.openCdnAuth && (!cli.quiet || job)) {
        warn("server reports openCdnAuth=true; CDN URLs may require signatures");
    }

    std::string manifestRaw;
    std::string manifestSource;
    if (!cli.manifestPath.empty()) {
        if (isUrl(cli.manifestPath)) {
            spdl::http::HttpClient http(httpOpts);
            spdl::http::HttpResponse res = http.get(cli.manifestPath);
            if (res.status != 200) {
                spdl::fail("manifest download failed: HTTP " + std::to_string(res.status));
            }
            manifestRaw = res.body;
            manifestSource = cli.manifestPath;
        } else {
            manifestRaw = spdl::util::readFile(cli.manifestPath);
            manifestSource = cli.manifestPath;
        }
    } else {
        if (gameData.manifestFileUrl.empty()) {
            spdl::fail("game data has no fullPackageManifest.manifestFileUrl; use --manifest");
        }
        spdl::http::HttpClient http(httpOpts);
        spdl::http::HttpResponse res;
        std::string url;
        std::string bestUrl;
        int bestStatus = 0;
        for (auto node = cdnBases.begin(); node != cdnBases.end(); ++node) {
            if (cancelled()) return 130;
            url = spdl::joinUrl(*node, gameData.manifestFileUrl);
            res = http.get(url, {{"Accept-Encoding", "identity"}});
            if (res.status == 200) {
                bestStatus = 200;
                bestUrl = url;
                std::rotate(cdnBases.begin(), node, node + 1);
                break;
            }
            if (bestStatus == 0 || (bestStatus == 404 && res.status == 403)) {
                bestStatus = res.status;
                bestUrl = url;
            }
        }
        if (bestStatus != 200) {
            std::string extra = (bestStatus == 403)
                                    ? " (403: this edition may require authentication or be unavailable)"
                                    : "";
            spdl::fail("manifest download failed: HTTP " + std::to_string(bestStatus) + " for " + bestUrl + extra);
        }
        manifestRaw = res.body;
        manifestSource = bestUrl;
    }

    if (cancelled()) return 130;
    bool encryptedManifest = manifestRaw.find("\"encryptData\"") != std::string::npos;
    if (!gameData.manifestFileMd5.empty() && encryptedManifest) {
        Bytes rawBytes(manifestRaw.begin(), manifestRaw.end());
        std::string actual = spdl::util::hex(spdl::crypto::md5(rawBytes));
        if (spdl::util::toLower(actual) != spdl::util::toLower(gameData.manifestFileMd5)) {
            spdl::fail("manifest MD5 mismatch: got " + actual + ", expected " + gameData.manifestFileMd5);
        }
    }

    spdl::JsonDocument manifestDoc = spdl::decryptManifestDocument(manifestRaw, cli.manifestKeyB64, cli.manifestIvB64);
    Manifest manifest = spdl::parseManifest(manifestDoc.value);
    if (!cli.saveManifest.empty()) spdl::util::writeFile(cli.saveManifest, manifestDoc.raw);
    if (job) job->package(manifest, manifestDoc.raw, {manifestSource, cdnBases.front()});
    if (cancelled()) return 130;

    DownloadOptions opt;
    opt.outDir = cli.outDir;
    opt.threads = cli.threads;
    opt.conns = cli.conns;
    opt.retries = cli.retries;
    opt.timeoutSec = cli.timeout;
    opt.verify = cli.verify;
    opt.force = cli.force;
    opt.quiet = cli.quiet || job;
    if (job) {
        opt.onLog = job->log;
        opt.onProgress = job->progress;
        opt.cancel = &job->cancel;
    }
    opt.chunkSpec = cli.chunks;
    opt.cdnBases = cdnBases;
    opt.proxy = cli.proxy;
    opt.systemProxy = cli.systemProxy;
    opt.userAgent = "SPDownloader/1.2";

    uint64_t total = spdl::totalSize(manifest);

    if (cli.command == "info") {
        if (job) return 0;
        if (cli.jsonOut) {
            std::cout << "{\n"
                      << "  \"appId\": " << jsonString(gameData.appId) << ",\n"
                      << "  \"edition\": " << jsonString(editionLabel(cli)) << ",\n"
                      << "  \"region\": " << jsonString(gameData.region) << ",\n"
                      << "  \"env\": " << jsonString(gameData.env) << ",\n"
                      << "  \"launchPlatform\": " << jsonString(gameData.launchPlatform) << ",\n"
                      << "  \"version\": " << jsonString(gameData.currentVersion) << ",\n"
                      << "  \"clientVersion\": " << jsonString(gameData.clientVersion) << ",\n"
                      << "  \"updateType\": " << jsonString(gameData.updateType) << ",\n"
                      << "  \"chunkCount\": " << manifest.chunkCount << ",\n"
                      << "  \"totalBytes\": " << total << ",\n"
                      << "  \"requiredDiskSpace\": " << gameData.requiredDiskSpace << ",\n"
                      << "  \"threads\": " << cli.threads << ",\n"
                      << "  \"conns\": " << cli.conns << ",\n"
                      << "  \"cdn\": " << jsonString(cdnBases.front()) << ",\n"
                      << "  \"manifest\": " << jsonString(manifestSource) << "\n"
                      << "}\n";
        } else {
            std::cout << "Silver Palace package\n";
            std::cout << "  edition:      " << editionLabel(cli) << "\n";
            std::cout << "  appId:        " << gameData.appId << "\n";
            std::cout << "  version:      " << gameData.currentVersion
                      << " (client " << gameData.clientVersion << ")\n";
            std::cout << "  region:       " << gameData.region << "\n";
            std::cout << "  platform:     " << gameData.launchPlatform << "\n";
            std::cout << "  env:          " << gameData.env << "\n";
            std::cout << "  update:       " << gameData.updateType
                      << " (need main package: " << (gameData.needUpdateMainPackage ? "yes" : "no") << ")\n";
            std::cout << "  chunks:       " << manifest.chunkCount << "\n";
            std::cout << "  total size:   " << spdl::util::humanSize(total) << " (" << total << " bytes)\n";
            if (gameData.requiredDiskSpace) {
                std::cout << "  disk needed:  " << spdl::util::humanSize(gameData.requiredDiskSpace) << "\n";
            }
            std::cout << "  manifest:     " << manifestSource << "\n";
            std::cout << "  cdn:" << "\n";
            for (size_t i = 0; i < cdnBases.size(); ++i) {
                std::cout << "    [" << i << "] " << cdnBases[i] << "\n";
            }
        }
        return 0;
    }

    if (cli.command == "verify") {
        const int problems = spdl::verifyChunks(manifest, opt);
        return cancelled() ? 130 : (problems == 0 ? 0 : 2);
    }

    if (cli.command == "merge") {
        if (!beginArchive()) return 130;
        return spdl::mergeChunks(manifest, opt, mergePath(cli, manifest), cli.removeParts) == 0 ? 0 : 2;
    }

    if (cli.command == "extract") {
        if (!beginArchive()) return 130;
        std::string first = firstChunkPath(manifest, opt);
        if (!spdl::util::fileExists(first)) {
            spdl::fail("missing first chunk: " + first + " (run download first)");
        }
        std::string dir = cli.extractDir.empty()
                              ? (fs::u8path(cli.outDir) / "extracted").u8string()
                              : cli.extractDir;
        return spdl::extractArchive(first, dir, cli.sevenZip, cli.quiet, job != nullptr) == 0 ? 0 : 2;
    }

    // download
    uint64_t need = std::max(total, gameData.requiredDiskSpace);
    uint64_t free = spdl::util::freeSpace(cli.outDir);
    if (free != 0 && free < need) {
        warn("only " + spdl::util::humanSize(free) +
             " free on target, need about " + spdl::util::humanSize(need));
    }
    spdl::DownloadSummary summary = spdl::downloadChunks(manifest, opt);
    std::string result = "Downloaded: " + std::to_string(summary.downloaded) +
                         "  skipped: " + std::to_string(summary.skipped) +
                         "  failed: " + std::to_string(summary.failed) +
                         "  in " + spdl::util::formatDuration(summary.seconds);
    if (job) job->log(result);
    else std::cout << result << "\n";
    if (summary.cancelled || cancelled()) return 130;
    if (summary.failed > 0) return 2;

    if (cli.merge) {
        if (!beginArchive()) return 130;
        if (spdl::mergeChunks(manifest, opt, mergePath(cli, manifest), cli.removeParts) != 0) return 2;
    }
    if (cli.extract) {
        if (!beginArchive()) return 130;
        std::string first = firstChunkPath(manifest, opt);
        if (!spdl::util::fileExists(first)) {
            spdl::fail("missing first chunk: " + first + " (run download without --chunks first)");
        }
        std::string dir = cli.extractDir.empty()
                              ? (fs::u8path(cli.outDir) / "extracted").u8string()
                              : cli.extractDir;
        if (spdl::extractArchive(first, dir, cli.sevenZip, cli.quiet, job != nullptr) != 0) return 2;
    }
    return 0;
}

void printEditions() {
    std::cout << "Edition presets:\n";
    for (const auto& e : editions()) {
        std::cout << "  " << e.id << "  -  " << e.label
                  << "  (platform=" << e.platform << ", base=" << e.baseVersion << ")"
                  << (e.note.empty() ? "" : "  [" + e.note + "]") << "\n";
    }
}

} // namespace spdl

int wmain(int argc, wchar_t** argv) {
    try {
        std::vector<std::string> args;
        for (int i = 0; i < argc; ++i) args.push_back(fs::path(argv[i]).u8string());
        spdl::Cli cli = spdl::parseArgs(args);
        if (cli.command == "help") {
            spdl::printUsage();
            return 0;
        }
        if (cli.command == "versions") {
            spdl::printEditions();
            return 0;
        }
        spdl::loadManifestCredentials(cli);
        if (cli.command == "menu") return spdl::interactive(cli);
        return spdl::execute(cli);
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
