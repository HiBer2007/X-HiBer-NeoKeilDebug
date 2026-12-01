#ifndef XH_DEBUG_ASSETS_HPP
#define XH_DEBUG_ASSETS_HPP

#include <cstddef>

namespace xh::debug::assets
{
struct Asset
{
    const char* path;      // 以 / 开头
    const unsigned char* data;
    size_t len;
    const char* mime;
};

extern const Asset kAssets[];
extern const size_t kAssetCount;
}  // namespace xh::debug::assets

#endif
