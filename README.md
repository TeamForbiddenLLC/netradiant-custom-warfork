> **MakeRadiant** is a fork of [NetRadiant-Custom](https://github.com/Garux/netradiant-custom).
>
> Visit [NetRadiant-Custom](https://github.com/Garux/netradiant-custom) for a list of its features.

## Changes in MakeRadiant

- Bundled `makebsp`/`makelight` with build-menu integration.
- Added `RunGame` and `NoAutoRun` build menu macros to launch games from compilation entries.
- Added map prefabs (`misc_prefab`): reusable external prefab maps with instancing, unit transforms, light support, and namespaced contents ([import specification](docs/extended-map-specs/misc_prefab.md)).
- Added trisoup polygon-mesh primitives for authoring triangle/quad/convex n-gon surfaces directly in the editor (shared vertices, Cut/Subdivide/Clip, Extrude, Fill and Weld operations), with automatic planar/world-axis UV generation, Surface Inspector per-surface and per-corner UV editing, per-corner normals (Set to Face / Average), and an authored collision type.
- Added `trisoupDef` extended map persistence ([format specification](docs/extended-map-specs/trisoupDef.md)): polygon loops, quad diagonals, per-corner UVs/normals, shader and flag/collision ints round-trip through `.map` files, and the bundled makebsp (0.9.4+) compiles them honoring the authored UVs, normals and collision type.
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

## MCP support

MakeRadiant ships a native MCP (Model Context Protocol) server so AI hosts
(OpenCode, Claude Desktop, Cursor, VS Code, Cline, Zed, ...) can drive the
live editor: inspect and build maps, edit brushes/patches/entities, adjust
UVs (including Surface Inspector-style transforms), run builds, and look
through the camera — all **locally only**, nothing is exposed to a network.

Setup:

1. In MakeRadiant, open **Preferences -> MCP** and tick **enabled**
   (restart the editor afterwards; the bridge listens on 127.0.0.1 only and
   writes a token-protected discovery file in the settings folder).
2. Point your AI host at the `netradiant-mcp` executable that ships beside
   `radiant` (`netradiant-mcp.exe` on Windows, `netradiant-mcp.x86_64` on
   Linux). No Python or other runtime is required.

Example (OpenCode `opencode.jsonc`):

```jsonc
{
  "mcp": {
    "servers": {
      "netradiant": {
        "type": "local",
        "command": ["E:/path/to/install/netradiant-mcp.exe"]
      }
    }
  }
}
```

Other hosts use the same child command, e.g.
`{"command": "<path>/install/netradiant-mcp.exe", "args": []}`.
Run `netradiant-mcp --print-config` for ready-made snippets, `--self-test`
to verify the shim, and `--check-bridge` to verify it against a running
editor.

The **developer (requires python)** sub-checkbox enables extra debugging
tools and the optional Python cross-check harness under `tools/mcp/dev/`
for people developing MCP itself; an AI can also switch it at runtime via
the `set_mcp_developer_mode` tool when a Python interpreter is present.
Normal users never need it.
