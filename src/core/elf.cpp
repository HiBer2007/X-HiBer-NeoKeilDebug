#include "elf.hpp"

#include <cstring>
#include <fstream>
#include <vector>

namespace xh::debug
{
namespace
{
struct Elf32Ehdr
{
    unsigned char e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint32_t e_entry;
    uint32_t e_phoff;
    uint32_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
};

struct Elf32Shdr
{
    uint32_t sh_name;
    uint32_t sh_type;
    uint32_t sh_flags;
    uint32_t sh_addr;
    uint32_t sh_offset;
    uint32_t sh_size;
    uint32_t sh_link;
    uint32_t sh_info;
    uint32_t sh_addralign;
    uint32_t sh_entsize;
};

struct Elf32Sym
{
    uint32_t st_name;
    uint32_t st_value;
    uint32_t st_size;
    uint8_t st_info;
    uint8_t st_other;
    uint16_t st_shndx;
};
}  // namespace

bool LoadElfSymbols(const std::string& path, std::map<std::string, ElfSymbol>* out,
                    std::string* error)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        if (error != nullptr) *error = "无法打开 ELF: " + path;
        return false;
    }
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
    if (data.size() < sizeof(Elf32Ehdr) || std::memcmp(data.data(), "\x7f" "ELF", 4) != 0 ||
        data[4] != 1 || data[5] != 1)
    {
        if (error != nullptr) *error = "不是 32 位小端 ELF";
        return false;
    }
    Elf32Ehdr eh{};
    std::memcpy(&eh, data.data(), sizeof(eh));
    if (eh.e_shoff == 0 || eh.e_shnum == 0 || eh.e_shentsize < sizeof(Elf32Shdr))
    {
        if (error != nullptr) *error = "ELF 没有节表";
        return false;
    }

    std::vector<Elf32Shdr> shdrs(eh.e_shnum);
    for (uint16_t i = 0; i < eh.e_shnum; ++i)
    {
        const size_t off = eh.e_shoff + static_cast<size_t>(i) * eh.e_shentsize;
        if (off + sizeof(Elf32Shdr) > data.size()) break;
        std::memcpy(&shdrs[i], data.data() + off, sizeof(Elf32Shdr));
    }

    for (uint16_t i = 0; i < eh.e_shnum; ++i)
    {
        const Elf32Shdr& sh = shdrs[i];
        if (sh.sh_type != 2 /*SHT_SYMTAB*/ && sh.sh_type != 11 /*SHT_DYNSYM*/) continue;
        if (sh.sh_entsize < sizeof(Elf32Sym) || sh.sh_link >= shdrs.size()) continue;
        const Elf32Shdr& strtab = shdrs[sh.sh_link];
        if (sh.sh_offset + sh.sh_size > data.size() ||
            strtab.sh_offset + strtab.sh_size > data.size())
            continue;

        const size_t count = sh.sh_size / sh.sh_entsize;
        for (size_t k = 0; k < count; ++k)
        {
            Elf32Sym sym{};
            std::memcpy(&sym, data.data() + sh.sh_offset + k * sh.sh_entsize, sizeof(sym));
            if (sym.st_name == 0 || sym.st_value == 0) continue;
            const size_t name_off = strtab.sh_offset + sym.st_name;
            if (name_off >= strtab.sh_offset + strtab.sh_size) continue;
            const char* name = reinterpret_cast<const char*>(data.data() + name_off);
            const size_t max_len = strtab.sh_offset + strtab.sh_size - name_off;
            size_t nlen = 0;
            while (nlen < max_len && name[nlen] != 0) ++nlen;
            if (nlen >= max_len) continue;
            ElfSymbol s;
            s.addr = sym.st_value;
            s.size = sym.st_size;
            s.info = sym.st_info;
            (*out)[name] = s;
        }
        if (sh.sh_type == 2) break;  // 优先 .symtab
    }
    if (out->empty())
    {
        if (error != nullptr) *error = "ELF 中没有符号";
        return false;
    }
    return true;
}
}  // namespace xh::debug
