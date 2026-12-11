#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace spdl::tui {

std::wstring wide(std::string_view text);
std::string utf8(std::wstring_view text);
int columns(std::wstring_view text);
std::wstring clip(std::wstring_view text, int limit);

struct Size {
    int width;
    int height;
};

class Terminal {
public:
    Terminal();
    ~Terminal();
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;

    bool ready() const { return active; }
    Size size() const;
    INPUT_RECORD read() const;
    void present(const std::wstring& frame);
    std::wstring paste() const;

private:
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD inputMode = 0;
    DWORD outputMode = 0;
    bool active = false;
    std::wstring previous;
    void write(std::wstring_view text) const;
};

} // namespace spdl::tui
