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

## Tool catalog (71 tools)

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

## Trisoups (trisoup branch only)

On the `trisoup` branch the endpoint adds trisoup awareness:

- `get_trisoup {handle, limit?}` — vertex/edge/polygon/face counts and
  vertex positions (`index`, `id`, `position`, `selected`). Indices are
  positional within the current topology: re-query after topology
  changes (subdivide/extrude/delete/cut).
- `select_trisoup_vertices {handle, indices[], add?}` — select mesh
  vertices by index (component vertex mode). `transform_selection` then
  moves them; `TriSoupMergeVertices` (below) merges ≥2 selected vertices.
- `execute_command` additionally allowlists the dialog-free trisoup
  commands, all self-undoing and selection-driven:
  `TriSoupPlane`/`TriSoupBox` (create at the workzone),
  `TriSoupFlipDiagonal`, `TriSoupSubdivide`, `TriSoupExtrudeEdges`,
  `TriSoupExtrudeFaces`, `TriSoupFill`, `TriSoupMergeVertices`,
  `TriSoupDeleteFaces`. Each is a no-op when its selection prerequisite
  isn't met — check the editor log/`undo.added`.
  `TriSoupCutFace`/`TriSoupCutFacesTool` are deliberately **not**
  allowlisted: they enter the interactive cut tool, which MCP cannot
  drive.

Brush-face tools (`get_brush`, `select_faces`, `transform_face_uv`, ...)
do not apply to trisoup instances, and trisoup UV editing remains
unsupported (no UV storage model for trisoups yet).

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
