#pragma once

// iconv as an independent oracle for CP1251 <-> UTF-8 (POSIX: glibc on Linux, libiconv on macOS).

#include <iconv.h>

#include <string>
#include <string_view>

namespace xr_test
{
inline bool IconvAvailable(const char* to, const char* from)
{
    const iconv_t cd = iconv_open(to, from);
    if (cd == reinterpret_cast<iconv_t>(-1))
        return false;
    iconv_close(cd);
    return true;
}

// Converts the whole input; false when iconv is unavailable or rejects any byte (e.g. CP1251 0x98).
inline bool IconvConvert(const char* to, const char* from, std::string_view in, std::string& out)
{
    out.clear();
    const iconv_t cd = iconv_open(to, from);
    if (cd == reinterpret_cast<iconv_t>(-1))
        return false;

    std::string src(in);
    std::string dst(in.size() * 4 + 8, '\0');
    char* inp = src.data();
    char* outp = dst.data();
    size_t inleft = src.size();
    size_t outleft = dst.size();
    const size_t r = iconv(cd, &inp, &inleft, &outp, &outleft);
    iconv_close(cd);
    if (r == static_cast<size_t>(-1) || inleft != 0)
        return false;
    out.assign(dst.data(), dst.size() - outleft);
    return true;
}

// First code point of a UTF-8 string (input is well-formed by construction), 0 when empty.
inline char32_t FirstCodePoint(std::string_view s)
{
    if (s.empty())
        return 0;
    const auto b = [&s](size_t i) { return static_cast<char32_t>(static_cast<unsigned char>(s[i])); };
    const char32_t lead = b(0);
    if (lead < 0x80)
        return lead;
    if ((lead & 0xE0) == 0xC0 && s.size() >= 2)
        return ((lead & 0x1F) << 6) | (b(1) & 0x3F);
    if ((lead & 0xF0) == 0xE0 && s.size() >= 3)
        return ((lead & 0x0F) << 12) | ((b(1) & 0x3F) << 6) | (b(2) & 0x3F);
    if ((lead & 0xF8) == 0xF0 && s.size() >= 4)
        return ((lead & 0x07) << 18) | ((b(1) & 0x3F) << 12) | ((b(2) & 0x3F) << 6) | (b(3) & 0x3F);
    return 0xFFFD;
}
} // namespace xr_test
