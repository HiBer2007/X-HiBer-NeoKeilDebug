# 把 src/web 下的静态资源转成 C++ 数组，供单文件 EXE 内置
# 用法：cmake -DWEB_DIR=<dir> -DOUT=<file> -P embed_assets.cmake
file(GLOB files RELATIVE "${WEB_DIR}" "${WEB_DIR}/*")

set(out "// 由 cmake/embed_assets.cmake 自动生成，勿手改\n#include \"core/assets.hpp\"\n\n")
set(decl "")
set(entries "")
set(index 0)

foreach(f ${files})
    file(READ "${WEB_DIR}/${f}" hex HEX)
    string(LENGTH "${hex}" hlen)
    math(EXPR blen "${hlen} / 2")

    string(REGEX REPLACE "(..)" "0x\\1," bytes "${hex}")
    if(blen EQUAL 0)
        set(bytes "")
    endif()

    set(name "asset_${index}")
    string(APPEND decl "static const unsigned char ${name}[] = {${bytes}};\n")

    set(ext "${f}")
    string(REGEX REPLACE ".*\\." "" ext "${ext}")
    if(ext STREQUAL "html")
        set(mime "text/html; charset=utf-8")
    elseif(ext STREQUAL "js")
        set(mime "application/javascript; charset=utf-8")
    elseif(ext STREQUAL "css")
        set(mime "text/css; charset=utf-8")
    elseif(ext STREQUAL "json")
        set(mime "application/json")
    elseif(ext STREQUAL "svg")
        set(mime "image/svg+xml")
    elseif(ext STREQUAL "png")
        set(mime "image/png")
    elseif(ext STREQUAL "ico")
        set(mime "image/x-icon")
    else()
        set(mime "application/octet-stream")
    endif()

    string(APPEND entries "    {\"/${f}\", ${name}, ${blen}, \"${mime}\"},\n")
    math(EXPR index "${index} + 1")
endforeach()

string(APPEND out "${decl}\nnamespace xh::debug::assets\n{\nconst Asset kAssets[] = {\n${entries}};\nconst size_t kAssetCount = sizeof(kAssets) / sizeof(kAssets[0]);\n}  // namespace xh::debug::assets\n")

file(WRITE "${OUT}" "${out}")
