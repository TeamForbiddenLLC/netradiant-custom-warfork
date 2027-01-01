# Using the NetRadiant MCP endpoint

Instructions for AI assistants driving a running NetRadiant/MakeRadiant
editor through its MCP (Model Context Protocol) endpoint — either to
**create/edit maps** or to **debug and test MCP features themselves**.

The MCP side is a native `netradiant-mcp` executable that ships beside
`radiant` (`netradiant-mcp.exe` on Windows, `netradiant-mcp.x86_64` on
Linux). Any MCP host (OpenCode, Claude Desktop, Cursor, VS Code/Copilot,
Cline, Zed, Windsurf, ...) can launch it over stdio; it forwards tool calls
to the editor over a private loopback-only (127.0.0.1) bridge with a
per-launch token. Nothing is exposed to a network.

## Setup (one time, by the user)

1. In the editor: **Preferences → MCP** tab, tick **enabled**, restart
   NetRadiant (the bridge starts only when the preference is on).
2. Point the AI host at the `netradiant-mcp` executable beside `radiant`.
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
   `netradiant-mcp --print-config` prints ready-made snippets.

Sanity checks you can run yourself from a shell:

- `netradiant-mcp --self-test` — protocol self-test, needs no editor.
- `netradiant-mcp --check-bridge` — compares the shim catalog against a
  running editor (needs the editor up with MCP enabled).
- `netradiant-mcp --mock` — runs the shim against a built-in fake bridge
  (no editor needed) for experimenting with result shapes.

Shim options/env (for multi-editor setups):

- `--pid <n>` / `RADIANT_MCP_PID` — pin a specific editor instance.
  Without it, the shim uses the first live bridge it can reach.
- `--discovery-dir <dir>` / `RADIANT_MCP_DISCOVERY` — directory directly
  containing `bridge-*.json` discovery files. Default search: portable
  `settings/*/mcp/` next to the exe, `%APPDATA%/NetRadiantSettings/*/mcp/`
  (Windows), `~/.netradiant/*/mcp/` (other OSes).
- Unknown CLI arguments are ignored (hosts sometimes append their own).

## Modes: normal vs developer — read this before enabling anything

There are two modes, controlled in **Preferences → MCP**:

- **Normal mode** (`enabled` on, `developer (requires python)` **off**) —
  the shipped product path. The AI host launches the native
  `netradiant-mcp`; **no Python is invoked, needed, or read anywhere**: not
  by the editor, not by the shim, not by setup. Only the production tool
  catalog exists. This is the mode to use for all mapping work.
- **Developer mode** (`enabled` + `developer (requires python)` **on**) —
  everything above, plus a debugging surface for developing/testing MCP
  itself: the optional Python cross-check harness under `tools/mcp/dev/`
  may attach to the bridge, and developer-only bridge tools
  (`_bridge_info`, `_bridge_trace`, `_set_log_level`, `_test_slow`,
  `_test_progress`, `_test_image`) become callable, with verbose frame
  tracing and larger log buffers.

Rules for developer mode:

- Developer mode **requires Python installed on the machine** (the harness
  and any Python-side debugging tools won't run without it). Normal mode
  never does.
- **You may enable developer mode yourself via the
  `set_mcp_developer_mode` tool** — that is part of the MCP feature set.
  The tool verifies a Python interpreter is actually on PATH
  (`python3`/`python`/`py`) and refuses with `precondition` when none is
  found; enabling takes effect immediately (no editor restart). The
  Preferences → MCP → `developer (requires python)` checkbox is the manual
  equivalent. (For headless test setups the same preference can be preset
  in the per-game `local.pref` as
  `<epair name="MCP/developer">true</epair>`.)
- **If Python cannot be found, do not force it — ask the user for
  permission first** (they may install Python or enable it manually). Do
  not assume Python is present just because it exists in some developer
  environments (e.g. an MSYS2 shell on the developer's own machine): the
  check is about the interpreter the *editor process* can find on PATH.
- Leave it off for normal mapping work and for end users; turn it back
  off with the same tool when debugging is done.

## Result and error format (applies to every tool)

- Success: `content` text that is **complete on its own** — a summary,
  the data as JSON, `undo: +N` when the call added undo steps, and a
  `--- editor log ---` section with captured editor output when non-empty.
  On protocol revisions ≥ 2025-06-18 the same data is also in
  `structuredContent`. Image results add `image` content blocks **beside**
  the text (caption included in the text), so text-only hosts still get
  the full answer. Never rely on images/structuredContent being rendered.
- Failure: an `isError` result whose text is
  `"<code>: <message> — <hint>"`. Codes you will see:

  | Code | Meaning / what to do |
  | --- | --- |
  | `invalid_args` | Bad or missing arguments, out-of-range indices, non-finite numbers. Fix the call. |
  | `not_found` | Unknown classname/shader/build/index/file. Query the list tools first. |
  | `stale_handle` | Handle no longer refers to a live instance. Re-query (`query_scene`, `get_selected`). |
  | `precondition` | Editor state forbids it (unnamed map for build/save, empty selection, nothing to undo, build already running is `busy`). Read the hint. |
  | `unsupported` | Shim/editor version skew for that tool. Update both sides. |
  | `busy` | A build is already running. Poll or `cancel_build` first. |
  | `too_large` | Inline export over the byte cap. Pass `path` instead. |
  | `cancelled` | The waiting call was cancelled (host-side). For builds, the build itself keeps running unless cancelled explicitly. |
  | `no_bridge` | No live editor bridge found (editor closed, MCP disabled, or wrong discovery dir). The message lists dirs searched. |
  | `connection_lost` | Editor died mid-call; state is unknown — re-query before retrying, check `radiant-crash.log`. Mutating calls are never auto-retried. |
  | `internal` | Unexpected failure; include the editor log section in any bug report. |

- Unknown tool names and malformed requests are protocol errors
  (JSON-RPC `-32602`/`-32700`/...), produced by the shim — distinct from
  tool `isError` results.
- Tool annotations (`readOnlyHint`, `destructiveHint`) are set honestly:
  destructive tools (delete, load/new map, clear undo) may prompt for
  confirmation in some hosts.

## Conventions

- World units are Quake units, **Z up**. Vectors are `[x, y, z]`; boxes are
  `{mins: [...], maxs: [...]}`. Camera angles are `[pitch, yaw, roll]` in
  degrees.
- **Handles** are opaque short-lived strings (`h12`) returned in
  descriptors. After any structural edit, undo/redo, map load, or CSG,
  re-query instead of trusting old handles. A positional `path`
  (array of child indices from the root, e.g. `[0, 3]`) is accepted
  anywhere a handle is, but indices shift on insert/delete — handles are
  the safer default.
- **Undo:** every modifying tool adds exactly one undo step (exceptions:
  `duplicate_instances` with `offset` adds two — clone, then translate;
  CSG tools use the editor's own undo). `undo.added` in the result is the
  ground truth. `undo`/`redo` tools and `get_undo_depth` exist;
  `clear_undo` needs `confirm: true` and is irreversible.
- **Paging:** list/query tools take `limit` (default 50, max 500) and a
  `cursor`; follow `next_cursor` instead of raising limits blindly.
  `get_console_tail` pages with `since_seq`; `get_build_output` with
  `offset`/`max_bytes`.
- **UV units:** `transform_*_uv` / `set_patch_uv` work in **tile units**
  (1.0 = one texture repeat, unwrapped — values outside 0..1 are normal).
  `set_texdef`/`get_texture` report texdef shift/scale/rotate as the
  editor does: shift in texels (**added** by set_texdef), scale
  **multiplicative**, rotate in degrees (added). Read with `get_texture`
  before adjusting.

## Tool catalog (80 tools)

Discovery/state (read-only): `get_editor_info`, `get_selection_summary`,
`get_selected`, `get_scene_summary`, `query_scene`, `get_entity`,
`list_entity_classes`, `get_entity_class`, `search_shaders`,
`get_console_tail`, `get_undo_depth`, `get_camera`, `get_grid_size`,
`list_builds`, `get_worldspawn`, `list_commands`, `get_map_feedback`.

Commands/undo: `execute_command` (allowlisted editor commands only — see
`list_commands` `callable` flags; zero-argument commands only), `undo`,
`redo`, `clear_undo`.

Selection/modes: `select_instance` (set/add/remove/toggle, by handle or
path), `select_by_key_value`, `select_by_shader` (`faces: true` for face
selection), `select_faces` (component face mode), `clear_selection`,
`select_all`, `set_selection_mode` (entity/primitive/component; component
mode requires a non-empty selection).

Entities: `create_entity` (point classes; brush classes are an error —
use the next one), `create_brush_entity` (container classes; fixed-size
classes are an error), `set_entity_keyvalues` (merge; `remove_keys` to
delete; empty-string value also deletes), `set_entity_classname`
(conversion, ends selected under the new classname),
`connect_entities` (source `target` → target's targetname),
`set_spawnflags` (flag `names[]` resolved via the class, or raw `bits`),
`delete_instances` (worldspawn refused; one undo step for the batch),
`duplicate_instances` (clones end up selected).

Brushes/patches/geometry: `create_brush_cuboid` (default parent
worldspawn), `create_brush_from_planes` (≥4 planes, optional per-plane
`shaders[]`), `create_patch` (prefabs:
`plane|bevel|endcap|cylinder|cone|sphere|exact`; `axis` 0/1/2 is the
plane-normal axis, default 2; `width`/`height` control points for
plane/exact), `transform_selection` (translate/rotate/scale in that
order, about the editor's current pivot — usually the selection center;
`rotate` takes `{axis, angle_deg}` or `{angles_deg: [rx,ry,rz]}`),
`csg_subtract` / `csg_merge` / `csg_intersect` (need ≥2 selected brushes;
merge/intersect are convex-only — failures are explained in the editor
log), `get_brush` (per-face planes/shader/texdef/flags), `get_patch`
(dims, subdivisions, control points), `set_patch_shader`,
`set_patch_subdivisions` (0..32), `validate_map`.

Textures/UV: `set_texture` (handle+faces, whole brush/patch, or current
selection incl. selected faces), `get_texture`, `fit_texture`,
`set_texdef`, and the Surface Inspector parity tools `get_patch_uv`,
`set_patch_uv`, `transform_patch_uv`, `transform_face_uv` (whole-figure
translate/scale/texel-space rotation in tile space about `pivot_uv`,
defaulting to bounds/centroid center), `naturalize_patch_uv`.

Trisoups: `get_trisoup`, `select_trisoup_vertices`/`faces`/`edges`,
`trisoup_auto_uv`, `set_trisoup_uvs`, `transform_trisoup_uvs`,
`set_trisoup_flags` — see "Trisoups" below and the Full tool reference.

Map files: `export_map_text` (whole map or `selection_only`; optional
format-module name; `path` writes a file, otherwise inline text capped at
`max_bytes`, default 256 KB → `too_large` with hint), `load_map` /
`new_map` (guarded by unsaved changes unless `discard_unsaved: true`;
handles invalidated), `save_map` (named maps only), `save_map_as`.

Builds: `run_build`, `wait_build`, `get_build_output`,
`get_build_status`, `cancel_build` — see "Builds" below.

View/feedback: `set_camera`, `look_at` (returns the resulting view vector
and an `alignment` dot product — 1.0 is perfect), `screenshot`,
`highlight_feedback`.

Resources (read-only, no subscriptions): `radiant://editor/info`,
`radiant://scene/summary`, `radiant://selection/summary`,
`radiant://console/tail`. There are no MCP prompts, no MCP logging
notifications (logs travel in tool results), and no sampling/elicitation —
by design, for maximum host compatibility.

## Working with the editor (mapping)

Start every session by orienting yourself:

- `get_editor_info` — editor/game version, map name, modified flag, grid.
- `get_scene_summary` — entity/brush/patch counts, classname histogram,
  world bounds, worldspawn handle.
- `list_entity_classes` / `get_entity_class` **before** placing entities
  (learn classnames, spawnflags, attributes/keys).
- `search_shaders` **before** assigning textures. Shader names must exist
  in the editor's shader list (real `.shader` definitions **and**
  loose-texture names both count; invented names are rejected).
  **Structural brushes need a real surface shader** (caulk, concrete,
  metal, ...). Hint/nodraw-type shaders (e.g. `textures/common/aidonotenter`)
  must not be used for world walls/floors: their surface flags exclude
  the brushes from the BSP tree and makebsp fails with
  "Backwards tree volume".

Core working rules:

- Prefer the composite tools (create/transform/CSG/texture) over replaying
  UI actions through `execute_command`.
- **Grid snapping:** interactive vertex/component drags in the editor snap
  to the current grid size (`get_grid_size` reports it; smallest step is
  0.125, default 16). That is desirable for most brush work, but for
  organic trisoup modelling set a very small grid size (1 unit or below)
  — or toggle grid snap off (`ToggleGridSnap`) — before dragging points;
  on a coarse grid the vertices quantize to grid steps and curves come
  out blocky/stepped. MCP `transform_selection` applies exact values
  without grid snapping, so this mainly matters for interactive/UI
  modelling (and for instructions you give the user in the editor).
- After structural changes, run `validate_map`, then build.

Typical mapping loop:

1. `create_brush_entity` for brush entities (e.g. `func_door`), then
   `create_brush_cuboid` with `parent` set to its handle. World brushes go
   under worldspawn (the default parent). `create_entity` for point
   entities (lights, spawns) with `origin` and `kv`.
2. `set_entity_keyvalues`, `set_spawnflags`, `connect_entities` for targets.
3. Geometry/textures/UV as catalogued above.
4. `validate_map`, then build (below).
5. Look at your work: `set_camera` / `look_at`, then `screenshot`.

### Builds

- `list_builds` first. **Prefer a fast build entry** (names containing
  "Fast" without "Light"/"Max") unless the user asks for full-quality
  lighting: higher modes can take many minutes and produce the same
  MCP-level signal.
- `run_build {build?: name|index, save?: true (default), wait_seconds?:
  50 (0–120)}`. The map must be **named** (`save_map_as` first) and is
  saved before building when modified. Builds run hidden (no console
  window, no modal dialogs) with merged captured output, step by step;
  the first step with a non-zero exit code stops the build.
- Waiting is bounded: if the build is still running after `wait_seconds`
  you get `state: "running"` with an `output_id` — continue with
  `wait_build` (same shape) or poll `get_build_status`. Progress
  notifications are sent only when your host requested them
  (`_meta.progressToken`). **A host timeout or cancellation stops the
  waiting, never the build** — only `cancel_build` kills it.
- Results: `{state: done|running|cancelled, exit_code, steps:
  [{command, exit_code}], errors: [...], warnings_count, output_tail,
  output_bytes, output_path}`. `errors` are lines parsed from the output
  (`ERROR`, `leaked`, ...); raw output is always available via
  `get_build_output` paging and the log file
  (`<SettingsPath>/mcp/build-<timestamp>-<id>.log`).
- Region builds are not supported (build the full map).
- `get_map_feedback`/`highlight_feedback` only see builds run manually
  from the editor UI (WatchBSP); MCP builds report through `run_build`.

### Camera and screenshots

- `set_camera {origin?, angles?}` — omitted parts keep current values;
  `look_at {point, origin?}` aims the camera and reports the resulting
  view vector + alignment score.
- `screenshot {max_size?: 768 (clamp 200–2000)}` — longest side capped;
  returns a caption ("Camera view, WxH, origin [...], angles [...]") plus
  an image block. Fails with `precondition` if the GL view isn't ready
  (e.g. screen updates off). Compare screenshots before/after a change to
  visually verify edits.

## Debugging MCP features themselves

When the task is developing or debugging the MCP implementation (rather
than mapping), you may use developer mode — subject to the permission rule
above. Useful surfaces:

- `netradiant-mcp --self-test`, `--mock`, `--check-bridge` (above).
- Developer bridge tools (direct bridge protocol or the Python harness in
  `tools/mcp/dev/`): `_bridge_info` (connections, pending calls, log-ring
  state), `_bridge_trace` (frame-level trace), `_set_log_level`,
  `_test_slow` / `_test_progress` / `_test_image` (exercise deferred
  replies, progress and image results against the **real** editor).
- `get_console_tail` (ring buffer, `since_seq` paging) for editor-side
  diagnostics; the full editor log is `radiant.log` in the settings dir.
- The bridge discovery file (`<SettingsPath>/mcp/bridge-<pid>.json`)
  holds port + token for direct protocol experiments.

## Troubleshooting

- **`no_bridge`** — editor closed, MCP disabled in Preferences, or stale
  discovery. The message lists searched dirs. Start the editor with MCP
  enabled (restart after toggling), or pin `--discovery-dir` /
  `RADIANT_MCP_PID`. Note `tools/list` works with the editor closed;
  only calls fail.
- **`connection_lost`** — the editor died mid-call (check
  `radiant-crash.log` / `radiant.log` in the settings dir). State is
  unknown; re-query before retrying anything mutating.
- **`unsupported` on many tools** — shim/editor version skew. Rebuild or
  reinstall both from the same tree; `netradiant-mcp --check-bridge`
  shows exactly which side has what.
- **Editor won't start / bridge DLL errors (Windows)** — `Qt5Network.dll`
  must sit next to `radiant.exe`/`netradiant-mcp.exe` (copy from the
  MSYS2 mingw64 `bin` dir, or rerun `install-dlls-msys2-mingw.sh`).
- **Build `busy`** — another build is running; poll `get_build_status`
  or `cancel_build`.
- **Screenshot precondition** — GL view not ready or screen updates off;
  bring the camera window to front / re-enable updates and retry.

## Trisoups

Trisoup primitives (polygon-mesh surfaces) are first-class MCP targets
alongside brushes and patches. `query_scene` with `kind: "trisoup"` finds
them; handles work like any other primitive handle. Mesh geometry vertices
are **shared**: dragging a selected trisoup vertex with
`transform_selection` moves the mesh point and every incident face with it
(except coincident but distinct unwelded vertices — use
`TriSoupWeldVertices` for those). UVs and normals, by contrast, are stored
**per face-corner**, so the same mesh vertex can have different UVs/normals
in different faces.

Tools:

- `get_trisoup {handle, limit?}` — mesh inspection: vertex/edge/polygon/
  derived-triangle counts, selected vertex count, shader, and the three
  primitive flag ints (`content_flags`, `surface_flags`, `collision_type`
  with legacy `value` alias; `nonsolid` mirrors collision none). Lists
  `vertices` (`index`, `id`, `position`, `selected`), `polygons`
  (`index`, `id`, `vertices`, `diagonal`, per-corner `uvs`, per-corner
  `normals` + `has_normals`, `uv_mode`
  (`unset|planar_face|planar_axis|atlas|custom`), `uv_axis`, `uv_scale`),
  derived fan `triangles` (`source_face`, `vertices`, `reversed`) and
  `edges` (`index`, `first`, `second`, `tessellation_only`). `limit`
  (default 500, max 5000) caps each list; `*_truncated` flags report
  overflow. All indices are positional within the current topology —
  re-query after any topology change (subdivide/extrude/delete/cut),
  undo/redo, or map load.
- `select_trisoup_vertices` / `select_trisoup_faces` /
  `select_trisoup_edges` `{handle, indices[], add?}` — select components by
  positional index (vertex / polygon / edge) in component mode. Without
  `add`, the previous component selection is replaced. Then
  `transform_selection` moves them, and the `TriSoup*` commands below act
  on the selection.
- `trisoup_auto_uv {handle?, mode?, axis?, scale?}` — generate automatic
  UVs for the given trisoup (or all selected trisoups). `mode` is
  `planar_face` (default, face-aligned) or `planar_axis` (world-axis;
  `axis` is `auto`/`dominant` or explicit `x|y|z`), and `scale` is a number
  or `[u, v]` multiplier pair over the default texture scale. Undoable and
  dry-run based (no change → no undo entry); returns `trisoups_updated`
  and `faces_updated`. Prefer this over the `TriSoupAutoUV*` commands when
  you need axis/scale control.
- `set_trisoup_uvs {handle, corners: [{polygon, corner, u, v}]}` — set
  individual per-corner UVs in tile units (indices match `get_trisoup`).
  Changed faces become `uv_mode: custom`; exactly one undo snapshot.
- `transform_trisoup_uvs {handle, corners?|polygon?|vertex_id?,
  translate_uv?, scale?, rotate_deg?, pivot_uv?}` — Surface-Inspector-style
  UV transform in tile space. Target: whole trisoup (default), explicit
  `corners` (`[{polygon, corner}]`), one `polygon` (all its corners), or
  one `vertex_id` (all face-corners sharing that mesh vertex across faces —
  the seam-expansion/Column unit). `scale` is a number or `[su, sv]`;
  `rotate_deg` rotates rigidly in texel space about `pivot_uv` (default:
  bounds center of the affected corners). Affected faces become
  `uv_mode: custom`. Undoable.
- `set_trisoup_flags {handle, content_flags?, surface_flags?,
  collision_type?|value?, nonsolid?}` — set the primitive’s three map flag
  ints. `collision_type` is the makebsp `modelCategory_t` enum (0 none,
  1 object, 2 wrap, 3 terrain, 4 extrude (default on new trisoups),
  5 objectdetail, 6 wrapdetail); `value` is a legacy alias for the same
  slot and `nonsolid: true/false` maps to none/extrude (applied last).
  Omitted fields keep their values; no-op-safe and undoable. Flags persist
  in `trisoupDef` on save (see `docs/extended-map-specs/trisoupDef.md`).
- `set_texture` / `get_texture` also work on a trisoup handle (whole
  primitive shader; there is one shader per trisoup).

`execute_command` additionally allowlists the dialog-free trisoup commands,
all self-undoing and selection-driven (each is a no-op when its selection
prerequisite is not met — check the editor log / `undo.added`):

- Create: `TriSoupPlane`, `TriSoupBox` (at the workzone).
- Topology: `TriSoupFlipDiagonal` (selected faces), `TriSoupSubdivide`
  (selected faces), `TriSoupExtrudeEdges` / `TriSoupFill` (selected
  edges), `TriSoupExtrudeFaces` (selected faces), `TriSoupMergeVertices`
  (≥2 selected vertices), `TriSoupWeldVertices`, `TriSoupDeleteFaces`
  (selected faces), `TriSoupDeleteUnusedVertices`.
- UV/normals: `TriSoupAutoUVPlanarFace`, `TriSoupAutoUVPlanarAxis`,
  `TriSoupSetNormalsToFace`, `TriSoupAverageNormals`.
- Collision type: `TriSoupCollisionNone`, `TriSoupCollisionObject`,
  `TriSoupCollisionWrap`, `TriSoupCollisionTerrain`,
  `TriSoupCollisionExtrude`, `TriSoupCollisionObjectDetail`,
  `TriSoupCollisionWrapDetail`.
- `TriSoupCutFace` is allowlisted (midpoint-cut between two selected
  edges); `TriSoupCutFacesTool` is deliberately **not** allowlisted: it
  enters the interactive cut tool, which MCP cannot drive.

Brush-face tools (`get_brush`, `select_faces`, `transform_face_uv`, ...)
do not apply to trisoup instances — use the trisoup selectors and UV tools
above. On save, trisoups persist natively as `trisoupDef` primitives
(polygon loops, quad diagonals, per-corner UVs/normals, shader and flags)
and compile with makebsp 0.9.4+ honoring the authored data.

## Full tool reference

Complete tool list as served by the shim’s `tools/list` catalog
(`tools/mcp/mcp_tool_catalog.h`). Argument names/types below are the
catalog input schemas; “required” marks schema-required properties.
Unless noted otherwise, handle-taking tools also accept a positional
`path` (see Conventions). Modifying tools report `undo.added` and
capture editor log output as described above.

(80 tools total.)

### `get_editor_info` — Get editor info (read-only, idempotent)

Editor version, gamepack/game name, current map name and modified flag, grid size, region flag, bridge protocol version.

Arguments: none.

### `get_selection_summary` — Get selection summary (read-only, idempotent)

Selection mode, component mode, manipulator mode, entity/brush/patch/component counts, selected bounds and handles.

Arguments: none.

### `get_selected` — Get selected (read-only, idempotent)

Descriptors (with handles) of currently selected instances plus component selection flags.

Arguments:

- `limit` (integer) (min 1)

### `get_scene_summary` — Get scene summary (read-only, idempotent)

Entity/brush/patch counts, classname histogram, overall world bounds and the worldspawn handle.

Arguments: none.

### `query_scene` — Query scene (read-only, idempotent)

Find instances by classname, key/value, shader, kind (entity|brush|patch) and/or bounds overlap. Returns descriptors with handles, total count and a paging cursor.

Arguments:

- `classname` (string)
- `key` (string)
- `value` (string)
- `shader` (string)
- `kind` (string — one of `entity`, `brush`, `patch`, `trisoup`)
- `bounds_overlap` (object)
- `limit` (integer) (min 1, max 500)
- `cursor` (string)

### `get_entity` — Get entity (read-only, idempotent)

Classname, key/value pairs (insertion order), bounds and child descriptors for one entity handle.

Arguments:

- `handle` (string) **(required)**

### `list_entity_classes` — List entity classes (read-only, idempotent)

Entity class names with fixedsize, mins/maxs, modelpath and spawnflag names. Optional substring filter, paging via limit/cursor.

Arguments:

- `filter` (string)
- `limit` (integer) (min 1, max 500)
- `cursor` (string)

### `get_entity_class` — Get entity class (read-only, idempotent)

Full entity class definition for a classname, including attributes (type, name, default, description) and flags.

Arguments:

- `classname` (string) **(required)**

### `search_shaders` — Search shaders (read-only, idempotent)

Shader names matching an optional pattern, with isDefault flag and dimensions when cheaply available.

Arguments:

- `pattern` (string)
- `limit` (integer) (min 1, max 500)
- `cursor` (string)

### `get_console_tail` — Get console tail (read-only, idempotent)

Last editor console lines from the bridge ring buffer: [{seq, level, text}] plus the latest seq. Pass since_seq to read only newer lines.

Arguments:

- `lines` (integer) (min 1)
- `since_seq` (integer) (min 0)

### `get_undo_depth` — Get undo depth (read-only, idempotent)

Current undo stack depth.

Arguments: none.

### `get_camera` — Get camera (read-only, idempotent)

Camera origin, angles and (when available) fov and active view size.

Arguments: none.

### `get_grid_size` — Get grid size (read-only, idempotent)

Current grid size and related snap preferences when exposed.

Arguments: none.

### `list_builds` — List builds (read-only, idempotent)

Configured build menu entries: [{index, name, step_count}].

Arguments: none.

### `get_worldspawn` — Get worldspawn (read-only, idempotent)

Handle and key/value summary of the worldspawn entity.

Arguments: none.

### `list_commands` — List commands (read-only, idempotent)

Registered editor commands/toggles/keyevents with accelerator, whether callable through execute_command, and whether mutating.

Arguments: none.

### `undo` — Undo

Undo the last editor operation. Reports the new undo depth.

Arguments: none.

### `redo` — Redo

Redo the last undone editor operation.

Arguments: none.

### `execute_command` — Execute command

Run one allowlisted editor command by name (commands are zero-argument). Refuses non-allowlisted names with a hint. Returns the captured editor log delta and undo delta.

Arguments:

- `name` (string) **(required)**

### `clear_undo` — Clear undo history (destructive)

Discard the entire undo stack. Requires confirm:true. Destructive and irreversible.

Arguments:

- `confirm` (boolean) **(required)**

### `select_instance` — Select instance

Select one instance by handle or positional path (array of child indices from the root). mode: set (default, clears first), add, remove, toggle. clear:true also deselects everything first.

Arguments:

- `handle` (string)
- `path` (array of integer)
- `mode` (string — one of `set`, `add`, `remove`, `toggle`)
- `clear` (boolean)

### `select_by_key_value` — Select by key/value

Clear the selection and select entities whose key equals value (value omitted: entities that have the key at all).

Arguments:

- `key` (string) **(required)**
- `value` (string)

### `select_by_shader` — Select by shader

Select all brushes and patches using the shader. faces:true selects matching brush faces and patches instead.

Arguments:

- `shader` (string) **(required)**
- `faces` (boolean)

### `select_faces` — Select faces

Select the given face indices of a brush (component face mode). Without add, the previous selection is replaced.

Arguments:

- `handle` (string) **(required)**
- `face_indices` (array of integer) **(required)**
- `add` (boolean)

### `clear_selection` — Clear selection (idempotent)

Deselect everything (instances and components). No undo entry.

Arguments: none.

### `select_all` — Select all (idempotent)

Select all instances. No undo entry.

Arguments: none.

### `set_selection_mode` — Set selection mode

Set selection mode to entity, primitive, or component (with component_mode default|vertex|edge|face). Component mode requires a non-empty selection.

Arguments:

- `mode` (string — one of `entity`, `primitive`, `component`) **(required)**
- `component_mode` (string — one of `default`, `vertex`, `edge`, `face`)

### `create_entity` — Create entity

Create a point entity of the given classname and insert it (at the root, or under parent when given). Sets origin and keyvalues. Returns a handle. Unknown classnames are created with a warning.

Arguments:

- `classname` (string) **(required)**
- `origin` (array of number) (minItems 3, maxItems 3)
- `kv` (object)
- `parent` (string)

### `create_brush_entity` — Create brush entity

Create an empty brush (container) entity of the given classname, e.g. func_door. Add brushes afterwards with create_brush_cuboid parent set to its handle. Fails for fixed-size/point classnames.

Arguments:

- `classname` (string) **(required)**
- `kv` (object)
- `parent` (string)

### `set_entity_keyvalues` — Set entity keyvalues

Set (merge) the given keyvalues on an entity. Use remove_keys to delete keys. Passing an empty string value deletes the key, like the editor.

Arguments:

- `handle` (string) **(required)**
- `kv` (object)
- `remove_keys` (array of string)

### `set_entity_classname` — Set entity classname

Change an entity's classname (conversion performed by the editor, including group/point conversion). The entity ends up selected under its new classname.

Arguments:

- `handle` (string) **(required)**
- `classname` (string) **(required)**

### `connect_entities` — Connect entities

Make source target target (targetname of target, or targeted entity). index disambiguates multiple targets (default 0).

Arguments:

- `source` (string) **(required)**
- `target` (string) **(required)**
- `index` (integer) (min 0)

### `set_spawnflags` — Set spawnflags

Set spawnflags by flag name list or raw bits. Names are resolved through the entity class flag names; unknown names are an error.

Arguments:

- `handle` (string) **(required)**
- `names` (array of string)
- `bits` (integer) (min 0)

### `delete_instances` — Delete instances (destructive)

Delete the given instances (handles). Refuses worldspawn. One undo step for the whole batch.

Arguments:

- `handles` (array of string) **(required)**

### `duplicate_instances` — Duplicate instances

Clone the given instances (the editor's Clone Selection). The clones end up selected; optional offset translates them (a second undo step).

Arguments:

- `handles` (array of string) **(required)**
- `offset` (array of number) (minItems 3, maxItems 3)

### `create_brush_cuboid` — Create brush cuboid

Create an axis-aligned brush (6 faces) from a min/max box and insert it under the parent entity (worldspawn by default). Returns a handle valid until the next structural change.

Arguments:

- `mins` (array of number) **(required)** (minItems 3, maxItems 3)
- `maxs` (array of number) **(required)** (minItems 3, maxItems 3)
- `shader` (string)
- `parent` (string)

### `create_brush_from_planes` — Create brush from planes

Create a brush from plane point triples (each plane: [x,y,z] points p0,p1,p2). Optional per-plane shaders array or one shader for all. The planes must form a closed convex brush.

Arguments:

- `planes` (array of any) **(required)**
- `shaders` (array of string)
- `shader` (string)
- `parent` (string)

### `create_patch` — Create patch

Create a patch prefab (plane|bevel|endcap|cylinder|cone|sphere|exact) inside the mins/maxs box under the parent entity (worldspawn by default). width/height are control-point counts for plane/exact prefabs.

Arguments:

- `prefab` (string) **(required)**
- `mins` (array of number) **(required)** (minItems 3, maxItems 3)
- `maxs` (array of number) **(required)** (minItems 3, maxItems 3)
- `shader` (string)
- `axis` (integer) (min 0, max 2)
- `width` (integer) (min 2)
- `height` (integer) (min 2)
- `parent` (string)

### `transform_selection` — Transform selection

Translate, rotate and/or scale the current selection (applied in that order) around the editor's current pivot. rotate: {axis:[x,y,z], angle_deg} or {angles_deg:[rx,ry,rz]}. scale: uniform number or [sx,sy,sz].

Arguments:

- `translate` (array of number) (minItems 3, maxItems 3)
- `rotate` (object)
- `scale` (number or [number, number])

### `csg_subtract` — CSG subtract

Subtract the selected brushes from the unselected world brushes (editor CSG Subtract). Requires selected brushes. Undoable by the editor.

Arguments: none.

### `csg_merge` — CSG merge

Merge the selected brushes into one convex brush (editor CSG Merge). Fails for non-convex combinations - read the returned editor log.

Arguments: none.

### `csg_intersect` — CSG intersect

Intersect the selected brushes (editor CSG Intersect). Fails for non-convex sets - read the returned editor log.

Arguments: none.

### `get_brush` — Get brush (read-only, idempotent)

Brush detail: bounds plus per-face plane points, shader, texdef (shift/rotate/scale) and content flags.

Arguments:

- `handle` (string) **(required)**

### `get_patch` — Get patch (read-only, idempotent)

Patch detail: dimensions, subdivisions, shader, and control points with vertices and texcoords.

Arguments:

- `handle` (string) **(required)**

### `set_patch_shader` — Set patch shader

Replace a patch's shader.

Arguments:

- `handle` (string) **(required)**
- `shader` (string) **(required)**

### `set_patch_subdivisions` — Set patch subdivisions

Set fixed subdivisions (1..32) and the patchDef3 flag on a patch.

Arguments:

- `handle` (string) **(required)**
- `x` (integer)
- `y` (integer)
- `fixed` (boolean)

### `validate_map` — Validate map (read-only, idempotent)

Structural sanity checks: worldspawn present, container entities without children, brushes/patches under non-container entities. Returns valid flag and issues (with handles).

Arguments: none.

### `set_texture` — Set texture

Assign a shader to a brush's faces (faces list, or all faces), a patch, a trisoup primitive (whole primitive), or the current selection when no handle is given.

Arguments:

- `shader` (string) **(required)**
- `handle` (string)
- `faces` (array of integer)

### `get_texture` — Get texture (read-only, idempotent)

Shader name and texdef of a brush face (default face 0), a patch, a trisoup primitive, or the first selected primitive when no handle is given.

Arguments:

- `handle` (string)
- `face` (integer) (min 0)

### `fit_texture` — Fit texture

Fit texture to brush faces (handle + optional faces list) or the current face selection. Natural size when repeats omitted.

Arguments:

- `handle` (string)
- `faces` (array of integer)
- `repeat` (array of number) (minItems 2, maxItems 2)

### `set_texdef` — Set texdef

Shift/scale/rotate texture coordinates on brush faces (handle + optional faces) or the face selection. shift is added in texels, scale multiplies, rotate is degrees.

Arguments:

- `handle` (string)
- `faces` (array of integer)
- `shift` (array of number) (minItems 2, maxItems 2)
- `scale` (array of number) (minItems 2, maxItems 2)
- `rotate` (number)

### `export_map_text` — Export map text (read-only, idempotent)

Export the current map (or selection with selection_only) in the given map format module (or the map's own format). With path, writes the file and returns {path, bytes}; otherwise returns inline text capped at max_bytes.

Arguments:

- `format` (string)
- `selection_only` (boolean)
- `path` (string)
- `max_bytes` (integer) (min 1024)

### `load_map` — Load map (destructive)

Replace the current map with the .map at path. Refuses when the current map has unsaved changes unless discard_unsaved:true. All handles are invalidated. Destructive.

Arguments:

- `path` (string) **(required)**
- `discard_unsaved` (boolean)

### `new_map` — New map (destructive)

Start a new empty (unnamed) map. Refuses when the current map has unsaved changes unless discard_unsaved:true. All handles are invalidated. Destructive.

Arguments:

- `discard_unsaved` (boolean)

### `save_map` — Save map (idempotent)

Save the current (named) map to its file. Errors when the map is unnamed - use save_map_as first.

Arguments: none.

### `save_map_as` — Save map as

Save the current map under a new path (the map takes the new name, like Save As).

Arguments:

- `path` (string) **(required)**

### `run_build` — Run build

Run a build menu entry (by index or name; default: first) hidden with captured output. Saves the map first when modified. Waits up to wait_seconds (0-120, default 50) reporting progress; if the build is still running returns state:running with output_id - poll with wait_build/get_build_status. A host timeout never kills the build; only cancel_build does.

Arguments:

- `build` (number or [number, number])
- `save` (boolean)
- `wait_seconds` (integer) (min 0, max 120)

### `wait_build` — Wait build

Wait again (up to wait_seconds) for a running build, reporting progress. Same result shape as run_build.

Arguments:

- `output_id` (integer)
- `wait_seconds` (integer) (min 0, max 120)

### `get_build_output` — Get build output (read-only, idempotent)

Paged raw output of the last build (also saved to a log file under the settings mcp dir). offset/max_bytes page through it.

Arguments:

- `output_id` (integer)
- `offset` (integer) (min 0)
- `max_bytes` (integer) (min 256)

### `get_build_status` — Get build status (read-only, idempotent)

Current/last build state: running|done|cancelled, current step, elapsed time, per-step exit codes.

Arguments:

- `output_id` (integer)

### `cancel_build` — Cancel build

Kill the running build process (the only thing that stops q3map2 during an MCP build).

Arguments:

- `output_id` (integer)

### `set_camera` — Set camera

Move the camera: origin [x,y,z] and/or angles [pitch,yaw,roll] in degrees. Omitted parts keep their current values.

Arguments:

- `origin` (array of number) (minItems 3, maxItems 3)
- `angles` (array of number) (minItems 3, maxItems 3)

### `screenshot` — Screenshot (read-only, idempotent)

Capture the camera view as an image (longest side capped at max_size, default 768, clamp 200-2000). The result includes an image block plus a text caption; hosts without image support still get the caption and dimensions.

Arguments:

- `max_size` (integer) (min 200, max 2000)

### `look_at` — Look at

Aim the camera at a world point (the current camera origin, or origin when given). Returns the resulting origin and angles.

Arguments:

- `point` (array of number) **(required)** (minItems 3, maxItems 3)
- `origin` (array of number) (minItems 3, maxItems 3)

### `get_patch_uv` — Get patch UV (read-only, idempotent)

Patch UV layout as u/v grids (rows x cols of control points), plus shader and texture size in texels. Mirrors the Surface Inspector patch overlay.

Arguments:

- `handle` (string) **(required)**

### `set_patch_uv` — Set patch UV points

Set texcoords (in tile/UV units, unwrapped) of individual patch control points: points:[{row,col,u,v}].

Arguments:

- `handle` (string) **(required)**
- `points` (array of any) **(required)**

### `transform_patch_uv` — Transform patch UV

Apply a Surface-Inspector-style whole-patch UV transform in tile space: translate_uv delta, scale (number or [su,sv]) and rotate_deg (rigid in texel space) about pivot_uv (default: texcoord bounds center), then translate.

Arguments:

- `handle` (string) **(required)**
- `translate_uv` (array of number) (minItems 2, maxItems 2)
- `scale` (number or [number, number])
- `rotate_deg` (number)
- `pivot_uv` (array of number) (minItems 2, maxItems 2)

### `transform_face_uv` — Transform face UV

Apply a Surface-Inspector-style whole-figure UV transform to brush faces (all faces, or faces list) in tile space: translate_uv, scale, rotate_deg (rigid in texel space) about pivot_uv (default: face centroid UV).

Arguments:

- `handle` (string) **(required)**
- `faces` (array of integer)
- `translate_uv` (array of number) (minItems 2, maxItems 2)
- `scale` (number or [number, number])
- `rotate_deg` (number)
- `pivot_uv` (array of number) (minItems 2, maxItems 2)

### `naturalize_patch_uv` — Naturalize patch UV

Recompute a patch's texcoords with the editor's Natural texture layout (arc-length along rows/columns).

Arguments:

- `handle` (string) **(required)**

### `get_map_feedback` — Get map feedback (read-only, idempotent)

Messages from the editor's build feedback dialog (populated when builds are run from the editor UI; MCP-run builds report errors in run_build instead).

Arguments: none.

### `highlight_feedback` — Highlight feedback

Highlight a feedback message's brush/entity/point in the editor (same as clicking it in the feedback dialog).

Arguments:

- `index` (integer) **(required)** (min 0)

### `set_mcp_developer_mode` — Set MCP developer mode (idempotent)

Enable or disable MCP developer mode in the running editor (same switch as Preferences -> MCP -> developer (requires python); takes effect immediately, no restart). Enabling requires a Python interpreter on PATH (python3/python/py) and fails with precondition when none is found - in that case ask the user instead of forcing it. Disabling always succeeds and also hides the developer tools again.

Arguments:

- `enabled` (boolean) **(required)**

### `get_trisoup` — Get trisoup (read-only, idempotent)

Trisoup mesh info: vertex/edge/polygon/face counts, selected vertex count, shader name, primitive flags, vertices (index, id, selected, position), polygons (index, id, vertices, quad diagonal, per-corner uvs, per-corner normals + has_normals [empty normals = face-derived flat], uv_mode, uv_axis, uv_scale), derived fan triangles (source_face, vertices, reversed) and edges (index, first, second, tessellation_only) up to limit.

Arguments:

- `handle` (string) **(required)**
- `limit` (integer) (min 1, max 5000)

Result fields: `vertex_count`, `edge_count`, `polygon_count`, `face_count` (derived triangles), `selected_vertex_count`, `vertices` (`index`, `id`, `position`, `selected`), `polygons` (`index`, `id`, `vertices`, `diagonal`, `uvs`, `normals`, `has_normals`, `uv_mode` (`unset|planar_face|planar_axis|atlas|custom`), `uv_axis`, `uv_scale`), `triangles` (`source_face`, `vertices`, `reversed`), `edges` (`index`, `first`, `second`, `tessellation_only`), `shader`, `content_flags`, `surface_flags`, `collision_type` (plus legacy `value` alias) and `nonsolid`. List fields are capped/truncated flags are reported (`vertices_truncated` etc.); raise `limit` (max 5000) for large meshes.

### `select_trisoup_vertices` — Select trisoup vertices

Select trisoup vertices by index (see get_trisoup) in component vertex mode. Without add, previous component selection is replaced. Then transform_selection moves them.

Arguments:

- `handle` (string) **(required)**
- `indices` (array of integer) **(required)**
- `add` (boolean)

### `select_trisoup_faces` — Select trisoup faces

Select trisoup polygon faces by polygon index (get_trisoup polygons order) in component face mode; use them with TriSoupSubdivide, TriSoupExtrudeFaces, TriSoupFlipDiagonal, TriSoupDeleteFaces. Without add, previous component selection is replaced.

Arguments:

- `handle` (string) **(required)**
- `indices` (array of integer) **(required)**
- `add` (boolean)

### `select_trisoup_edges` — Select trisoup edges

Select trisoup polygon edges by edge index (get_trisoup edges order) in component edge mode; use them with TriSoupExtrudeEdges and TriSoupFill. Without add, previous component selection is replaced.

Arguments:

- `handle` (string) **(required)**
- `indices` (array of integer) **(required)**
- `add` (boolean)

### `trisoup_auto_uv` — Auto UV trisoup

Generate automatic UVs for the selected trisoup primitive(s), or the given handle/path. mode planar_face = face-aligned planar projection (default); planar_axis = world-axis projection with axis auto/dominant or x/y/z. scale = scalar or [u,v] multiplier over the default texture scale. Undoable; returns trisoups_updated and faces_updated.

Arguments:

- `handle` (string)
- `mode` (string — one of `planar_face`, `planar_axis`)
- `axis` (string — one of `auto`, `dominant`, `x`, `y`, `z`)
- `scale` (number or [number, number])

Without `handle`, applies to selected trisoup(s). `mode` defaults to `planar_face`. With `planar_axis`, `axis` defaults to `auto` (dominant face-normal axis per face) or explicit `x|y|z`. `scale` multiplies the default texture scale. Dry-run based: no change, no undo entry, when nothing would change. Returns `trisoups_updated` and `faces_updated`.

### `set_trisoup_uvs` — Set trisoup UV corners

Set per-corner UVs (tile units) on a trisoup: corners:[{polygon,corner,u,v}] (indices match get_trisoup polygons and their vertices/uvs order). Faces with changed corners become uv_mode custom; one undo snapshot. Undoable.

Arguments:

- `handle` (string) **(required)**
- `corners` (array of any) **(required)**

Each corner: `{polygon, corner, u, v}` in tile units; polygons/corners are indices into `get_trisoup` output. Changed faces become `uv_mode: custom`.

### `transform_trisoup_uvs` — Transform trisoup UVs

Apply a Surface-Inspector-style UV transform in tile space to a trisoup: translate_uv, scale (number or [su,sv]) and rotate_deg (rigid in texel space) about pivot_uv (default: bounds center of the affected corners). By default transforms the whole trisoup; select corners with corners:[{polygon,corner}], or all corners of a polygon with polygon, or all corners sharing a mesh vertex id across faces with vertex_id (Row/Col units). Affected faces become uv_mode custom. Undoable.

Arguments:

- `handle` (string) **(required)**
- `corners` (array of any)
- `polygon` (integer)
- `vertex_id` (integer)
- `translate_uv` (array of number) (minItems 2, maxItems 2)
- `scale` (number or [number, number])
- `rotate_deg` (number)
- `pivot_uv` (array of number) (minItems 2, maxItems 2)

Target selection is exclusive-ish: default whole trisoup; `corners: [{polygon, corner}]` for explicit corners; `polygon` (index) for all corners of one face; `vertex_id` for all corners sharing one mesh vertex across faces (Row/Col seam expansion). `scale` is a number or `[su, sv]`; `rotate_deg` rotates rigidly in texel space about `pivot_uv` (default: bounds center of affected corners). Affected faces become `uv_mode: custom`.

### `set_trisoup_flags` — Set trisoup flags

Set the trisoup primitive's map flags (same three integers as brushDef face flags, persisted in trisoupDef): content_flags, surface_flags, and collision_type in the third slot (makebsp modelCategory_t enum: 0 none, 1 object, 2 wrap, 3 terrain, 4 extrude, 5 objectdetail, 6 wrapdetail; new trisoups default to extrude). Legacy alias value sets the same slot. nonsolid is a convenience boolean mapping true->collision none, false->extrude (applied last). Omitted fields keep current values. No-op-safe undoable.

Arguments:

- `handle` (string) **(required)**
- `content_flags` (integer)
- `surface_flags` (integer)
- `collision_type` (integer)
- `value` (integer)
- `nonsolid` (boolean)

Omitted fields keep current values; unchanged values are a no-op (no undo entry). `collision_type` accepts 0–6 (none=render-only, object, wrap, terrain, extrude (default for new trisoups), objectdetail, wrapdetail). Legacy `value` is an alias for the same slot. `nonsolid: true` maps to collision none, `false` to extrude, and is applied last when combined. Flags persist in `trisoupDef` (see `docs/extended-map-specs/trisoupDef.md`).

## Safety

- The bridge is **local only** (127.0.0.1, ephemeral port, per-launch
  token). Never expose it, and don't widen the listener.
- Before destructive operations (delete, `load_map`/`new_map` discarding
  unsaved work, `clear_undo`), make sure unsaved user work isn't lost;
  the tools guard modified maps unless `discard_unsaved: true` is passed —
  don't pass it without the user's OK.
- For tests, work on scratch copies (e.g. under the system temp dir);
  never save over the user's maps unless asked.
- The user may also be editing in the same session; if results look stale,
  re-query state instead of assuming.
