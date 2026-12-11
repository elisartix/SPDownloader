#include "tui_catalog.h"

#include "crypto.h"
#include "tui_console.h"
#include "util.h"

#include <algorithm>
#include <cwchar>
#include <fstream>

namespace spdl::tui {
namespace fs = std::filesystem;
namespace {

std::wstring fingerprint(const std::string& value) {
    return wide(util::hex(crypto::sha256(Bytes(value.begin(), value.end()))));
}

std::wstring folderKey(const Build& build) {
    return fingerprint(build.platform + ":" + build.manifestPath).substr(0, 20);
}

} // namespace

Catalog::Catalog(const std::string& dataDir)
    : directory(dataDir.empty() ? util::appDataDirectory() : fs::absolute(fs::u8path(dataDir))),
      ini(directory / L"settings.ini") {
    fs::create_directories(directory);
    if (!fs::exists(ini)) {
        // The Windows profile APIs preserve Unicode in INI files with a UTF-16 BOM.
        std::ofstream file(ini, std::ios::binary);
        file.write("\xFF\xFE", 2);
    }
    builds = {
        {L"Global", L"", "official", "stable", "", ""},
        {L"Epic Games", L"", "epic", "stable", "", ""},
        {L"HE / XQ", L"", "he", "experimental", "", ""},
    };
    const int count = std::clamp(number(L"catalog", L"count", 0), 0, 500);
    for (int i = 0; i < count; ++i) {
        const auto section = L"build" + std::to_wstring(i);
        Build build;
        build.name = read(section.c_str(), L"name");
        build.version = read(section.c_str(), L"version");
        build.platform = utf8(read(section.c_str(), L"platform", L"official"));
        build.category = utf8(read(section.c_str(), L"category", L"archive"));
        build.manifestPath = utf8(read(section.c_str(), L"path"));
        build.cdnBase = utf8(read(section.c_str(), L"cdn"));
        if (!build.name.empty() && util::fileExists(build.manifestPath)) builds.push_back(std::move(build));
    }
}

std::wstring Catalog::read(const wchar_t* section, const wchar_t* key, const wchar_t* fallback) const {
    std::wstring result(32768, L'\0');
    auto length = GetPrivateProfileStringW(section, key, fallback, result.data(),
                                           static_cast<DWORD>(result.size()), ini.c_str());
    result.resize(length);
    return result;
}

int Catalog::number(const wchar_t* section, const wchar_t* key, int fallback) const {
    const std::wstring value = read(section, key);
    if (value.empty()) return fallback;
    wchar_t* end = nullptr;
    long result = std::wcstol(value.c_str(), &end, 10);
    return *end == L'\0' ? result : fallback;
}

void Catalog::write(const wchar_t* section, const wchar_t* key, const std::wstring& value) const {
    if (!WritePrivateProfileStringW(section, key, value.c_str(), ini.c_str())) fail("Unable to write settings.ini.");
}

void Catalog::loadSettings(Cli& cli) const {
    auto defaulted = [&](const char* option) {
        return std::find(cli.explicitOptions.begin(), cli.explicitOptions.end(), option) == cli.explicitOptions.end();
    };
    const int profile = std::clamp(number(L"settings", L"profile", 1), 0, 2);
    const int legacyThreads[] = {2, 4, 6}, legacyConns[] = {1, 4, 4};
    if (defaulted("--threads")) cli.threads = std::clamp(number(L"settings", L"threads", legacyThreads[profile]), 1, 64);
    if (defaulted("--conns")) cli.conns = std::clamp(number(L"settings", L"conns", legacyConns[profile]), 1, 32);
    if (defaulted("--retries")) cli.retries = std::clamp(number(L"settings", L"retries", cli.retries), 0, 20);
    if (defaulted("--timeout")) cli.timeout = std::clamp(number(L"settings", L"timeout", cli.timeout), 5, 600);
    if (defaulted("--no-verify")) cli.verify = number(L"settings", L"verify", 1) != 0;
    if (defaulted("--cdn-base") && defaulted("--cdn")) cli.cdnBase = utf8(read(L"settings", L"cdn"));
}

void Catalog::saveSettings(const Cli& cli) const {
    write(L"settings", L"threads", std::to_wstring(cli.threads));
    write(L"settings", L"conns", std::to_wstring(cli.conns));
    write(L"settings", L"retries", std::to_wstring(cli.retries));
    write(L"settings", L"timeout", std::to_wstring(cli.timeout));
    write(L"settings", L"verify", cli.verify ? L"1" : L"0");
    write(L"settings", L"cdn", wide(cli.cdnBase));
}

std::string Catalog::folder(const Build& build) const {
    const auto key = folderKey(build);
    const auto name = build.manifestPath.empty() ? wide(build.platform) : L"archive-" + key;
    const auto fallback = directory / L"Downloads" / name;
    return utf8(read(L"folders", key.c_str(), fallback.c_str()));
}

void Catalog::saveFolder(const Build& build, const std::string& path) const {
    write(L"folders", folderKey(build).c_str(), wide(path));
}

size_t Catalog::add(Build build, const std::string& raw) {
    const auto stem = fingerprint(build.platform + "\n" + build.category + "\n" + raw).substr(0, 24);
    const auto path = directory / (L"manifest-" + stem + L".json");
    build.manifestPath = path.u8string();
    for (size_t i = 0; i < builds.size(); ++i) {
        if (builds[i].manifestPath == build.manifestPath) return i;
    }
    if (!build.cdnBase.empty()) build.name += L" · " + stem.substr(0, 8);
    const int index = std::max(0, number(L"catalog", L"count", 0));
    if (index >= 500) fail("The catalog is limited to 500 saved builds.");
    if (!fs::exists(path)) util::writeFile(build.manifestPath, raw);
    const auto section = L"build" + std::to_wstring(index);
    write(section.c_str(), L"name", build.name);
    write(section.c_str(), L"version", build.version);
    write(section.c_str(), L"category", wide(build.category));
    write(section.c_str(), L"platform", wide(build.platform));
    write(section.c_str(), L"path", path.wstring());
    if (!build.cdnBase.empty()) write(section.c_str(), L"cdn", wide(build.cdnBase));
    write(L"catalog", L"count", std::to_wstring(index + 1));
    builds.push_back(std::move(build));
    return builds.size() - 1;
}

} // namespace spdl::tui
