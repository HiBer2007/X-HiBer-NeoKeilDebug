#ifndef XH_DEBUG_JSON_HPP
#define XH_DEBUG_JSON_HPP

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace xh::debug
{
/**
 * @brief 极简 JSON DOM（无第三方依赖）
 *
 * 支持解析/序列化、对象保序、数组；用于 MCP JSON-RPC、HTTP API 与 Web UI 数据。
 */
class Json
{
 public:
    using ArrayType = std::vector<Json>;
    using ObjectType = std::vector<std::pair<std::string, Json>>;

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool v) : type_(Type::Bool), bool_(v) {}
    Json(int v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Json(unsigned v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Json(long long v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Json(unsigned long long v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Json(double v) : type_(Type::Number), num_(v) {}
    Json(const char* v) : type_(Type::String), str_(v == nullptr ? "" : v) {}
    Json(std::string v) : type_(Type::String), str_(std::move(v)) {}

    static Json Array() { Json j; j.type_ = Type::Array; return j; }
    static Json Object() { Json j; j.type_ = Type::Object; return j; }

    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Number; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }

    bool as_bool(bool def = false) const { return type_ == Type::Bool ? bool_ : def; }
    double as_number(double def = 0.0) const { return type_ == Type::Number ? num_ : def; }
    long long as_int(long long def = 0) const
    {
        return type_ == Type::Number ? static_cast<long long>(num_) : def;
    }
    const std::string& as_string() const { return str_; }
    const std::string& str(const std::string& def = Empty()) const
    {
        return type_ == Type::String ? str_ : def;
    }

    size_t size() const
    {
        if (type_ == Type::Array) return array_.size();
        if (type_ == Type::Object) return object_.size();
        return 0;
    }

    const Json& operator[](size_t i) const { return array_[i]; }
    Json& operator[](size_t i) { return array_[i]; }

    const Json& operator[](const std::string& key) const
    {
        static const Json kEmpty;
        if (type_ != Type::Object) return kEmpty;
        for (const auto& kv : object_)
        {
            if (kv.first == key) return kv.second;
        }
        return kEmpty;
    }

    Json& operator[](const std::string& key)
    {
        if (type_ != Type::Object)
        {
            type_ = Type::Object;
        }
        for (auto& kv : object_)
        {
            if (kv.first == key) return kv.second;
        }
        object_.emplace_back(key, Json());
        return object_.back().second;
    }

    bool has(const std::string& key) const
    {
        if (type_ != Type::Object) return false;
        for (const auto& kv : object_)
        {
            if (kv.first == key) return true;
        }
        return false;
    }

    void push_back(Json v)
    {
        if (type_ != Type::Array)
        {
            type_ = Type::Array;
            array_.clear();
        }
        array_.push_back(std::move(v));
    }

    const ArrayType& array() const { return array_; }
    const ObjectType& object() const { return object_; }

    std::string dump() const
    {
        std::string out;
        dump_to(out);
        return out;
    }

    Json& erase(const std::string& key)
    {
        if (type_ == Type::Object)
        {
            for (size_t i = 0; i < object_.size(); ++i)
            {
                if (object_[i].first == key)
                {
                    object_.erase(object_.begin() + static_cast<long>(i));
                    break;
                }
            }
        }
        return *this;
    }

    static Json parse(const std::string& text, std::string* error = nullptr)
    {
        Parser p{text, 0};
        std::string err;
        Json v = p.parse_value(&err, 0);
        p.skip_ws();
        if (err.empty() && p.pos != text.size())
        {
            err = "trailing characters at offset " + std::to_string(p.pos);
        }
        if (!err.empty())
        {
            if (error != nullptr) *error = err;
            return Json();
        }
        return v;
    }

 private:
    enum class Type
    {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object
    };

    static const std::string& Empty()
    {
        static const std::string empty;
        return empty;
    }

    void dump_to(std::string& out) const
    {
        switch (type_)
        {
            case Type::Null: out += "null"; break;
            case Type::Bool: out += bool_ ? "true" : "false"; break;
            case Type::Number: dump_number(out, num_); break;
            case Type::String: dump_string(out, str_); break;
            case Type::Array:
            {
                out += '[';
                for (size_t i = 0; i < array_.size(); ++i)
                {
                    if (i != 0) out += ',';
                    array_[i].dump_to(out);
                }
                out += ']';
                break;
            }
            case Type::Object:
            {
                out += '{';
                for (size_t i = 0; i < object_.size(); ++i)
                {
                    if (i != 0) out += ',';
                    dump_string(out, object_[i].first);
                    out += ':';
                    object_[i].second.dump_to(out);
                }
                out += '}';
                break;
            }
        }
    }

    static void dump_number(std::string& out, double d)
    {
        if (d != d)
        {
            out += "null";
            return;
        }
        char buf[64];
        if (d == static_cast<double>(static_cast<long long>(d)) && d < 9.0e15 && d > -9.0e15)
        {
            std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(d));
        }
        else
        {
            std::snprintf(buf, sizeof(buf), "%.17g", d);
        }
        out += buf;
    }

    static void dump_string(std::string& out, const std::string& s)
    {
        out += '"';
        for (unsigned char c : s)
        {
            switch (c)
            {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20)
                    {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                        out += buf;
                    }
                    else
                    {
                        out += static_cast<char>(c);
                    }
            }
        }
        out += '"';
    }

    struct Parser
    {
        const std::string& text;
        size_t pos;

        void skip_ws()
        {
            while (pos < text.size())
            {
                const char c = text[pos];
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                    ++pos;
                else
                    break;
            }
        }

        Json parse_value(std::string* err, int depth)
        {
            if (depth > 200)
            {
                *err = "nesting too deep";
                return Json();
            }
            skip_ws();
            if (pos >= text.size())
            {
                *err = "unexpected end";
                return Json();
            }
            const char c = text[pos];
            if (c == '{') return parse_object(err, depth);
            if (c == '[') return parse_array(err, depth);
            if (c == '"') return parse_string(err);
            if (c == 't' || c == 'f') return parse_bool(err);
            if (c == 'n') return parse_null(err);
            return parse_number(err);
        }

        Json parse_object(std::string* err, int depth)
        {
            Json obj = Json::Object();
            ++pos;
            skip_ws();
            if (pos < text.size() && text[pos] == '}')
            {
                ++pos;
                return obj;
            }
            while (true)
            {
                skip_ws();
                if (pos >= text.size() || text[pos] != '"')
                {
                    *err = "expected object key at offset " + std::to_string(pos);
                    return Json();
                }
                Json key = parse_string(err);
                if (!err->empty()) return Json();
                skip_ws();
                if (pos >= text.size() || text[pos] != ':')
                {
                    *err = "expected ':' at offset " + std::to_string(pos);
                    return Json();
                }
                ++pos;
                Json val = parse_value(err, depth + 1);
                if (!err->empty()) return Json();
                obj.object_.emplace_back(key.as_string(), std::move(val));
                skip_ws();
                if (pos < text.size() && text[pos] == ',')
                {
                    ++pos;
                    continue;
                }
                if (pos < text.size() && text[pos] == '}')
                {
                    ++pos;
                    return obj;
                }
                *err = "expected ',' or '}' at offset " + std::to_string(pos);
                return Json();
            }
        }

        Json parse_array(std::string* err, int depth)
        {
            Json arr = Json::Array();
            ++pos;
            skip_ws();
            if (pos < text.size() && text[pos] == ']')
            {
                ++pos;
                return arr;
            }
            while (true)
            {
                Json val = parse_value(err, depth + 1);
                if (!err->empty()) return Json();
                arr.array_.push_back(std::move(val));
                skip_ws();
                if (pos < text.size() && text[pos] == ',')
                {
                    ++pos;
                    continue;
                }
                if (pos < text.size() && text[pos] == ']')
                {
                    ++pos;
                    return arr;
                }
                *err = "expected ',' or ']' at offset " + std::to_string(pos);
                return Json();
            }
        }

        static void append_utf8(std::string& out, unsigned cp)
        {
            if (cp < 0x80)
            {
                out += static_cast<char>(cp);
            }
            else if (cp < 0x800)
            {
                out += static_cast<char>(0xC0 | (cp >> 6));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            }
            else if (cp < 0x10000)
            {
                out += static_cast<char>(0xE0 | (cp >> 12));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            }
            else
            {
                out += static_cast<char>(0xF0 | (cp >> 18));
                out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            }
        }

        Json parse_string(std::string* err)
        {
            std::string out;
            ++pos;  // "
            while (pos < text.size())
            {
                const char c = text[pos++];
                if (c == '"')
                {
                    return Json(std::move(out));
                }
                if (c != '\\')
                {
                    out += c;
                    continue;
                }
                if (pos >= text.size())
                {
                    *err = "bad escape";
                    return Json();
                }
                const char e = text[pos++];
                switch (e)
                {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u':
                    {
                        if (pos + 4 > text.size())
                        {
                            *err = "bad \\u escape";
                            return Json();
                        }
                        unsigned cp = 0;
                        for (int i = 0; i < 4; ++i)
                        {
                            const char h = text[pos++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                            else
                            {
                                *err = "bad hex in \\u escape";
                                return Json();
                            }
                        }
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= text.size() &&
                            text[pos] == '\\' && text[pos + 1] == 'u')
                        {
                            const size_t save = pos;
                            pos += 2;
                            unsigned lo = 0;
                            bool ok = true;
                            for (int i = 0; i < 4; ++i)
                            {
                                const char h = text[pos++];
                                lo <<= 4;
                                if (h >= '0' && h <= '9') lo |= static_cast<unsigned>(h - '0');
                                else if (h >= 'a' && h <= 'f') lo |= static_cast<unsigned>(h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') lo |= static_cast<unsigned>(h - 'A' + 10);
                                else { ok = false; break; }
                            }
                            if (ok && lo >= 0xDC00 && lo <= 0xDFFF)
                            {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            }
                            else
                            {
                                pos = save;
                            }
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        *err = std::string("bad escape '\\") + e + "'";
                        return Json();
                }
            }
            *err = "unterminated string";
            return Json();
        }

        Json parse_bool(std::string* err)
        {
            if (text.compare(pos, 4, "true") == 0)
            {
                pos += 4;
                return Json(true);
            }
            if (text.compare(pos, 5, "false") == 0)
            {
                pos += 5;
                return Json(false);
            }
            *err = "bad literal at offset " + std::to_string(pos);
            return Json();
        }

        Json parse_null(std::string* err)
        {
            if (text.compare(pos, 4, "null") == 0)
            {
                pos += 4;
                return Json();
            }
            *err = "bad literal at offset " + std::to_string(pos);
            return Json();
        }

        Json parse_number(std::string* err)
        {
            const size_t start = pos;
            while (pos < text.size())
            {
                const char c = text[pos];
                if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' ||
                    c == 'E')
                    ++pos;
                else
                    break;
            }
            if (pos == start)
            {
                *err = "unexpected character at offset " + std::to_string(pos);
                return Json();
            }
            const std::string num = text.substr(start, pos - start);
            char* endp = nullptr;
            const double d = std::strtod(num.c_str(), &endp);
            if (endp == nullptr || *endp != '\0')
            {
                *err = "bad number '" + num + "'";
                return Json();
            }
            return Json(d);
        }
    };

    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0.0;
    std::string str_;
    ArrayType array_;
    ObjectType object_;
};
}  // namespace xh::debug

#endif
