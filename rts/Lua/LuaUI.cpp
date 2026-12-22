/* This file is part of the Spring engine (GPL v2 or later), see LICENSE.html */

#include "LuaUI.h"

#include "LuaConfig.h"
#include "LuaInclude.h"
#include "LuaUnsyncedCtrl.h"
#include "LuaArchive.h"
#include "LuaCallInCheck.h"
#include "LuaConstGL.h"
#include "LuaConstCMD.h"
#include "LuaConstCMDTYPE.h"
#include "LuaConstEngine.h"
#include "LuaConstGame.h"
#include "LuaConstPlatform.h"
#include "LuaDebugExtra.h"
#include "LuaSyncedRead.h"
#include "LuaInterCall.h"
#include "LuaLibs.h"
#include "LuaUnsyncedRead.h"
#include "LuaUICommand.h"
#include "LuaFeatureDefs.h"
#include "LuaUnitDefs.h"
#include "LuaWeaponDefs.h"
#include "LuaScream.h"
#include "LuaOpenGL.h"
#include "LuaUtils.h"
#include "LuaVFS.h"
#include "LuaVFSDownload.h"
#include "LuaZip.h"
#include "Game/Camera.h"
#include "Game/GlobalUnsynced.h"
#include "Game/UI/MiniMap.h"
#include "Rendering/GlobalRendering.h"
#include "Sim/Misc/GlobalSynced.h"
#include "Sim/Misc/LosHandler.h"
#include "Sim/Units/CommandAI/CommandDescription.h"
#include "Sim/Weapons/WeaponDefHandler.h"
#include "System/EventHandler.h"
#include "System/Log/ILog.h"
#include "System/FileSystem/FileHandler.h"
#include "System/FileSystem/VFSModes.h"
#include "System/Config/ConfigHandler.h"
#include "System/StringUtil.h"
#include "System/Threading/SpringThreading.h"

#include <cctype>

CONFIG(bool, LuaSocketEnabled)
	.defaultValue(true)
	.description("Enable LuaSocket support, allows Lua widgets to make TCP/UDP connections")
	.readOnly(true)
;


CLuaUI* luaUI = nullptr;


/******************************************************************************/
/******************************************************************************/

static spring::mutex m_singleton;

DECL_LOAD_HANDLER(CLuaUI, luaUI)
DECL_FREE_HANDLER(CLuaUI, luaUI)


/******************************************************************************/

/***
 * @class UI : Callins
 * @see Callins
 */

CLuaUI::CLuaUI()
: CLuaHandle("LuaUI", LUA_HANDLE_ORDER_UI, true, false)
{
	luaUI = this;

	if (!IsValid())
		return;

	UpdateTeams();

	queuedAction = ACTION_NOVALUE;

	haveShockFront = false;
	shockFrontMinArea  = 0.0f;
	shockFrontMinPower = 0.0f;
	shockFrontDistAdj  = 100.0f;

	const bool luaSocketEnabled = configHandler->GetBool("LuaSocketEnabled");

	const std::string mode = (CLuaHandle::GetDevMode()) ? SPRING_VFS_RAW_FIRST : SPRING_VFS_MOD;
	const std::string file = (CFileHandler::FileExists("luaui.lua", mode) ? "luaui.lua": "LuaUI/main.lua");
	std::string code = LoadFile(file, mode);

	LOG("LuaUI Entry Point: \"%s\"", file.c_str());
	LOG("LuaSocket Support: %s", (luaSocketEnabled? "enabled": "disabled"));

	if (code.empty()) {
		KillLua();
		return;
	}

	LuaLibs::OpenUnsynced(L);

	if (luaSocketEnabled)
		InitLuaSocket(L);

	lua_pushvalue(L, LUA_GLOBALSINDEX);

	// version of loadstring allowing bytecode in some situations
	LuaPushNamedCFunc(L, "loadstring", CLuaHandle::LoadStringData);

	AddBasicCalls(L); // into Global

	// load the spring libraries
	if (!LoadCFunctions(L)                                                   ||
	    !AddCommonModules(L)						 ||
	    !AddEntriesToTable(L, "VFS",         LuaVFS::PushUnsynced)           ||
	    !AddEntriesToTable(L, "VFS",         LuaZipFileReader::PushUnsynced) ||
	    !AddEntriesToTable(L, "VFS",         LuaZipFileWriter::PushUnsynced) ||
	    !AddEntriesToTable(L, "VFS",         LuaArchive::PushEntries)        ||
	    !AddEntriesToTable(L, "UnitDefs",    LuaUnitDefs::PushEntries)       ||
	    !AddEntriesToTable(L, "WeaponDefs",  LuaWeaponDefs::PushEntries)     ||
	    !AddEntriesToTable(L, "FeatureDefs", LuaFeatureDefs::PushEntries)    ||
	    !AddEntriesToTable(L, "Script",      LuaInterCall::PushEntriesLuaUI) ||
	    !AddEntriesToTable(L, "Script",      LuaScream::PushEntries)         ||
	    !AddEntriesToTable(L, "Spring",      LuaSyncedRead::PushEntries)     ||
	    !AddEntriesToTable(L, "Spring",      LuaUnsyncedCtrl::PushEntries)   ||
	    !AddEntriesToTable(L, "Spring",      LuaUnsyncedRead::PushEntries)   ||
	    !AddEntriesToTable(L, "Spring",      LuaUICommand::PushEntries)      ||
	    !AddEntriesToTable(L, "debug",       LuaDebugExtra::PushEntries)     ||
	    !AddEntriesToTable(L, "gl",          LuaOpenGL::PushEntries)         ||
	    !AddEntriesToTable(L, "GL",          LuaConstGL::PushEntries)        ||
	    !AddEntriesToTable(L, "Engine",      LuaConstEngine::PushEntries)    ||
	    !AddEntriesToTable(L, "Platform",    LuaConstPlatform::PushEntries)  ||
	    !AddEntriesToTable(L, "Game",        LuaConstGame::PushEntries)      ||
	    !AddEntriesToTable(L, "CMD",         LuaConstCMD::PushEntries)       ||
	    !AddEntriesToTable(L, "CMDTYPE",     LuaConstCMDTYPE::PushEntries)   ||
	    !AddEntriesToTable(L, "LOG",         LuaUtils::PushLogEntries)       ||
	    !AddEntriesToTable(L, "VFS",         LuaVFSDownload::PushEntries)
	) {
		KillLua();
		return;
	}

	lua_getglobal(L, "Script");
		LuaPushNamedCFunc(L, "GetWatchExplosion",    GetWatchExplosionDef);
		LuaPushNamedCFunc(L, "SetWatchExplosion",    SetWatchExplosionDef);
	lua_pop(L, 1); // Script

	InitializeRmlUi();

	watchExplosionDefs.resize(weaponDefHandler->NumWeaponDefs(), false);

	lua_settop(L, 0);
	if (!LoadCode(L, std::move(code), file)) {
		KillLua();
		return;
	}

	// register for call-ins
	eventHandler.AddClient(this);

	// update extra call-ins
	UpdateCallIn(L, "WorldTooltip");
	UpdateCallIn(L, "MapDrawCmd");
	UpdateCallIn(L, "DrawBuildSquare");

	lua_settop(L, 0);
}


CLuaUI::~CLuaUI()
{
	if (L != nullptr && secondaryHandlerRef != LUA_NOREF) {
		luaL_unref(L, LUA_REGISTRYINDEX, secondaryHandlerRef);
		secondaryHandlerRef = LUA_NOREF;
	}
	luaUI = nullptr;
}

#define GetWatchDef(DefType)                                                \
	int CLuaUI::GetWatch ## DefType ## Def(lua_State* L) {        \
		CLuaHandle* lhs = GetHandle(L);                         \
		const auto& vec = lhs->watch ## DefType ## Defs;                    \
                                                                            \
		const uint32_t defIdx = luaL_checkint(L, 1);                        \
                                                                           \
		if (defIdx >= vec.size())                                           \
			return 0;                                                       \
                                                                            \
		lua_pushboolean(L, vec[defIdx]);                                    \
		return 1;                                                           \
	}

#define SetWatchDef(DefType)                                                \
	int CLuaUI::SetWatch ## DefType ## Def(lua_State* L) {        \
		CLuaHandle* lhs = GetHandle(L);                         \
		auto& vec = lhs->watch ## DefType ## Defs;                          \
                                                                            \
		const uint32_t defIdx = luaL_checkint(L, 1);                        \
                                                                            \
		if (defIdx >= vec.size())                                           \
			return 0;                                                       \
                                                                            \
		vec[defIdx] = luaL_checkboolean(L, 2);                              \
		return 0;                                                           \
	}

GetWatchDef(Explosion)
SetWatchDef(Explosion)


string CLuaUI::LoadFile(const string& name, const std::string& mode) const
{
	CFileHandler f(name, mode);

	string code;
	if (!f.LoadStringData(code))
		code.clear();

	return code;
}


static bool IsDisallowedCallIn(const string& name)
{
	switch (hashString(name.c_str())) {
		case hashString("DrawUnit"      ): { return true; } break;
		case hashString("DrawFeature"   ): { return true; } break;
		case hashString("DrawShield"    ): { return true; } break;
		case hashString("DrawProjectile"): { return true; } break;
		case hashString("DrawMaterial"  ): { return true; } break;
		default                          : {              } break;
	}

	return false;
}

bool CLuaUI::HasCallIn(lua_State* L, const string& name) const
{
	// never allow these calls
	if (IsDisallowedCallIn(name))
		return false;

	return CLuaHandle::HasCallIn(L, name);
}


void CLuaUI::UpdateTeams()
{
	if (luaUI == nullptr)
		return;

	const bool allAccessCtrl = (gs->godMode == GODMODE_MAX_VAL);
	const bool  noAccessCtrl = (gs->godMode == 0 && gu->spectating);

	luaUI->SetFullCtrl(allAccessCtrl);
	luaUI->SetCtrlTeam(allAccessCtrl ? AllAccessTeam : (noAccessCtrl ? NoAccessTeam : gu->myTeam));
	luaUI->SetFullRead(gu->spectatingFullView);
	luaUI->SetReadTeam(luaUI->GetFullRead() ? AllAccessTeam : gu->myTeam);
	luaUI->SetReadAllyTeam(luaUI->GetFullRead() ? AllAccessTeam : gu->myAllyTeam);
	luaUI->SetSelectTeam(gu->spectatingFullSelect ? AllAccessTeam : gu->myTeam);
}


/******************************************************************************/
/******************************************************************************/

bool CLuaUI::LoadCFunctions(lua_State* L)
{
	lua_createtable(L, 0, 5);

	REGISTER_LUA_CFUNC(SetShockFrontFactors);
	REGISTER_LUA_CFUNC(SetSecondaryWindowHandler);
	REGISTER_LUA_CFUNC(GetSecondaryViewGeometry);
	REGISTER_LUA_CFUNC(GetSecondaryMouseState);
	REGISTER_LUA_CFUNC(IsSecondaryWindowActive);
	REGISTER_LUA_CFUNC(SetSecondaryWindowEnabled);
	REGISTER_LUA_CFUNC(SetSecondaryWindowResolution);
	REGISTER_LUA_CFUNC(SetSecondaryWindowLayout);
	REGISTER_LUA_CFUNC(SwapSecondaryWindowDisplays);
	REGISTER_LUA_CFUNC(GetSecondaryDisplayIndex);
	REGISTER_LUA_CFUNC(CreateAuxWindow);
	REGISTER_LUA_CFUNC(DestroyAuxWindow);
	REGISTER_LUA_CFUNC(ShowAuxWindow);
	REGISTER_LUA_CFUNC(SetAuxWindowResolution);
	REGISTER_LUA_CFUNC(GetAuxWindowCount);
	REGISTER_LUA_CFUNC(GetAuxWindowGeometry);
	REGISTER_LUA_CFUNC(SetAuxWindowHandler);
	REGISTER_LUA_CFUNC(GetRealWidgetHandler);

	lua_setglobal(L, "Spring");
	return true;
}

// Compatibility helper for drop-in user-widget bundles on unpatched BAR installs
// (removed on the upstream PR branch feat/secondary-monitor-window).
int CLuaUI::GetRealWidgetHandler(lua_State* L)
{
	if (globalRendering == nullptr || !globalRendering->secondaryWindowEnabled)
		return 0;

	lua_getglobal(L, "widgetHandler");
	if (lua_istable(L, -1))
		return 1;
	lua_pop(L, 1);

	lua_getglobal(L, "DrawScreen");
	if (lua_isfunction(L, -1)) {
		for (int i = 1; i <= 16; ++i) {
			const char* upName = lua_getupvalue(L, -1, i);
			if (upName == nullptr)
				break;
			if (std::strcmp(upName, "widgetHandler") == 0 && lua_istable(L, -1)) {
				lua_remove(L, -2);
				return 1;
			}
			lua_pop(L, 1);
		}
	}
	lua_pop(L, 1);
	return 0;
}

int CLuaUI::GetAuxHandlerRef(int auxId) const
{
	auto it = auxHandlerRefs.find(auxId);
	if (it != auxHandlerRefs.end() && it->second != LUA_NOREF)
		return it->second;
	if (auxId == 1)
		return secondaryHandlerRef;
	return LUA_NOREF;
}

/***
 * Register a Lua callback table for the primary secondary monitor window (auxiliary window 1).
 * @function Spring.SetSecondaryWindowHandler
 * @param handler table? Table with optional callbacks: `Draw`, `MousePress`, `MouseMove`, `MouseRelease`, `MouseWheel`, `Resize`.
 */
int CLuaUI::SetSecondaryWindowHandler(lua_State* L)
{
	if (luaUI == nullptr)
		return 0;

	if (luaUI->secondaryHandlerRef != LUA_NOREF) {
		luaL_unref(L, LUA_REGISTRYINDEX, luaUI->secondaryHandlerRef);
		luaUI->secondaryHandlerRef = LUA_NOREF;
	}

	if (lua_istable(L, 1)) {
		lua_pushvalue(L, 1);
		luaUI->secondaryHandlerRef = luaL_ref(L, LUA_REGISTRYINDEX);
	}
	return 0;
}

/***
 * Get the UI viewport geometry of the primary secondary monitor window.
 * @function Spring.GetSecondaryViewGeometry
 * @return number width
 * @return number uiHeight
 * @return number posX
 * @return number posY
 * @return number fullWidth
 * @return number fullHeight
 */
int CLuaUI::GetSecondaryViewGeometry(lua_State* L)
{
	const auto* primary = (globalRendering != nullptr && globalRendering->IsSecondaryWindowActive())
		? globalRendering->GetPrimaryAuxWindow()
		: nullptr;
	if (primary == nullptr) {
		lua_pushnumber(L, 0);
		lua_pushnumber(L, 0);
		lua_pushnumber(L, 0);
		lua_pushnumber(L, 0);
		lua_pushnumber(L, 0);
		lua_pushnumber(L, 0);
		return 6;
	}
	lua_pushnumber(L, primary->uiWidth);
	lua_pushnumber(L, primary->uiHeight);
	lua_pushnumber(L, primary->uiPosX);
	lua_pushnumber(L, 0);
	lua_pushnumber(L, primary->sizeX);
	lua_pushnumber(L, primary->sizeY);
	return 6;
}

/***
 * Get the mouse position and button states on the primary secondary monitor window.
 * @function Spring.GetSecondaryMouseState
 * @return number x
 * @return number y
 * @return boolean lmb
 * @return boolean mmb
 * @return boolean rmb
 * @return boolean offscreen
 */
int CLuaUI::GetSecondaryMouseState(lua_State* L)
{
	const auto* primary = (globalRendering != nullptr && globalRendering->IsSecondaryWindowActive())
		? globalRendering->GetPrimaryAuxWindow()
		: nullptr;
	if (primary == nullptr) {
		lua_pushnumber(L, 0);
		lua_pushnumber(L, 0);
		lua_pushboolean(L, false);
		lua_pushboolean(L, false);
		lua_pushboolean(L, false);
		lua_pushboolean(L, true);
		return 6;
	}
	lua_pushnumber(L, primary->mouseX - primary->uiPosX);
	lua_pushnumber(L, primary->sizeY - 1 - primary->mouseY);
	lua_pushboolean(L, primary->mouseButtons[1]);
	lua_pushboolean(L, primary->mouseButtons[2]);
	lua_pushboolean(L, primary->mouseButtons[3]);
	lua_pushboolean(L, !primary->mouseInside);
	return 6;
}

/***
 * Check whether the primary secondary monitor window is currently enabled and created.
 * @function Spring.IsSecondaryWindowActive
 * @return boolean active
 */
int CLuaUI::IsSecondaryWindowActive(lua_State* L)
{
	const auto* primary = (globalRendering != nullptr) ? globalRendering->GetPrimaryAuxWindow() : nullptr;
	lua_pushboolean(L, globalRendering != nullptr && globalRendering->secondaryWindowEnabled && primary != nullptr && primary->sdlWindow != nullptr);
	return 1;
}

/***
 * Enable or disable the primary secondary monitor window at runtime.
 * @function Spring.SetSecondaryWindowEnabled
 * @param enabled boolean
 */
int CLuaUI::SetSecondaryWindowEnabled(lua_State* L)
{
	if (globalRendering == nullptr)
		return 0;
	const bool enabled = luaL_optboolean(L, 1, false);
	globalRendering->SetSecondaryWindowEnabled(enabled);
	if (minimap != nullptr)
		minimap->UpdateGeometry();
	if (enabled && luaUI != nullptr && globalRendering->IsSecondaryWindowActive()) {
		if (const auto* primary = globalRendering->GetPrimaryAuxWindow())
			luaUI->SecondaryViewResize(primary->uiWidth, primary->uiHeight);
	}
	return 0;
}

/***
 * Set the resolution and borderless mode of the primary secondary monitor window.
 * @function Spring.SetSecondaryWindowResolution
 * @param width integer
 * @param height integer
 * @param borderless boolean? (Default: `true`)
 */
int CLuaUI::SetSecondaryWindowResolution(lua_State* L)
{
	if (globalRendering == nullptr)
		return 0;
	const int w = luaL_checkint(L, 1);
	const int h = luaL_checkint(L, 2);
	const bool borderless = luaL_optboolean(L, 3, true);
	globalRendering->SetSecondaryWindowResolution(w, h, borderless);
	if (minimap != nullptr)
		minimap->UpdateGeometry();
	if (luaUI != nullptr && globalRendering->IsSecondaryWindowActive()) {
		if (const auto* primary = globalRendering->GetPrimaryAuxWindow())
			luaUI->SecondaryViewResize(primary->uiWidth, primary->uiHeight);
	}
	return 0;
}

/***
 * Set the split layout mode of the primary secondary monitor window.
 * @function Spring.SetSecondaryWindowLayout
 * @param mode integer `0` = Auto, `1` = Portrait (minimap top), `2` = Landscape (secondary left, minimap top-right), `3` = Landscape (secondary right, minimap top-left).
 */
int CLuaUI::SetSecondaryWindowLayout(lua_State* L)
{
	if (globalRendering == nullptr)
		return 0;
	const int mode = luaL_checkint(L, 1);
	globalRendering->SetSecondaryWindowLayout(mode);
	if (minimap != nullptr)
		minimap->UpdateGeometry();
	if (luaUI != nullptr && globalRendering->IsSecondaryWindowActive()) {
		if (const auto* primary = globalRendering->GetPrimaryAuxWindow())
			luaUI->SecondaryViewResize(primary->uiWidth, primary->uiHeight);
	}
	return 0;
}

/***
 * Swap which displays host the main game window and the primary secondary monitor window.
 * @function Spring.SwapSecondaryWindowDisplays
 */
int CLuaUI::SwapSecondaryWindowDisplays(lua_State* L)
{
	if (globalRendering == nullptr)
		return 0;
	globalRendering->SwapSecondaryWindowDisplays();
	if (minimap != nullptr)
		minimap->UpdateGeometry();
	if (luaUI != nullptr && globalRendering->IsSecondaryWindowActive()) {
		if (const auto* primary = globalRendering->GetPrimaryAuxWindow())
			luaUI->SecondaryViewResize(primary->uiWidth, primary->uiHeight);
	}
	return 0;
}

/***
 * Get the 1-based display index currently hosting the primary secondary monitor window.
 * @function Spring.GetSecondaryDisplayIndex
 * @return integer displayIndex
 */
int CLuaUI::GetSecondaryDisplayIndex(lua_State* L)
{
	if (globalRendering == nullptr) {
		lua_pushnumber(L, 1);
		return 1;
	}
	lua_pushnumber(L, globalRendering->GetSecondaryDisplayIndex() + 1);
	return 1;
}

/***
 * Create a new auxiliary display window sharing the main OpenGL context.
 * @function Spring.CreateAuxWindow
 * @param opts table? Optional table: `{ title=string, display=integer (1-based, 0=auto), width=integer, height=integer, borderless=boolean, drawMinimap=boolean, minimapRatio=number, visible=boolean }`
 * @return integer auxId Stable 1-based auxiliary window ID (0 on failure).
 */
int CLuaUI::CreateAuxWindow(lua_State* L)
{
	if (globalRendering == nullptr) {
		lua_pushnumber(L, 0);
		return 1;
	}
	std::string title = "Recoil - Auxiliary Display";
	int displayIdx = -1;
	int w = 0;
	int h = 0;
	bool borderless = true;
	bool drawMinimap = false;
	float minimapRatio = 0.0f;
	bool visible = true;

	if (lua_istable(L, 1)) {
		lua_getfield(L, 1, "title");
		if (lua_isstring(L, -1)) title = lua_tostring(L, -1);
		lua_pop(L, 1);

		lua_getfield(L, 1, "display");
		if (lua_isnumber(L, -1)) displayIdx = lua_tointeger(L, -1) - 1;
		lua_pop(L, 1);

		lua_getfield(L, 1, "width");
		if (lua_isnumber(L, -1)) w = lua_tointeger(L, -1);
		lua_pop(L, 1);

		lua_getfield(L, 1, "height");
		if (lua_isnumber(L, -1)) h = lua_tointeger(L, -1);
		lua_pop(L, 1);

		lua_getfield(L, 1, "borderless");
		if (lua_isboolean(L, -1)) borderless = lua_toboolean(L, -1) != 0;
		lua_pop(L, 1);

		lua_getfield(L, 1, "drawMinimap");
		if (lua_isboolean(L, -1)) drawMinimap = lua_toboolean(L, -1) != 0;
		lua_pop(L, 1);

		lua_getfield(L, 1, "minimapRatio");
		if (lua_isnumber(L, -1)) minimapRatio = static_cast<float>(lua_tonumber(L, -1));
		lua_pop(L, 1);

		lua_getfield(L, 1, "visible");
		if (lua_isboolean(L, -1)) visible = lua_toboolean(L, -1) != 0;
		lua_pop(L, 1);
	}

	const int auxId = globalRendering->CreateAuxWindow(title.c_str(), displayIdx, w, h, borderless, drawMinimap, minimapRatio);
	if (auxId > 0 && visible)
		globalRendering->ShowAuxWindow(auxId, true);
	lua_pushnumber(L, auxId);
	return 1;
}

/***
 * Destroy an auxiliary display window by ID.
 * @function Spring.DestroyAuxWindow
 * @param auxId integer
 * @return boolean destroyed
 */
int CLuaUI::DestroyAuxWindow(lua_State* L)
{
	if (globalRendering == nullptr) {
		lua_pushboolean(L, false);
		return 1;
	}
	const int auxId = luaL_checkint(L, 1);
	if (luaUI != nullptr) {
		auto it = luaUI->auxHandlerRefs.find(auxId);
		if (it != luaUI->auxHandlerRefs.end()) {
			if (it->second != LUA_NOREF)
				luaL_unref(L, LUA_REGISTRYINDEX, it->second);
			luaUI->auxHandlerRefs.erase(it);
		}
	}
	lua_pushboolean(L, globalRendering->DestroyAuxWindow(auxId));
	return 1;
}

/***
 * Show or hide an auxiliary display window by ID.
 * @function Spring.ShowAuxWindow
 * @param auxId integer
 * @param show boolean
 * @return boolean ok
 */
int CLuaUI::ShowAuxWindow(lua_State* L)
{
	if (globalRendering == nullptr) {
		lua_pushboolean(L, false);
		return 1;
	}
	const int auxId = luaL_checkint(L, 1);
	const bool show = luaL_optboolean(L, 2, true);
	lua_pushboolean(L, globalRendering->ShowAuxWindow(auxId, show));
	return 1;
}

/***
 * Set the resolution and borderless mode of an auxiliary display window by ID.
 * @function Spring.SetAuxWindowResolution
 * @param auxId integer
 * @param width integer
 * @param height integer
 * @param borderless boolean? (Default: `true`)
 */
int CLuaUI::SetAuxWindowResolution(lua_State* L)
{
	if (globalRendering == nullptr)
		return 0;
	const int auxId = luaL_checkint(L, 1);
	const int w = luaL_checkint(L, 2);
	const int h = luaL_checkint(L, 3);
	const bool borderless = luaL_optboolean(L, 4, true);
	globalRendering->SetAuxWindowResolution(auxId, w, h, borderless);
	if (const auto* aw = globalRendering->GetAuxWindow(auxId)) {
		if (aw->drawMinimap && minimap != nullptr)
			minimap->UpdateGeometry();
		if (luaUI != nullptr && aw->visible)
			luaUI->AuxViewResize(auxId, aw->uiWidth, aw->uiHeight);
	}
	return 0;
}

/***
 * Get the number of currently created auxiliary display windows.
 * @function Spring.GetAuxWindowCount
 * @return integer count
 */
int CLuaUI::GetAuxWindowCount(lua_State* L)
{
	lua_pushnumber(L, globalRendering != nullptr ? static_cast<int>(globalRendering->auxWindows.size()) : 0);
	return 1;
}

/***
 * Get the geometry and display index of an auxiliary display window by ID.
 * @function Spring.GetAuxWindowGeometry
 * @param auxId integer
 * @return number width
 * @return number uiHeight
 * @return number fullHeight
 * @return number minimapHeight
 * @return integer displayIndex (1-based)
 */
int CLuaUI::GetAuxWindowGeometry(lua_State* L)
{
	const int auxId = luaL_checkint(L, 1);
	const auto* aw = (globalRendering != nullptr) ? globalRendering->GetAuxWindow(auxId) : nullptr;
	if (aw == nullptr) {
		lua_pushnumber(L, 0);
		lua_pushnumber(L, 0);
		lua_pushnumber(L, 0);
		lua_pushnumber(L, 0);
		lua_pushnumber(L, 0);
		return 5;
	}
	lua_pushnumber(L, aw->uiWidth);
	lua_pushnumber(L, aw->uiHeight);
	lua_pushnumber(L, aw->sizeY);
	lua_pushnumber(L, aw->minimapSizeY);
	lua_pushnumber(L, aw->displayIndex + 1);
	return 5;
}

/***
 * Register a Lua callback table for a specific auxiliary display window.
 * @function Spring.SetAuxWindowHandler
 * @param auxId integer
 * @param handler table? Table with optional callbacks: `Draw`, `MousePress`, `MouseMove`, `MouseRelease`, `MouseWheel`, `Resize`.
 */
int CLuaUI::SetAuxWindowHandler(lua_State* L)
{
	if (luaUI == nullptr)
		return 0;
	const int auxId = luaL_checkint(L, 1);
	auto it = luaUI->auxHandlerRefs.find(auxId);
	if (it != luaUI->auxHandlerRefs.end() && it->second != LUA_NOREF) {
		luaL_unref(L, LUA_REGISTRYINDEX, it->second);
		luaUI->auxHandlerRefs.erase(it);
	}
	if (lua_istable(L, 2)) {
		lua_pushvalue(L, 2);
		luaUI->auxHandlerRefs[auxId] = luaL_ref(L, LUA_REGISTRYINDEX);
	}
	return 0;
}

void CLuaUI::DrawAuxScreen(int auxId)
{
	const int handlerRef = GetAuxHandlerRef(auxId);
	const auto* aw = (globalRendering != nullptr) ? globalRendering->GetAuxWindow(auxId) : nullptr;
	if (L == nullptr || handlerRef == LUA_NOREF || aw == nullptr || aw->sdlWindow == nullptr || !aw->visible)
		return;

	LUA_CALL_IN_CHECK(L);
	luaL_checkstack(L, 6, __func__);

	const int top = lua_gettop(L);
	lua_rawgeti(L, LUA_REGISTRYINDEX, handlerRef);
	if (!lua_istable(L, -1)) {
		lua_settop(L, top);
		return;
	}
	lua_getfield(L, -1, "Draw");
	if (!lua_isfunction(L, -1)) {
		lua_settop(L, top);
		return;
	}

	CGlobalRendering::ScopedSecondaryViewport scopedVp(globalRendering, *aw, true);
	LuaOpenGL::EnableDrawScreen();
	LuaOpenGL::SetDrawingEnabled(L, true);

	lua_pushnumber(L, aw->uiWidth);
	lua_pushnumber(L, aw->uiHeight);
	if (lua_pcall(L, 2, 0, 0) != 0) {
		LOG_L(L_ERROR, "[CLuaUI::%s] %s", __func__, lua_tostring(L, -1));
	}

	LuaOpenGL::SetDrawingEnabled(L, false);
	LuaOpenGL::DisableDrawScreen();
	lua_settop(L, top);
}

bool CLuaUI::AuxMousePress(int auxId, int x, int y, int button)
{
	const int handlerRef = GetAuxHandlerRef(auxId);
	const auto* aw = (globalRendering != nullptr) ? globalRendering->GetAuxWindow(auxId) : nullptr;
	if (L == nullptr || handlerRef == LUA_NOREF || aw == nullptr || !aw->visible)
		return false;

	LUA_CALL_IN_CHECK(L, false);
	luaL_checkstack(L, 6, __func__);

	const int top = lua_gettop(L);
	lua_rawgeti(L, LUA_REGISTRYINDEX, handlerRef);
	if (!lua_istable(L, -1)) {
		lua_settop(L, top);
		return false;
	}
	lua_getfield(L, -1, "MousePress");
	if (!lua_isfunction(L, -1)) {
		lua_settop(L, top);
		return false;
	}

	CGlobalRendering::ScopedSecondaryViewport scopedVp(globalRendering, *aw, false);
	lua_pushnumber(L, x);
	lua_pushnumber(L, y);
	lua_pushnumber(L, button);
	bool handled = false;
	if (lua_pcall(L, 3, 1, 0) != 0) {
		LOG_L(L_ERROR, "[CLuaUI::%s] %s", __func__, lua_tostring(L, -1));
	} else {
		handled = lua_toboolean(L, -1) != 0;
	}
	lua_settop(L, top);
	return handled;
}

void CLuaUI::AuxMouseMove(int auxId, int x, int y, int dx, int dy, int button)
{
	const int handlerRef = GetAuxHandlerRef(auxId);
	const auto* aw = (globalRendering != nullptr) ? globalRendering->GetAuxWindow(auxId) : nullptr;
	if (L == nullptr || handlerRef == LUA_NOREF || aw == nullptr || !aw->visible)
		return;

	LUA_CALL_IN_CHECK(L);
	luaL_checkstack(L, 8, __func__);

	const int top = lua_gettop(L);
	lua_rawgeti(L, LUA_REGISTRYINDEX, handlerRef);
	if (!lua_istable(L, -1)) {
		lua_settop(L, top);
		return;
	}
	lua_getfield(L, -1, "MouseMove");
	if (!lua_isfunction(L, -1)) {
		lua_settop(L, top);
		return;
	}

	CGlobalRendering::ScopedSecondaryViewport scopedVp(globalRendering, *aw, false);
	lua_pushnumber(L, x);
	lua_pushnumber(L, y);
	lua_pushnumber(L, dx);
	lua_pushnumber(L, dy);
	lua_pushnumber(L, button);
	if (lua_pcall(L, 5, 0, 0) != 0) {
		LOG_L(L_ERROR, "[CLuaUI::%s] %s", __func__, lua_tostring(L, -1));
	}
	lua_settop(L, top);
}

void CLuaUI::AuxMouseRelease(int auxId, int x, int y, int button)
{
	const int handlerRef = GetAuxHandlerRef(auxId);
	const auto* aw = (globalRendering != nullptr) ? globalRendering->GetAuxWindow(auxId) : nullptr;
	if (L == nullptr || handlerRef == LUA_NOREF || aw == nullptr || !aw->visible)
		return;

	LUA_CALL_IN_CHECK(L);
	luaL_checkstack(L, 6, __func__);

	const int top = lua_gettop(L);
	lua_rawgeti(L, LUA_REGISTRYINDEX, handlerRef);
	if (!lua_istable(L, -1)) {
		lua_settop(L, top);
		return;
	}
	lua_getfield(L, -1, "MouseRelease");
	if (!lua_isfunction(L, -1)) {
		lua_settop(L, top);
		return;
	}

	CGlobalRendering::ScopedSecondaryViewport scopedVp(globalRendering, *aw, false);
	lua_pushnumber(L, x);
	lua_pushnumber(L, y);
	lua_pushnumber(L, button);
	if (lua_pcall(L, 3, 0, 0) != 0) {
		LOG_L(L_ERROR, "[CLuaUI::%s] %s", __func__, lua_tostring(L, -1));
	}
	lua_settop(L, top);
}

bool CLuaUI::AuxMouseWheel(int auxId, bool up, float value)
{
	const int handlerRef = GetAuxHandlerRef(auxId);
	const auto* aw = (globalRendering != nullptr) ? globalRendering->GetAuxWindow(auxId) : nullptr;
	if (L == nullptr || handlerRef == LUA_NOREF || aw == nullptr || !aw->visible)
		return false;

	LUA_CALL_IN_CHECK(L, false);
	luaL_checkstack(L, 6, __func__);

	const int top = lua_gettop(L);
	lua_rawgeti(L, LUA_REGISTRYINDEX, handlerRef);
	if (!lua_istable(L, -1)) {
		lua_settop(L, top);
		return false;
	}
	lua_getfield(L, -1, "MouseWheel");
	if (!lua_isfunction(L, -1)) {
		lua_settop(L, top);
		return false;
	}

	CGlobalRendering::ScopedSecondaryViewport scopedVp(globalRendering, *aw, false);
	lua_pushboolean(L, up);
	lua_pushnumber(L, value);
	bool handled = false;
	if (lua_pcall(L, 2, 1, 0) != 0) {
		LOG_L(L_ERROR, "[CLuaUI::%s] %s", __func__, lua_tostring(L, -1));
	} else {
		handled = lua_toboolean(L, -1) != 0;
	}
	lua_settop(L, top);
	return handled;
}

void CLuaUI::AuxViewResize(int auxId, int w, int h)
{
	const int handlerRef = GetAuxHandlerRef(auxId);
	const auto* aw = (globalRendering != nullptr) ? globalRendering->GetAuxWindow(auxId) : nullptr;
	if (L == nullptr || handlerRef == LUA_NOREF || aw == nullptr || !aw->visible)
		return;

	LUA_CALL_IN_CHECK(L);
	luaL_checkstack(L, 6, __func__);

	const int top = lua_gettop(L);
	lua_rawgeti(L, LUA_REGISTRYINDEX, handlerRef);
	if (!lua_istable(L, -1)) {
		lua_settop(L, top);
		return;
	}
	lua_getfield(L, -1, "Resize");
	if (!lua_isfunction(L, -1)) {
		lua_settop(L, top);
		return;
	}

	CGlobalRendering::ScopedSecondaryViewport scopedVp(globalRendering, *aw, false);
	lua_pushnumber(L, w);
	lua_pushnumber(L, h);
	if (lua_pcall(L, 2, 0, 0) != 0) {
		LOG_L(L_ERROR, "[CLuaUI::%s] %s", __func__, lua_tostring(L, -1));
	}
	lua_settop(L, top);
}

void CLuaUI::DrawSecondaryScreen()
{
	DrawAuxScreen(1);
}

bool CLuaUI::SecondaryMousePress(int x, int y, int button)
{
	return AuxMousePress(1, x, y, button);
}

void CLuaUI::SecondaryMouseMove(int x, int y, int dx, int dy, int button)
{
	AuxMouseMove(1, x, y, dx, dy, button);
}

void CLuaUI::SecondaryMouseRelease(int x, int y, int button)
{
	AuxMouseRelease(1, x, y, button);
}

bool CLuaUI::SecondaryMouseWheel(bool up, float value)
{
	return AuxMouseWheel(1, up, value);
}

void CLuaUI::SecondaryViewResize(int w, int h)
{
	AuxViewResize(1, w, h);
}


/******************************************************************************/
/******************************************************************************/

/***
 * @function UI:ConfigureLayout
 */
bool CLuaUI::ConfigureLayout(const string& command)
{
	LUA_CALL_IN_CHECK(L, true);
	luaL_checkstack(L, 2, __func__);
	static const LuaHashString cmdStr(__func__);
	if (!cmdStr.GetGlobalFunc(L))
		return false; // the call is not defined

	lua_pushsstring(L, command);

	// call the routine
	return RunCallIn(L, cmdStr, 1, 0);
}



static inline float fuzzRand(float fuzz)
{
	return (1.0f + fuzz) - ((2.0f * fuzz) * guRNG.NextFloat());
}


void CLuaUI::ShockFront(const float3& pos, float power, float areaOfEffect, const float* distMod)
{
	if (!haveShockFront)
		return;
	if (power <= 0.0f)
		return;
	if (areaOfEffect < shockFrontMinArea && distMod == nullptr)
		return;

	float3 gap = (camera->GetPos() - pos);

	const float shockFrontDistMod = this->shockFrontDistAdj;
	float dist = gap.Length() + shockFrontDistMod;

	if ((power /= (dist * dist)) < shockFrontMinPower && distMod == nullptr)
		return;

	LUA_CALL_IN_CHECK(L);

	luaL_checkstack(L, 6, __func__);
	static const LuaHashString cmdStr(__func__);

	if (!cmdStr.GetGlobalFunc(L)) {
		haveShockFront = false; //FIXME improve in GameHelper.cpp and pipe instead through eventHandler?
		return; // the call is not defined
	}

	if (!gu->spectatingFullView && !losHandler->InLos(pos, gu->myAllyTeam)) {
		gap.x *= fuzzRand(0.25f);
		gap.y *= fuzzRand(0.25f);
		gap.z *= fuzzRand(0.25f);
		dist = gap.Length() + shockFrontDistMod;
	}
	const float3 dir = (gap / dist); // normalize

	lua_pushnumber(L, power);
	lua_pushnumber(L, dir.x);
	lua_pushnumber(L, dir.y);
	lua_pushnumber(L, dir.z);

	// call the routine
	RunCallIn(L, cmdStr, 4, 0);
}


/******************************************************************************/

bool CLuaUI::LayoutButtons(
	int& xButtons,
	int& yButtons,
	const vector<SCommandDescription>& cmds,
	vector<int>& removeCmds,
	vector<SCommandDescription>& customCmds,
	vector<int>& onlyTextureCmds,
	vector<ReStringPair>& reTextureCmds,
	vector<ReStringPair>& reNamedCmds,
	vector<ReStringPair>& reTooltipCmds,
	vector<ReParamsPair>& reParamsCmds,
	spring::unordered_map<int, int>& buttonList,
	string& menuName
) {
	customCmds.clear();
	removeCmds.clear();
	reTextureCmds.clear();
	reNamedCmds.clear();
	reTooltipCmds.clear();
	onlyTextureCmds.clear();
	buttonList.clear();
	menuName = "";

	LUA_CALL_IN_CHECK(L, false);
	luaL_checkstack(L, 6, __func__);
	const int top = lua_gettop(L);

	static const LuaHashString cmdStr(__func__);
	if (!cmdStr.GetGlobalFunc(L))
		return false;

	lua_pushnumber(L, xButtons);
	lua_pushnumber(L, yButtons);
	lua_pushnumber(L, cmds.size());

	if (!BuildCmdDescTable(L, cmds)) {
		lua_settop(L, top);
		return false;
	}

	// call the function
	if (!RunCallIn(L, cmdStr, 4, LUA_MULTRET)) {
		lua_settop(L, top);
		return false;
	}

	// get the results
	const int args = lua_gettop(L) - top;

	if (lua_israwstring(L, -1) &&
	    (string(lua_tostring(L, -1)) == "disabled")) {
		lua_settop(L, top);
		return false; // no warnings
	}
	else if (args != 11) {
		LOG_L(L_WARNING, "LayoutButtons() bad number of return values (%i)", args);
		lua_settop(L, top);
		return false;
	}

	if (!lua_isstring(L, 1)) {
		LOG_L(L_WARNING, "LayoutButtons() bad menuName value");
		lua_settop(L, top);
		return false;
	}
	menuName = string(lua_tostring(L, 1), lua_strlen(L, 1));

	if (!lua_isnumber(L, 2) || !lua_isnumber(L, 3)) {
		LOG_L(L_WARNING, "LayoutButtons() bad xButtons or yButtons values");
		lua_settop(L, top);
		return false;
	}
	xButtons = lua_toint(L, 2);
	yButtons = lua_toint(L, 3);

	if (!GetLuaIntList(L, 4, removeCmds)) {
		LOG_L(L_WARNING, "LayoutButtons() bad removeCommands table");
		lua_settop(L, top);
		return false;
	}

	if (!GetLuaCmdDescList(L, 5, customCmds)) {
		LOG_L(L_WARNING, "LayoutButtons() bad customCommands table");
		lua_settop(L, top);
		return false;
	}

	if (!GetLuaIntList(L, 6, onlyTextureCmds)) {
		LOG_L(L_WARNING, "LayoutButtons() bad onlyTexture table");
		lua_settop(L, top);
		return false;
	}

	if (!GetLuaReStringList(L, 7, reTextureCmds)) {
		LOG_L(L_WARNING, "LayoutButtons() bad reTexture table");
		lua_settop(L, top);
		return false;
	}

	if (!GetLuaReStringList(L, 8, reNamedCmds)) {
		LOG_L(L_WARNING, "LayoutButtons() bad reNamed table");
		lua_settop(L, top);
		return false;
	}

	if (!GetLuaReStringList(L, 9, reTooltipCmds)) {
		LOG_L(L_WARNING, "LayoutButtons() bad reTooltip table");
		lua_settop(L, top);
		return false;
	}

	if (!GetLuaReParamsList(L, 10, reParamsCmds)) {
		LOG_L(L_WARNING, "LayoutButtons() bad reParams table");
		lua_settop(L, top);
		return false;
	}

	if (!GetLuaIntMap(L, 11, buttonList)) {
		LOG_L(L_WARNING, "LayoutButtons() bad buttonList table");
		lua_settop(L, top);
		return false;
	}

	lua_settop(L, top);

	return true;
}


bool CLuaUI::BuildCmdDescTable(lua_State* L, const vector<SCommandDescription>& cmds)
{
	lua_createtable(L, cmds.size(), 0);

	for (size_t i = 0; i < cmds.size(); i++) {
		lua_pushnumber(L, i + CMD_INDEX_OFFSET);
		LuaUtils::PushCommandDesc(L, cmds[i]);
		lua_rawset(L, -3);
	}

	return true;
}


bool CLuaUI::GetLuaIntMap(lua_State* L, int index, spring::unordered_map<int, int>& intMap)
{
	const int table = index;
	if (!lua_istable(L, table))
		return false;

	for (lua_pushnil(L); lua_next(L, table) != 0; lua_pop(L, 1)) {
		if (!lua_isnumber(L, -1) || !lua_israwnumber(L, -2)) {
			lua_pop(L, 2);
			return false;
		}
		const int key = lua_toint(L, -2);
		const int value = lua_toint(L, -1) - CMD_INDEX_OFFSET;
		intMap[key] = value;
	}

	return true;
}


bool CLuaUI::GetLuaIntList(lua_State* L, int index, vector<int>& intList)
{
	const int table = index;
	if (!lua_istable(L, table)) {
		return false;
	}
	for (lua_pushnil(L); lua_next(L, table) != 0; lua_pop(L, 1)) {
		if (!lua_isnumber(L, -1)) { // the value  (key is at -2)
			lua_pop(L, 2);
			return false;
		}
		const int value = lua_toint(L, -1) - CMD_INDEX_OFFSET;
		intList.push_back(value);
	}

	return true;
}


bool CLuaUI::GetLuaReStringList(lua_State* L, int index,
                                vector<ReStringPair>& reStringList)
{
	const int table = index;
	if (!lua_istable(L, table)) {
		return false;
	}

	for (lua_pushnil(L); lua_next(L, table) != 0; lua_pop(L, 1)) {
		if (!lua_israwnumber(L, -2) || !lua_isstring(L, -1)) {
			lua_pop(L, 2);
			return false;
		}
		ReStringPair rp;
		rp.cmdIndex = lua_toint(L, -2) - CMD_INDEX_OFFSET;
		rp.texture = lua_tostring(L, -1);
		reStringList.push_back(rp);
	}

	return true;
}


bool CLuaUI::GetLuaReParamsList(lua_State* L, int index,
                                vector<ReParamsPair>& reParamsCmds)
{
	const int table = index;
	if (!lua_istable(L, table)) {
		return false;
	}

	for (lua_pushnil(L); lua_next(L, table) != 0; lua_pop(L, 1)) {
		if (!lua_israwnumber(L, -2) || !lua_istable(L, -1)) {
			lua_pop(L, 2);
			return false;
		}
		ReParamsPair paramsPair;
		paramsPair.cmdIndex = lua_toint(L, -2) - CMD_INDEX_OFFSET;
		const int paramTable = lua_gettop(L);
		for (lua_pushnil(L); lua_next(L, paramTable) != 0; lua_pop(L, 1)) {
			if (!lua_israwnumber(L, -2) || !lua_isstring(L, -1)) {
				lua_pop(L, 4);
				return false;
			}
			const int paramIndex = lua_toint(L, -2);
			const string paramValue = string(lua_tostring(L, -1), lua_strlen(L, -1));
			paramsPair.params[paramIndex] = paramValue;
		}
		reParamsCmds.push_back(paramsPair);
	}

	return true;
}


bool CLuaUI::GetLuaCmdDescList(lua_State* L, int index, vector<SCommandDescription>& cmdDescs)
{
	const int table = index;
	if (!lua_istable(L, table))
		return false;

	int paramIndex = 1;
	for (lua_rawgeti(L, table, paramIndex);
	     lua_istable(L, -1);
	     lua_pop(L, 1), paramIndex++, lua_rawgeti(L, table, paramIndex)) {
		SCommandDescription cd;
		cd.id   = CMD_INTERNAL;
		cd.type = CMDTYPE_CUSTOM;
		const int cmdDescTable = lua_gettop(L);
		for (lua_pushnil(L); lua_next(L, cmdDescTable) != 0; lua_pop(L, 1)) {
			if (lua_israwstring(L, -2) && lua_isstring(L, -1)) {
				const string key = StringToLower(string(lua_tostring(L, -2), lua_strlen(L, -2)));
				const string value(lua_tostring(L, -1), lua_strlen(L, -1));
				if (key == "id") {
					cd.id = atoi(value.c_str());
				} else if (key == "type") {
					cd.type = atoi(value.c_str());
				} else if (key == "name") {
					cd.name = value;
				} else if (key == "action") {
					cd.action = value;
				} else if (key == "texture") {
					cd.iconname = value;
				} else if (key == "cursor") {
					cd.mouseicon = value;
				} else if (key == "tooltip") {
					cd.tooltip = value;
				} else if (key == "nwtext") {
					cd.params.push_back(string("$nw$") + value);
				} else if (key == "swtext") {
					cd.params.push_back(string("$sw$") + value);
				} else if (key == "netext") {
					cd.params.push_back(string("$ne$") + value);
				} else if (key == "setext") {
					cd.params.push_back(string("$se$") + value);
				} else {
					LOG_L(L_WARNING, "GetLuaCmdDescList() unknown key (%s)", key.c_str());
				}
			}
			else if (lua_israwstring(L, -2) && lua_istable(L, -1)) {
				const string key = StringToLower(lua_tostring(L, -2));
				if (key != "actions") {
					LOG_L(L_WARNING, "GetLuaCmdDescList() non \"actions\" table: %s",
							key.c_str());
					continue;
				}
				const int actionsTable = lua_gettop(L);
				for (lua_pushnil(L); lua_next(L, actionsTable) != 0; lua_pop(L, 1)) {
					if (lua_isstring(L, -1)) {
						string action = lua_tostring(L, -1);
						if (action[0] != '@') {
							action = "@@" + action;
						}
						cd.params.push_back(action);
					}
				}
			}
			else {
				LOG_L(L_WARNING, "GetLuaCmdDescList() bad entry");
			}
		}
		cmdDescs.push_back(cd);
	}

	if (!lua_isnil(L, -1)) {
		LOG_L(L_WARNING, "GetLuaCmdDescList() entry %i is not a table", paramIndex);
		lua_pop(L, 1);
		return false;
	}
	lua_pop(L, 1);

	return true;
}


/******************************************************************************/
/******************************************************************************/
//
// Lua Callbacks
//

/***
 * @function Spring.SetShockFrontFactors
 * @param minArea number?
 * @param minPower number?
 * @param distAdj number?
 */
int CLuaUI::SetShockFrontFactors(lua_State* L)
{
	luaUI->haveShockFront = true;

	if (lua_isnumber(L, 1))
		luaUI->shockFrontMinArea = std::max(0.0f, lua_tofloat(L, 1));

	if (lua_isnumber(L, 2))
		luaUI->shockFrontMinPower = std::max(0.0f, lua_tofloat(L, 2));

	if (lua_isnumber(L, 3))
		luaUI->shockFrontDistAdj = std::max(1.0f, lua_tofloat(L, 3));

	return 0;
}

/******************************************************************************/
/******************************************************************************/
