#pragma once

#include "xrCommon/xr_string.h"
#include "xrCommon/xr_map.h"

#include "xrCore/xrstring.h"

#include "xrEngine/xr_input.h" // Don't remove this include
#include "platform/InputActions.hpp"

#include "xrScriptEngine/ScriptExporter.hpp"

// EGameActions / EKeyContext: L1 `platform/InputActions.hpp` (shared with L2 ui_core).

constexpr char GAME_ACTION_MARK = 27; // escape symbol

struct keyboard_key
{
    pcstr key_name;
    int dik;
    xr_string key_local_name;
};

enum EKeyGroup
{
    _both = (1 << 0),
    _sp = _both | (1 << 1),
    _mp = _both | (1 << 2),
};

struct game_action
{
    pcstr action_name;
    EGameActions id;
    EKeyGroup key_group;
    EKeyContext key_context{EKeyContext::Undefined};
};

#define bindtypes_count 3
struct key_binding
{
    game_action* m_action;
    keyboard_key* m_keyboard[bindtypes_count];
};

extern EKeyGroup g_current_keygroup;

extern game_action actions[];
extern keyboard_key keyboards[];

extern key_binding g_key_bindings[];

bool IsGroupNotConflicted(EKeyGroup g1, EKeyGroup g2);
bool IsContextNotConflicted(EKeyContext c1, EKeyContext c2);

pcstr IdToActionName(EGameActions id);
EGameActions ActionNameToId(pcstr name, bool silent = false);
game_action* ActionNameToPtr(pcstr name, bool silent = false);

pcstr DikToKeyname(int dik);
int KeynameToDik(pcstr name, bool silent = false);
keyboard_key* KeynameToPtr(pcstr name, bool silent = false);
keyboard_key* DikToPtr(int dik, bool silent);

bool IsBinded(EGameActions action_id, int dik, EKeyContext context = EKeyContext::Undefined);
int GetActionDik(EGameActions action_id, int idx = -1);
EGameActions GetBindedAction(int dik, EKeyContext context = EKeyContext::Undefined);

pcstr GetActionBinding(EGameActions action);

template <typename Invocable> void ForAllActionKeys(EGameActions action_id, Invocable&& invocable)
{
    for (size_t i = 0; i < bindtypes_count; ++i)
    {
        const int key = GetActionDik(action_id, i);
        if (key == SDL_SCANCODE_UNKNOWN)
            continue;

        if constexpr (std::is_invocable_r_v<bool, Invocable, size_t, int>)
        {
            if (invocable(i, key))
                break;
        }
        else
        {
            static_assert(std::is_invocable_v<Invocable, size_t, int>);
            invocable(i, key);
        }
    }
}

extern void CCC_RegisterInput();
extern void CCC_DeregisterInput();

struct con_cmd
{
    shared_str cmd;
};

class ConsoleBindCmds
{
public:
    xr_map<int, con_cmd> m_bindConsoleCmds;

    void bind(int dik, LPCSTR N);
    void unbind(int dik);
    bool execute(int dik);
    void clear();
    void save(IWriter* F);
};

extern ConsoleBindCmds g_consoleBindCmds;

struct key_binding_registrator
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};
