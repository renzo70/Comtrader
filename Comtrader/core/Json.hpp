#ifndef COMTRADER_APP_JSON_HPP
#define COMTRADER_APP_JSON_HPP

#include <cctype>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <cmath>
#include <cstdio>
#include <string>
#include <variant>
#include <vector>

namespace ctjson {

class Json {
public:
    using Object = std::map<std::string, Json>;
    using Array = std::vector<Json>;

    Json() : value_(nullptr) {}
    Json(bool value) : value_(value) {}
    Json(int value) : value_(static_cast<double>(value)) {}
    Json(double value) : value_(value) {}
    Json(const char* value) : value_(std::string(value)) {}
    Json(std::string value) : value_(std::move(value)) {}

    static Json object() {
        Json json;
        json.value_ = Object{};
        return json;
    }

    static Json array() {
        Json json;
        json.value_ = Array{};
        return json;
    }

    static Json parseObject(const std::string& text) {
        Parser parser(text);
        Json value = parser.parseValue();
        parser.skipSpace();
        if (!parser.done()) {
            throw std::runtime_error("unexpected trailing JSON input");
        }
        if (!value.isObject()) {
            throw std::runtime_error("request must be a JSON object");
        }
        return value;
    }

    bool isObject() const { return std::holds_alternative<Object>(value_); }
    bool isArray() const { return std::holds_alternative<Array>(value_); }
    bool isString() const { return std::holds_alternative<std::string>(value_); }
    bool isNumber() const { return std::holds_alternative<double>(value_); }

    const Object& objectItems() const {
        if (!isObject()) {
            throw std::runtime_error("JSON value is not an object");
        }
        return std::get<Object>(value_);
    }

    const Array& arrayItems() const {
        if (!isArray()) {
            throw std::runtime_error("JSON value is not an array");
        }
        return std::get<Array>(value_);
    }

    const Json* getValue(const std::string& key) const {
        return get(key);
    }

    void put(const std::string& key, const Json& value) {
        asObject()[key] = value;
    }

    void push(const Json& value) {
        asArray().push_back(value);
    }

    // Remove a key of an object; nothing if it is not there.
    void erase(const std::string& key) {
        if (isObject()) std::get<Object>(value_).erase(key);
    }

    bool contains(const std::string& key) const {
        if (!isObject()) {
            return false;
        }
        const auto& object = std::get<Object>(value_);
        return object.find(key) != object.end();
    }

    std::string getString(const std::string& key, const std::string& fallback = "") const {
        const Json* value = get(key);
        if (value == nullptr || !value->isString()) {
            return fallback;
        }
        return std::get<std::string>(value->value_);
    }

    bool getBool(const std::string& key, bool fallback = false) const {
        const Json* value = get(key);
        if (value == nullptr || !std::holds_alternative<bool>(value->value_)) {
            return fallback;
        }
        return std::get<bool>(value->value_);
    }

    double getDouble(const std::string& key, double fallback = 0.0) const {
        const Json* value = get(key);
        if (value == nullptr || !std::holds_alternative<double>(value->value_)) {
            return fallback;
        }
        return std::get<double>(value->value_);
    }

    double asDouble(double fallback = 0.0) const {
        if (!std::holds_alternative<double>(value_)) {
            return fallback;
        }
        return std::get<double>(value_);
    }

    std::vector<std::string> getStringArray(const std::string& key) const {
        std::vector<std::string> values;
        const Json* value = get(key);
        if (value == nullptr || !value->isArray()) {
            return values;
        }
        for (const auto& item : std::get<Array>(value->value_)) {
            if (item.isString()) {
                values.push_back(std::get<std::string>(item.value_));
            }
        }
        return values;
    }

    std::vector<double> getDoubleArray(const std::string& key) const {
        std::vector<double> values;
        const Json* value = get(key);
        if (value == nullptr || !value->isArray()) {
            return values;
        }
        for (const auto& item : std::get<Array>(value->value_)) {
            if (std::holds_alternative<double>(item.value_)) {
                values.push_back(std::get<double>(item.value_));
            }
        }
        return values;
    }

    std::string dump() const {
        if (std::holds_alternative<std::nullptr_t>(value_)) {
            return "null";
        }
        if (std::holds_alternative<bool>(value_)) {
            return std::get<bool>(value_) ? "true" : "false";
        }
        if (std::holds_alternative<double>(value_)) {
            // JSON has no NaN or infinity: an undefined number is null
            if (!std::isfinite(std::get<double>(value_))) return "null";
            // the shortest text that reads back as the same double: a scale
            // factor of 0.00883883476 must not come back as 0.008839
            const double v = std::get<double>(value_);
            char b[32];
            // a whole number in full (2000000 samples, not 2e+06), as far as
            // a double counts them one by one
            if (v == std::floor(v) && std::fabs(v) < 9007199254740992.0) {
                std::snprintf(b, sizeof b, "%.0f", v);
                return b[0] == '-' && b[1] == '0' && b[2] == 0 ? "0" : b;
            }
            for (int p = 1; p <= 17; ++p) {
                std::snprintf(b, sizeof b, "%.*g", p, v);
                if (std::strtod(b, nullptr) == v) break;
            }
            return b;
        }
        if (std::holds_alternative<std::string>(value_)) {
            return quote(std::get<std::string>(value_));
        }
        if (std::holds_alternative<Array>(value_)) {
            std::string out = "[";
            const auto& array = std::get<Array>(value_);
            for (std::size_t i = 0; i < array.size(); ++i) {
                if (i != 0) {
                    out += ",";
                }
                out += array[i].dump();
            }
            out += "]";
            return out;
        }

        std::string out = "{";
        const auto& object = std::get<Object>(value_);
        bool first = true;
        for (const auto& item : object) {
            if (!first) {
                out += ",";
            }
            first = false;
            out += quote(item.first);
            out += ":";
            out += item.second.dump();
        }
        out += "}";
        return out;
    }

private:
    class Parser {
    public:
        explicit Parser(const std::string& text) : text_(text) {}

        Json parseValue() {
            skipSpace();
            if (done()) {
                throw std::runtime_error("empty JSON input");
            }
            if (peek() == '{') {
                return parseObjectValue();
            }
            if (peek() == '[') {
                return parseArrayValue();
            }
            if (peek() == '"') {
                return Json(parseString());
            }
            if (startsWith("true")) {
                pos_ += 4;
                return Json(true);
            }
            if (startsWith("false")) {
                pos_ += 5;
                return Json(false);
            }
            if (startsWith("null")) {
                pos_ += 4;
                return Json();
            }
            return parseNumber();
        }

        void skipSpace() {
            while (!done() && std::isspace(static_cast<unsigned char>(text_[pos_]))) {
                pos_++;
            }
        }

        bool done() const { return pos_ >= text_.size(); }

    private:
        char peek() const { return text_[pos_]; }

        bool startsWith(const std::string& token) const {
            return text_.compare(pos_, token.size(), token) == 0;
        }

        void expect(char c) {
            skipSpace();
            if (done() || text_[pos_] != c) {
                throw std::runtime_error("invalid JSON syntax");
            }
            pos_++;
        }

        Json parseObjectValue() {
            Json object = Json::object();
            expect('{');
            skipSpace();
            if (!done() && peek() == '}') {
                pos_++;
                return object;
            }
            while (true) {
                skipSpace();
                std::string key = parseString();
                expect(':');
                object.put(key, parseValue());
                skipSpace();
                if (!done() && peek() == '}') {
                    pos_++;
                    return object;
                }
                expect(',');
            }
        }

        Json parseArrayValue() {
            Json array = Json::array();
            expect('[');
            skipSpace();
            if (!done() && peek() == ']') {
                pos_++;
                return array;
            }
            while (true) {
                array.push(parseValue());
                skipSpace();
                if (!done() && peek() == ']') {
                    pos_++;
                    return array;
                }
                expect(',');
            }
        }

        std::string parseString() {
            expect('"');
            std::string out;
            while (!done()) {
                char c = text_[pos_++];
                if (c == '"') {
                    return out;
                }
                if (c == '\\') {
                    if (done()) {
                        throw std::runtime_error("unterminated JSON escape");
                    }
                    char esc = text_[pos_++];
                    if (esc == 'n') out += '\n';
                    else if (esc == 't') out += '\t';
                    else if (esc == 'r') out += '\r';
                    else if (esc == 'b') out += '\b';
                    else if (esc == 'f') out += '\f';
                    else if (esc == 'u') appendUtf8(out, parseCodePoint());
                    else out += esc;
                } else {
                    out += c;
                }
            }
            throw std::runtime_error("unterminated JSON string");
        }

        // \uXXXX, and a surrogate pair \uD83D\uDE00 as one code point
        unsigned parseHex4() {
            if (pos_ + 4 > text_.size()) throw std::runtime_error("short JSON \\u escape");
            unsigned v = 0;
            for (int k = 0; k < 4; ++k) {
                const char h = text_[pos_++];
                v <<= 4;
                if (h >= '0' && h <= '9') v |= static_cast<unsigned>(h - '0');
                else if (h >= 'a' && h <= 'f') v |= static_cast<unsigned>(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') v |= static_cast<unsigned>(h - 'A' + 10);
                else throw std::runtime_error("bad JSON \\u escape");
            }
            return v;
        }

        unsigned parseCodePoint() {
            unsigned cp = parseHex4();
            if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 6 <= text_.size() &&
                text_[pos_] == '\\' && text_[pos_ + 1] == 'u') {
                pos_ += 2;
                const unsigned lo = parseHex4();
                if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            return cp;
        }

        static void appendUtf8(std::string& out, unsigned cp) {
            if (cp < 0x80) {
                out += static_cast<char>(cp);
            } else if (cp < 0x800) {
                out += static_cast<char>(0xC0 | (cp >> 6));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                out += static_cast<char>(0xE0 | (cp >> 12));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            } else {
                out += static_cast<char>(0xF0 | (cp >> 18));
                out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            }
        }

        Json parseNumber() {
            const char* start = text_.c_str() + pos_;
            char* end = nullptr;
            double value = std::strtod(start, &end);
            if (end == start) {
                throw std::runtime_error("invalid JSON value");
            }
            pos_ = static_cast<std::size_t>(end - text_.c_str());
            return Json(value);
        }

        const std::string& text_;
        std::size_t pos_ = 0;
    };

    static std::string quote(const std::string& value) {
        std::string out = "\"";
        for (char c : value) {
            if (c == '"' || c == '\\') {
                out += '\\';
                out += c;
            } else if (c == '\n') {
                out += "\\n";
            } else if (c == '\t') {
                out += "\\t";
            } else if (c == '\r') {
                out += "\\r";
            } else if (static_cast<unsigned char>(c) < 0x20) {
                // any other control character: JSON allows none raw
                char b[8];
                std::snprintf(b, sizeof b, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += b;
            } else {
                out += c;
            }
        }
        out += "\"";
        return out;
    }

    Object& asObject() {
        if (!isObject()) {
            value_ = Object{};
        }
        return std::get<Object>(value_);
    }

    Array& asArray() {
        if (!isArray()) {
            value_ = Array{};
        }
        return std::get<Array>(value_);
    }

    const Json* get(const std::string& key) const {
        if (!isObject()) {
            return nullptr;
        }
        const auto& object = std::get<Object>(value_);
        const auto it = object.find(key);
        if (it == object.end()) {
            return nullptr;
        }
        return &it->second;
    }

    std::variant<std::nullptr_t, bool, double, std::string, Object, Array> value_;
};

inline Json stringArray(const std::vector<std::string>& values) {
    Json array = Json::array();
    for (const auto& value : values) {
        array.push(Json(value));
    }
    return array;
}

} // namespace ctjson

#endif // COMTRADER_APP_JSON_HPP
