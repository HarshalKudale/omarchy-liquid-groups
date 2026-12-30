// Test helper: drives the pointer from Lua in a nested Hyprland. Never load it
// into a real session.

#define WLR_USE_UNSTABLE

#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/pointer/PointerManager.hpp>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

static int move(lua_State* L) {
    Pointer::mgr()->warpTo({luaL_checknumber(L, 1), luaL_checknumber(L, 2)});
    g_pInputManager->simulateMouseMovement();
    return 0;
}

static int button(lua_State* L) {
    const auto DOWN = lua_toboolean(L, 1);
    const auto CODE = luaL_optinteger(L, 2, 272);
    // Binds only go by a press that a device made.
    const auto POINTER = g_pInputManager->m_pointers.empty() ? nullptr : g_pInputManager->m_pointers.front();
    g_pInputManager->onMouseButton({.timeMs = 0, .button = (uint32_t)CODE, .state = DOWN ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED, .mouse = true},
                                   POINTER);
    return 0;
}

static int mods(lua_State* L) {
    for (auto& k : g_pInputManager->m_keyboards)
        k->updateModifiers(luaL_checkinteger(L, 1), 0, 0, 0);
    return 0;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    HyprlandAPI::addLuaFunction(handle, "testkit", "move", ::move);
    HyprlandAPI::addLuaFunction(handle, "testkit", "button", ::button);
    HyprlandAPI::addLuaFunction(handle, "testkit", "mods", ::mods);
    return {"testkit", "pointer driver", "liquid-groups", "0"};
}

APICALL EXPORT void PLUGIN_EXIT() {}
