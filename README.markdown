# Recoil Engine — Multi-Window Secondary Monitor Fork (`feat/secondary-monitor-window`)

## Multi-Window Secondary Monitor Support

This branch adds native multi-window support to Recoil Engine so the **minimap** and **LuaUI tactical panels** (Build Menu, Order Menu, Unit Info, Player List, Music/FPS, Unit Groups, Idle Builders, Tooltips) can run in a dedicated second SDL2 window on a secondary monitor—including mixed landscape + portrait setups—while keeping the main 3D battlefield uncluttered on the primary display.

### Key Engine Changes
- **Secondary Window & Shared GL Context** (`rts/Rendering/GlobalRendering.{h,cpp}`):
  - Creates a secondary SDL2 window (`sdlWindow2`) on the non-main display sharing the primary OpenGL context via `SDL_GL_MakeCurrent`.
  - Adds `ScopedSecondaryViewport` RAII helper to swap `viewSizeX/Y`, `winSizeX/Y`, screen projection/view matrices, and `glViewport` while rendering or handling input for Window 2.
  - Locks the primary window to the landscape display under Wayland (`SDL_WINDOW_FULLSCREEN_DESKTOP`) and disables cursor grabbing while the secondary window is active so the mouse glides freely across monitors.
- **Secondary Window Rendering & Minimap Routing** (`rts/Game/Game.{h,cpp}`, `rts/Game/UI/MiniMap.{h,cpp}`, `rts/Lua/LuaOpenGL.cpp`):
  - `CGame::DrawSecondaryWindow()` renders after Window 1's `SwapBuffers()`, drawing the interactive minimap in the top region (configurable via `SecondaryWindowMinimapRatio`) and secondary LuaUI widgets in the bottom region.
  - Suppresses duplicate minimap rendering on Window 1 (`CMiniMap::Draw` and `LuaOpenGL::DrawMiniMap`) and gates minimap hit-testing (`IsInside`, `IsAbove`, `MousePress`) to Window 2 so no ghost hitbox blocks clicks on the main screen.
- **Secondary LuaUI Bridge** (`rts/Lua/LuaUI.{h,cpp}`, `rts/Lua/LuaUnsyncedRead.cpp`):
  - Exposes `Spring.SetSecondaryWindowHandler(tbl)`, `Spring.GetSecondaryViewGeometry()`, `Spring.GetSecondaryMouseState()`, `Spring.IsSecondaryWindowActive()`, `Spring.GetSecondaryDisplayIndex()`, `Spring.SetSecondaryWindowEnabled(enabled)`, `Spring.SetSecondaryWindowResolution(w, h, [borderless])`, `Spring.SwapSecondaryWindowDisplays()`, and `Spring.GetRealWidgetHandler()`.
  - Routes `Spring.GetMouseState()` to secondary window coordinates while secondary LuaUI is drawing or handling input.
- **Cross-Window Input & Wayland Modifiers** (`rts/System/Input/MouseInput.cpp`, `rts/System/Input/KeyInput.cpp`, `rts/System/SpringApp.cpp`):
  - Routes Window 2 mouse motion, press, release, and wheel events to the minimap (top region) or secondary LuaUI (bottom region), and clears secondary hover coordinates on leave / main-window enter.
  - Syncs `KeyInput` modifier state (`Shift`/`Ctrl`/`Alt`) on mouse events and suppresses Wayland `wl_keyboard.leave`/`enter` synthetic `SDL_KEYUP`/`SDL_KEYDOWN` edges when focus transfers between Window 1 and Window 2, preserving Shift+left-click build queueing and hotkeys across monitors.

### Configuration (`springsettings.cfg`)
| Key | Default | Description |
| --- | --- | --- |
| `SecondaryWindow` | `0` | Set to `1` to enable the secondary monitor window during gameplay. |
| `SecondaryWindowDisplay` | `-1` | SDL display index for Window 2 (`-1` auto-selects the non-primary display). |
| `SecondaryWindowBorderless` | `1` | Create Window 2 as a borderless fullscreen-sized window on its display. |
| `SecondaryWindowXResolution` | `0` | Width of Window 2 in pixels (`0` = native display width). |
| `SecondaryWindowYResolution` | `0` | Height of Window 2 in pixels (`0` = native display height). |
| `SecondaryWindowSwap` | `0` | Swap which monitor hosts the main game window vs. the secondary tactical window. |
| `SecondaryWindowMinimapRatio` | `0.5` | Fraction of Window 2 height allocated to the top minimap (`0.0–1.0`); the remainder hosts secondary LuaUI. |

### Linux / Wayland Notes
- On NVIDIA Linux systems, run natively on Wayland EGL (`SDL_VIDEODRIVER=wayland`) rather than XWayland GLX (NVIDIA's GLX driver hits `BadAlloc` when switching a shared context between two full-resolution windows).
- Set `SDL_MOUSE_FOCUS_CLICKTHROUGH=1` so the first click returning from Window 2 to Window 1 passes through immediately.

---

# Recoil is an open source real time strategy game engine

Visit the [Official Website](https://recoilengine.org)

## Get the engine sources

    git clone https://github.com/beyond-all-reason/RecoilEngine --recursive

Recoil is a fork and continuation of an RTS [engine](https://github.com/spring/spring) version 105.0

Visit our [Discord](https://discord.gg/GUpRg6Wz3e) for help, suggestions, bugs, community forum and everything Recoil related.

## Installation

You can use a pre-compiled binary, usually, you want to use an installer or a package prepared for your OS:

* <https://github.com/beyond-all-reason/RecoilEngine/releases>


## Compiling

### Preparation

Start with `master` as the primary branch.

Verify you're seeing tags:

```bash
>>> git tag
spring_bar_{BAR105}105.0-430-g2727993
spring_bar_{BAR105}105.1.1-1005-ga7ea1cc
spring_bar_{BAR105}105.1.1-1011-g325620e
spring_bar_{BAR105}105.1.1-1032-gf4d6126
spring_bar_{BAR105}105.1.1-1039-g895d540
spring_bar_{BAR105}105.1.1-1050-g5075cc0
...
```

If you aren't seeing these (often, when you've cloned your fork of the repository and not the upstream version), try the following:

```bash
git remote add upstream https://github.com/beyond-all-reason/RecoilEngine
git fetch --all --tags
```

Make sure `master` is pointing to upstream `master`:

```bash
git checkout master
git branch -u upstream/master
```

### Triggering a build

If you are just starting out and want to get an engine binary, we recommend using our Docker scripts documented in [docker-build-v2/](docker-build-v2/README.md).

If you want to compile the engine without Docker to use a different compiler, to have a better setup with code completion in an IDE, etc., you might want to follow the [building without Docker article](https://recoilengine.org/development/building-without-docker/).

## License

Our Terms are documented in the [LICENSE](LICENSE).

## AI Policy usage

Please adhere to the [AI usage policy](https://github.com/beyond-all-reason/RecoilEngine/blob/master/AI_POLICY.md), if you use such tools.
