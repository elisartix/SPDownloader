#include "tui_console.h"

namespace spdl::tui {
namespace {

bool highSurrogate(wchar_t ch) { return ch >= 0xD800 && ch <= 0xDBFF; }
bool lowSurrogate(wchar_t ch) { return ch >= 0xDC00 && ch <= 0xDFFF; }

int glyphWidth(wchar_t ch) {
    if ((ch >= 0x300 && ch <= 0x36F) || (ch >= 0xFE00 && ch <= 0xFE0F) || lowSurrogate(ch)) return 0;
    if ((ch >= 0x1100 && ch <= 0x115F) || (ch >= 0x2E80 && ch <= 0xA4CF) ||
        (ch >= 0xAC00 && ch <= 0xD7A3) || (ch >= 0xF900 && ch <= 0xFAFF) ||
        (ch >= 0xFF01 && ch <= 0xFF60) || (ch >= 0xFFE0 && ch <= 0xFFE6) || highSurrogate(ch)) return 2;
    return 1;
}

} // namespace

std::wstring wide(std::string_view text) {
    if (text.empty()) return {};
    int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), count);
    return result;
}

std::string utf8(std::wstring_view text) {
    if (text.empty()) return {};
    int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), count, nullptr, nullptr);
    return result;
}

int columns(std::wstring_view text) {
    int length = 0;
    for (wchar_t ch : text) length += glyphWidth(ch);
    return length;
}

std::wstring clip(std::wstring_view text, int limit) {
    if (limit <= 0) return {};
    const bool ellipsis = columns(text) > limit;
    int remaining = limit - (ellipsis ? 1 : 0);
    std::wstring result;
    for (wchar_t ch : text) {
        const int width = glyphWidth(ch);
        if (width > remaining) break;
        // An imported label, URL, or server error must never emit terminal controls.
        if (ch < 32 || (ch >= 0x7F && ch <= 0x9F)) ch = L' ';
        result.push_back(ch);
        remaining -= width;
    }
    if (ellipsis) result += L'…';
    return result;
}

Terminal::Terminal() {
    if (!GetConsoleMode(input, &inputMode) || !GetConsoleMode(output, &outputMode)) return;
    if (!SetConsoleMode(output, outputMode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) return;
    DWORD raw = inputMode & ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT |
                              ENABLE_QUICK_EDIT_MODE | ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_MOUSE_INPUT);
    if (!SetConsoleMode(input, raw | ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT)) {
        SetConsoleMode(output, outputMode);
        return;
    }
    active = true;
    write(L"\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[2J");
}

Terminal::~Terminal() {
    if (!active) return;
    write(L"\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l");
    SetConsoleMode(input, inputMode);
    SetConsoleMode(output, outputMode);
}

Size Terminal::size() const {
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(output, &info)) return {0, 0};
    return {info.srWindow.Right - info.srWindow.Left + 1, info.srWindow.Bottom - info.srWindow.Top + 1};
}

INPUT_RECORD Terminal::read() const {
    INPUT_RECORD record{};
    if (WaitForSingleObject(input, 110) == WAIT_OBJECT_0) {
        DWORD count = 0;
        ReadConsoleInputW(input, &record, 1, &count);
    }
    return record;
}

void Terminal::present(const std::wstring& frame) {
    if (frame == previous) return;
    write(frame);
    previous = frame;
}

std::wstring Terminal::paste() const {
    std::wstring value;
    if (!OpenClipboard(nullptr)) return value;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (data) {
        const auto* text = static_cast<const wchar_t*>(GlobalLock(data));
        if (text) {
            const size_t count = GlobalSize(data) / sizeof(wchar_t);
            for (size_t i = 0; i < count && text[i] && text[i] != L'\n' && text[i] != L'\r'; ++i) {
                if (text[i] >= 32 && value.size() < 32767) value += text[i];
            }
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return value;
}

void Terminal::write(std::wstring_view text) const {
    while (!text.empty()) {
        // Keep individual writes below the console server's buffer limit.
        const auto count = static_cast<DWORD>(text.size() > 16000 ? 16000 : text.size());
        DWORD actual = 0;
        if (!WriteConsoleW(output, text.data(), count, &actual, nullptr) || actual == 0) return;
        text.remove_prefix(actual);
    }
}

} // namespace spdl::tui
