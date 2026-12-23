> **MakeRadiant** is a fork of [NetRadiant-Custom](https://github.com/Garux/netradiant-custom).
>
> Visit [NetRadiant-Custom](https://github.com/Garux/netradiant-custom) for a list of its features.

## Changes in MakeRadiant

- Bundled `makebsp`/`makelight` with build-menu integration.
- Added `RunGame` and `NoAutoRun` build menu macros to launch games from compilation entries.
- Added map prefabs (`misc_prefab`): reusable external prefab maps with instancing, unit transforms, light support, and namespaced contents.
- Added the Prefab Browser with geometry previews and a dedicated display filter.
- Added centered `Save Selected as Prefab`, `Open Prefab Map`, and `Convert Prefab to Primitives` preserving transforms and `nosolid`/`forcedetail`.
- Added viewport context menu actions: Make detail/structural, Caulk selection, Copy/Paste/Open shader, Display submenu, Move selection to layer, Select vertex row/column, Convert Prefab to Primitives, and Open Prefab Map.
- Improved 3D camera RMB hold/freelook behavior and added a configurable context menu hold delay.
- Rendered `polygonOffset` decal shaders with a depth bias to stop z-fighting in the 3D camera and Model Browser.
- Added `vertexcolor` camera preview for supported entities, with per-entity Hide Color, a global display vertex colors preference, and RGB 8-bit/HEX color readouts.
- Entity Color Set and Normalize Color now use the selected color key.
- Added a Skip visibility filter, plus filters for `func_group`, `func_trim`, `func_trisoup`, fullclip patches, and clip shader filters on patches.
- Added the Issue Browser for map diagnostics (ported from viberadiant).
- Added selection actions to the undo/redo chain.
- Added configurable UI font scaling in Preferences -> Interface.
- Added manipulator scale and depth occlusion options in Preferences -> Selection.
- Added a Preferences -> Camera option to reduce texture brightness in the 3D view for better visibility of selections, text, and point entities.
- Added flat-color rendering for `tag_light` model surfaces.
- Hid the NULL-texture sentinel shader from the texture browser.
- Update Warfork and Unvanquished gamepacks for being used with Makebsp.
- Forced direction arrows for `func_door` and `func_button` entities.
