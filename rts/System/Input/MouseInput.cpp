/* This file is part of the Spring engine (GPL v2 or later), see LICENSE.html */

/*
	This workaround fixes the windows slow mouse movement problem
	(happens on full-screen mode + pressing keys).
	The code hacks around the mouse input from DirectInput,
	which SDL uses in full-screen mode.
	Instead it installs a window message proc and reads input from WM_MOUSEMOVE.
	On non-windows, the normal SDL events are used for mouse input

	new:
	It also workarounds a issue with SDL+windows and hardware cursors
	(->it has to block WM_SETCURSOR),
	so it is used now always even in window mode!

	newer:
	SDL_Event struct is used for new input handling.
	Several people confirmed its working.
*/


#include "MouseInput.h"
#include "InputHandler.h"
#include "KeyInput.h"

#include "Game/UI/KeyBindings.h"
#include "Game/UI/MouseHandler.h"
#include "Game/UI/MiniMap.h"
#include "Lua/LuaUI.h"
#include "Rendering/GlobalRendering.h"
#include "System/MainDefines.h"
#include "System/SafeUtil.h"

#include <SDL_events.h>
#include <SDL_hints.h>
#include <SDL_syswm.h>


IMouseInput* mouseInput = nullptr;

IMouseInput::IMouseInput(bool relModeWarp)
{
	inputCon = input.AddHandler([this](const SDL_Event& event) { return this->HandleSDLMouseEvent(event); });
	#ifndef HEADLESS
	// Windows 10 FCU (Fall Creators Update) causes spurious SDL_MOUSEMOTION
	// events to be generated with SDL_HINT_MOUSE_RELATIVE_MODE_WARP enabled
	//
	// while Spring did not previously set this hint and SDL defaults to raw
	// input, the update also affects MMB scrolling via SDL_WarpMouseInWindow
	// (our ancient manually implemented method of achieving relative motion)
	//
	// win32 SDL hides these events in 2.0.8 only if mouse->relative_mode_warp
	// (which configures relative mouse mode to *internally* use mouse warping
	// instead of raw input and gets toggled by SDL_SetRelativeMouseMode based
	// on the hint given here); the alternative to RMW would be to *duplicate*
	// the SDL patch in WarpPos
	SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_MODE_WARP, relModeWarp? "1": "0");
	#endif
}

IMouseInput::~IMouseInput()
{
	#ifndef HEADLESS
	SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_MODE_WARP, "0");
	#endif
}


bool IMouseInput::HandleSDLMouseEvent(const SDL_Event& event)
{
	// Route secondary window mouse events to minimap (top half) and secondary LuaUI (bottom half)
	if (globalRendering != nullptr && globalRendering->IsSecondaryWindowActive()) {
		uint32_t evWinId = 0;
		switch (event.type) {
			case SDL_MOUSEMOTION:     evWinId = event.motion.windowID; break;
			case SDL_MOUSEBUTTONDOWN:
			case SDL_MOUSEBUTTONUP:   evWinId = event.button.windowID; break;
			case SDL_MOUSEWHEEL:      evWinId = event.wheel.windowID;  break;
			case SDL_WINDOWEVENT:     evWinId = event.window.windowID; break;
			default: break;
		}
		if (evWinId != 0 && evWinId == globalRendering->sdlWindow2Id) {
			static bool secMinimapOwned = false;
			static int secActiveButton = 0;
			switch (event.type) {
				case SDL_MOUSEMOTION: {
					const int prevX = globalRendering->secMouseX;
					const int prevY = globalRendering->secMouseY;
					globalRendering->secMouseX = event.motion.x;
					globalRendering->secMouseY = event.motion.y;
					globalRendering->secMouseInside = true;
					const int dx = event.motion.x - prevX;
					const int dy = event.motion.y - prevY;
					if (secMinimapOwned && minimap != nullptr) {
						globalRendering->renderingSecondaryWindow = true;
						minimap->MouseMove(event.motion.x, event.motion.y, dx, dy, secActiveButton);
						globalRendering->renderingSecondaryWindow = false;
					} else if (luaUI != nullptr) {
						const int luaY = globalRendering->win2SizeY - 1 - event.motion.y;
						luaUI->SecondaryMouseMove(event.motion.x, luaY, dx, -dy, secActiveButton);
					}
				} break;
				case SDL_MOUSEBUTTONDOWN: {
					KeyInput::Update(keyBindings.GetFakeMetaKey());
					globalRendering->secMouseX = event.button.x;
					globalRendering->secMouseY = event.button.y;
					globalRendering->secMouseInside = true;
					const int btn = event.button.button;
					if (btn >= 0 && btn < static_cast<int>(globalRendering->secMouseButtons.size()))
						globalRendering->secMouseButtons[btn] = true;
					secActiveButton = btn;
					if (event.button.y < globalRendering->win2MinimapSizeY && minimap != nullptr) {
						globalRendering->renderingSecondaryWindow = true;
						secMinimapOwned = minimap->MousePress(event.button.x, event.button.y, btn);
						globalRendering->renderingSecondaryWindow = false;
					} else {
						secMinimapOwned = false;
						if (luaUI != nullptr) {
							const int luaY = globalRendering->win2SizeY - 1 - event.button.y;
							luaUI->SecondaryMousePress(event.button.x, luaY, btn);
						}
					}
				} break;
				case SDL_MOUSEBUTTONUP: {
					KeyInput::Update(keyBindings.GetFakeMetaKey());
					globalRendering->secMouseX = event.button.x;
					globalRendering->secMouseY = event.button.y;
					const int btn = event.button.button;
					if (btn >= 0 && btn < static_cast<int>(globalRendering->secMouseButtons.size()))
						globalRendering->secMouseButtons[btn] = false;
					if (secMinimapOwned && minimap != nullptr) {
						globalRendering->renderingSecondaryWindow = true;
						minimap->MouseRelease(event.button.x, event.button.y, btn);
						globalRendering->renderingSecondaryWindow = false;
						secMinimapOwned = false;
					} else if (luaUI != nullptr) {
						const int luaY = globalRendering->win2SizeY - 1 - event.button.y;
						luaUI->SecondaryMouseRelease(event.button.x, luaY, btn);
					}
					secActiveButton = 0;
				} break;
				case SDL_MOUSEWHEEL: {
					const bool up = event.wheel.y > 0;
					const float val = static_cast<float>(event.wheel.y);
					if (globalRendering->secMouseY < globalRendering->win2MinimapSizeY && minimap != nullptr) {
						globalRendering->renderingSecondaryWindow = true;
						minimap->MouseWheel(up, val);
						globalRendering->renderingSecondaryWindow = false;
					} else if (luaUI != nullptr) {
						luaUI->SecondaryMouseWheel(up, val);
					}
				} break;
				case SDL_WINDOWEVENT: {
					if (event.window.event == SDL_WINDOWEVENT_ENTER) {
						globalRendering->secMouseInside = true;
					} else if (event.window.event == SDL_WINDOWEVENT_LEAVE) {
						globalRendering->secMouseInside = false;
						globalRendering->secMouseX = -10000;
						globalRendering->secMouseY = -10000;
					}
				} break;
				default:
					break;
			}
			return true;
		}
	}

	switch (event.type) {
		case SDL_MOUSEMOTION: {
			if (globalRendering != nullptr && globalRendering->secMouseInside) {
				globalRendering->secMouseInside = false;
				globalRendering->secMouseX = -10000;
				globalRendering->secMouseY = -10000;
			}
			mousepos = int2(event.motion.x, event.motion.y);

			if (mouse != nullptr)
				mouse->MouseMove(mousepos.x, mousepos.y, event.motion.xrel, event.motion.yrel);

		} break;
		case SDL_MOUSEBUTTONDOWN: {
			if (globalRendering != nullptr && globalRendering->IsSecondaryWindowActive())
				KeyInput::Update(keyBindings.GetFakeMetaKey());
			mousepos = int2(event.button.x, event.button.y);

			// suppress if the button is already held via input emulation
			if (mouse != nullptr && !mouse->IsButtonEmulated(event.button.button))
				mouse->MousePress(mousepos.x, mousepos.y, event.button.button);

		} break;
		case SDL_MOUSEBUTTONUP: {
			if (globalRendering != nullptr && globalRendering->IsSecondaryWindowActive())
				KeyInput::Update(keyBindings.GetFakeMetaKey());
			mousepos = int2(event.button.x, event.button.y);

			if (mouse != nullptr && !mouse->IsButtonEmulated(event.button.button))
				mouse->MouseRelease(mousepos.x, mousepos.y, event.button.button);

		} break;
		case SDL_MOUSEWHEEL: {
			if (mouse != nullptr)
				mouse->MouseWheel(event.wheel.y);

		} break;
		case SDL_WINDOWEVENT: {
			switch (event.window.event) {
				case SDL_WINDOWEVENT_ENTER: {
					if (globalRendering != nullptr) {
						globalRendering->secMouseInside = false;
						globalRendering->secMouseX = -10000;
						globalRendering->secMouseY = -10000;
					}
					if (mouse != nullptr)
						mouse->WindowEnter();
				} break;
				case SDL_WINDOWEVENT_LEAVE: {
					// mouse left window; set pos internally to view center-pixel to prevent endless scrolling
					mousepos = {
						globalRendering->viewPosX          + (globalRendering->viewSizeX >> 1),
						globalRendering->viewWindowOffsetY + (globalRendering->viewSizeY >> 1)
					};

					if (mouse != nullptr)
						mouse->WindowLeave();
				} break;
			}
		} break;
	}

	return false;
}

//////////////////////////////////////////////////////////////////////

#if defined(_WIN32) && !defined(HEADLESS)

class CWin32MouseInput : public IMouseInput
{
public:
	static CWin32MouseInput* inst;

	LONG_PTR sdl_wndproc;
	HWND wnd;
	HCURSOR hCursor;

	static LRESULT CALLBACK SpringWndProc(HWND wnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg) {
			case WM_SETCURSOR: {
				if (inst->hCursor != nullptr) {
					const Uint16 hittest = LOWORD(lParam);

					if (hittest == HTCLIENT) {
						SetCursor(inst->hCursor);
						return TRUE;
					}
				}
			} break;
		}
		return CallWindowProc((WNDPROC)inst->sdl_wndproc, wnd, msg, wParam, lParam);
	}

	void SetWMMouseCursor(void* wmcursor)
	{
		hCursor = (HCURSOR)wmcursor;
	}

	void InstallWndCallback()
	{
		SDL_SysWMinfo info;
		SDL_VERSION(&info.version);
		if (!SDL_GetWindowWMInfo(globalRendering->GetWindow(), &info))
			return;

		wnd = info.info.win.window;

		LONG_PTR cur_wndproc = GetWindowLongPtr(wnd, GWLP_WNDPROC);

		if (cur_wndproc != (LONG_PTR)SpringWndProc) {
			sdl_wndproc = GetWindowLongPtr(wnd, GWLP_WNDPROC);
			SetWindowLongPtr(wnd, GWLP_WNDPROC, (LONG_PTR)SpringWndProc);
		}
	}

	CWin32MouseInput(bool relModeWarp): IMouseInput(relModeWarp)
	{
		inst = this;
		hCursor = nullptr;
		sdl_wndproc = 0;
		wnd = 0;

		InstallWndCallback();
	}
	~CWin32MouseInput()
	{
		// reinstall the SDL window proc
		SetWindowLongPtr(wnd, GWLP_WNDPROC, sdl_wndproc);
	}
};

CWin32MouseInput* CWin32MouseInput::inst = nullptr;


alignas(CWin32MouseInput) static std::byte mouseInputMem[sizeof(CWin32MouseInput)];
#else
alignas(IMouseInput) static std::byte mouseInputMem[sizeof(IMouseInput)];
#endif



#if 1
static SDL_Event events[100];
#endif

bool IMouseInput::SetPos(int2 pos)
{
	if (!globalRendering->active)
		return false;

	// calling SDL_WarpMouse at 300fps eats ~5% cpu usage, so only update when needed
	if (pos.x == mousepos.x && pos.y == mousepos.y)
		return false;

	return (mousepos = pos, true);
}

bool IMouseInput::WarpPos(int2 pos)
{
	#if __unix__
		/* Needed for SDL2+Wayland where warping isn't allowed otherwise, works fine with X11.
		 * One would think there should be a corresponding `SDL_ShowCursor(SDL_ENABLE);` below,
		 * but apparently this prevents this work-around from working (?!). */
		SDL_ShowCursor(SDL_DISABLE);
	#endif

	SDL_WarpMouseInWindow(globalRendering->GetWindow(), pos.x, pos.y);

	// SDL_WarpMouse generates SDL_MOUSEMOTION events
	// in `middle click scrolling` those SDL generated ones would point into
	// the opposite direction the user moved the mouse, and so events would
	// cancel each other -> camera wouldn't move at all or jitter
	// need to catch the SDL generated events and delete them from its queue
	//
	// NOTE [2018]:
	//   the above comment dates back to 2010, but also describes the recent
	//   Windows 10 FCU bug with relative mode warping which similarly relies
	//   on WMIW
	#if 1
	SDL_PumpEvents();
	SDL_PeepEvents(&events[0], sizeof(events) / sizeof(events[0]), SDL_GETEVENT, SDL_MOUSEMOTION, SDL_MOUSEMOTION);
	#else
	// should be equivalent, but for some reason is not
	SDL_FlushEvent(SDL_MOUSEMOTION);
	#endif

	return true;
}



IMouseInput* IMouseInput::GetInstance(bool relModeWarp)
{
	if (mouseInput == nullptr) {
#if defined(_WIN32) && !defined(HEADLESS)
		mouseInput = new (mouseInputMem) CWin32MouseInput(relModeWarp);
#else
		mouseInput = new (mouseInputMem) IMouseInput(relModeWarp);
#endif
	}

	return mouseInput;
}

void IMouseInput::FreeInstance(IMouseInput* mouseInp) {
	assert(mouseInp == mouseInput);
	spring::SafeDestruct(mouseInp);
	memset(mouseInputMem, 0, sizeof(mouseInputMem));
	mouseInput = nullptr;
}

