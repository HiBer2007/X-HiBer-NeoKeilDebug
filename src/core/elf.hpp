#ifndef XH_DEBUG_ELF_HPP
#define XH_DEBUG_ELF_HPP

#include <cstdint>
#include <map>
#include <string>

namespace xh::debug
{
struct ElfSymbol
{
    uint32_t addr = 0;
    uint32_t size = 0;
    uint8_t info = 0;
};

/// 解析 ELF 的 .symtab/.dynsym，拿到全局/静态符号的地址与大小（32 位小端，够 Cortex-M 用）
bool LoadElfSymbols(const std::string& path, std::map<std::string, ElfSymbol>* out,
                    std::string* error);
}  // namespace xh::debug

#endif
