#pragma once

#include "cli.h"

#include <filesystem>

namespace spdl::tui {

struct Build {
    std::wstring name;
    std::wstring version;
    std::string platform;
    std::string category;
    std::string manifestPath;
    std::string cdnBase;
    uint64_t bytes = 0;
    int chunks = 0;
};

class Catalog {
public:
    explicit Catalog(const std::string& dataDir);
    void loadSettings(Cli& cli) const;
    void saveSettings(const Cli& cli) const;
    std::string folder(const Build& build) const;
    void saveFolder(const Build& build, const std::string& path) const;
    size_t add(Build build, const std::string& raw);
    std::vector<Build> builds;

private:
    std::filesystem::path directory;
    std::filesystem::path ini;
    std::wstring read(const wchar_t* section, const wchar_t* key, const wchar_t* fallback = L"") const;
    int number(const wchar_t* section, const wchar_t* key, int fallback) const;
    void write(const wchar_t* section, const wchar_t* key, const std::wstring& value) const;
};

} // namespace spdl::tui
