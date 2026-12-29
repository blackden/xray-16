#include "stdafx.h"
#include "xrEngine/StringTable/StringTable.h"

#include "xr_level_controller.h"

#include "core/Text/StringConversion.hpp"
#include "xrCore/XML/XMLDocument.hpp"
#include "xrCore/Threading/ParallelForEach.hpp"

#include <algorithm>

constexpr pcstr OPENXRAY_XML = "openxray.xml";

namespace
{
#ifdef XR_PLATFORM_APPLE
constexpr bool kIsApplePlatform = true;
#else
constexpr bool kIsApplePlatform = false;
#endif

struct ParsedStringFile
{
    string_path filename{};
    bool is_overlay{false};
    xr_vector<std::pair<STRING_ID, STRING_VALUE>> entries;
};
} // namespace

CStringTable& StringTable()
{
    static CStringTable string_table;
    return string_table;
}

std::mutex CStringTable::pDataMutex;
xr_unique_ptr<STRING_TABLE_DATA> CStringTable::pData{};
u32 CStringTable::LanguageID = std::numeric_limits<u32>::max();
string32 CStringTable::LanguageIDInLTX{};
xr_vector<xr_token> CStringTable::languagesToken;

void CStringTable::Destroy()
{
    pData.reset(nullptr);

    for (auto& token : languagesToken)
    {
        auto tokenName = const_cast<char*>(token.name);
        xr_free(tokenName);
    }

    languagesToken.clear();
}

void CStringTable::rescan()
{
    if (!pData)
    {
        Destroy();
        Init();
    }
}

void CStringTable::Init()
{
    if (pData)
        return;

    ZoneScoped;

    pData = xr_make_unique<STRING_TABLE_DATA>();

    FillLanguageToken();
    SetLanguage();

    FS_FileSet fset;
    string_path files_mask;
    xr_sprintf(files_mask, "text" DELIMITER "%s" DELIMITER "*.xml", pData->m_sLanguage.c_str());
    FS.file_list(fset, "$game_config$", FS_ListFiles, files_mask);

    xr_vector<ParsedStringFile> files;
    files.reserve(fset.size());
    for (const FS_File& it : fset)
    {
        ParsedStringFile file;
        string_path fn, ext;
        _splitpath(it.name.c_str(), nullptr, nullptr, fn, ext);
        xr_strcat(fn, ext);
        xr_strcpy(file.filename, fn);
        file.is_overlay = (0 == xr_stricmp(file.filename, OPENXRAY_XML));
        files.push_back(std::move(file));
    }

    // Partition deterministically so base/vanilla string tables merge in lexicographical
    // order first and `openxray.xml` always merges last ('o' < 'u' would otherwise invert).
    std::stable_partition(files.begin(), files.end(), [](const ParsedStringFile& file) { return !file.is_overlay; });

    if (!files.empty())
    {
        xr_parallel_for_each(files, [this](ParsedStringFile& file) { LoadFileEntries(file.filename, file.entries); });
    }

    {
        std::lock_guard guard{pDataMutex};
        for (const auto& file : files)
        {
            for (const auto& [id, val] : file.entries)
            {
                auto [it, inserted] = pData->m_StringTable.emplace(id, val);
                if (!inserted)
                {
#ifndef MASTER_GOLD
                    if (!file.is_overlay)
                        Msg("~ duplicate string table id [%s]", id.c_str());
#endif
                    it->second = val;
                }
            }
        }
    }

    if (!translate("st_currency", pData->m_sCurrency) && !translate("ui_st_money_descr", pData->m_sCurrency) && // OGSR
        !translate("ui_st_money_regional", pData->m_sCurrency)) // xp-dev
    {
        pData->m_sCurrency =
            pSettingsOpenXRay ? pSettingsOpenXRay->read_if_exists<pcstr>("gameplay", "currency", "RU") : "RU";
    }

#ifndef MASTER_GOLD
    Msg("StringTable: loaded %d files", fset.size());
#endif
}

void CStringTable::FillLanguageToken()
{
    ZoneScoped;

    languagesToken.clear();

    string_path path;
    FS.update_path(path, _game_config_, "text" DELIMITER);
    auto languages = FS.file_list_open(path, FS_ListFolders | FS_RootOnly);

    const bool localizationPresent = languages != nullptr;

    // We must warn about lack of localization
    // However we can work without it
    VERIFY(localizationPresent);
    if (localizationPresent)
    {
        int i = 0;
        for (const auto& language : *languages)
        {
            const auto pos = strchr(language, _DELIMITER);
            *pos = '\0'; // we don't need that backslash in the end

            // Skip map_desc folder
            if (0 == xr_strcmp(language, "map_desc"))
                continue;

            bool shouldSkip = false;

            // Open current language folder
            string_path folder;
            strconcat(sizeof(folder), folder, path, language, DELIMITER);
            auto files = FS.file_list_open(folder, FS_ListFiles | FS_RootOnly);

            // Skip empty folder
            if (!files || files->empty())
                shouldSkip = true;

            // Skip folder with only openxray.xml file in it
            // It's important to have 'else if' instead of simple 'if'
            else if (files->size() == 1 && xr_strcmp(files->at(0), OPENXRAY_XML) == 0)
                shouldSkip = true;

            // Don't forget to close opened folder
            FS.file_list_close(files);

            if (shouldSkip)
                continue;

            // Finally, we can add language
            languagesToken.emplace_back(xr_strdup(language), i++); // It's important to have postfix increment!
        }
        FS.file_list_close(languages);
    }

    languagesToken.emplace_back(nullptr, -1);
}

void CStringTable::SetLanguage()
{
    cpcstr defined_language = pSettings->r_string("string_table", "language");
    cpcstr defined_prefix = pSettings->r_string("string_table", "font_prefix");

    // Before introducing a console command to change the language,
    // mods used to change localization.ltx. We detect that
    // by saving the last value in LanguageIDInLTX
    if (LanguageID != std::numeric_limits<u32>::max() && xr_strcmp(LanguageIDInLTX, defined_language) == 0)
    {
        pData->m_sLanguage = languagesToken.at(LanguageID).name;

        if (0 == xr_strcmp(pData->m_sLanguage, defined_language))
            pData->m_fontPrefix = defined_prefix;
        else
        {
            pData->m_fontPrefix = nullptr;

            constexpr std::tuple<pcstr, pcstr> known_prefixes[] = {
                {"fra", "_west"}, {"ger", "_west"}, {"ita", "_west"},
                {"spa", "_west"}, {"pol", "_cent"}, {"cze", "_cent"},
            };
            for (const auto& [language, prefix] : known_prefixes)
            {
                if (0 == xr_strcmp(pData->m_sLanguage, language))
                    pData->m_fontPrefix = prefix;
            }
        }
    }
    else
    {
        pData->m_sLanguage = defined_language;
        pData->m_fontPrefix = defined_prefix;

        const auto it = std::find_if(languagesToken.begin(), languagesToken.end(), [](const xr_token& token)
                                     { return token.name && token.name == pData->m_sLanguage; });

        R_ASSERT3(it != languagesToken.end(), "Check localization.ltx! Current language: ", pData->m_sLanguage.c_str());
        if (it != languagesToken.end())
            LanguageID = it->id;
    }
    xr_strcpy(LanguageIDInLTX, defined_language);
}

shared_str CStringTable::GetCurrentLanguage() const
{
    return pData ? pData->m_sLanguage : nullptr;
}

shared_str CStringTable::GetCurrentFontPrefix() const
{
    return pData ? pData->m_fontPrefix : nullptr;
}

shared_str CStringTable::GetCurrency() const
{
    return pData ? pData->m_sCurrency : "RU";
}

xr_token* CStringTable::GetLanguagesToken() const
{
    return languagesToken.data();
}

void CStringTable::LoadFileEntries(pcstr xml_file_full,
                                   xr_vector<std::pair<STRING_ID, STRING_VALUE>>& out_entries) const
{
    ZoneScoped;

    XMLDocument uiXml;
    string_path _s;
    strconcat(sizeof(_s), _s, "text" DELIMITER, pData->m_sLanguage.c_str());

    uiXml.Load(CONFIG_PATH, _s, xml_file_full);

    // общий список всех записей таблицы в файле
    const size_t string_num = uiXml.GetNodesNum(uiXml.GetRoot(), "string");
    out_entries.reserve(string_num);

    for (size_t i = 0; i < string_num; ++i)
    {
        LPCSTR string_name = uiXml.ReadAttrib(uiXml.GetRoot(), "string", i, "id", NULL);
        LPCSTR string_text = uiXml.Read(uiXml.GetRoot(), "string:text", i, NULL);

        if (!string_name || !string_text)
        {
#ifndef MASTER_GOLD
            if (!string_text)
            {
                Msg("! [%s] string table entry[%s] doesn't have a translation (no 'text' tag)", xml_file_full,
                    string_name ? string_name : "<null>");
            }
#endif
            continue;
        }

        const xr_string normalized = NormalizeToUtf8(string_text);
        const STRING_VALUE str_val = ParseLine(normalized.c_str()); // NOLINT
        out_entries.emplace_back(STRING_ID{string_name}, str_val);
    }
}

void CStringTable::ReloadLanguage()
{
    if (0 == xr_strcmp(languagesToken.at(LanguageID).name, pData->m_sLanguage.c_str()))
        return;

    Destroy();
    Init();
}

STRING_VALUE CStringTable::ParseLine(pcstr str)
{
    ZoneScoped;

    constexpr char ACTION_STR[] = "$$ACTION_";
    constexpr size_t ACTION_STR_LEN = std::size(ACTION_STR) - 1;

    constexpr char ACTION_STR_END[] = "$$";
    constexpr size_t ACTION_STR_END_LEN = std::size(ACTION_STR_END) - 1;

    xr_string string{str};
    string.erase(std::remove_if(string.begin(), string.end(),
                                [](char ch)
                                {
                                    VERIFY2(ch != GAME_ACTION_MARK,
                                            "Using of escape symbol is not allowed in localization.");
                                    return ch == GAME_ACTION_MARK;
                                }),
                 string.end());

    size_t actionStartPos = 0;

    while ((actionStartPos = string.find(ACTION_STR, actionStartPos)) != xr_string::npos)
    {
        const size_t actionEndPos = string.find(ACTION_STR_END, actionStartPos + ACTION_STR_LEN);
        const xr_string actionName =
            string.substr(actionStartPos + ACTION_STR_LEN, actionEndPos - (actionStartPos + ACTION_STR_LEN));

        if (const auto action = ActionNameToPtr(actionName.c_str())) // if exist, get bindings
        {
            static_assert(kLASTACTION < type_max<u8>, "Modify the code to have more than 255 actions.");
            const char actionCode[] = {GAME_ACTION_MARK, (char)action->id, '\0'};
            string.replace(actionStartPos, actionEndPos + ACTION_STR_END_LEN - actionStartPos, actionCode);
            actionStartPos += std::size(actionCode) - 1;
        }
        else // skip
        {
            actionStartPos = actionEndPos + ACTION_STR_END_LEN;
        }
    }

    return {string.c_str()};
}

STRING_ID CStringTable::ResolvePlatformStringId(const STRING_ID& str_id, bool is_apple)
{
    if (!is_apple || !str_id)
        return str_id;

    if (0 == xr_strcmp(str_id.c_str(), "ui_mm_quit2windows"))
        return "ui_mm_quit2macos";

    if (0 == xr_strcmp(str_id.c_str(), "ui_mm_quit_windows_message"))
        return "ui_mm_quit_macos_message";

    return str_id;
}

STRING_TABLE_MAP::const_iterator CStringTable::FindTranslation(const STRING_ID& str_id, bool is_apple) const
{
    VERIFY(pData);
    const STRING_ID resolved_id = ResolvePlatformStringId(str_id, is_apple);
    if (resolved_id != str_id)
    {
        if (const auto it = pData->m_StringTable.find(resolved_id); it != pData->m_StringTable.end())
            return it;
    }

    return pData->m_StringTable.find(str_id);
}

STRING_VALUE CStringTable::translate(const STRING_ID& str_id) const
{
    return translate_for_platform(str_id, kIsApplePlatform);
}

STRING_VALUE CStringTable::translate(const STRING_ID& str_id, const STRING_ID& str_id2) const
{
    return translate_for_platform(str_id, str_id2, kIsApplePlatform);
}

bool CStringTable::translate(const STRING_ID& str_id, STRING_VALUE& out) const
{
    return translate_for_platform(str_id, out, kIsApplePlatform);
}

bool CStringTable::has_translation(const STRING_ID& str_id) const
{
    return has_translation_for_platform(str_id, kIsApplePlatform);
}

STRING_VALUE CStringTable::translate_for_platform(const STRING_ID& str_id, bool is_apple) const
{
    if (!pData)
        return str_id;

    if (const auto it = FindTranslation(str_id, is_apple); it != pData->m_StringTable.end())
        return it->second;

    return str_id;
}

STRING_VALUE CStringTable::translate_for_platform(const STRING_ID& str_id, const STRING_ID& str_id2,
                                                  bool is_apple) const
{
    STRING_VALUE out = str_id;
    if (!translate_for_platform(str_id, out, is_apple))
        translate_for_platform(str_id2, out, is_apple);
    return out;
}

bool CStringTable::translate_for_platform(const STRING_ID& str_id, STRING_VALUE& out, bool is_apple) const
{
    if (!pData)
        return false;

    if (const auto it = FindTranslation(str_id, is_apple); it != pData->m_StringTable.end())
    {
        out = it->second;
        return true;
    }
    return false;
}

bool CStringTable::has_translation_for_platform(const STRING_ID& str_id, bool is_apple) const
{
    if (!pData)
        return false;

    return FindTranslation(str_id, is_apple) != pData->m_StringTable.end();
}
