#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <utility>
#include <stdexcept>

namespace spdl {

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

[[noreturn]] inline void fail(const std::string& message) {
    throw Error(message);
}

using Bytes = std::vector<uint8_t>;

} // namespace spdl
