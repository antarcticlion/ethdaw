#include "json.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace ethdaw {
namespace {

void escapeString(const std::string& s, std::ostringstream& out) {
    out << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\b': out << "\\b";  break;
            case '\f': out << "\\f";  break;
            case '\n': out << "\\n";  break;
            case '\r': out << "\\r";  break;
            case '\t': out << "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out << buf;
                } else {
                    out << static_cast<char>(c);
                }
        }
    }
    out << '"';
}

void dumpImpl(const JsonValue& v, std::ostringstream& out, int indent, int depth) {
    auto writeIndent = [&](int d) {
        if (indent > 0) {
            for (int i = 0; i < d * indent; ++i) out << ' ';
        }
    };

    switch (v.type()) {
        case JsonValue::Type::Null:
            out << "null";
            break;
        case JsonValue::Type::Bool:
            out << (v.asBool() ? "true" : "false");
            break;
        case JsonValue::Type::Number: {
            double d = v.asDouble();
            if (!std::isfinite(d)) {
                out << "null";
            } else {
                double intpart = 0.0;
                if (std::modf(d, &intpart) == 0.0 && d >= -9007199254740992.0 && d <= 9007199254740992.0) {
                    out << static_cast<int64_t>(intpart);
                } else {
                    std::ostringstream ns;
                    ns << std::setprecision(15) << d;
                    out << ns.str();
                }
            }
            break;
        }
        case JsonValue::Type::String:
            escapeString(v.asString(), out);
            break;
        case JsonValue::Type::Array: {
            const auto& arr = v.asArray();
            if (arr.empty()) {
                out << "[]";
                break;
            }
            out << '[';
            if (indent > 0) out << '\n';
            for (size_t i = 0; i < arr.size(); ++i) {
                writeIndent(depth + 1);
                dumpImpl(arr[i], out, indent, depth + 1);
                if (i + 1 < arr.size()) out << ',';
                if (indent > 0) out << '\n';
            }
            writeIndent(depth);
            out << ']';
            break;
        }
        case JsonValue::Type::Object: {
            const auto& obj = v.asObject();
            if (obj.empty()) {
                out << "{}";
                break;
            }
            out << '{';
            if (indent > 0) out << '\n';
            size_t idx = 0;
            for (const auto& kv : obj) {
                writeIndent(depth + 1);
                escapeString(kv.first, out);
                out << (indent > 0 ? ": " : ":");
                dumpImpl(kv.second, out, indent, depth + 1);
                if (++idx < obj.size()) out << ',';
                if (indent > 0) out << '\n';
            }
            writeIndent(depth);
            out << '}';
            break;
        }
    }
}

class Parser {
public:
    explicit Parser(const std::string& s) : s_(s) {}

    bool parse(JsonValue& out, std::string& err) {
        skipWs();
        if (!parseValue(out, err)) return false;
        skipWs();
        if (pos_ != s_.size()) {
            err = "Unexpected trailing characters at pos " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) {
            ++pos_;
        }
    }

    bool parseValue(JsonValue& out, std::string& err) {
        skipWs();
        if (pos_ >= s_.size()) {
            err = "Unexpected end of JSON";
            return false;
        }
        char c = s_[pos_];
        if (c == 'n') return parseLiteral("null", JsonValue(nullptr), out, err);
        if (c == 't') return parseLiteral("true", JsonValue(true), out, err);
        if (c == 'f') return parseLiteral("false", JsonValue(false), out, err);
        if (c == '"') {
            std::string str;
            if (!parseString(str, err)) return false;
            out = JsonValue(std::move(str));
            return true;
        }
        if (c == '[') return parseArray(out, err);
        if (c == '{') return parseObject(out, err);
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out, err);
        err = std::string("Unexpected character '") + c + "' at pos " + std::to_string(pos_);
        return false;
    }

    bool parseLiteral(const char* lit, JsonValue val, JsonValue& out, std::string& err) {
        size_t i = 0;
        while (lit[i]) {
            if (pos_ + i >= s_.size() || s_[pos_ + i] != lit[i]) {
                err = std::string("Expected '") + lit + "' at pos " + std::to_string(pos_);
                return false;
            }
            ++i;
        }
        pos_ += i;
        out = std::move(val);
        return true;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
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

    bool parseHex4(uint32_t& val, std::string& err) {
        if (pos_ + 4 > s_.size()) {
            err = "Incomplete \\u escape";
            return false;
        }
        val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= (c - '0');
            else if (c >= 'a' && c <= 'f') val |= (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') val |= (c - 'A' + 10);
            else {
                err = "Invalid hex digit in \\u escape";
                return false;
            }
        }
        return true;
    }

    bool parseString(std::string& out, std::string& err) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            err = "Expected '\"'";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) {
                err = "Unescaped control char in string";
                return false;
            }
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (pos_ >= s_.size()) {
                err = "Unterminated escape";
                return false;
            }
            char e = s_[pos_++];
            switch (e) {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!parseHex4(cp, err)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            uint32_t low = 0;
                            if (!parseHex4(low, err)) return false;
                            if (low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            }
                        }
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default:
                    err = std::string("Invalid escape \\") + e;
                    return false;
            }
        }
        err = "Unterminated string";
        return false;
    }

    bool parseNumber(JsonValue& out, std::string& err) {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) { err = "Invalid number"; return false; }
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        } else {
            err = "Invalid number";
            return false;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                err = "Invalid fraction in number";
                return false;
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                err = "Invalid exponent in number";
                return false;
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        std::string token = s_.substr(start, pos_ - start);
        char* endptr = nullptr;
        double val = std::strtod(token.c_str(), &endptr);
        if (endptr != token.c_str() + token.size()) {
            err = "Failed to parse number: " + token;
            return false;
        }
        out = JsonValue(val);
        return true;
    }

    bool parseArray(JsonValue& out, std::string& err) {
        ++pos_; // '['
        JsonValue::Array arr;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            out = JsonValue(std::move(arr));
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parseValue(elem, err)) return false;
            arr.push_back(std::move(elem));
            skipWs();
            if (pos_ >= s_.size()) { err = "Unterminated array"; return false; }
            if (s_[pos_] == ']') { ++pos_; break; }
            if (s_[pos_] != ',') { err = "Expected ',' or ']' in array"; return false; }
            ++pos_;
        }
        out = JsonValue(std::move(arr));
        return true;
    }

    bool parseObject(JsonValue& out, std::string& err) {
        ++pos_; // '{'
        JsonValue::Object obj;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            out = JsonValue(std::move(obj));
            return true;
        }
        while (true) {
            skipWs();
            std::string key;
            if (!parseString(key, err)) return false;
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                err = "Expected ':' after object key";
                return false;
            }
            ++pos_;
            JsonValue val;
            if (!parseValue(val, err)) return false;
            obj[std::move(key)] = std::move(val);
            skipWs();
            if (pos_ >= s_.size()) { err = "Unterminated object"; return false; }
            if (s_[pos_] == '}') { ++pos_; break; }
            if (s_[pos_] != ',') { err = "Expected ',' or '}' in object"; return false; }
            ++pos_;
        }
        out = JsonValue(std::move(obj));
        return true;
    }
};

} // namespace

std::string JsonValue::dump(int indent) const {
    std::ostringstream out;
    dumpImpl(*this, out, indent, 0);
    return out.str();
}

bool JsonValue::parse(const std::string& text, JsonValue& out, std::string& err) {
    Parser p(text);
    return p.parse(out, err);
}

} // namespace ethdaw
