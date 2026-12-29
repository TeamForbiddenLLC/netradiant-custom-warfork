# Project Context

Compressed architecture overview of this repository for AI-assisted development. Read this before exploring the codebase.

## What This Project Is

**MakeRadiant** is a fork of [NetRadiant-Custom](https://github.com/Garux/netradiant-custom), which itself descends from GtkRadiant 1.4/1.5. It is a C++ level editor for id Tech games (Quake, Quake III Arena, Quake Live, Warfork/QFusion, Unvanquished, etc.) with its own editor UI (microui on SDL3, drawn with Metal) and a plugin/module architecture influenced by GtkRadiant legacy code.

This fork focuses on **makebsp/makelight workflows** and a customized **Warfork** gamepack. Fork additions include bundled compiler integration, viewport context-menu tools, `vertexcolor` preview, prefab support (`misc_prefab`), UI font scaling, and updated gamepack overlays.

## Repository Layout

- `radiant/` — main editor application: UI, window management, mainframe, preferences, viewports, rendering, selection, undo, plugin wiring. Builds `install/radiant.exe`.
- `plugins/` — editor modules loaded dynamically (`.dll`/`.so`): map formats, entity system, models, shaders, archives, image loaders, texture tools.
  - `plugins/entity/` — entity classes, key observers, model/light/target/group classes, and special classes such as `misc_prefab`.
  - `plugins/mapq3/`, `plugins/mapxml/` — Quake III `.map` and XML map readers/writers.
  - `plugins/model/`, `plugins/assmodel/`, `plugins/md3model/`, `plugins/md5model/` (as applicable), `plugins/spritemodel/` — model loader backends.
  - `plugins/shaders/` — shader parsing and rendering state.
  - `plugins/image*`, `plugins/archive*`, `plugins/vfspk3/` — image loaders and VFS/archive support.
- `libs/` — reusable support libraries: math, strings, XML, containers, signals/callbacks, scene graph (`scenelib.h`, `instancelib.h`, `traverselib.h`), file system, plugin/module system, allocators, debugging.
- `include/` — public module interfaces (`imap.h`, `iscenegraph.h`, `iselection.h`, `ishaders.h`, `iprefab.h`, `iplugin.h`, `irender.h`, etc.).
- `games/` — downloaded/stock game assets and packs (generated/local, generally not edited by hand).
- `setup/data/` — tracked assets installed into `install/`: tools, themes, configs, gamepack overlays.
  - `setup/data/gamepack-overlays/` — **authoritative source for customized gamepacks**, applied after stock packs during install.
- `install/` — runtime build/install output (`radiants.exe`, plugin DLLs, `gamepacks/`, `settings/`, shaders, etc.). Treated as a local runtime directory, not source.
- `games/NRCPack/` may appear locally but is generated/downloaded and not authoritative for customized packs.
- `regression_tests/` — tests and fixtures, including prefab tests under `regression_tests/radiant/prefabs/`.
- `Makefile`, `Makefile.conf`, `msys2-Makefile.conf`, `*-Makefile.conf` — GNU Make build configuration.
- `studies/` — local research/design notes (excluded locally via `.git/info/exclude`, not intended for commit).

## Build System

- CMake + Ninja (`CMakePresets.json`, `cmake/`) builds into `build/<preset>/install/`; see `COMPILING`. It exists next to the Makefile, which upstream uses: add new sources to both and run `cmake/check-sources.py`.
- GNU Make based. The active local Windows build uses MSYS2 with `msys2-Makefile.conf` and `BUILD=release`.
- Main target: `install/radiant.exe` for editor code-only changes; `binaries-radiant` rebuilds/relinks editor and plugin/module DLLs into `install/`.
- Typical build (PowerShell + MSYS2 bash, from repo root):
  ```powershell
  $env:MSYSTEM='MINGW64'
  & 'E:\CODE\msys64\usr\bin\bash.exe' -lc 'export MSYSTEM=MINGW64; export PATH=/mingw64/bin:$PATH; cd /e/CODE/antigravity/netradiant-custom && make MAKEFILE_CONF=msys2-Makefile.conf BUILD=release binaries-radiant -j$(nproc) PKG_CONFIG_PATH=/mingw64/lib/pkgconfig:/mingw64/share/pkgconfig'
  ```
- `make clean` must not be run casually: it deletes `install/`, including local settings and copied compiler binaries.
- Close `radiant.exe` before relinking core executable or loaded plugin DLLs; Windows locks files in `install/` while running.
- Full builds/install targets run `install-data` and `install-gamepacks.sh`, which apply tracked overlays over downloaded gamepacks.

## Gamepacks and Assets

- Gamepacks are data-driven directories under `install/gamepacks/<game>.game/` plus descriptors under `install/gamepacks/games/<game>.game`.
- Customized packs live in `setup/data/gamepack-overlays/`:
  - `setup/data/gamepack-overlays/warfork.game/` — complete authoritative Warfork pack (notably `basewf/entities.ent`, build menus, etc.).
  - `setup/data/gamepack-overlays/games/warfork.game` — Warfork game descriptor.
  - `setup/data/gamepack-overlays/unvanquished.game/` — partial overlay.
- When editing gamepack data, edit the overlay source first, then copy/deploy to `install/gamepacks/...` (and old/reference installs only when requested). Gamepack XML/menu changes do not require recompilation; restart the editor to reload.
- Stock packs are downloaded/generated; do not treat `games/NRCPack/` as source for customized files.
- Warfork uses FTE/QFusion-style **XML entity definitions** (`entities.ent`), with entity classes, keys, models, colors, etc. `entities.def` is legacy and removed from the customized Warfork pack.

## Editor Architecture (radiant/)

- **Entry/lifecycle**: `radiant/radiant.cpp`/`main.cpp`, `mainframe.cpp`, `plugin.cpp`. The editor loads modules through the module system, constructs UI panels (texture/model/prefab browsers, entity inspector, console, etc.), and runs the event loop of `libs/shell`. Everything is drawn into one window.
- **Preferences/settings**: `preferences.cpp`, `theme.cpp`. Preferences and shortcuts are the same files as before the removal of Qt; places of windows are kept separately (`radiant/groupdialog.cpp`).
- **Scene graph** (`libs/scenelib.h`, `traverselib.h`, `instancelib.h`, `radiant/scenegraph.cpp`):
  - `scene::Node` is the hierarchical graph node; `scene::Instance` represents a concrete instantiation with parent/child transforms and bounds.
  - Nodes support contained interfaces via `NodeTypeCastTable` / `NodeContainedCast`, e.g. `TransformNode`, `Bounded`, `Renderable`, `Selectable`, `Instantiable`, `Traversable`.
  - `GlobalSceneGraph()` is the root scene graph; `GlobalSelection()` tracks selected instances; `GlobalUndoSystem()` records undoable commands.
  - `TransformNode`/`MatrixTransform` and `Instance` manage local-to-parent/local-to-world transforms; bounds may use `childBounds()`/`bounds()` depending on instance type.
- **Map handling** (`radiant/map.cpp`, `radiant/map.h`, `radiant/mapfile.cpp`, `plugins/mapq3/`, `plugins/mapxml/`):
  - Maps are loaded into a scene graph, saved through writers, and represented through `MapFile` / `MapFormat` modules.
  - Selection is manipulated through `GlobalSelection()` and undoable commands; viewport context menus are wired in `radiant/xywindow.cpp`, `radiant/map.cpp`, etc.
- **Viewports/renderer**: camera, XY, and entity/model preview windows (`camwindow.cpp`, `xywindow.cpp`, `renderer.cpp`, `render.cpp`, etc.) derive from `radiant/viewwidget.h` and draw with `gfx::DrawContext`; so do the texture/model/prefab browsers.
- **Drawing**: `libs/ri` (render interface, Metal; its Vulkan backend does not work yet, so the editor only runs on macOS), `libs/gfx` (`draw.h`: drawing for the views, shaders in `libs/gfx/shaders`, Slang).
- **Interface**: `libs/ui` (widgets on microui, read `libs/ui/README.md` first: build functions only build, everything else goes into `ui.post()`), `libs/shell` (window, input, timers, file dialogs on SDL3), `radiant/panel.h` (pages and tool windows), `radiant/dialog.h` (preferences and dialogs), `libs/gtkutil/{menu,toolbar}.h` (menus and toolbars as data, connected to commands by name). Plugins get windows from `include/ipluginui.h`.
- **Tests**: `make ui-test gfx-test shell-test editor-test`. `editor-test` runs the scripts in `regression_tests/radiant/interface` in the real editor without a window; their commands are listed at the top of `radiant/script.cpp`. `regression_tests/radiant/rendering` compares pictures and maps with those of the last Qt version (commit `b60edbf8`).
- **Entity system** (`plugins/entity/`): entity plugin provides `EntityCreator`/`EntityClass` definitions parsed from `.ent`/`.def`, instantiates scene nodes for entity classes, handles keys (`origin`, `angle`/`angles`, `modelscale`, `targetname`, etc.), filters, target/name dependency tracking, and undo support.
- **Modulesystem** (`libs/modulesystem/`, `include/iplugin.h`, `imodule.h`): shared libraries register named modules (e.g. `prefab`, `shaders`, `image`, `mapq3`, `entity`) through `GlobalModuleServer`/`ModuleRegistry`; they are discovered via `.xlink`/plugin paths and loaded dynamically.

## Prefab System (fork feature)

- `misc_prefab` is an editor entity referencing an external `.map` prefab via the `prefab` key (game-root-relative path).
- Host maps store only the `misc_prefab` entity reference; prefab contents are not baked into host maps.
- Loader: `PrefabLoader` module (`include/iprefab.h`, `radiant/prefab.cpp`) reads a prefab `.map`, filters/imports allowed content, namespaces internal names, and returns a `PrefabFragmentNode` root. Allowed content includes primitives and selected compiler-only/primitive entities; forbidden classes and helper brushes (all-caulk/all-fog) are filtered.
- Entity implementation: `plugins/entity/prefab.cpp` / `prefab.h` models `misc_prefab` like `misc_model`: the fragment is loaded as internal content under a wrapper node marked with `scene::Node::ePrefabContent` (`libs/scenelib.h`) to keep it immutable/non-selectable as host content, while the outer entity is selectable and transformable (`prefab`, `origin`, `angle`/`angles`, uniform positive `modelscale`).
- Save/export: `Save Selected as Prefab` writes standalone Quake III `brushDef` primitives; host map save emits only the `misc_prefab` entity block.
- Editing flows: insert prefab, select existing `misc_prefab` and assign path, reload prefabs, and viewport `Convert Prefab to Primitives` (detaches flagged content, unflags/reinserts, transforms to host space as one undoable command).
- Prefab Browser UI: `radiant/prefabwindow.{h,cpp}` (wired in `mainframe.cpp`, `plugin.cpp`, `colors.cpp`, `Makefile`), modeled on the Model Browser: folder tree + tile grid, preview graph (custom `MapFile`/preview graph), geometry-only rendering and bounds for brushes/patches/`misc_model`; left-click assign selected `misc_prefab`, drag rotate preview, double-click insert at camera, right-click reset; preference `ColorPrefabBroBackground` in themes and `PrefabBrowserFolders`.
- Makebsp side: the compiler's `makebsp` companion project expands `misc_prefab` at load time using the same filtering/namespacing/transform semantics (not implemented in this repo; see local studies).

## Local Conventions and Safety

- Do **not** commit or push unless explicitly requested in the current conversation. Testing/building approval is not commit approval. Never push to the `upstream` remote.
- Use `AGENTS.md` (local, excluded) for agent instructions and this `CONTEXT.md` for shared architecture context (`CONTEXT.md` is tracked and may be committed with normal changes).
- Preserve user edits and local runtime data under `install/`, `settings/`, `studies/`, etc.
- Prefer existing GtkRadiant/NetRadiant patterns (scene graph type casts, callbacks, module registration, `CopiedString`, `UndoableCommand`) over introducing new abstractions.
- Fork branding changes are limited to user-facing names/packaging; keep the names of settings directories and files stable.
