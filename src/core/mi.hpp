#ifndef XH_DEBUG_MI_HPP
#define XH_DEBUG_MI_HPP

#include <string>
#include <utility>
#include <vector>

#include "json.hpp"

namespace xh::debug
{
/** GDB/MI 值：字符串 / 元组 {...} / 列表 [...] / 裸标识（如 stopped） */
struct MiValue
{
    enum class Kind
    {
        Const,
        String,
        Tuple,
        List
    };

    Kind kind = Kind::Const;
    std::string str;  // String 的内容 / Const 的原文
    std::vector<std::pair<std::string, MiValue>> tuple;
    std::vector<MiValue> list;

    bool is_string() const { return kind == Kind::String; }
    bool is_tuple() const { return kind == Kind::Tuple; }
    bool is_list() const { return kind == Kind::List; }

    const MiValue* find(const std::string& key) const
    {
        for (const auto& kv : tuple)
        {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    std::string as_string(const std::string& def = "") const
    {
        return kind == Kind::String ? str : (kind == Kind::Const ? str : def);
    }

    Json to_json() const
    {
        switch (kind)
        {
            case Kind::String: return Json(str);
            case Kind::Const: return Json(str);
            case Kind::List:
            {
                Json arr = Json::Array();
                for (const auto& v : list) arr.push_back(v.to_json());
                return arr;
            }
            case Kind::Tuple:
            {
                Json obj = Json::Object();
                for (const auto& kv : tuple) obj[kv.first] = kv.second.to_json();
                return obj;
            }
        }
        return Json();
    }
};

/** 一条 MI 输出记录 */
struct MiRecord
{
    std::string token;
    char type = 0;  // '^' 结果, '*' 异步, '=' 通知, '+' 状态, '~' console, '@' target, '&' log
    std::string cls;  // done / running / stopped / error / connected / ...
    MiValue payload;
    std::string stream;  // ~ / @ / & 的文本
    std::string raw;

    bool is_result() const { return type == '^'; }
    bool is_async() const { return type == '*' || type == '=' || type == '+'; }
    bool is_stream() const { return type == '~' || type == '@' || type == '&'; }
    bool is_error() const { return is_result() && cls == "error"; }

    /// 解析一行（去行尾）。返回 false 表示无法识别（普通 gdb console 输出）。
    bool parse(const std::string& line, std::string* error = nullptr);
};
}  // namespace xh::debug

#endif
