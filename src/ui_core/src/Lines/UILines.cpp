// File:		UILines.cpp
// Description:	Multi-line Text Control
// Created:		12.03.2005
// Author:		Serge Vynnycheko
// Mail:		narrator@gsc-game.kiev.ua
//
// Copyright 2005 GSC Game World

#include "pch.hpp"
#include "Lines/UILines.h"
#include "XML/UIXmlInitBase.h"
#include "xrCore/Text/StringConversion.hpp"

#include <algorithm>

constexpr auto COLOR_TAG_BEGIN = "%c[";
constexpr auto COLOR_TAG_END = ']';

CUILines::CUILines()
{
    uFlags.set(flNeedReparse, false);
    uFlags.set(flComplexMode, false);
    uFlags.set(flPasswordMode, false);
    uFlags.set(flColoringMode, true);
    uFlags.set(flCutWordsMode, false);
    uFlags.set(flRecognizeNewLine, true);
}

void CUILines::SetTextComplexMode(bool mode)
{
    uFlags.set(flComplexMode, mode);
    if (mode)
        uFlags.set(flPasswordMode, false);
}

void CUILines::SetPasswordMode(bool mode)
{
    uFlags.set(flPasswordMode, mode);
    if (mode)
        uFlags.set(flComplexMode, false);
}

void CUILines::SetColoringMode(bool mode)
{
    uFlags.set(flColoringMode, mode);
}
void CUILines::SetCutWordsMode(bool mode)
{
    uFlags.set(flCutWordsMode, mode);
}
void CUILines::SetEllipsis(bool mode)
{
    uFlags.set(flEllipsis, mode);
}
void CUILines::SetUseNewLineMode(bool mode)
{
    uFlags.set(flRecognizeNewLine, mode);
}
void CUILines::SetText(const char* text)
{
    if (!m_pFont)
        m_pFont = UI().Font().pFontLetterica16Russian;

    if (text && text[0] != 0)
    {
        const xr_string norm = NormalizeToUtf8(text);
        if (m_text == norm.c_str())
            return;
        m_text = norm.c_str();
        uFlags.set(flNeedReparse, true);
    }
    else
    {
        m_text = "";
        Reset();
    }
}
void CUILines::SetTextST(LPCSTR str_id)
{
    SetText(xray::ui::Translate(str_id).c_str());
}
LPCSTR CUILines::GetText() const
{
    return m_text.c_str();
}
void CUILines::Reset()
{
    m_lines.clear();
}
float get_str_width(IUIFont* pFont, char ch)
{
    float ll = pFont->SizeOf_(ch);
    UI().ClientToScreenScaledWidth(ll);
    return ll;
}

void CUILines::ParseText(bool force)
{
    if (!force && (!uFlags.test(flComplexMode) || !uFlags.test(flNeedReparse)))
        return;

    if (!m_pFont)
        return;

    Reset();

    CUILine line;
    if (uFlags.test(flColoringMode))
        line = ParseTextToColoredLine(m_text.c_str());
    else
        line.AddSubLine({m_text.c_str(), GetTextColor()});

    if (uFlags.test(flRecognizeNewLine))
    {
        if (m_pFont->IsMultibyte())
        {
            CUILine tmp_line;
            const size_t vsz = line.m_subLines.size();
            VERIFY(vsz);
            for (size_t i = 0; i < vsz; i++)
            {
                const u32 tcolor = line.m_subLines[i].m_color;
                const xr_string& src = line.m_subLines[i].m_text;
                size_t search_pos = 0;
                while (true)
                {
                    const size_t nl_pos = src.find("\\n", search_pos);
                    if (nl_pos == xr_string::npos)
                        break;
                    tmp_line.AddSubLine({src.substr(search_pos, nl_pos - search_pos), tcolor, true});
                    search_pos = nl_pos + 2;
                }
                tmp_line.AddSubLine(src.substr(search_pos), tcolor);
            }
            line = std::move(tmp_line);
        }
        else
        {
            line.ProcessNewLines();
        }
    }
    if (m_pFont->IsMultibyte())
    {
        xr_vector<u16> aMarkers(512);
        char szTempLine[MAX_MB_CHARS];
        float fTargetWidth = 1.0f;
        UI().ClientToScreenScaledWidth(fTargetWidth);
        VERIFY((m_wndSize.x > 0) && (fTargetWidth > 0));
        fTargetWidth = m_wndSize.x / fTargetWidth;
        const size_t vsz = line.m_subLines.size();
        VERIFY(vsz);

        CUILine tmp_line;
        float curr_line_width = 0.0f;

        auto push_chunk = [&](const char* start, size_t len, u32 color)
        {
            while (len > 0)
            {
                size_t chunk_len = std::min<size_t>(len, MAX_MB_CHARS - 1);
                if (chunk_len < len)
                    chunk_len = Utf8SnapBoundary(start, chunk_len, len);
                if (chunk_len == 0)
                    chunk_len = std::min<size_t>(Utf8LeadSize(static_cast<u8>(start[0])), len);
                memcpy(szTempLine, start, chunk_len);
                szTempLine[chunk_len] = '\0';
                tmp_line.AddSubLine(szTempLine, color);
                start += chunk_len;
                len -= chunk_len;
            }
        };

        auto flush_line = [&]()
        {
            m_lines.emplace_back(std::move(tmp_line));
            tmp_line.Clear();
            curr_line_width = 0.0f;
        };

        for (size_t i = 0; i < vsz; i++)
        {
            const CUISubLine& subLine = line.m_subLines[i];
            const xr_string& src = subLine.m_text;
            const u32 tcolor = subLine.m_color;
            size_t offset = 0;
            bool flushed_subline = false;

            if (src.empty())
            {
                if (subLine.m_last_in_line || i == (vsz - 1))
                    flush_line();
                continue;
            }

            if (curr_line_width > 0.0f)
            {
                const float sub_w = m_pFont->SizeOf_(src.c_str());
                if (curr_line_width + sub_w <= fTargetWidth)
                {
                    push_chunk(src.c_str(), src.size(), tcolor);
                    curr_line_width += sub_w;
                    if (subLine.m_last_in_line || i == (vsz - 1))
                        flush_line();
                    continue;
                }

                const float rem_w = fTargetWidth - curr_line_width;
                size_t first_cut = (rem_w > 0.0f) ? m_pFont->GetCutLengthPos(rem_w, src.c_str()) : 0;
                first_cut = std::min<size_t>(first_cut, src.size());
                first_cut = Utf8SnapBoundary(src.c_str(), first_cut, src.size());

                if (first_cut > 0 && first_cut < src.size() && src[first_cut] != ' ' && src[first_cut] != '\t')
                {
                    size_t sp = first_cut;
                    while (sp > 0 && src[sp - 1] != ' ' && src[sp - 1] != '\t')
                        --sp;
                    first_cut = sp;
                }

                if (first_cut == 0)
                {
                    flush_line();
                }
                else
                {
                    push_chunk(src.c_str(), first_cut, tcolor);
                    flush_line();
                    offset = first_cut;
                    while (offset < src.size() && (src[offset] == ' ' || src[offset] == '\t'))
                        ++offset;
                    if (offset == src.size())
                        flushed_subline = true;
                }
            }

            if (offset < src.size())
            {
                const char* pszText = src.c_str() + offset;
                const size_t rem_len = src.size() - offset;
                u16 nMarkers = 0;
                while (true)
                {
                    nMarkers = m_pFont->SplitByWidth(aMarkers.data(), static_cast<u16>(aMarkers.size()), fTargetWidth,
                                                     pszText);
                    if (nMarkers < aMarkers.size() || aMarkers.size() >= 32768)
                        break;
                    aMarkers.resize(aMarkers.size() * 2);
                }

                size_t uFrom = 0;
                for (u16 j = 0; j < nMarkers; j++)
                {
                    const size_t marker = std::min<size_t>(aMarkers[j], rem_len);
                    if (marker <= uFrom)
                        continue;
                    const size_t snapped = Utf8SnapBoundary(pszText, marker, rem_len);
                    if (snapped <= uFrom)
                        continue;
                    push_chunk(pszText + uFrom, snapped - uFrom, tcolor);
                    flush_line();
                    uFrom = snapped;
                }

                if (uFrom < rem_len)
                {
                    push_chunk(pszText + uFrom, rem_len - uFrom, tcolor);
                    curr_line_width = m_pFont->SizeOf_(pszText + uFrom);
                }
            }

            if (subLine.m_last_in_line || i == (vsz - 1))
            {
                if (!tmp_line.IsEmpty() || (subLine.m_last_in_line && !flushed_subline))
                    flush_line();
            }
        }
    }
    else
    {
        const float max_width = m_wndSize.x;
        const size_t sbl_cnt = line.m_subLines.size();
        CUILine tmp_line;
        string4096 buff;
        float curr_width = 0.0f;

        const float eps = get_str_width(m_pFont, 'o'); // hack -(
        for (size_t sbl_idx = 0; sbl_idx < sbl_cnt; ++sbl_idx)
        {
            const bool b_last_subl = (sbl_idx == sbl_cnt - 1);
            const CUISubLine& sbl = line.m_subLines[sbl_idx];
            const char* text = sbl.m_text.c_str();
            const size_t sub_len = sbl.m_text.length();
            size_t curr_w_pos = 0;
            size_t last_space_end = 0;

            size_t idx = 0;
            while (idx < sub_len)
            {
                size_t next_idx = Utf8NextBoundary(text, idx, sub_len);
                if (next_idx <= idx)
                    next_idx = idx + 1;
                const size_t cp_len = next_idx - idx;
                const bool b_last_ch = (next_idx >= sub_len);

                if (cp_len == 1 && isspace(static_cast<unsigned char>(text[idx])))
                    last_space_end = next_idx;

                char cp_buf[8];
                const size_t copy_cp_len = std::min<size_t>(cp_len, sizeof(cp_buf) - 1);
                memcpy(cp_buf, text + idx, copy_cp_len);
                cp_buf[copy_cp_len] = '\0';
                float w1 = m_pFont->SizeOf_(cp_buf);
                UI().ClientToScreenScaledWidth(w1);
                const bool bOver = (curr_width + w1 + eps > max_width);

                if (bOver || b_last_ch)
                {
                    size_t end_pos = next_idx;
                    if (bOver && !b_last_ch)
                    {
                        if (last_space_end > curr_w_pos)
                        {
                            end_pos = Utf8SnapBoundary(text, last_space_end, sub_len);
                            last_space_end = 0;
                        }
                        else if (idx > curr_w_pos)
                        {
                            end_pos = idx;
                        }
                    }

                    size_t slice_len = end_pos - curr_w_pos;
                    if (slice_len >= sizeof(buff))
                    {
                        slice_len = Utf8SnapBoundary(text + curr_w_pos, sizeof(buff) - 1, slice_len);
                        end_pos = curr_w_pos + slice_len;
                    }
                    if (slice_len > 0)
                        memcpy(buff, text + curr_w_pos, slice_len);
                    buff[slice_len] = '\0';
                    tmp_line.AddSubLine(buff, sbl.m_color);
                    curr_w_pos = end_pos;
                    next_idx = end_pos;
                    if (bOver && !b_last_ch)
                        last_space_end = 0;
                }
                else
                {
                    curr_width += w1;
                }

                if (bOver || (b_last_ch && sbl.m_last_in_line))
                {
                    m_lines.emplace_back(std::move(tmp_line));
                    tmp_line.Clear();
                    curr_width = 0.0f;
                }

                idx = next_idx;
            }
            if (b_last_subl && !tmp_line.IsEmpty())
            {
                m_lines.emplace_back(std::move(tmp_line));
                tmp_line.Clear();
                curr_width = 0.0f;
            }
        }
    }
    uFlags.set(flNeedReparse, false);
}

float CUILines::GetVisibleHeight()
{
    if (uFlags.test(flComplexMode))
    {
        if (uFlags.test(flNeedReparse))
            ParseText();

        float _curr_h = m_pFont->CurrentHeight_();
        UI().ClientToScreenScaledHeight(_curr_h);
        return _curr_h * m_lines.size();
    }
    else
    {
        float _curr_h = m_pFont->GetHeight();
        UI().ClientToScreenScaledHeight(_curr_h);
        return _curr_h;
    }
}

void CUILines::SetTextColor(u32 color)
{
    if (color == m_dwTextColor)
        return;
    uFlags.set(flNeedReparse, true);
    m_dwTextColor = color;
}

void CUILines::SetFont(IUIFont* pFont)
{
    if (pFont == m_pFont)
        return;
    uFlags.set(flNeedReparse, true);
    m_pFont = pFont;
}

LPCSTR GetElipsisText(IUIFont* pFont, float width, LPCSTR source_text, pstr buff, int buff_len)
{
    if (!buff || buff_len <= 0)
        return source_text ? source_text : "";
    if (!source_text)
    {
        buff[0] = '\0';
        return buff;
    }
    if (buff_len <= 3)
    {
        if (buff_len == 3)
        {
            buff[0] = '.';
            buff[1] = '.';
            buff[2] = '\0';
        }
        else
        {
            buff[0] = '\0';
        }
        return buff;
    }

    float text_len = pFont->SizeOf_(source_text);
    UI().ClientToScreenScaledWidth(text_len);
    if (text_len <= width)
        return source_text;

    float el_len = pFont->SizeOf_("..");
    UI().ClientToScreenScaledWidth(el_len);

    float one_px = 1.0f;
    UI().ClientToScreenScaledWidth(one_px);
    const float target_px = (one_px > 0.0f) ? (width - el_len) / one_px : (width - el_len);

    const size_t src_len = xr_strlen(source_text);
    const u16 cut = pFont->GetCutLengthPos(std::max(0.0f, target_px), source_text);
    size_t cut_pos = std::min<size_t>({static_cast<size_t>(cut), src_len, static_cast<size_t>(buff_len - 3)});
    cut_pos = Utf8SnapBoundary(source_text, cut_pos, src_len);

    if (cut_pos > 0)
        memcpy(buff, source_text, cut_pos);
    buff[cut_pos] = '\0';
    xr_strcat(buff, buff_len, "..");
    return buff;
}

void CUILines::Draw(float x, float y)
{
    x += m_TextOffset.x;
    y += m_TextOffset.y;

    static string256 passText;

    if (m_text.empty())
        return;

    R_ASSERT(m_pFont);
    m_pFont->SetColor(m_dwTextColor);

    if (!uFlags.is(flComplexMode))
    {
        Fvector2 text_pos;
        text_pos.set(0, 0);

        text_pos.x = x + GetIndentByAlign();
        text_pos.y = y + GetVIndentByAlign();
        UI().ClientToScreenScaled(text_pos);

        if (uFlags.test(flPasswordMode))
        {
            const size_t sz = std::min<size_t>(m_pFont->smart_strlen(m_text.c_str()), sizeof(passText) - 1);
            for (size_t i = 0; i < sz; i++)
                passText[i] = '*';
            passText[sz] = 0;
            m_pFont->SetAligment((IUIFont::EAligment)m_eTextAlign);
            m_pFont->Out(text_pos.x, text_pos.y, "%s", passText);
        }
        else
        {
            m_pFont->SetAligment((IUIFont::EAligment)m_eTextAlign);
            if (uFlags.test(flEllipsis))
            {
                const size_t buff_len = xr_strlen(m_text.c_str()) + 4;

                char* p = static_cast<char*>(xr_alloca(buff_len));
                LPCSTR str = GetElipsisText(m_pFont, m_wndSize.x, m_text.c_str(), p, static_cast<int>(buff_len));

                m_pFont->Out(text_pos.x, text_pos.y, "%s", str);
            }
            else
                m_pFont->Out(text_pos.x, text_pos.y, "%s", m_text.c_str());
        }
    }
    else
    {
        ParseText();

        Fvector2 pos;
        // get vertical indent
        pos.y = y + GetVIndentByAlign();
        float height = m_pFont->CurrentHeight_();
        UI().ClientToScreenScaledHeight(height);

        m_pFont->SetAligment((IUIFont::EAligment)m_eTextAlign);
        for (const auto& line : m_lines)
        {
            pos.x = x + GetIndentByAlign();
            line.Draw(m_pFont, pos.x, pos.y);
            pos.y += height;
        }
    }
    m_pFont->OnRender();
}

void CUILines::OnDeviceReset()
{
    uFlags.set(flNeedReparse, true);
}
float CUILines::GetIndentByAlign() const
{
    switch (m_eTextAlign)
    {
    case IUIFont::alCenter:
    {
        return (m_wndSize.x) / 2;
    }
    break;
    case IUIFont::alLeft:
    {
        return 0;
    }
    break;
    case IUIFont::alRight:
    {
        return (m_wndSize.x);
    }
    break;
    default:
        NODEFAULT;
    }
#ifdef DEBUG
    return 0;
#endif
}

float CUILines::GetVIndentByAlign()
{
    switch (m_eVTextAlign)
    {
    case valTop:
        return 0;
    case valCenter:
        return (m_wndSize.y - GetVisibleHeight()) / 2;
    case valBottom:
        return m_wndSize.y - GetVisibleHeight();
    default:
        NODEFAULT;
    }
#ifdef DEBUG
    return 0;
#endif
}

// %c[255,255,255,255]
// %c[default]
// %c[color_name]
u32 CUILines::GetColorFromText(const xr_string& str) const
{
    auto begin = str.find(COLOR_TAG_BEGIN);
    const auto end = str.find(COLOR_TAG_END, begin);

    // Check if there even is a valid color tag
    if (begin == xr_string::npos || end == xr_string::npos || end - begin < 3)
        return m_dwTextColor;

    // Extract color tag value
    const xr_string color_tag = str.substr(begin + 3, end - begin - 3);

    // Try default color
    if (color_tag == "default")
        return m_dwTextColor;

    // Try predefined XML colors
    const auto* color_defs = CUIXmlInitBase::GetColorDefs();
    if (color_defs->find(color_tag.c_str()) != color_defs->end())
        return color_defs->at(color_tag.c_str());

    // Try parse values separated by commas
    const auto comma1_pos = str.find(',', begin);
    const auto comma2_pos = str.find(',', comma1_pos + 1);
    const auto comma3_pos = str.find(',', comma2_pos + 1);
    if (comma1_pos == xr_string::npos || comma2_pos == xr_string::npos || comma3_pos == xr_string::npos)
        return m_dwTextColor;

    xr_string single_color;

    begin += 3;

    single_color = str.substr(begin, comma1_pos - 1);
    const u32 a = atoi(single_color.c_str());
    single_color = str.substr(comma1_pos + 1, comma2_pos - 1);
    const u32 r = atoi(single_color.c_str());
    single_color = str.substr(comma2_pos + 1, comma3_pos - 1);
    const u32 g = atoi(single_color.c_str());
    single_color = str.substr(comma3_pos + 1, end - 1);
    const u32 b = atoi(single_color.c_str());

    return color_argb(a, r, g, b);
}

CUILine CUILines::ParseTextToColoredLine(const std::string_view& str)
{
    xr_string tmp{str};

    CUILine line;
    do
    {
        u32 color;
        xr_string entry = CutFirstColoredTextEntry(color, tmp);
        line.AddSubLine({std::move(entry), subst_alpha(color, color_get_A(GetTextColor()))});
    } while (!tmp.empty());

    return line;
}

xr_string CUILines::CutFirstColoredTextEntry(u32& color, xr_string& text) const
{
    xr_string entry;

    auto begin = text.find(COLOR_TAG_BEGIN);
    auto end = text.find(COLOR_TAG_END, begin);
    if (xr_string::npos == end)
        begin = end;
    auto begin2 = text.find(COLOR_TAG_BEGIN, end);
    auto end2 = text.find(COLOR_TAG_END, begin2);
    if (xr_string::npos == end2)
        begin2 = end2;

    // if we do not have any color entry or it is single with 0 position
    if (xr_string::npos == begin)
    {
        entry = text;
        color = m_dwTextColor;
        text.clear();
    }
    else if (0 == begin && xr_string::npos == begin2)
    {
        entry = text;
        color = GetColorFromText(entry);
        entry.replace(begin, end - begin + 1, "");
        text.clear();
    }
    // if we have color entry not at begin
    else if (0 != begin)
    {
        entry = text.substr(0, begin);
        color = m_dwTextColor;
        text.replace(0, begin, "");
    }
    // if we have two color entries. and first has 0 position
    else if (0 == begin && xr_string::npos != begin2)
    {
        entry = text.substr(0, begin2);
        color = GetColorFromText(entry);
        entry.replace(begin, end - begin + 1, "");
        text.replace(0, begin2, "");
    }

    return entry;
}
