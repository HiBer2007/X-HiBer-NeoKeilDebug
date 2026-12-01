#include "mi.hpp"

#include <cctype>
#include <cstdint>

namespace xh::debug
{
namespace
{
struct Parser
{
    const std::string& s;
    size_t i = 0;

    explicit Parser(const std::string& text) : s(text) {}

    bool eof() const { return i >= s.size(); }
    char peek() const { return eof() ? '\0' : s[i]; }
    char get() { return eof() ? '\0' : s[i++]; }

    void skip_ws()
    {
        while (!eof() && (s[i] == ' ' || s[i] == '\t'))
        {
            ++i;
        }
    }

    bool parse_string(std::string* out, std::string* err)
    {
        ++i;  // opening quote
        while (!eof())
        {
            char c = get();
            if (c == '"') return true;
            if (c != '\\')
            {
                *out += c;
                continue;
            }
            if (eof())
            {
                *err = "unterminated escape";
                return false;
            }
            const char e = get();
            switch (e)
            {
                case 'n': *out += '\n'; break;
                case 't': *out += '\t'; break;
                case 'r': *out += '\r'; break;
                case 'a': *out += '\a'; break;
                case 'b': *out += '\b'; break;
                case 'f': *out += '\f'; break;
                case 'v': *out += '\v'; break;
                case '"': *out += '"'; break;
                case '\\': *out += '\\'; break;
                case '\'': *out += '\''; break;
                case 'x':
                case 'X':
                {
                    unsigned v = 0;
                    int n = 0;
                    while (n < 2 && !eof() && std::isxdigit(static_cast<unsigned char>(s[i])))
                    {
                        const char h = get();
                        v <<= 4;
                        if (h >= '0' && h <= '9') v |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f') v |= static_cast<unsigned>(h - 'a' + 10);
                        else v |= static_cast<unsigned>(h - 'A' + 10);
                        ++n;
                    }
                    *out += static_cast<char>(v);
                    break;
                }
                default:
                    if (e >= '0' && e <= '7')
                    {
                        unsigned v = static_cast<unsigned>(e - '0');
                        int n = 1;
                        while (n < 3 && !eof() && s[i] >= '0' && s[i] <= '7')
                        {
                            v = (v << 3) | static_cast<unsigned>(get() - '0');
                            ++n;
                        }
                        *out += static_cast<char>(v);
                    }
                    else
                    {
                        *out += e;
                    }
            }
        }
        *err = "unterminated string";
        return false;
    }

    bool parse_list_item(MiValue* out, std::string* err)
    {
        skip_ws();
        const char c = peek();
        if (c == '{' || c == '[' || c == '"')
        {
            return parse_value(out, err);
        }
        std::string name;
        while (!eof())
        {
            const char ch = peek();
            if (ch == '=' || ch == ',' || ch == ']' || ch == '}' || ch == ' ' || ch == '\t') break;
            name += get();
        }
        if (peek() == '=')
        {
            ++i;
            MiValue v;
            if (!parse_value(&v, err)) return false;
            out->kind = MiValue::Kind::Tuple;
            out->tuple.emplace_back(name, std::move(v));
            return true;
        }
        out->kind = MiValue::Kind::Const;
        out->str = name;
        return true;
    }

    bool parse_value(MiValue* out, std::string* err)
    {
        skip_ws();
        const char c = peek();
        if (c == '"')
        {
            out->kind = MiValue::Kind::String;
            return parse_string(&out->str, err);
        }
        if (c == '{')
        {
            out->kind = MiValue::Kind::Tuple;
            ++i;
            skip_ws();
            if (peek() == '}') { ++i; return true; }
            while (true)
            {
                std::string key;
                while (!eof() && peek() != '=')
                {
                    key += get();
                }
                if (eof())
                {
                    *err = "tuple key without '='";
                    return false;
                }
                ++i;  // '='
                MiValue v;
                if (!parse_value(&v, err)) return false;
                out->tuple.emplace_back(key, std::move(v));
                skip_ws();
                if (peek() == ',') { ++i; continue; }
                if (peek() == '}') { ++i; return true; }
                *err = "bad tuple separator";
                return false;
            }
        }
        if (c == '[')
        {
            out->kind = MiValue::Kind::List;
            ++i;
            skip_ws();
            if (peek() == ']') { ++i; return true; }
            while (true)
            {
                MiValue v;
                if (!parse_list_item(&v, err)) return false;
                out->list.push_back(std::move(v));
                skip_ws();
                if (peek() == ',') { ++i; continue; }
                if (peek() == ']') { ++i; return true; }
                *err = "bad list separator";
                return false;
            }
        }
        // 裸标识
        out->kind = MiValue::Kind::Const;
        while (!eof())
        {
            const char ch = peek();
            if (ch == ',' || ch == '}' || ch == ']' || ch == ' ' || ch == '\t') break;
            out->str += get();
        }
        return true;
    }
};
}  // namespace

bool MiRecord::parse(const std::string& line, std::string* error)
{
    raw = line;
    token.clear();
    type = 0;
    cls.clear();
    payload = MiValue{};
    stream.clear();

    Parser p(line);
    while (!p.eof() && std::isdigit(static_cast<unsigned char>(p.peek())))
    {
        token += p.get();
    }
    if (p.eof())
    {
        if (error != nullptr) *error = "empty mi line";
        return false;
    }

    type = p.get();
    switch (type)
    {
        case '^':
        case '*':
        case '=':
        case '+':
            break;
        case '~':
        case '@':
        case '&':
            while (!p.eof()) stream += p.get();
            if (!stream.empty() && stream[0] == '"')
            {
                std::string text;
                Parser sp(stream);
                std::string err;
                if (sp.parse_string(&text, &err))
                {
                    stream = text;
                }
            }
            return true;
        default:
            if (error != nullptr) *error = "unknown mi record type";
            return false;
    }

    while (!p.eof())
    {
        const char c = p.peek();
        if (c == ',' || c == ' ') break;
        cls += p.get();
    }

    p.skip_ws();
    if (!p.eof() && p.peek() == ',')
    {
        ++p.i;
    }

    if (p.eof()) return true;

    // 顶层结果列表：key=value,key=value,...
    if (payload.kind == MiValue::Kind::Const && payload.str.empty())
    {
        payload.kind = MiValue::Kind::Tuple;
    }
    p.skip_ws();
    while (!p.eof())
    {
        std::string key;
        while (!p.eof() && p.peek() != '=')
        {
            key += p.get();
        }
        if (p.eof())
        {
            if (error != nullptr) *error = "result key without '='";
            return false;
        }
        ++p.i;
        MiValue v;
        if (!p.parse_value(&v, error)) return false;
        payload.tuple.emplace_back(key, std::move(v));
        p.skip_ws();
        if (!p.eof() && p.peek() == ',') { ++p.i; continue; }
        if (!p.eof())
        {
            // 少数 gdb 版本在结果后跟空白/杂项，忽略
            while (!p.eof()) ++p.i;
        }
    }
    return true;
}
}  // namespace xh::debug
