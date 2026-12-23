
// EngineAPI.cpp: implementation of the CEngineAPI class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#include "EngineAPI.h"
#include "EngineContext.hpp"
#include "RenderEngineHost.h"
#include "XR_IOConsole.h"

#include "render/IRenderFrontend.hpp"
#include "Include/xrRender/RenderFactory.h"

#include "xrCore/xr_token.h"

#include "xrScriptEngine/ScriptExporter.hpp"
#include "xrScriptEngine/script_space.hpp"

extern xr_vector<xr_token> VidQualityToken;

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

CEngineAPI::CEngineAPI()
{
    pCreate = [](CLASS_ID) -> IFactoryObject* { return nullptr; };

    pDestroy = [](IFactoryObject* p)
    { R_ASSERT2(p == nullptr, "Attempting to release an object that shouldn't be allocated"); };
}

CEngineAPI::~CEngineAPI()
{
    VidQualityToken.clear();
}

bool is_enough_address_space_available()
{
    return true; // In Linux allocated memory limited only by pointer size
}

namespace xray::engine
{
IFactoryObject* CreateGameObjectInstance(CLASS_ID clsid)
{
    return GetEngine().External.pCreate(clsid);
}

void DestroyGameObjectInstance(IFactoryObject*& object)
{
    GetEngine().External.pDestroy(object);
    object = nullptr;
}
} // namespace xray::engine

void CEngineAPI::SelectRenderer()
{
    ZoneScoped;

    // User has some renderer selected, find it
    pcstr selected_mode = xray::engine::GetConsole()->GetString("renderer");
    const auto it = std::find_if(renderModes.begin(), renderModes.end(), [selected_mode](const auto& pair)
                                 { return xr_strcmp(selected_mode, pair.first) == 0; });

    // Check if we can use it
    if (it != renderModes.end())
    {
        if (it->second->CheckGameRequirements())
            selectedRenderer = it->second;
    }

    // Renderer is either fully unsupported (hardware)
    // or we don't comply with it's requirements (e.g. shaders missing)
    if (!selectedRenderer)
    {
        // Select any suitable
        for (const auto& [mode, renderer] : renderModes)
        {
            if (renderer->CheckGameRequirements())
            {
                selectedRenderer = renderer;
                selected_mode = mode;
                string64 buf;
                xr_sprintf(buf, "renderer %s", selected_mode);
                xray::engine::GetConsole()->Execute(buf);
                break;
            }
        }
    }

    R_ASSERT2(selectedRenderer, "Can't setup renderer");

    // Ask current renderer to set up, then publish its services (the module writes no globals).
    selectedRenderer->SetupEnv(selected_mode);
    {
        const RendererModuleServices services = selectedRenderer->GetServices();
        xray::render::SetActiveRenderFactory(services.factory); // FactoryPtr<I*> (L2)
        if (m_context)
        {
            m_context->render = services.render;
            m_context->render_factory = services.factory;
            m_context->draw_utils = services.draw_utils;
            m_context->ui_render = services.ui;
            m_context->debug_render = services.debug;
            // CEngine::OnFrame() ticks this backend through the frontend every frame (M3.3 #35).
            if (const auto frontend = m_context->render_frontend)
                frontend->BindBackend(selectedRenderer->GetRenderBackend());
        }
    }

    Log("Selected renderer:", selected_mode);
}

void CEngineAPI::Initialize(GameModule* game)
{
    ZoneScoped;

    SelectRenderer();

    if (game)
    {
        R_ASSERT2(m_context, "CEngineAPI::Initialize: the engine context is not bound");
        gameModule = game;
        gameModule->initialize(*m_context, pCreate, pDestroy);
        R_ASSERT(pCreate);
        R_ASSERT(pDestroy);
    }
}

void CEngineAPI::Destroy()
{
    ZoneScoped;

    if (gameModule)
        gameModule->finalize();

    selectedRenderer = nullptr;
    if (m_context)
    {
        // The frontend itself is engine-owned and stays; only the module's backend goes.
        if (const auto frontend = m_context->render_frontend)
            frontend->BindBackend(nullptr);
        // Renderer ClearEnv() is not called here: drop the published render pointers only.
        m_context->ClearRender();
        m_context = nullptr;
    }

    pCreate = nullptr;
    pDestroy = nullptr;

    // The device (and with it every renderer) is destroyed before CEngine::Destroy(): no backend
    // code needs the host any more. Static destructors in the module see nullptr, not a host
    // that static teardown may already have destroyed.
    for (RendererModule* module : m_hostBoundModules)
        module->BindEngineHost(nullptr);
    m_hostBoundModules.clear();

    XRC.r_clear_compact();
}

void CEngineAPI::CreateRendererList(const std::array<RendererModule*, 1>& modules)
{
    if (!VidQualityToken.empty())
        return;

    ZoneScoped;

    const auto loadRenderer = [this](RendererModule* module) -> bool
    {
        if (!module)
            return false;

        // The backend reads device state and engine services only through this host (M3.4 #36).
        module->BindEngineHost(&xray::engine::GetRenderEngineHost());
        m_hostBoundModules.push_back(module);

        const auto& modes = module->ObtainSupportedModes(); // Performs HW tests, may take time
        if (modes.empty())
            return false;

        for (const auto [mode, modeIndex] : modes)
        {
            const auto it = renderModes.find(mode);
            if (it != renderModes.end())
            {
                VERIFY3(false, "Renderer mode duplicate. Skipping.", mode);
                continue;
            }
            renderModes[mode] = module;
            VidQualityToken.emplace_back(mode, modeIndex);
        }

        return true;
    };

    for (const auto& module : modules)
        loadRenderer(module);

    auto& modes = VidQualityToken;
    Msg("Available render modes[%d]:", modes.size());
    for (const auto& mode : modes)
    {
        if (mode.name)
            Log(mode.name);
    }
    modes.emplace_back(nullptr, -1);
}

struct CEngineAPIExport
{
    // Not in CEngineAPI directly due to linking problems with xrCDB
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

void CEngineAPIExport::script_register(lua_State* luaState)
{
    using namespace luabind;
    module(luaState)[(def("is_enough_address_space_available", &is_enough_address_space_available),
                      def("xrRender_test_r2_hw", +[]() { return true; }))];
}
