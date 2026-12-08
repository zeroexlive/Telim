// Telim — minimal JSON value, parser and serializer (header-only).
//
// TDLib's JSON interface (td_json_client.h) speaks JSON objects whose field
// names match td_api field names; int64 values arrive as strings, int32 /
// int53 / double as numbers. This file is deliberately dependency-free:
// Telim does not vendor a JSON library in P1. It handles the full JSON
// grammar, including \uXXXX escapes with surrogate pairs (emoji in chat
// text), and round-trips numbers without loss for int53 ids.

#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace telim {

struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0;       // for Number when !isInt
    int64_t integer = 0;     // for Number when isInt
    bool isInt = false;
    std::string str;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    static Json makeBool(bool b) { Json j; j.type = Type::Bool; j.boolean = b; return j; }
    static Json makeInt(int64_t v) { Json j; j.type = Type::Number; j.isInt = true; j.integer = v; j.number = (double)v; return j; }
    static Json makeNum(double v) { Json j; j.type = Type::Number; j.isInt = false; j.number = v; return j; }
    static Json makeStr(std::string s) { Json j; j.type = Type::String; j.str = std::move(s); return j; }
    static Json makeArr() { Json j; j.type = Type::Array; return j; }
    static Json makeObj() { Json j; j.type = Type::Object; return j; }

    bool isNull() const { return type == Type::Null; }
    bool isObject() const { return type == Type::Object; }
    bool isArray() const { return type == Type::Array; }
    bool isString() const { return type == Type::String; }

    const Json *find(const char *key) const {
        if (type != Type::Object) return nullptr;
        for (const auto &kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    void set(const char *key, Json value) {
        if (type != Type::Object) { type = Type::Object; obj.clear(); }
        for (auto &kv : obj)
            if (kv.first == key) { kv.second = std::move(value); return; }
        obj.emplace_back(key, std::move(value));
    }
    void push(Json value) {
        if (type != Type::Array) { type = Type::Array; arr.clear(); }
        arr.push_back(std::move(value));
    }

    std::string asString(const std::string &fallback = "") const {
        if (type == Type::String) return str;
        if (type == Type::Number && isInt) return std::to_string(integer);
        return fallback;
    }
    int64_t asInt(int64_t fallback = 0) const {
        if (type == Type::Number) return isInt ? integer : (int64_t)number;
        if (type == Type::String) {
            try { return std::stoll(str); } catch (...) { return fallback; }
        }
        if (type == Type::Bool) return boolean ? 1 : 0;
        return fallback;
    }
    double asDouble(double fallback = 0) const {
        if (type == Type::Number) return isInt ? (double)integer : number;
        return fallback;
    }
    bool asBool(bool fallback = false) const {
        if (type == Type::Bool) return boolean;
        return fallback;
    }
    // "@type" of a TDLib object, or "".
    std::string tdType() const {
        const Json *t = find("@type");
        return t ? t->asString() : std::string();
    }

    std::string dump() const {
        std::string out;
        dumpInto(out);
        return out;
    }

    // UTF-8 encoder, also used by the parser for \u escapes.
    static void appendUtf8(std::string &out, unsigned cp) {
        if (cp < 0x80) {
            out += (char)cp;
        } else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18));
            out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
    }
    static void appendEscaped(std::string &out, const std::string &s) {
        out += '"';
        for (unsigned char c : s) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof buf, "\\u%04x", c);
                        out += buf;
                    } else {
                        out += (char)c;
                    }
            }
        }
        out += '"';
    }
    void dumpInto(std::string &out) const {
        switch (type) {
            case Type::Null: out += "null"; break;
            case Type::Bool: out += boolean ? "true" : "false"; break;
            case Type::Number:
                if (isInt) {
                    out += std::to_string(integer);
                } else {
                    char buf[32];
                    std::snprintf(buf, sizeof buf, "%.17g", number);
                    out += buf;
                }
                break;
            case Type::String: appendEscaped(out, str); break;
            case Type::Array: {
                out += '[';
                for (size_t i = 0; i < arr.size(); i++) {
                    if (i) out += ',';
                    arr[i].dumpInto(out);
                }
                out += ']';
                break;
            }
            case Type::Object: {
                out += '{';
                for (size_t i = 0; i < obj.size(); i++) {
                    if (i) out += ',';
                    appendEscaped(out, obj[i].first);
                    out += ':';
                    obj[i].second.dumpInto(out);
                }
                out += '}';
                break;
            }
        }
    }
};

// ---------------------------------------------------------------- parser
class JsonParser {
public:
    explicit JsonParser(const std::string &text) : s_(text) {}

    // Returns false (and leaves `out` null) on malformed input.
    bool parse(Json &out) {
        skipWs();
        if (!parseValue(out)) return false;
        skipWs();
        return pos_ == s_.size();
    }

private:
    const std::string &s_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r'))
            pos_++;
    }
    bool consume(char c) {
        if (pos_ < s_.size() && s_[pos_] == c) { pos_++; return true; }
        return false;
    }
    bool parseValue(Json &out) {
        skipWs();
        if (pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '{') return parseObject(out);
        if (c == '[') return parseArray(out);
        if (c == '"') {
            std::string v;
            if (!parseString(v)) return false;
            out = Json::makeStr(std::move(v));
            return true;
        }
        if (c == 't') {
            if (s_.compare(pos_, 4, "true") == 0) { pos_ += 4; out = Json::makeBool(true); return true; }
            return false;
        }
        if (c == 'f') {
            if (s_.compare(pos_, 5, "false") == 0) { pos_ += 5; out = Json::makeBool(false); return true; }
            return false;
        }
        if (c == 'n') {
            if (s_.compare(pos_, 4, "null") == 0) { pos_ += 4; out = Json(); return true; }
            return false;
        }
        return parseNumber(out);
    }
    bool parseNumber(Json &out) {
        size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == '-') pos_++;
        bool isInt = true;
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c >= '0' && c <= '9') { pos_++; continue; }
            if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') { isInt = false; pos_++; continue; }
            break;
        }
        if (pos_ == start) return false;
        std::string tok = s_.substr(start, pos_ - start);
        if (isInt) {
            try { out = Json::makeInt(std::stoll(tok)); }
            catch (...) { out = Json::makeNum(std::stod(tok)); }
        } else {
            try { out = Json::makeNum(std::stod(tok)); }
            catch (...) { return false; }
        }
        return true;
    }
    bool parseHex4(unsigned &cp) {
        if (pos_ + 4 > s_.size()) return false;
        cp = 0;
        for (int i = 0; i < 4; i++) {
            char c = s_[pos_++];
            cp <<= 4;
            if (c >= '0' && c <= '9') cp |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') cp |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') cp |= (unsigned)(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool parseString(std::string &out) {
        if (!consume('"')) return false;
        while (pos_ < s_.size()) {
            unsigned char c = (unsigned char)s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char e = s_[pos_++];
                switch (e) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        unsigned cp = 0;
                        if (!parseHex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            // High surrogate: expect \uDC00-\uDFFF next.
                            if (pos_ + 6 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                                pos_ += 2;
                                unsigned lo = 0;
                                if (parseHex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF)
                                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                                else
                                    return false;
                            } else {
                                return false;
                            }
                        }
                        Json::appendUtf8(out, cp);
                        break;
                    }
                    default: return false;
                }
            } else if (c < 0x20) {
                return false;
            } else {
                out += (char)c;
            }
        }
        return false;
    }
    bool parseArray(Json &out) {
        if (!consume('[')) return false;
        out = Json::makeArr();
        skipWs();
        if (consume(']')) return true;
        while (true) {
            Json v;
            if (!parseValue(v)) return false;
            out.push(std::move(v));
            skipWs();
            if (consume(']')) return true;
            if (!consume(',')) return false;
        }
    }
    bool parseObject(Json &out) {
        if (!consume('{')) return false;
        out = Json::makeObj();
        skipWs();
        if (consume('}')) return true;
        while (true) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (!consume(':')) return false;
            Json v;
            if (!parseValue(v)) return false;
            out.set(key.c_str(), std::move(v));
            skipWs();
            if (consume('}')) return true;
            if (!consume(',')) return false;
        }
    }
};

inline bool jsonParse(const std::string &text, Json &out) {
    JsonParser p(text);
    return p.parse(out);
}

}  // namespace telim
