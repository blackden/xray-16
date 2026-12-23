#pragma once

// Observe xrCore's real strict UTF-8 decoder (DecodeUTF8 inside StringFromUTF8) from a test.
// StringFromUTF8 narrows every decoded code point through the locale's ctype<wchar_t>; the probe
// facet maps each code point to one byte "signature":
//   ASCII -> itself, U+FFFD -> '?', anything else -> 0x80 + cp % 0x7F (never ASCII, never '?').
// Comparing signatures shows whether two decoders produced the same code point sequence.

#include <locale>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "core/Text/StringConversion.hpp"

namespace xr_test
{
inline char ProbeSignature(char32_t cp)
{
    if (cp < 0x80)
        return static_cast<char>(cp);
    if (cp == 0xFFFD)
        return '?';
    return static_cast<char>(0x80 + cp % 0x7F);
}

class ProbeCtype final : public std::ctype<wchar_t>
{
public:
    explicit ProbeCtype(std::size_t refs = 0) : std::ctype<wchar_t>(refs) {}

protected:
    char do_narrow(wchar_t wc, char /*dfault*/) const override
    {
        return ProbeSignature(static_cast<char32_t>(static_cast<std::make_unsigned_t<wchar_t>>(wc)));
    }
    const wchar_t* do_narrow(const wchar_t* lo, const wchar_t* hi, char dfault, char* dest) const override
    {
        for (; lo != hi; ++lo, ++dest)
            *dest = do_narrow(*lo, dfault);
        return hi;
    }
};

inline const std::locale& ProbeLocale()
{
    static const std::locale locale(std::locale::classic(), new ProbeCtype());
    return locale;
}

// Signature of what xrCore's StringFromUTF8 decodes from `utf8`.
inline std::string RealDecodeSignature(const char* utf8)
{
    const xr_string s = StringFromUTF8(utf8, ProbeLocale());
    return std::string(s.data(), s.size());
}

inline std::string SignatureOf(const std::vector<char32_t>& cps)
{
    std::string out;
    for (const char32_t cp : cps)
        out += ProbeSignature(cp);
    return out;
}
} // namespace xr_test
