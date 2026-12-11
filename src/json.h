#pragma once

#include "common.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace spdl::json {

enum class Type { Null, Bool, Number, String, Array, Object };

class Value {
public:
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object;

    bool isNull() const { return type == Type::Null; }
    bool isObject() const { return type == Type::Object; }
    bool isArray() const { return type == Type::Array; }
    bool isString() const { return type == Type::String; }
    bool isNumber() const { return type == Type::Number; }
    bool isBool() const { return type == Type::Bool; }

    const Value* find(std::string_view key) const;
    const Value& at(size_t index) const;
    size_t size() const;

    std::string asString(const std::string& def = {}) const;
    int64_t asInt64(int64_t def = 0) const;
    double asDouble(double def = 0.0) const;
    bool asBool(bool def = false) const;
};

Value parse(std::string_view text);

} // namespace spdl::json
