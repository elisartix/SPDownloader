#include "cli.h"
#include "tui_catalog.h"
#include "tui_console.h"
#include "util.h"

#include <shellapi.h>

#include <algorithm>
#include <cwchar>
#include <deque>
#include <iostream>
#include <mutex>
#include <optional>
#include <thread>

namespace spdl {
namespace {
namespace fs = std::filesystem;
using namespace tui;
using namespace std::string_literals;

constexpr auto Base = L"21;21;21";
constexpr auto Edge = L"59;58;56";
constexpr auto Text = L"235;233;228";
constexpr auto Muted = L"161;160;154";
constexpr auto Accent = L"190;218;199";
constexpr auto Red = L"238;175;171";

class Frame {
public:
    explicit Frame(Size size) : width(size.width), height(size.height) {
        data = L"\x1b[0m\x1b[48;2;"s + Base + L"m";
        for (int row = 1; row <= height; ++row) data += L"\x1b[" + std::to_wstring(row) + L";1H\x1b[2K";
    }

    void line(int x, int y, int w, std::wstring_view label, const wchar_t* fg = Text, bool bold = false) {
        if (x < 0 || y < 0 || y >= height || x >= width) return;
        w = std::min(w, width - x);
        if (w <= 0) return;
        data += L"\x1b[" + std::to_wstring(y + 1) + L";" + std::to_wstring(x + 1) +
                L"H\x1b[0;38;2;" + fg + L";48;2;" + Base + (bold ? L";1m" : L"m") + clip(label, w);
    }

    void rule(int x, int y, int w) {
        line(x, y, w, std::wstring(w, L'─'), Edge);
    }

    std::wstring data;
private:
    int width;
    int height;
};

enum class Page { Builds, Actions, Settings, Log };
constexpr const wchar_t* Tabs[] = {L"Builds", L"Actions", L"Settings", L"Log"};
enum class State { Idle, Running, Stopping, Done, Failed, Stopped };

bool active(State state) {
    return state == State::Running || state == State::Stopping;
}

struct Action {
    const char* command;
    const wchar_t* label;
    const wchar_t* detail;
    WORD key;
};

const Action Actions[] = {
    {"info", L"Inspect Build", L"Show package details.", 'P'},
    {"download", L"Download or Resume", L"Resume from saved segments.", 'D'},
    {"verify", L"Verify MD5", L"Check chunks against the manifest.", 'V'},
    {"merge", L"Merge ZIP", L"Combine chunks into one archive.", 'M'},
    {"extract", L"Extract", L"Extract with 7-Zip.", 'X'},
};

struct Event {
    std::wstring time;
    std::wstring message;
};

struct JobView {
    State state = State::Idle;
    bool canStop = false;
    std::wstring status;
    DownloadProgress progress;
    std::deque<Event> events;
};

struct Package {
    std::wstring version;
    int chunks;
    uint64_t bytes;
    std::string raw;
    std::string cdnBase;
};

class Session {
public:
    ~Session() {
        cancel = true;
        if (worker.joinable()) worker.join();
    }

    JobView view() const {
        std::lock_guard lock(mutex);
        return data;
    }

    void log(const std::string& value) {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        wchar_t time[10]{};
        swprintf_s(time, L"%02u:%02u:%02u", now.wHour, now.wMinute, now.wSecond);
        std::lock_guard lock(mutex);
        data.events.push_back({time, wide(value)});
        if (data.events.size() > 300) data.events.pop_front();
    }

    void notify(std::wstring message) {
        log(utf8(message));
        std::lock_guard lock(mutex);
        data.status = std::move(message);
    }

    void stop() {
        std::lock_guard lock(mutex);
        if (!data.canStop) return;
        cancel = true;
        data.canStop = false;
        data.state = State::Stopping;
        data.status = L"Stopping…";
    }

    void start(Cli cli, const Action& action) {
        if (worker.joinable()) worker.join();
        cancel = false;
        {
            std::lock_guard lock(mutex);
            data.state = State::Running;
            data.canStop = true;
            data.status = L"Fetching manifest…";
            data.progress = {};
            package.reset();
        }
        cli.command = action.command;
        log(utf8(action.label));
        try {
            worker = std::thread([this, cli = std::move(cli)] { run(cli); });
        } catch (...) {
            std::lock_guard lock(mutex);
            data.state = State::Failed;
            data.canStop = false;
            throw;
        }
    }

    std::optional<Package> takePackage() {
        std::lock_guard lock(mutex);
        auto result = std::move(package);
        package.reset();
        return result;
    }

private:
    void run(const Cli& cli) {
        int code = 1;
        const wchar_t* result = L"Operation failed. See the log.";
        try {
            const JobOutput output{
                [this](const std::string& line) { log(line); },
                [this](const DownloadProgress& progress) {
                    std::lock_guard lock(mutex);
                    data.progress = progress;
                    if (data.canStop) data.status = L"Downloading…";
                },
                [this, &cli](const Manifest& manifest, const std::string& raw, const PackageSource& source) {
                    log("Manifest: " + source.location);
                    std::lock_guard lock(mutex);
                    package = Package{wide(manifest.version), manifest.chunkCount, totalSize(manifest),
                                      cli.manifestPath.empty() ? raw : "", source.cdn};
                    if (!cancel) data.status = L"Manifest loaded.";
                },
                [this] {
                    std::lock_guard lock(mutex);
                    data.canStop = false;
                    if (!cancel) data.status = L"Processing archive…";
                },
                cancel
            };
            code = execute(cli, &output);
            if (code == 0) result = L"Complete.";
            if (code == 2 && cli.command == "verify") result = L"Some chunks are missing or invalid.";
        } catch (const std::exception& e) {
            log("[FAIL] "s + e.what());
            if (cancel) code = 130;
        }
        if (code == 130) {
            result = cli.command == "download"
                ? L"Stopped. Partial segments saved." : L"Operation stopped.";
        }
        {
            std::lock_guard lock(mutex);
            data.status = result;
            data.state = code == 0 ? State::Done : (code == 130 ? State::Stopped : State::Failed);
            data.canStop = false;
        }
        log(utf8(result));
    }

    mutable std::mutex mutex;
    std::atomic<bool> cancel{false};
    JobView data;
    std::optional<Package> package;
    std::thread worker;
};

struct Edit {
    std::wstring title;
    std::wstring hint;
    std::wstring value;
    std::function<void(const std::wstring&)> apply;
    size_t cursor;
    std::wstring error;
};

struct Setting {
    const wchar_t* label;
    std::wstring value;
    const wchar_t* help;
    std::function<void()> open;
};

const wchar_t* CategoryLabels[] = {L"All Builds", L"Stable Builds", L"Test Builds", L"Archive"};

std::wstring channel(const Build& build) {
    if (build.category == "beta") return L"Beta";
    if (build.category == "experimental") return L"Experimental";
    if (build.category == "archive") return L"Archive";
    if (build.category == "local") return L"Manifest";
    return L"Stable";
}

int firstRow(int index, int slots, int count) {
    return std::clamp(index - slots + 1, 0, std::max(0, count - slots));
}

std::wstring bytes(uint64_t amount) { return wide(util::humanSize(amount)); }

std::string enteredPath(const std::wstring& value) {
    auto path = util::trim(utf8(value));
    if (path.size() > 1 && path.front() == '"' && path.back() == '"') path = path.substr(1, path.size() - 2);
    return path;
}

WORD keyCode(const KEY_EVENT_RECORD& key) {
    const wchar_t ch = key.uChar.UnicodeChar;
    if (ch >= L'a' && ch <= L'z') return static_cast<WORD>(ch - L'a' + 'A');
    if (ch >= L'A' && ch <= L'Z') return static_cast<WORD>(ch);
    if (key.wVirtualKeyCode && key.wVirtualKeyCode != VK_PACKET) return key.wVirtualKeyCode;
    switch (ch) {
        case L'\t': return VK_TAB;
        case L'\r': return VK_RETURN;
        case L'\b': return VK_BACK;
        case 27: return VK_ESCAPE;
        case 3: return 'C';
        case 21: return 'U';
        case 22: return 'V';
        default: return 0;
    }
}


class Dashboard {
public:
    Dashboard(Cli cli, Terminal& terminal)
        : terminal(terminal), catalog(cli.dataDir), config(std::move(cli)) {
        catalog.loadSettings(config);
        if (!config.manifestPath.empty()) {
            catalog.builds.push_back({L"Local Manifest", L"", config.platform, "local", config.manifestPath, ""});
            selected = catalog.builds.size() - 1;
        } else {
            for (size_t i = 0; i < editions().size(); ++i) {
                if (editions()[i].id == config.edition) selected = i;
            }
        }
        refresh();
        out = config.outDir;
        if (out == "." && std::find(config.explicitOptions.begin(), config.explicitOptions.end(), "--out")
                               == config.explicitOptions.end()) out = catalog.folder(catalog.builds[selected]);
    }

    void run() {
        while (!quit) {
            harvestPackage();
            draw(session.view());
            const auto event = terminal.read();
            if (event.EventType == KEY_EVENT && event.Event.KeyEvent.bKeyDown) {
                try {
                    handle(event.Event.KeyEvent);
                } catch (const std::exception& e) {
                    session.notify(L"Error: " + wide(e.what()));
                }
            }
        }
    }

private:
    Terminal& terminal;
    Catalog catalog;
    Cli config;
    Session session;
    std::string out;
    Page page = Page::Builds;
    std::vector<size_t> visible;
    std::optional<Edit> edit;
    size_t selected = 0;
    int filter = 0, row = 0, action = 1, setting = 0, logOffset = 0;
    bool quit = false;

    const Build* current() const { return visible.empty() ? nullptr : &catalog.builds[selected]; }

    void refresh() {
        visible.clear();
        for (size_t i = 0; i < catalog.builds.size(); ++i) {
            const auto& category = catalog.builds[i].category;
            if (filter == 0 || (filter == 1 && category == "stable") ||
                (filter == 2 && (category == "experimental" || category == "beta")) ||
                (filter == 3 && category == "archive")) visible.push_back(i);
        }
        auto where = std::find(visible.begin(), visible.end(), selected);
        row = where == visible.end() ? 0 : static_cast<int>(where - visible.begin());
        if (!visible.empty() && selected != visible[row]) select(row);
    }

    void select(int next) {
        if (visible.empty()) return;
        row = std::clamp(next, 0, static_cast<int>(visible.size()) - 1);
        if (selected == visible[row]) return;
        selected = visible[row];
        out = catalog.folder(catalog.builds[selected]);
    }

    void harvestPackage() {
        auto result = session.takePackage();
        if (!result) return;
        auto& build = catalog.builds[selected];
        build.version = result->version;
        build.bytes = result->bytes;
        build.chunks = result->chunks;
        if (result->raw.empty()) return;
        try {
            Build archive = build;
            archive.category = "archive";
            archive.cdnBase = std::move(result->cdnBase);
            auto count = catalog.builds.size();
            catalog.add(std::move(archive), result->raw);
            if (catalog.builds.size() != count) {
                refresh();
                session.log("Manifest archived.");
            }
        } catch (const std::exception& e) {
            session.log("[FAIL] "s + e.what());
        }
    }

    void launch(const Action& cmd) {
        if (!current()) return;
        const auto& build = *current();
        Cli job = config;
        job.platform = config.platformSet && build.manifestPath.empty() ? config.platform : build.platform;
        job.baseVersion = config.baseVersionSet ? config.baseVersion : "0.0.0.0";
        job.manifestPath = build.manifestPath;
        if (job.cdnBase.empty() && job.cdnIndex < 0) job.cdnBase = build.cdnBase;
        job.outDir = out;
        session.start(std::move(job), cmd);
        logOffset = 0;
    }

    void prompt(std::wstring title, std::wstring hint, std::wstring value,
                std::function<void(const std::wstring&)> apply) {
        size_t cursor = value.size();
        edit = Edit{std::move(title), std::move(hint), std::move(value), std::move(apply), cursor, {}};
    }

    void importManifest(bool beta) {
        prompt(beta ? L"Import Beta Manifest" : L"Import Archive Manifest", L"JSON file path.", L"",
            [this, beta](const std::wstring& input) {
                auto source = enteredPath(input);
                if (source.empty()) fail("Enter a JSON file path.");
                auto doc = decryptManifestDocument(util::readFile(source), config.manifestKeyB64, config.manifestIvB64);
                auto manifest = parseManifest(doc.value);
                auto version = wide(manifest.version);
                auto label = version.empty() ? fs::u8path(source).stem().wstring() : version;
                Build build{(beta ? L"Beta · "s : L"Archive · "s) + label, version,
                            "local", beta ? "beta" : "archive", "", "", totalSize(manifest), manifest.chunkCount};
                selected = catalog.add(std::move(build), doc.raw);
                out = catalog.folder(catalog.builds[selected]);
                filter = beta ? 2 : 3;
                page = Page::Builds;
                refresh();
                session.notify(L"Manifest imported.");
            });
    }

    void editFolder() {
        if (!current()) return;
        prompt(L"Download Folder", L"Location for chunks and partial segments.", wide(out),
            [this](const std::wstring& input) {
                auto path = enteredPath(input);
                if (path.empty()) fail("Enter a download folder.");
                path = fs::absolute(fs::u8path(path)).u8string();
                catalog.saveFolder(*current(), path);
                out = std::move(path);
                session.notify(L"Folder saved.");
            });
    }

    std::vector<Setting> settings() {
        std::vector<Setting> fields;
        fields.push_back({L"Download Folder", current() ? wide(out) : L"—", L"Folder for the selected build.", [this] { editFolder(); }});
        auto number = [&](const wchar_t* label, int& value, int lo, int hi, const wchar_t* help, bool persist) {
            const auto range = L"Range: " + std::to_wstring(lo) + L"–" + std::to_wstring(hi);
            fields.push_back({label, std::to_wstring(value), help, [this, label, &value, lo, hi, range, persist] {
                prompt(label, range, std::to_wstring(value), [this, &value, lo, hi, persist](const std::wstring& input) {
                    wchar_t* end = nullptr;
                    long parsed = std::wcstol(input.c_str(), &end, 10);
                    if (end == input.c_str() || *end != L'\0' || parsed < lo || parsed > hi) fail("Value out of range.");
                    value = parsed;
                    if (persist) catalog.saveSettings(config);
                });
            }});
        };
        auto toggle = [&](const wchar_t* label, bool& value, const wchar_t* help, bool persist) {
            fields.push_back({label, value ? L"On" : L"Off", help, [this, &value, persist] {
                value = !value;
                if (persist) catalog.saveSettings(config);
            }});
        };
        auto textField = [&](const wchar_t* label, std::string& value, const wchar_t* help, bool persist) {
            fields.push_back({label, value.empty() ? L"—" : wide(value), help, [this, label, &value, help, persist] {
                prompt(label, help, wide(value), [this, &value, persist](const std::wstring& input) {
                    value = util::trim(utf8(input));
                    if (persist) catalog.saveSettings(config);
                });
            }});
        };
        number(L"Threads", config.threads, 1, 64, L"Parallel chunks.", true);
        number(L"Connections", config.conns, 1, 32, L"Connections per chunk.", true);
        toggle(L"Verify MD5", config.verify, L"Verify downloaded chunks.", true);
        number(L"Retries", config.retries, 0, 20, L"Retries after a network error.", true);
        number(L"Timeout (s)", config.timeout, 5, 600, L"Network timeout.", true);
        textField(L"Chunks", config.chunks, L"Example: 1-5,9. Leave blank for all chunks.", false);
        toggle(L"Force Download", config.force, L"Replace complete and partial chunks.", false);
        textField(L"CDN URL", config.cdnBase, L"Leave blank to use the CDN index.", true);
        number(L"CDN Index", config.cdnIndex, -1, 99, L"Use -1 for automatic selection.", false);
        fields.push_back({L"Proxy URL", config.proxy.empty() ? L"—" : L"Set", L"HTTP proxy override.", [this] {
            prompt(L"Proxy URL", L"Leave blank to clear the proxy.", L"",
                   [this](const std::wstring& input) { config.proxy = util::trim(utf8(input)); });
        }});
        toggle(L"System Proxy", config.systemProxy, L"Use Windows proxy settings.", false);
        fields.push_back({L"API Platform", config.platformSet ? wide(config.platform) : L"Build Default",
                          L"Platform override for built-in channels.", [this] {
            prompt(L"API Platform", L"Leave blank to use the build platform.", config.platformSet ? wide(config.platform) : L"",
                   [this](const std::wstring& input) {
                       config.platform = util::trim(utf8(input)); config.platformSet = !config.platform.empty();
                   });
        }});
        fields.push_back({L"Client Version", config.baseVersionSet ? wide(config.baseVersion) : L"Auto",
                          L"Installed version sent to the API.", [this] {
            prompt(L"Client Version", L"Enter the installed version.", config.baseVersionSet ? wide(config.baseVersion) : L"",
                   [this](const std::wstring& input) {
                       config.baseVersion = util::trim(utf8(input)); config.baseVersionSet = !config.baseVersion.empty();
                   });
        }});
        return fields;
    }

    void editKey(const KEY_EVENT_RECORD& key, bool ctrl) {
        auto& field = *edit;
        const auto code = keyCode(key);
        if (code == VK_ESCAPE || (ctrl && code == 'C')) {
            edit.reset();
        } else if (code == VK_RETURN) {
            try {
                field.apply(field.value);
                edit.reset();
            } catch (const std::exception& e) {
                field.error = wide(e.what());
            }
        } else if (ctrl && code == 'U') {
            field.value.clear();
            field.cursor = 0;
        } else if (ctrl && code == 'V') {
            auto text = terminal.paste();
            text.resize(std::min<size_t>(text.size(), 32767 - field.value.size()));
            field.value.insert(field.cursor, text);
            field.cursor += text.size();
        } else if (code == VK_HOME) {
            field.cursor = 0;
        } else if (code == VK_END) {
            field.cursor = field.value.size();
        } else if (code == VK_LEFT || code == VK_BACK) {
            if (field.cursor > 0) {
                size_t previous = field.cursor - 1;
                if (previous > 0 && field.value[previous] >= 0xDC00 && field.value[previous] <= 0xDFFF) --previous;
                if (code == VK_BACK) field.value.erase(previous, field.cursor - previous);
                field.cursor = previous;
            }
        } else if (code == VK_RIGHT || code == VK_DELETE) {
            if (field.cursor < field.value.size()) {
                size_t next = field.cursor + 1;
                if (next < field.value.size() && field.value[next] >= 0xDC00 && field.value[next] <= 0xDFFF) ++next;
                if (code == VK_DELETE) field.value.erase(field.cursor, next - field.cursor);
                else field.cursor = next;
            }
        } else if ((!ctrl || (key.dwControlKeyState & RIGHT_ALT_PRESSED)) &&
                   key.uChar.UnicodeChar >= 32 && key.uChar.UnicodeChar != 127 && field.value.size() < 32767) {
            field.value.insert(field.cursor++, 1, key.uChar.UnicodeChar);
        }
    }

    void handle(const KEY_EVENT_RECORD& key) {
        const auto code = keyCode(key);
        const wchar_t ch = key.uChar.UnicodeChar;
        const auto modifiers = key.dwControlKeyState;
        const bool ctrl = ((modifiers & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) && !(modifiers & RIGHT_ALT_PRESSED)) ||
                          ch == 3 || ch == 21 || ch == 22;
        if (edit) { editKey(key, ctrl); return; }
        const auto view = session.view();
        const bool busy = active(view.state);
        if (!busy) harvestPackage();
        if (code == VK_LEFT || code == VK_RIGHT || code == VK_TAB) {
            const bool backwards = code == VK_LEFT || (code == VK_TAB && (modifiers & SHIFT_PRESSED));
            const int count = static_cast<int>(std::size(Tabs));
            page = static_cast<Page>((static_cast<int>(page) + (backwards ? count - 1 : 1)) % count);
        } else if (code == 'Q' || code == VK_ESCAPE || (ctrl && code == 'C')) {
            if (busy) session.stop();
            else if (code == VK_ESCAPE && page != Page::Builds) page = Page::Builds;
            else quit = true;
        } else if (page == Page::Log &&
                   (code == VK_UP || code == VK_DOWN || code == VK_PRIOR || code == VK_NEXT || code == VK_END)) {
            int delta = code == VK_UP ? 1 : code == VK_DOWN ? -1 : code == VK_PRIOR ? 10 : -10;
            logOffset = code == VK_END ? 0 : std::clamp(logOffset + delta, 0, std::max(0, static_cast<int>(view.events.size()) - 1));
        } else if (!busy) {
            for (const auto& cmd : Actions) {
                if (code == cmd.key && !ctrl) { launch(cmd); return; }
            }
            switch (code) {
                case 'I': importManifest(false); return;
                case 'B': importManifest(true); return;
                case 'O': editFolder(); return;
                case 'F':
                    if (current()) {
                        util::ensureDir(out);
                        if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wide(out).c_str(),
                                                                    nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                            fail("Unable to open the folder.");
                    }
                    return;
                case VK_F2:
                    page = Page::Builds;
                    filter = (filter + 1) % 4;
                    refresh();
                    return;
            }
            const int step = std::max<int>(1, key.wRepeatCount);
            const int delta = code == VK_UP ? -step : code == VK_DOWN ? step : 0;
            if (page == Page::Builds) {
                if (delta) select(row + delta);
                if (code == VK_RETURN) launch(Actions[0]);
            } else if (page == Page::Actions) {
                action = std::clamp(action + delta, 0, static_cast<int>(std::size(Actions)) - 1);
                if (code == VK_RETURN) launch(Actions[action]);
            } else if (page == Page::Settings) {
                auto fields = settings();
                setting = std::clamp(setting + delta, 0, static_cast<int>(fields.size()) - 1);
                if (code == VK_RETURN) fields[setting].open();
            }
        }
    }

    void selectedLine(Frame& f, int x, int y, int w, std::wstring_view label, bool focused) const {
        if (focused) f.line(x, y, 1, L"›", Accent, true);
        f.line(x + 2, y, w - 2, label, focused ? Accent : Text, focused);
    }

    void drawBuilds(Frame& f, int x, int y, int w, int end) const {
        const auto filterLabel = std::wstring(CategoryLabels[filter]);
        if (visible.empty()) {
            f.line(x, y, w, L"No builds in this category.", Muted);
            f.line(x, y + 2, w, L"I   Import Manifest", Accent);
            return;
        }

        const bool showVersion = w >= 53;
        const int channelX = showVersion ? w - 31 : w - 14;
        const int versionX = w - 15;
        f.line(x + 2, y, channelX - 3, filterLabel, Muted);
        f.line(x + channelX, y, 14, L"Type", Muted);
        if (showVersion) f.line(x + versionX, y, 15, L"Version", Muted);

        const int slots = std::min(static_cast<int>(visible.size()), std::max(1, end - y - 4));
        const int start = firstRow(row, slots, static_cast<int>(visible.size()));
        for (int i = start; i < start + slots; ++i) {
            const auto& build = catalog.builds[visible[i]];
            const int itemY = y + 1 + i - start;
            selectedLine(f, x, itemY, channelX - 1, build.name, i == row);
            f.line(x + channelX, itemY, 14, channel(build), Muted);
            if (showVersion) f.line(x + versionX, itemY, 15, build.version.empty() ? L"—" : build.version, Muted);
        }

        const auto& build = *current();
        const int metaY = y + slots + 2;
        f.line(x + 2, metaY, 7, L"Folder", Muted);
        f.line(x + 11, metaY, w - 11, wide(out));
        if (build.chunks) {
            f.line(x + 2, metaY + 1, 7, L"Package", Muted);
            auto info = bytes(build.bytes) + L"   ·   Chunks " + std::to_wstring(build.chunks);
            if (!showVersion && !build.version.empty()) info += L"   ·   " + build.version;
            f.line(x + 11, metaY + 1, w - 11, info);
        } else if (build.category == "experimental") {
            f.line(x + 2, metaY + 1, w - 2, L"This channel may require authentication.", Muted);
        }
    }

    void drawActions(Frame& f, int x, int y, int w, int end) const {
        if (const auto* build = current()) f.line(x + 2, y, w - 2, build->name, Muted);
        const int slots = std::min(static_cast<int>(std::size(Actions)), end - y - 1);
        const int start = firstRow(action, slots, static_cast<int>(std::size(Actions)));
        for (int i = start; i < start + slots; ++i) {
            const auto& item = Actions[i];
            const int itemY = y + 1 + i - start;
            selectedLine(f, x, itemY, w - 5, item.label, i == action);
            f.line(x + w - 3, itemY, 1, std::wstring(1, static_cast<wchar_t>(item.key)), Muted);
        }
        if (y + slots + 2 < end) f.line(x + 2, y + slots + 2, w - 2, Actions[action].detail, Muted);
    }

    void drawSettings(Frame& f, int x, int y, int w, int end) {
        const auto fields = settings();
        const int slots = end - y - 2;
        const int start = firstRow(setting, slots, static_cast<int>(fields.size()));
        const int valueX = std::min(28, w / 2);
        for (int i = start; i < start + slots && i < static_cast<int>(fields.size()); ++i) {
            const int itemY = y + i - start;
            selectedLine(f, x, itemY, valueX - 1, fields[i].label, i == setting);
            f.line(x + valueX, itemY, w - valueX, fields[i].value, i == setting ? Text : Muted);
        }
        f.line(x + 2, end - 1, w - 2, fields[setting].help, Muted);
    }

    void drawLog(Frame& f, int x, int y, int w, int end, const JobView& view) const {
        if (view.events.empty()) {
            f.line(x, y, w, L"No log entries.", Muted);
            return;
        }
        struct LogLine {
            std::wstring_view time;
            std::wstring_view body;
            const wchar_t* color;
        };
        std::deque<LogLine> lines;
        const int textWidth = w - 11;
        for (int i = static_cast<int>(view.events.size()) - 1 - logOffset;
             i >= 0 && static_cast<int>(lines.size()) < end - y; --i) {
            const auto& e = view.events[i];
            auto remaining = std::wstring_view(e.message);
            auto color = remaining.rfind(L"[FAIL]", 0) == 0 ? Red : Text;
            std::vector<LogLine> entry;
            do {
                size_t length = std::min<size_t>(textWidth, remaining.size());
                while (columns(remaining.substr(0, length)) > textWidth) --length;
                if (length < remaining.size() && remaining[length] >= 0xDC00 && remaining[length] <= 0xDFFF) --length;
                entry.push_back({entry.empty() ? std::wstring_view(e.time) : L"", remaining.substr(0, length), color});
                remaining.remove_prefix(length);
            } while (!remaining.empty() && static_cast<int>(entry.size()) < end - y);
            lines.insert(lines.begin(), entry.begin(), entry.end());
        }
        while (static_cast<int>(lines.size()) > end - y) lines.pop_front();
        for (const auto& line : lines) {
            f.line(x, y, 8, line.time, Muted);
            f.line(x + 11, y++, textWidth, line.body, line.color);
        }
    }

    void drawEdit(Frame& f, int x, int y, int w) const {
        const auto& field = *edit;
        f.line(x, y, w, field.title, Text, true);
        f.line(x, y + 1, w, field.hint, Muted);

        size_t start = field.cursor > static_cast<size_t>(w - 2) ? field.cursor - w + 2 : 0;
        const auto value = std::wstring_view(field.value);
        while (start < field.cursor && columns(value.substr(start, field.cursor - start)) >= w - 1) ++start;
        if (start < value.size() && value[start] >= 0xDC00 && value[start] <= 0xDFFF) ++start;
        start = std::min(start, field.cursor);
        f.line(x, y + 3, w, value.substr(start));
        f.rule(x, y + 4, w);
        const int caret = columns(value.substr(start, field.cursor - start));
        f.line(x + caret, y + 4, 1, L"▔", Accent, true);
        f.line(x, y + 5, w, field.error, Red);
        f.line(x, y + 7, w, L"Enter Save   Esc Cancel   Ctrl+U Clear", Muted);
    }

    void drawTransfer(Frame& f, int x, int y, int w, const JobView& view) const {
        const auto& p = view.progress;
        if (!p.total) return;
        const double ratio = std::clamp(static_cast<double>(p.done) / p.total, 0.0, 1.0);
        const int bar = std::min(21, w / 4);
        const int done = std::clamp(static_cast<int>(ratio * bar), 0, bar);
        f.rule(x, y, bar);
        f.line(x, y, done, std::wstring(done, L'━'), Accent);
        f.line(x + bar + 2, y, 7, wide(util::formatPercent(ratio)), Accent, true);
        std::wstring stats = bytes(p.done) + L" / " + bytes(p.total);
        if (active(view.state) && p.bytesPerSecond > 0) {
            auto speed = bytes(static_cast<uint64_t>(p.bytesPerSecond)) + L"/s";
            auto eta = wide(util::formatDuration(p.etaSeconds));
            if (w >= 73) stats += L"   " + speed + L"   ETA " + eta;
            else stats = speed + L"   ETA " + eta;
        }
        f.line(x + bar + 10, y, w - bar - 10, stats, Muted);
    }

    void drawFooter(Frame& f, int x, int y, int w, const JobView& view) const {
        const bool busy = active(view.state);
        drawTransfer(f, x, y, w, view);
        f.line(x, y + 1, w, view.status, view.state == State::Failed ? Red : Muted);
        if (busy) {
            if (view.canStop) f.line(x, y + 3, w, L"Esc Stop", Accent);
            return;
        }
        const wchar_t* hints[] = {
            L"↑↓ Select   Enter Inspect   D Download   F2 Filter",
            L"Enter Run   I Archive   B Beta   O Folder   F Open",
            L"↑↓ Select   Enter Edit",
            L"↑↓ Scroll   End Latest",
        };
        const wchar_t* compactHints[] = {
            L"Enter Inspect  D Resume  F2 Filter",
            L"I Archive  B Beta  O Folder  F Open",
            L"↑↓ Select   Enter Edit",
            L"↑↓ Scroll   End Latest",
        };
        const auto index = static_cast<int>(page);
        f.line(x, y + 3, w - 9, (w < 63 ? compactHints : hints)[index], Muted);
        f.line(x + w - 6, y + 3, 6, L"Q Quit", Muted);
    }

    void draw(const JobView& view) {
        const auto size = terminal.size();
        Frame f(size);
        if (size.width < 48 || size.height < 16) {
            f.line(1, 1, size.width - 2, L"Silver Palace", Text, true);
            f.line(1, 3, size.width - 2, L"Minimum terminal size: 48×16.", Muted);
            f.line(1, 4, size.width - 2, L"Esc Back", Muted);
            terminal.present(f.data);
            return;
        }
        const int w = std::min(size.width - 4, 82);
        const int x = (size.width - w) / 2;
        const bool shortWindow = size.height < 21;
        const int top = shortWindow ? 1 : 2;
        const int body = top + (shortWindow ? 4 : 5);
        const int footer = size.height - (shortWindow ? 4 : 5);

        f.line(x, top, w, L"Silver Palace", Text, true);
        if (edit) {
            f.rule(x, body - 1, w);
            drawEdit(f, x, body, w);
        } else {
            int tabX = x;
            for (int i = 0; i < static_cast<int>(std::size(Tabs)); ++i) {
                const bool focused = i == static_cast<int>(page);
                const int width = columns(Tabs[i]);
                f.line(tabX, body - 2, width, Tabs[i], focused ? Accent : Muted, focused);
                tabX += width + 3;
            }
            f.line(x + w - 2, body - 2, 2, L"←→", Muted);
            f.rule(x, body - 1, w);
            switch (page) {
                case Page::Builds: drawBuilds(f, x, body, w, footer); break;
                case Page::Actions: drawActions(f, x, body, w, footer); break;
                case Page::Settings: drawSettings(f, x, body, w, footer); break;
                case Page::Log: drawLog(f, x, body, w, footer, view); break;
            }
            drawFooter(f, x, footer, w, view);
        }
        terminal.present(f.data);
    }
};

} // namespace

int interactive(Cli cli) {
    Terminal terminal;
    if (!terminal.ready()) {
        std::cerr << "An interactive Windows terminal is required. Run SPDownloader --help.\n";
        return 1;
    }
    Dashboard(std::move(cli), terminal).run();
    return 0;
}

} // namespace spdl
