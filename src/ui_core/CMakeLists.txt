# L2 `ui_core` (M3.5 #37): UI widgets, XML layout, focus, fonts and the HiDPI UI scale (#101).
# Canonical contract `ui_core/IUICore.hpp` + injected engine services `ui_core/UIContext.hpp`
# (IUIRenderBackend, IUIFont(Factory), IUISoundSink, IUIInputSource, IUIConsoleSink,
# ILightAnimSource, IUIStringTable, UIEngineHooks, IUIDebugInspector); the legacy widget API stays
# public under `include/xrUICore/` for L4 until M4.1. Depends only on L0 (xrCore, xrVfs,
# xrMiscMath) + the L1 `platform` data headers: no xrEngine / xrAPI / render / xrSound /
# xrScriptEngine / ImGui. The engine side is L3 `src/xrEngine/UIHost.cpp`; Lua bindings live in
# L4 `src/xrGame/ui_core_script_export.cpp`. Target name `xrUICore` is kept for consumers.
add_library(xrUICore STATIC)

target_sources(xrUICore PRIVATE
    # Public: service contracts
    include/ui_core/IUICore.hpp
    include/ui_core/IUIDebugInspector.hpp
    include/ui_core/IUIFont.hpp
    include/ui_core/IUIInputSource.hpp
    include/ui_core/IUIRenderBackend.hpp
    include/ui_core/UIContext.hpp
    include/ui_core/UIScale.hpp

    # Public: transitional legacy API (L4 includes `xrUICore/*`)
    include/xrUICore/Buttons/UI3tButton.h
    include/xrUICore/Buttons/UIBtnHint.h
    include/xrUICore/Buttons/UIButton.h
    include/xrUICore/Buttons/UICheckButton.h
    include/xrUICore/Buttons/UIRadioButton.h
    include/xrUICore/Callbacks/UIWndCallback.h
    include/xrUICore/Callbacks/callback_info.h
    include/xrUICore/ComboBox/UIComboBox.h
    include/xrUICore/Cursor/UICursor.h
    include/xrUICore/EditBox/UICustomEdit.h
    include/xrUICore/EditBox/UIEditBox.h
    include/xrUICore/EditBox/UIEditBoxEx.h
    include/xrUICore/FontManager/FontManager.h
    include/xrUICore/Hint/UIHint.h
    include/xrUICore/InteractiveBackground/UIInteractiveBackground.h
    include/xrUICore/InteractiveBackground/UI_IB_Static.h
    include/xrUICore/Lines/UILine.h
    include/xrUICore/Lines/UILines.h
    include/xrUICore/Lines/UISubLine.h
    include/xrUICore/ListBox/UIListBox.h
    include/xrUICore/ListBox/UIListBoxItem.h
    include/xrUICore/ListBox/UIListBoxItemMsgChain.h
    include/xrUICore/ListWnd/UIListItem.h
    include/xrUICore/ListWnd/UIListItemEx.h
    include/xrUICore/ListWnd/UIListWnd.h
    include/xrUICore/ListWnd/UIListWnd_inline.h
    include/xrUICore/MessageBox/UIMessageBox.h
    include/xrUICore/Options/UIOptionsItem.h
    include/xrUICore/Options/UIOptionsManager.h
    include/xrUICore/ProgressBar/UIDoubleProgressBar.h
    include/xrUICore/ProgressBar/UIProgressBar.h
    include/xrUICore/ProgressBar/UIProgressShape.h
    include/xrUICore/PropertiesBox/UIPropertiesBox.h
    include/xrUICore/ScrollBar/UIFixedScrollBar.h
    include/xrUICore/ScrollBar/UIScrollBar.h
    include/xrUICore/ScrollBar/UIScrollBox.h
    include/xrUICore/ScrollView/UIScrollView.h
    include/xrUICore/SpinBox/UICustomSpin.h
    include/xrUICore/SpinBox/UISpinNum.h
    include/xrUICore/SpinBox/UISpinText.h
    include/xrUICore/Static/UIAnimatedStatic.h
    include/xrUICore/Static/UILanimController.h
    include/xrUICore/Static/UIStatic.h
    include/xrUICore/Static/UIStaticItem.h
    include/xrUICore/TabControl/UITabButton.h
    include/xrUICore/TabControl/UITabControl.h
    include/xrUICore/TrackBar/UITrackBar.h
    include/xrUICore/UIMessages.h
    include/xrUICore/Windows/UIFrameLineWnd.h
    include/xrUICore/Windows/UIFrameWindow.h
    include/xrUICore/Windows/UIWindow.h
    include/xrUICore/XML/UITextureMaster.h
    include/xrUICore/XML/UIXmlInitBase.h
    include/xrUICore/XML/xrUIXmlParser.h
    include/xrUICore/arrow/ui_arrow.h
    include/xrUICore/ui_base.h
    include/xrUICore/ui_debug.h
    include/xrUICore/ui_defs.h
    include/xrUICore/ui_focus.h
    include/xrUICore/ui_styles.h
    include/xrUICore/uiabstract.h

    # Implementation
    src/Buttons/UI3tButton.cpp
    src/Buttons/UIBtnHint.cpp
    src/Buttons/UIButton.cpp
    src/Buttons/UICheckButton.cpp
    src/Buttons/UIRadioButton.cpp
    src/Callbacks/UIWndCallback.cpp
    src/ComboBox/UIComboBox.cpp
    src/Cursor/UICursor.cpp
    src/EditBox/UICustomEdit.cpp
    src/EditBox/UIEditBox.cpp
    src/EditBox/UIEditBoxEx.cpp
    src/FontManager/FontManager.cpp
    src/Hint/UIHint.cpp
    src/InteractiveBackground/UI_IB_Static.cpp
    src/Lines/UILine.cpp
    src/Lines/UILines.cpp
    src/Lines/UISubLine.cpp
    src/ListBox/UIListBox.cpp
    src/ListBox/UIListBoxItem.cpp
    src/ListBox/UIListBoxItemMsgChain.cpp
    src/ListWnd/UIListItem.cpp
    src/ListWnd/UIListItemEx.cpp
    src/ListWnd/UIListWnd.cpp
    src/MessageBox/UIMessageBox.cpp
    src/Options/UIOptionsItem.cpp
    src/Options/UIOptionsManager.cpp
    src/ProgressBar/UIDoubleProgressBar.cpp
    src/ProgressBar/UIProgressBar.cpp
    src/ProgressBar/UIProgressShape.cpp
    src/PropertiesBox/UIPropertiesBox.cpp
    src/ScrollBar/UIFixedScrollBar.cpp
    src/ScrollBar/UIScrollBar.cpp
    src/ScrollBar/UIScrollBox.cpp
    src/ScrollView/UIScrollView.cpp
    src/SpinBox/UICustomSpin.cpp
    src/SpinBox/UISpinNum.cpp
    src/SpinBox/UISpinText.cpp
    src/Static/UIAnimatedStatic.cpp
    src/Static/UILanimController.cpp
    src/Static/UIStatic.cpp
    src/Static/UIStaticItem.cpp
    src/TabControl/UITabButton.cpp
    src/TabControl/UITabControl.cpp
    src/TrackBar/UITrackBar.cpp
    src/UICoreInternal.hpp
    src/UICoreService.cpp
    src/Windows/UIFrameLineWnd.cpp
    src/Windows/UIFrameWindow.cpp
    src/Windows/UIWindow.cpp
    src/XML/UITextureMaster.cpp
    src/XML/UIXmlInitBase.cpp
    src/XML/xrUIXmlParser.cpp
    src/arrow/ui_arrow.cpp
    src/pch.cpp
    src/pch.hpp
    src/ui_base.cpp
    src/ui_debug.cpp
    src/ui_focus.cpp
    src/ui_styles.cpp
)

target_include_directories(xrUICore
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include/xrUICore"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrUICore
    PUBLIC
    xrCore
    xrVfs
    xrMiscMath
    # L1 `platform` data headers only (InputCodes / InputActions): no link to the SDL backend.
    xrPlatformHeaders
)

target_compile_features(xrUICore PUBLIC cxx_std_20)

target_compile_options(xrUICore PRIVATE -Wall -Wextra -Werror)

target_compile_definitions(xrUICore
    PRIVATE
    PURE_DYNAMIC_CAST
)

set_target_properties(xrUICore PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrUICore
    PRIVATE
    src/pch.hpp
)
