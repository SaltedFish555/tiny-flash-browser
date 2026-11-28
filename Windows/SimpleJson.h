#pragma once

#include <windows.h>
#include <string>
#include <vector>
#include <map>
#include <cstdio>
#include <cstdlib>
#include <cmath>

namespace tfb {

inline std::wstring utf8ToWide(const std::string &s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n);
    return out;
}

inline std::string wideToUtf8(const std::wstring &w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &out[0], n, nullptr, nullptr);
    return out;
}

struct JsonValue {
    enum Type { Null, Bool, Number, String, Array, Object };
    Type type = Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<JsonValue> arr;
    std::map<std::string, JsonValue> obj;

    static JsonValue makeNull() { return JsonValue{}; }
    static JsonValue makeBool(bool v) { JsonValue j; j.type = Bool; j.b = v; return j; }
    static JsonValue makeNumber(double v) { JsonValue j; j.type = Number; j.num = v; return j; }
    static JsonValue makeString(const std::string &v) { JsonValue j; j.type = String; j.str = v; return j; }
    static JsonValue makeArray() { JsonValue j; j.type = Array; return j; }
    static JsonValue makeObject() { JsonValue j; j.type = Object; return j; }

    const JsonValue *get(const std::string &k) const {
        if (type != Object) return nullptr;
        auto it = obj.find(k);
        return it == obj.end() ? nullptr : &it->second;
    }
    std::string getString(const std::string &k, const std::string &def = "") const {
        auto *v = get(k);
        return (v && v->type == String) ? v->str : def;
    }
    double getNumber(const std::string &k, double def = 0.0) const {
        auto *v = get(k);
        return (v && v->type == Number) ? v->num : def;
    }
    bool getBool(const std::string &k, bool def = false) const {
        auto *v = get(k);
        if (!v) return def;
        if (v->type == Bool) return v->b;
        if (v->type == Number) return v->num != 0.0;
        return def;
    }

    static std::string escapeString(const std::string &s) {
        std::string out = "\"";
        for (unsigned char c : s) {
            switch (c) {
                case '\"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                        out += buf;
                    } else {
                        out.push_back((char)c);
                    }
            }
        }
        out.push_back('\"');
        return out;
    }

    std::string dump() const {
        switch (type) {
            case Null: return "null";
            case Bool: return b ? "true" : "false";
            case Number: {
                if (!std::isfinite(num)) return "0";
                char buf[64];
                if (std::floor(num) == num && std::fabs(num) < 9e15) {
                    std::snprintf(buf, sizeof(buf), "%.0f", num);
                } else {
                    std::snprintf(buf, sizeof(buf), "%.15g", num);
                }
                return buf;
            }
            case String: return escapeString(str);
            case Array: {
                std::string out = "[";
                for (size_t i = 0; i < arr.size(); i++) {
                    if (i) out.push_back(',');
                    out += arr[i].dump();
                }
                out.push_back(']');
                return out;
            }
            case Object: {
                std::string out = "{";
                bool first = true;
                for (const auto &kv : obj) {
                    if (!first) out.push_back(',');
                    first = false;
                    out += escapeString(kv.first);
                    out.push_back(':');
                    out += kv.second.dump();
                }
                out.push_back('}');
                return out;
            }
        }
        return "null";
    }
};

class JsonParser {
    const std::string &s_;
    size_t i_ = 0;

    void skipWs() {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\r' || s_[i_] == '\n')) i_++;
    }

    static void appendUtf8(std::string &out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back((char)cp);
        } else if (cp <= 0x7FF) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }

    bool parseHex4(uint32_t &out) {
        if (i_ + 4 > s_.size()) return false;
        out = 0;
        for (int k = 0; k < 4; k++) {
            char c = s_[i_++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f') out |= (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= (uint32_t)(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool parseString(std::string &out) {
        if (i_ >= s_.size() || s_[i_] != '\"') return false;
        i_++;
        out.clear();
        while (i_ < s_.size()) {
            char c = s_[i_++];
            if (c == '\"') return true;
            if (c == '\\') {
                if (i_ >= s_.size()) return false;
                char e = s_[i_++];
                switch (e) {
                    case '\"': out.push_back('\"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!parseHex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && i_ + 6 <= s_.size() && s_[i_] == '\\' && s_[i_ + 1] == 'u') {
                            i_ += 2;
                            uint32_t lo = 0;
                            if (!parseHex4(lo)) return false;
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                        }
                        appendUtf8(out, cp);
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseValue(JsonValue &v) {
        skipWs();
        if (i_ >= s_.size()) return false;
        char c = s_[i_];
        if (c == '\"') {
            v.type = JsonValue::String;
            return parseString(v.str);
        }
        if (c == '{') {
            i_++;
            v = JsonValue::makeObject();
            skipWs();
            if (i_ < s_.size() && s_[i_] == '}') { i_++; return true; }
            while (i_ < s_.size()) {
                skipWs();
                std::string key;
                if (!parseString(key)) return false;
                skipWs();
                if (i_ >= s_.size() || s_[i_] != ':') return false;
                i_++;
                JsonValue child;
                if (!parseValue(child)) return false;
                v.obj[key] = std::move(child);
                skipWs();
                if (i_ < s_.size() && s_[i_] == ',') { i_++; continue; }
                if (i_ < s_.size() && s_[i_] == '}') { i_++; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            i_++;
            v = JsonValue::makeArray();
            skipWs();
            if (i_ < s_.size() && s_[i_] == ']') { i_++; return true; }
            while (i_ < s_.size()) {
                JsonValue child;
                if (!parseValue(child)) return false;
                v.arr.push_back(std::move(child));
                skipWs();
                if (i_ < s_.size() && s_[i_] == ',') { i_++; continue; }
                if (i_ < s_.size() && s_[i_] == ']') { i_++; return true; }
                return false;
            }
            return false;
        }
        if (s_.compare(i_, 4, "true") == 0)  { i_ += 4; v = JsonValue::makeBool(true); return true; }
        if (s_.compare(i_, 5, "false") == 0) { i_ += 5; v = JsonValue::makeBool(false); return true; }
        if (s_.compare(i_, 4, "null") == 0)  { i_ += 4; v = JsonValue::makeNull(); return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const char *start = s_.c_str() + i_;
            char *end = nullptr;
            double d = std::strtod(start, &end);
            if (end == start) return false;
            i_ = (size_t)(end - s_.c_str());
            v = JsonValue::makeNumber(d);
            return true;
        }
        return false;
    }

public:
    explicit JsonParser(const std::string &s) : s_(s) {}
    bool parse(JsonValue &out) {
        if (!parseValue(out)) return false;
        return true;
    }
};

inline bool parseJson(const std::string &text, JsonValue &out) {
    JsonParser p(text);
    return p.parse(out);
}

} // namespace tfb
