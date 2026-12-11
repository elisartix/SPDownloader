#include "json.h"

#include <cmath>
#include <cstdlib>

namespace spdl::json {

namespace {

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

class Parser {
public:
    explicit Parser(std::string_view text) : s_(text) {}

    Value parse() {
        skipWs();
        Value v = parseValue();
        skipWs();
        if (p_ != s_.size()) fail("trailing characters in JSON");
        return v;
    }

private:
    std::string_view s_;
    size_t p_ = 0;

    [[noreturn]] void fail(const std::string& m) const {
        spdl::fail("JSON parse error at offset " + std::to_string(p_) + ": " + m);
    }

    char peek() const {
        if (p_ >= s_.size()) fail("unexpected end of input");
        return s_[p_];
    }
    char get() {
        char c = peek();
        ++p_;
        return c;
    }
    void skipWs() {
        while (p_ < s_.size()) {
            char c = s_[p_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++p_;
            else break;
        }
    }
    bool consume(char c) {
        if (p_ < s_.size() && s_[p_] == c) {
            ++p_;
            return true;
        }
        return false;
    }
    void expect(char c) {
        if (!consume(c)) fail(std::string("expected '") + c + "'");
    }
    bool startsWith(std::string_view lit) const {
        return s_.substr(p_, lit.size()) == lit;
    }

    Value parseValue() {
        skipWs();
        char c = peek();
        switch (c) {
            case '{': return parseObject();
            case '[': return parseArray();
            case '"': {
                Value v;
                v.type = Type::String;
                v.string = parseString();
                return v;
            }
            case 't':
                if (!startsWith("true")) fail("invalid literal");
                p_ += 4;
                { Value v; v.type = Type::Bool; v.boolean = true; return v; }
            case 'f':
                if (!startsWith("false")) fail("invalid literal");
                p_ += 5;
                { Value v; v.type = Type::Bool; v.boolean = false; return v; }
            case 'n':
                if (!startsWith("null")) fail("invalid literal");
                p_ += 4;
                { Value v; v.type = Type::Null; return v; }
            default:
                if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
                fail("unexpected character");
        }
    }

    Value parseObject() {
        Value v;
        v.type = Type::Object;
        expect('{');
        skipWs();
        if (consume('}')) return v;
        while (true) {
            skipWs();
            if (peek() != '"') fail("expected object key");
            std::string key = parseString();
            skipWs();
            expect(':');
            Value val = parseValue();
            v.object.emplace_back(std::move(key), std::move(val));
            skipWs();
            if (consume('}')) break;
            expect(',');
        }
        return v;
    }

    Value parseArray() {
        Value v;
        v.type = Type::Array;
        expect('[');
        skipWs();
        if (consume(']')) return v;
        while (true) {
            v.array.push_back(parseValue());
            skipWs();
            if (consume(']')) break;
            expect(',');
        }
        return v;
    }

    std::string parseString() {
        expect('"');
        std::string out;
        while (true) {
            char c = get();
            if (c == '"') break;
            if (c == '\\') {
                char e = get();
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (p_ + 4 > s_.size()) fail("bad unicode escape");
                        uint32_t cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            int d = hexDigit(s_[p_++]);
                            if (d < 0) fail("bad unicode hex");
                            cp = (cp << 4) | static_cast<uint32_t>(d);
                        }
                        if (cp >= 0xD800 && cp <= 0xDBFF && p_ + 6 <= s_.size() &&
                            s_[p_] == '\\' && s_[p_ + 1] == 'u') {
                            uint32_t lo = 0;
                            size_t save = p_;
                            p_ += 2;
                            bool ok = true;
                            for (int i = 0; i < 4; ++i) {
                                int d = hexDigit(s_[p_++]);
                                if (d < 0) { ok = false; break; }
                                lo = (lo << 4) | static_cast<uint32_t>(d);
                            }
                            if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            } else {
                                p_ = save;
                            }
                        }
                        appendUtf8(out, cp);
                        break;
                    }
                    default: fail("bad escape");
                }
            } else {
                out.push_back(c);
            }
        }
        return out;
    }

    Value parseNumber() {
        size_t start = p_;
        if (peek() == '-') ++p_;
        while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
        if (p_ < s_.size() && s_[p_] == '.') {
            ++p_;
            while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
        }
        if (p_ < s_.size() && (s_[p_] == 'e' || s_[p_] == 'E')) {
            ++p_;
            if (p_ < s_.size() && (s_[p_] == '+' || s_[p_] == '-')) ++p_;
            while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
        }
        std::string num(s_.substr(start, p_ - start));
        Value v;
        v.type = Type::Number;
        v.number = std::strtod(num.c_str(), nullptr);
        return v;
    }
};

} // namespace

const Value* Value::find(std::string_view key) const {
    if (type != Type::Object) return nullptr;
    for (const auto& kv : object) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

const Value& Value::at(size_t index) const {
    if (type != Type::Array || index >= array.size()) fail("JSON array index out of range");
    return array[index];
}

size_t Value::size() const {
    if (type == Type::Array) return array.size();
    if (type == Type::Object) return object.size();
    if (type == Type::String) return string.size();
    return 0;
}

std::string Value::asString(const std::string& def) const {
    return type == Type::String ? string : def;
}

int64_t Value::asInt64(int64_t def) const {
    if (type == Type::Number) return static_cast<int64_t>(number);
    if (type == Type::String) {
        try { return std::stoll(string); } catch (...) { return def; }
    }
    return def;
}

double Value::asDouble(double def) const {
    return type == Type::Number ? number : def;
}

bool Value::asBool(bool def) const {
    if (type == Type::Bool) return boolean;
    if (type == Type::Number) return number != 0;
    return def;
}

Value parse(std::string_view text) {
    Parser p(text);
    return p.parse();
}

} // namespace spdl::json
