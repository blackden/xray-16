//////////////////////////////////////////////////////////////////////////
// string_table.h: таблица строк, используемых в игре
//////////////////////////////////////////////////////////////////////////

#pragma once

#include "xrCommon/xr_map.h"
#include "xrCore/xrstring.h"
#include "xrCore/xr_token.h"

#include <mutex>
#include <utility>

using STRING_ID = shared_str;
using STRING_VALUE = shared_str;

using STRING_TABLE_MAP = xr_map<STRING_ID, STRING_VALUE>;

struct STRING_TABLE_DATA
{
    shared_str m_fontPrefix;
    shared_str m_sLanguage;
    shared_str m_sCurrency;
    STRING_TABLE_MAP m_StringTable;
};

class CStringTable final
{
public:
    void Init();
    static void Destroy();

    [[nodiscard]]
    static STRING_ID ResolvePlatformStringId(const STRING_ID& str_id, bool is_apple);

    [[nodiscard]]
    STRING_VALUE translate(const STRING_ID& str_id) const;

    [[nodiscard]]
    STRING_VALUE translate(const STRING_ID& str_id,
                           const STRING_ID& str_id2) const; // returns str_id if no translation found

    bool translate(const STRING_ID& str_id, STRING_VALUE& out) const;

    [[nodiscard]]
    bool has_translation(const STRING_ID& str_id) const;

    [[nodiscard]]
    STRING_VALUE translate_for_platform(const STRING_ID& str_id, bool is_apple) const;

    [[nodiscard]]
    STRING_VALUE translate_for_platform(const STRING_ID& str_id, const STRING_ID& str_id2, bool is_apple) const;

    bool translate_for_platform(const STRING_ID& str_id, STRING_VALUE& out, bool is_apple) const;

    [[nodiscard]]
    bool has_translation_for_platform(const STRING_ID& str_id, bool is_apple) const;

    void rescan();

    void ReloadLanguage();

    shared_str GetCurrentLanguage() const;
    shared_str GetCurrentFontPrefix() const;
    shared_str GetCurrency() const;
    xr_token* GetLanguagesToken() const;

    static u32 LanguageID;
    static string32 LanguageIDInLTX;

private:
    void LoadFileEntries(pcstr xml_file, xr_vector<std::pair<STRING_ID, STRING_VALUE>>& out_entries) const;
    STRING_TABLE_MAP::const_iterator FindTranslation(const STRING_ID& str_id, bool is_apple) const;
    void FillLanguageToken();
    void SetLanguage();
    static STRING_VALUE ParseLine(pcstr str);

    static std::mutex pDataMutex;
    static xr_unique_ptr<STRING_TABLE_DATA> pData;
    static xr_vector<xr_token> languagesToken;
};

CStringTable& StringTable();
