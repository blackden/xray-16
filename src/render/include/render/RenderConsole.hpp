#pragma once

// L2 `render` (M3.4 #36): console variables of a render backend without `xrEngine/xr_ioc_cmd.h`.
//
// A backend describes each command as an IRenderConsoleCommand and hands it to
// IRenderEngineHost::AddConsoleCommand(). L3 wraps it in an adapter of the matching legacy class
// (`CCC_Float`, `CCC_Mask`, ...; chosen by Kind(), bound through Binding()) so `CConsole::GetFloat()`
// and friends, used by the options UI, keep seeing typed commands. Every call the console makes
// (Execute, GetStatus, Info, tips) is forwarded back here, so custom commands keep their logic.
//
// The generic commands below mirror the legacy `CCC_*` classes of the same name.

#include "xrCore/xrCore.h"
#include "xrCore/xr_token.h"

namespace xray::render
{
class XR_NOVTABLE IRenderConsoleCommand
{
public:
    using TInfo = char[256];
    using TStatus = char[256];
    using vecTips = xr_vector<shared_str>;

    enum class Kind
    {
        Plain,
        Mask,
        Token,
        Float,
        Integer,
        Vector3,
    };

    // Where a typed command keeps its value (only the fields of its Kind are set).
    struct Binding
    {
        Flags32* mask_value{};
        u32 mask{};
        u32* token_value{};
        float* float_value{};
        float float_min{}, float_max{};
        int* int_value{};
        int int_min{}, int_max{};
        Fvector* vector_value{};
        Fvector vector_min{}, vector_max{};
    };

    virtual ~IRenderConsoleCommand() = default;

    [[nodiscard]] virtual pcstr Name() const = 0;
    [[nodiscard]] virtual Kind GetKind() const { return Kind::Plain; }
    [[nodiscard]] virtual Binding GetBinding() const { return {}; }
    [[nodiscard]] virtual const xr_token* GetToken() noexcept { return nullptr; }
    [[nodiscard]] virtual bool LowerCaseArgs() const { return false; }
    [[nodiscard]] virtual bool EmptyArgsHandled() const { return false; }

    virtual void Execute(pcstr args) = 0;
    virtual void GetStatus(TStatus& S) { S[0] = 0; }
    virtual void Info(TInfo& I) { xr_strcpy(I, "(no arguments)"); }
    // `history`: the console's recent arguments of this command, appended by the default tips.
    virtual void fill_tips(vecTips& tips, u32 /*mode*/) {}
    // Written to the user config? (`IConsole_Command::Save` writes the status when non-empty)
    [[nodiscard]] virtual bool Savable() const { return true; }

protected:
    void InvalidSyntax()
    {
        TInfo I;
        Info(I);
        Msg("~ Invalid syntax in call to '%s'", Name());
        Msg("~ Valid arguments: %s", I);
    }

    static bool EQ(pcstr S1, pcstr S2) { return xr_strcmp(S1, S2) == 0; }
};

// Named base: keeps the command name like `IConsole_Command::cName`.
class RenderConsoleCommand : public IRenderConsoleCommand
{
protected:
    pcstr cName;
    bool bLowerCaseArgs{};
    bool bEmptyArgsHandled{};

public:
    explicit RenderConsoleCommand(pcstr name) : cName(name) {}
    [[nodiscard]] pcstr Name() const override { return cName; }
    [[nodiscard]] bool LowerCaseArgs() const override { return bLowerCaseArgs; }
    [[nodiscard]] bool EmptyArgsHandled() const override { return bEmptyArgsHandled; }
};

class CCC_Mask : public RenderConsoleCommand
{
protected:
    Flags32* value;
    u32 mask;

public:
    CCC_Mask(pcstr N, Flags32* V, u32 M) : RenderConsoleCommand(N), value(V), mask(M) {}
    [[nodiscard]] Kind GetKind() const override { return Kind::Mask; }
    [[nodiscard]] Binding GetBinding() const override
    {
        Binding b;
        b.mask_value = value;
        b.mask = mask;
        return b;
    }
    bool GetValue() const { return value->test(mask); }
    void Execute(pcstr args) override
    {
        if (EQ(args, "on") || EQ(args, "1"))
            value->set(mask, true);
        else if (EQ(args, "off") || EQ(args, "0"))
            value->set(mask, false);
        else
            InvalidSyntax();
    }
    void GetStatus(TStatus& S) override { xr_strcpy(S, value->test(mask) ? "on" : "off"); }
    void Info(TInfo& I) override { xr_strcpy(I, "'on/off' or '1/0'"); }
    void fill_tips(vecTips& tips, u32 /*mode*/) override
    {
        TStatus str;
        xr_sprintf(str, sizeof(str), "%s (current) [on/off]", value->test(mask) ? "on" : "off");
        tips.push_back(str);
    }
};

class CCC_Token : public RenderConsoleCommand
{
protected:
    u32* value;
    const xr_token* tokens;

public:
    CCC_Token(pcstr N, u32* V, const xr_token* T) : RenderConsoleCommand(N), value(V), tokens(T) {}
    [[nodiscard]] Kind GetKind() const override { return Kind::Token; }
    [[nodiscard]] Binding GetBinding() const override
    {
        Binding b;
        b.token_value = value;
        return b;
    }
    [[nodiscard]] const xr_token* GetToken() noexcept override { return tokens; }

    void Execute(pcstr args) override
    {
        const xr_token* tok = GetToken();
        if (!tok)
        {
            Msg("! token [%s] is null", cName);
            return;
        }
        while (tok->name)
        {
            if (xr_stricmp(tok->name, args) == 0)
            {
                *value = tok->id;
                break;
            }
            tok++;
        }
        if (!tok->name)
            InvalidSyntax();
    }
    void GetStatus(TStatus& S) override
    {
        for (const xr_token* tok = GetToken(); tok->name; tok++)
        {
            if (tok->id == (int)(*value))
            {
                xr_strcpy(S, tok->name);
                return;
            }
        }
        xr_strcpy(S, "?");
    }
    void Info(TInfo& I) override
    {
        auto available_size = (std::intptr_t)std::size(I) - 1;
        I[0] = 0;
        for (const xr_token* tok = GetToken(); tok->name; tok++)
        {
            if (I[0])
                xr_strcat(I, "/");
            const auto name_size = (std::intptr_t)xr_strlen(tok->name);
            if (name_size > available_size)
            {
                if (available_size >= 3)
                    xr_strcat(I, "...");
                break;
            }
            xr_strcat(I, tok->name);
            available_size -= name_size;
        }
    }
    void fill_tips(vecTips& tips, u32 /*mode*/) override
    {
        TStatus str;
        bool res = false;
        const xr_token* tok = GetToken();
        while (tok->name && !res)
        {
            if (tok->id == (int)(*value))
            {
                xr_sprintf(str, sizeof(str), "%s (current)", tok->name);
                tips.push_back(str);
                res = true;
            }
            tok++;
        }
        if (!res)
            tips.push_back("--- (current)");
        for (tok = GetToken(); tok->name; tok++)
            tips.push_back(tok->name);
    }
};

class CCC_Float : public RenderConsoleCommand
{
protected:
    float* value;
    float min, max;

public:
    CCC_Float(pcstr N, float* V, float _min = 0, float _max = 1)
        : RenderConsoleCommand(N), value(V), min(_min), max(_max)
    {
    }
    [[nodiscard]] Kind GetKind() const override { return Kind::Float; }
    [[nodiscard]] Binding GetBinding() const override
    {
        Binding b;
        b.float_value = value;
        b.float_min = min;
        b.float_max = max;
        return b;
    }
    float GetValue() const { return *value; }

    void Execute(pcstr args) override
    {
        const float v = float(atof(args));
        if (v < (min - EPS) || v > (max + EPS))
            InvalidSyntax();
        else
            *value = v;
    }
    void GetStatus(TStatus& S) override
    {
        xr_sprintf(S, sizeof(S), "%3.5f", *value);
        while (xr_strlen(S) && ('0' == S[xr_strlen(S) - 1]))
            S[xr_strlen(S) - 1] = 0;
    }
    void Info(TInfo& I) override { xr_sprintf(I, sizeof(I), "float value in range [%3.3f,%3.3f]", min, max); }
    void fill_tips(vecTips& tips, u32 /*mode*/) override
    {
        TStatus str;
        xr_sprintf(str, sizeof(str), "%3.5f (current) [%3.3f,%3.3f]", *value, min, max);
        tips.push_back(str);
    }
};

class CCC_Vector3 : public RenderConsoleCommand
{
protected:
    Fvector* value;
    Fvector min, max;

public:
    CCC_Vector3(pcstr N, Fvector* V, const Fvector _min, const Fvector _max) : RenderConsoleCommand(N), value(V)
    {
        min.set(_min);
        max.set(_max);
    }
    [[nodiscard]] Kind GetKind() const override { return Kind::Vector3; }
    [[nodiscard]] Binding GetBinding() const override
    {
        Binding b;
        b.vector_value = value;
        b.vector_min = min;
        b.vector_max = max;
        return b;
    }
    void Execute(pcstr args) override
    {
        Fvector v;
        if (3 != sscanf(args, "%f,%f,%f", &v.x, &v.y, &v.z) && 3 != sscanf(args, "(%f,%f,%f)", &v.x, &v.y, &v.z))
        {
            InvalidSyntax();
            return;
        }
        if (v.x < min.x || v.y < min.y || v.z < min.z || v.x > max.x || v.y > max.y || v.z > max.z)
        {
            InvalidSyntax();
            return;
        }
        value->set(v);
    }
    void GetStatus(TStatus& S) override { xr_sprintf(S, sizeof(S), "(%f, %f, %f)", value->x, value->y, value->z); }
    void Info(TInfo& I) override
    {
        xr_sprintf(I, sizeof(I), "vector3 in range [%e,%e,%e]-[%e,%e,%e]", min.x, min.y, min.z, max.x, max.y, max.z);
    }
    void fill_tips(vecTips& tips, u32 /*mode*/) override
    {
        TStatus str;
        xr_sprintf(str, sizeof(str), "(%e, %e, %e) (current) [(%e,%e,%e)-(%e,%e,%e)]", value->x, value->y, value->z,
                   min.x, min.y, min.z, max.x, max.y, max.z);
        tips.push_back(str);
    }
};

class CCC_Integer : public RenderConsoleCommand
{
protected:
    int* value;
    int min, max;

public:
    CCC_Integer(pcstr N, int* V, int _min = 0, int _max = 999) : RenderConsoleCommand(N), value(V), min(_min), max(_max)
    {
    }
    [[nodiscard]] Kind GetKind() const override { return Kind::Integer; }
    [[nodiscard]] Binding GetBinding() const override
    {
        Binding b;
        b.int_value = value;
        b.int_min = min;
        b.int_max = max;
        return b;
    }
    int GetValue() const { return *value; }

    void Execute(pcstr args) override
    {
        const int v = atoi(args);
        if (v < min || v > max)
            InvalidSyntax();
        else
            *value = v;
    }
    void GetStatus(TStatus& S) override { xr_itoa(*value, S, 10); }
    void Info(TInfo& I) override { xr_sprintf(I, sizeof(I), "integer value in range [%d,%d]", min, max); }
    void fill_tips(vecTips& tips, u32 /*mode*/) override
    {
        TStatus str;
        xr_sprintf(str, sizeof(str), "%d (current) [%d,%d]", *value, min, max);
        tips.push_back(str);
    }
};
} // namespace xray::render
