#pragma once
#ifndef xr_iniH
#define xr_iniH

#include "core/fastdelegate.h"
#include "core/xrstring.h"
#include "core/_flags.h"
#include "math/_color.h"
#include "math/_vector2.h"
#include "math/_vector3d.h"
#include "math/_vector4.h"
#include "core/clsid.h"
#include "xrCommon/xr_vector.h"

constexpr pcstr OPENXRAY_INI_SECTION = "openxray";

// refs
class CInifile;
struct xr_token;
class IReader;

class CInifile
{
public:
    struct Item
    {
        shared_str first;
        shared_str second;
        // #ifdef DEBUG
        //  shared_str comment;
        // #endif
        Item()
            : first(nullptr), second(nullptr)
        // #ifdef DEBUG
        //  , comment(0)
        // #endif
        {};
    };

    using Items = xr_vector<Item>;

    struct Sect
    {
        shared_str Name;
        Items Data;

        bool line_exist(pcstr line, pcstr* value = nullptr);
    };

    using Root = xr_vector<Sect*>;

    using allow_include_func_t = fastdelegate::FastDelegate1<pcstr, bool>;

    static CInifile* Create(pcstr fileName, bool readOnly = true);
    static void Destroy(CInifile*);
    static bool isBool(pcstr str)
    {
        return xr_strcmp(str, "on") == 0 || xr_strcmp(str, "yes") == 0 || xr_strcmp(str, "true") == 0 ||
               xr_strcmp(str, "1") == 0;
    }

private:
    enum
    {
        eSaveAtEnd = 1 << 0,
        eReadOnly = 1 << 1,
        eOverrideNames = 1 << 2,
    };
    Flags8 m_flags;
    string_path m_file_name;
    Root DATA;
    xr_vector<xr_string> m_includes;

    bool Load(IReader* F, pcstr path, allow_include_func_t allow_include_func = nullptr, bool fatal = true,
              u32 include_depth = 0);
    const Sect* find_section(pcstr S) const noexcept;

public:
    CInifile() noexcept;
    CInifile(IReader* F, pcstr path = nullptr, allow_include_func_t allow_include_func = nullptr);

    CInifile(pcstr fileName, bool readOnly = true, bool loadAtStart = true, bool saveAtEnd = true, u32 sect_count = 0,
             allow_include_func_t allow_include_func = nullptr);

    static bool TryParse(IReader* F, CInifile& out, allow_include_func_t allow_include_func = nullptr,
                         pcstr path = nullptr);

    virtual ~CInifile();
    bool save_as(pcstr new_fname = nullptr);
    void save_as(IWriter& writer, bool bcheck = false) const;
    void save_at_end(bool b) noexcept { m_flags.set(eSaveAtEnd, b); }
    void set_readonly(bool b) noexcept { m_flags.set(eReadOnly, b); }
    void set_override_names(bool b) noexcept { m_flags.set(eOverrideNames, b); }
    pcstr fname() const noexcept { return m_file_name; }
    Sect& r_section(pcstr S) const;
    Sect& r_section(const shared_str& S) const;
    bool line_exist(pcstr S, pcstr L) const;
    bool line_exist(const shared_str& S, const shared_str& L) const;
    u32 line_count(pcstr S) const;
    u32 line_count(const shared_str& S) const;
    u32 section_count() const;
    bool section_exist(pcstr S) const;
    bool section_exist(const shared_str& S) const;
    Root& sections() { return DATA; }
    Root const& sections() const { return DATA; }

    // Generic reading templated functions
    template <typename T> T read(pcstr section, pcstr line) const;

    template <typename T> T read(const shared_str& section, pcstr line) const { return read<T>(section.c_str(), line); }

    template <typename T> bool try_read(T& outValue, pcstr section, pcstr line) const;

    template <typename T> bool try_read(T& outValue, const shared_str& section, pcstr line) const
    {
        return try_read<T>(outValue, section.c_str(), line);
    }

    // Returns value if it exist, or returns default value
    template <typename T> T read_if_exists(pcstr section, pcstr line, T defaultValue) const
    {
        if (line_exist(section, line))
        {
            return read<T>(section, line);
        }
        return defaultValue;
    }

    template <typename T> T read_if_exists(const shared_str& section, pcstr line, T defaultValue) const
    {
        return read_if_exists<T>(section.c_str(), line, defaultValue);
    }

    // Returns true if value is exist and assigns it or returns false
    template <typename T> bool read_if_exists(T& outValue, pcstr section, pcstr line) const
    {
        if (line_exist(section, line))
        {
            outValue = read<T>(section, line);
            return true;
        }
        return false;
    }

    template <typename T> bool read_if_exists(T& outValue, const shared_str& section, pcstr line) const
    {
        return read_if_exists(outValue, section.c_str(), line);
    }

    // Returns true if value or fallback value exist, crashes otherwise
    template <typename T>
    bool read_if_exists(T& outValue, pcstr section, pcstr line, pcstr line2, bool at_least_one = false) const
    {
        if (line_exist(section, line))
        {
            outValue = read<T>(section, line);
            return true;
        }
        if (line_exist(section, line2))
        {
            outValue = read<T>(section, line2);
            return true;
        }
        if (at_least_one)
            outValue = read<T>(section, line); // provoke crash
        return false;
    }

    template <typename T>
    bool read_if_exists(T& outValue, const shared_str& section, pcstr line, pcstr line2,
                        bool at_least_one = false) const
    {
        return read_if_exists(outValue, section.c_str(), line, line2, at_least_one);
    }

    template <typename T> bool try_read_if_exists(T& outValue, pcstr section, pcstr line) const
    {
        if (line_exist(section, line))
        {
            return try_read<T>(outValue, section, line);
        }
        return false;
    }

    template <typename T> bool try_read_if_exists(T& outValue, const shared_str& section, pcstr line) const
    {
        return try_read_if_exists(outValue, section.c_str(), line);
    }

    // Generic reading functions
    CLASS_ID r_clsid(pcstr S, pcstr L) const;
    CLASS_ID r_clsid(const shared_str& S, pcstr L) const { return r_clsid(S.c_str(), L); }
    pcstr r_string(pcstr S, pcstr L) const;                                               // Left quotes in place
    pcstr r_string(const shared_str& S, pcstr L) const { return r_string(S.c_str(), L); } // Left quotes in place
    shared_str r_string_wb(pcstr S, pcstr L) const;                                       // Remove quotes
    shared_str r_string_wb(const shared_str& S, pcstr L) const { return r_string_wb(S.c_str(), L); } // Remove quotes
    u8 r_u8(pcstr S, pcstr L) const;
    u8 r_u8(const shared_str& S, pcstr L) const { return r_u8(S.c_str(), L); }
    u16 r_u16(pcstr S, pcstr L) const;
    u16 r_u16(const shared_str& S, pcstr L) const { return r_u16(S.c_str(), L); }
    u32 r_u32(pcstr S, pcstr L) const;
    u32 r_u32(const shared_str& S, pcstr L) const { return r_u32(S.c_str(), L); }
    u64 r_u64(pcstr S, pcstr L) const;
    s8 r_s8(pcstr S, pcstr L) const;
    s8 r_s8(const shared_str& S, pcstr L) const { return r_s8(S.c_str(), L); }
    s16 r_s16(pcstr S, pcstr L) const;
    s16 r_s16(const shared_str& S, pcstr L) const { return r_s16(S.c_str(), L); }
    s32 r_s32(pcstr S, pcstr L) const;
    s32 r_s32(const shared_str& S, pcstr L) const { return r_s32(S.c_str(), L); }
    s64 r_s64(pcstr S, pcstr L) const;
    float r_float(pcstr S, pcstr L) const;
    float r_float(const shared_str& S, pcstr L) const { return r_float(S.c_str(), L); }
    Fcolor r_fcolor(pcstr S, pcstr L) const;
    Fcolor r_fcolor(const shared_str& S, pcstr L) const { return r_fcolor(S.c_str(), L); }
    u32 r_color(pcstr S, pcstr L) const;
    u32 r_color(const shared_str& S, pcstr L) const { return r_color(S.c_str(), L); }
    Ivector2 r_ivector2(pcstr S, pcstr L) const;
    Ivector2 r_ivector2(const shared_str& S, pcstr L) const { return r_ivector2(S.c_str(), L); }
    Ivector3 r_ivector3(pcstr S, pcstr L) const;
    Ivector3 r_ivector3(const shared_str& S, pcstr L) const { return r_ivector3(S.c_str(), L); }
    Ivector4 r_ivector4(pcstr S, pcstr L) const;
    Ivector4 r_ivector4(const shared_str& S, pcstr L) const { return r_ivector4(S.c_str(), L); }
    Fvector2 r_fvector2(pcstr S, pcstr L) const;
    Fvector2 r_fvector2(const shared_str& S, pcstr L) const { return r_fvector2(S.c_str(), L); }
    Fvector3 r_fvector3(pcstr S, pcstr L) const;
    Fvector3 r_fvector3(const shared_str& S, pcstr L) const { return r_fvector3(S.c_str(), L); }
    Fvector4 r_fvector4(pcstr S, pcstr L) const;
    Fvector4 r_fvector4(const shared_str& S, pcstr L) const { return r_fvector4(S.c_str(), L); }
    bool r_bool(pcstr S, pcstr L) const;
    bool r_bool(const shared_str& S, pcstr L) const { return r_bool(S.c_str(), L); }
    int r_token(pcstr S, pcstr L, const xr_token* token_list) const;
    bool r_line(pcstr S, int L, pcstr* N, pcstr* V) const;
    bool r_line(const shared_str& S, int L, pcstr* N, pcstr* V) const;

    void w_include(pcstr include);
    void w_string(pcstr S, pcstr L, pcstr V, pcstr comment = nullptr);
    void w_u8(pcstr S, pcstr L, u8 V, pcstr comment = nullptr);
    void w_u16(pcstr S, pcstr L, u16 V, pcstr comment = nullptr);
    void w_u32(pcstr S, pcstr L, u32 V, pcstr comment = nullptr);
    void w_u64(pcstr S, pcstr L, u64 V, pcstr comment = nullptr);
    void w_s64(pcstr S, pcstr L, s64 V, pcstr comment = nullptr);
    void w_s8(pcstr S, pcstr L, s8 V, pcstr comment = nullptr);
    void w_s16(pcstr S, pcstr L, s16 V, pcstr comment = nullptr);
    void w_s32(pcstr S, pcstr L, s32 V, pcstr comment = nullptr);
    void w_float(pcstr S, pcstr L, float V, pcstr comment = nullptr);
    void w_fcolor(pcstr S, pcstr L, const Fcolor& V, pcstr comment = nullptr);
    void w_color(pcstr S, pcstr L, u32 V, pcstr comment = nullptr);
    void w_ivector2(pcstr S, pcstr L, const Ivector2& V, pcstr comment = nullptr);
    void w_ivector3(pcstr S, pcstr L, const Ivector3& V, pcstr comment = nullptr);
    void w_ivector4(pcstr S, pcstr L, const Ivector4& V, pcstr comment = nullptr);
    void w_fvector2(pcstr S, pcstr L, const Fvector2& V, pcstr comment = nullptr);
    void w_fvector3(pcstr S, pcstr L, const Fvector3& V, pcstr comment = nullptr);
    void w_fvector4(pcstr S, pcstr L, const Fvector4& V, pcstr comment = nullptr);
    void w_bool(pcstr S, pcstr L, bool V, pcstr comment = nullptr);

    void remove_line(pcstr S, pcstr L);
    void remove_include(pcstr include);
};

#define READ_IF_EXISTS(ltx, method, section, name, default_value)                                                      \
    (((ltx)->line_exist(section, name)) ? ((ltx)->method(section, name)) : (default_value))

// Main configuration file
extern CInifile const* pSettings;
extern CInifile const* pSettingsOpenXRay;

#endif //__XR_INI_H__
