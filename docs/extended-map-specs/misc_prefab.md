# misc_prefab import specification

Status: describes how a compiler expands `misc_prefab` reference entities in a host
`.map` into ordinary entities and primitives, so compiled maps receive the same prefab
content the editor previews. Reference implementation: the MakeRadiant editor
(`radiant/prefab.cpp`, `include/iprefab.h`, `plugins/entity/prefab.cpp`). The
compiler-side import described here is guidance for compilers such as MakeBSP; it is
not implemented in the bundled makebsp yet.

A prefab instance in the host `.map` stores only a reference entity; the prefab source
is a normal `.map` file that the compiler parses and filters at import time:

```text
{
"classname" "misc_prefab"
"prefab" "models/mapobjects/wdm16/source/model_fluoroscent.map"
"origin" "128 64 0"
"angles" "0 90 0"
"modelscale" "2"
}
```

## 1. Goal and integration point

`makebsp` must expand every `misc_prefab` into ordinary map entities/brushes/patches **right after parsing the main map, before any other map processing**.

In `q3map/map.c`, `LoadMapFile()` currently:

1. `LoadScriptFile(filename);`
2. `while (ParseMapEntity()) {}`
3. legacy brush-primitives check
4. `ProcessMapEntities();`
5. map bounds/statistics

Insert prefab expansion between steps 2 and 3 (or immediately after step 2, before `ProcessMapEntities` and before anything snapshots entity indices, swaps brushes into worldspawn, registers trims/decals/lights, or frees epairs). After expansion completes:

- no `misc_prefab` entity remains in `entities[]`/`num_entities`;
- all imported content is ordinary data in `entities[]` (with brushes/patches linked to the generated entities and worldspawn);
- normal `ProcessMapEntities()` and the rest of the compiler then process the expanded data exactly as if the user had authored it in the host map.

The importer must **not** call `ProcessMapEntities()` on prefab data itself, and must not defer expansion to surface/compile stages. Target/name validation and namespacing also happen at this import stage, before normal processing.

### Parsing a prefab source

- Parse the prefab `.map` with the existing map parser (`LoadScriptFile`/`ParseMapEntity` or an equivalent temporary parse context) so Brush Primitives, legacy brushes, `patchDef2`, planes, shaders, epairs, and brush/entity structures are identical to a normal map.
- Do not run `LoadMapFile()` on the prefab (it would reset global maps arrays and call `ProcessMapEntities()`). Parse into temporary entity/brush storage, or save/restore the parser globals carefully, then merge only the filtered/transformed results into the main map.
- Keep parser state/global map data of the host map intact. Do not disturb main-map brush-format detection (`g_bBrushPrimit`) or existing entities/brushes.
- Multiple instances of the same prefab are independent. A parsed source template may be cached for performance, but every instance must receive its own transformed copies of brushes/patches/epairs and its own namespace; never share mutable entity/brush structures between instances.

## 2. Path resolution and failure handling

- `prefab` is a game-root-relative path using `/` separators (for example `prefabs/foo.map`, or temporarily `models/mapobjects/wdm16/source/foo.map`). No directory name is hardcoded.
- Resolve it using makebsp's normal game/mod search paths (`-fs_basepath`, `-fs_homepath`, `-fs_game`, current game path, and the main map/source directory if applicable), matching how `.map` sources and assets are located. An absolute path fallback is acceptable for editor-created test maps.
- Missing, unreadable, unsupported-format, or unparseable prefab source: log a clear warning/error naming the path and the host `misc_prefab` entity, skip that instance, and continue compiling. Do not crash and do not leave the `misc_prefab` entity in the output. (The editor also logs the failure and keeps the host reference; there is no content to bake.)

## 3. Entity filtering

The prefab source is a standard map. Filter top-level entities as follows—this is exactly the editor's NetRadiant import allowlist.

### 3.1 `worldspawn`

- Discard the prefab's `worldspawn` entity and all its keys.
- Keep its direct brush and patch children, appended to the host map's worldspawn geometry (after caulk filtering and transformation).
- Do not merge any prefab worldspawn keys (`message`, `_lightingIntensity`, ambient keys, etc.) into the host worldspawn.

### 3.2 Allowed entity classes

Keep only:

- `func_group`
- `func_trisoup`
- `func_light`
- `light` (point/spot/sun; aims via `target`, `angles`, or `dir`)
- `func_trim`
- `_decal`
- `misc_model`
- `misc_decal`
- `misc_text_decal`
- `target_position`
- `info_notnull` (compiler-only internal aim markers)

All are compiler-consumed/compiler-only or decal/model entities; none are engine gameplay entities except markers that makebsp already strips.

Special validation:

- `misc_model`: skip (with warning) if `model` is empty or its extension is `.map` (map-as-model resources are outside the prefab contract).
- `func_trim`: keep only if its `target` is a non-empty string matching a `targetname` defined by a kept entity inside the **same prefab source** (before namespacing). Otherwise skip the whole `func_trim` entity with a warning; a blank target would otherwise trim unrelated host models.
- `target_position`/`info_notnull`: keep as normal content entities initially, transform/namespace them, and let normal makebsp compiler-marker stripping remove them from the final BSP. They exist so `func_light` / `light` / `_decal` / `misc_decal` / `misc_text_decal` can aim at a target inside the prefab.

### 3.3 Excluded entity classes

Skip the entire entity/subtree with a log warning for everything else, including:

- point `lightJunior` (deferred; not present in Warfork);
- `func_terrain` (deferred);
- every engine-spawned brushmodel entity (`func_static`, `func_wall`, doors, plats, trains, buttons, rotating/conveyor/explosive/clock entities, triggers, etc.);
- spawn points, items, weapons/ammo/armor, team entities, `target_location`, teleport destinations, portals/skyportals, `misc_particles`, `misc_portal_*`, `info_player_*`, `info_null`/other info entities not listed above;
- nested `misc_prefab` (no nested prefab support; skip and warn);
- unknown/unlisted classnames.

### 3.4 All-caulk / all-fog brush filtering

For `worldspawn` brush children and for brush/patch children of kept brush entities (`func_group`, `func_trisoup`, `func_light`, `func_trim`, `_decal`):

- Drop any **brush** whose every face uses a helper shader: `common/caulk` or `common/fog`. Match the resolved shader name case-insensitively as `textures/common/caulk`/`common/caulk` or `textures/common/fog`/`common/fog` (in makebsp sides normally carry the resolved shader). A brush whose faces are all caulk/fog in combination is also dropped.
- Do **not** drop patches by this rule.
- Do not drop mixed-shader brushes that happen to contain some caulk/fog faces.

## 4. Key filtering and naming

Prefab entities are compiler-only content. Preserve keys, except for the following explicit rules. These rules are applied to kept entities (not worldspawn, whose keys are entirely discarded).

### 4.1 Dropped keys

Remove (and optionally log once):

- `killtarget`
- any key beginning with `target` followed immediately by a digit: `target2`, `target3`, … (`target` itself and `targetname` are not dropped).

Only `target`/`targetname` are meaningful for compiler-only prefab content; gameplay chain targets are not supported.

### 4.2 Per-instance namespacing

Every expanded prefab instance gets its **own namespacing prefix**. The namespaces are compile-time/import-time only and are never persisted. Different instances of the same prefab must not share names or group values.

Prefix selection:

- Generate a fresh per-instance prefix that does not occur in any entity key value already present in the host map (scan `entities[0..num_entities-1]` epair values, or all keys/values) and does not collide with previously allocated prefixes for this compile.
- The editor uses an ephemeral random/counter prefix such as `_pf<nonce>_<counter>_`; makebsp may choose any unique scheme, but it should likewise avoid collisions with existing host-map entity keys/values and use a distinct prefix per instance.
- Literal strings do not need to match NetRadiant's namespaces. Only internal consistency and per-instance isolation matter.
- Makebsp must also remove/never emit any `misc_prefab` entity block in the compiled entity lump; the host entity is consumed by expansion.

Collect internal raw target names first: for every kept entity in this prefab source, record the raw value of its `targetname` key (if non-empty). Then rewrite keys on all kept entities:

- **Name-defining/group keys — prefix all non-empty values with the instance prefix:**
  - `targetname`
  - `modelgroup` and its alias `modelsgroup`
  - `decalgroup`
  - `smoothgroup`
- **Reference key `target`:**
  - if non-empty and equal to one of the internal raw `targetname` values above, rewrite it to `prefix + value`;
  - if non-empty and not internal, **drop the `target` key** and log a warning (external/cross-prefab references are forbidden);
  - if empty, leave it empty/absent.
- All other keys are preserved unchanged (except section 3/4 entity-level and caulk rules and transform adjustments in Section 5).

Consequences to preserve:

- `func_trim` can only cut `misc_model` entities inside the same prefab instance (its internal `target` matches that model's namespaced `targetname`); it can never trim host models or another prefab's models.
- `modelgroup`/`decalgroup`/`smoothgroup` values only match within the same prefab instance.
- Host entities can never intentionally reference prefab-internal names; prefab entities can never reference host names or names in other prefabs. Both directions are isolated by namespacing and by dropping external `target` values.
- `func_trim` with blank/external target is skipped per Section 3.2 before namespacing.
- Blank targets on `_decal`/`misc_decal`/`misc_text_decal`/`func_light`/`light` keep their normal default behavior.

## 5. Transform semantics

### 5.1 Outer instance matrix

Read from the host `misc_prefab` entity:

- `origin` — translation; default `0 0 0`.
- `angles` / `angle` — rotation:
  - if the `angles` key is present, use it (`pitch yaw roll`) even if it is zero; otherwise use `angle` (yaw only).
  - use the same Quake angle parsing/sign conventions as normal makebsp `misc_model` handling; in NetRadiant the resulting matrix is equivalent to `Translate(origin) * RotateZ(yaw) * RotateY(pitch) * RotateX(roll) * Scale(uniform)`.
- `modelscale` — positive uniform scale factor; default `1`. Outer `modelscale_vec` is ignored (warn optionally). A non-positive/invalid outer `modelscale` is warned and treated as `1` (mirroring is not supported).
- Do not support non-uniform outer scale or outer mirroring: it can shear internal rotations and is outside the saved contract.
- Invalid/missing values fall back to defaults with a warning.

Call this matrix `M_outer`. It applies to the whole prefab instance (all kept geometry, entities, markers).

### 5.2 Geometry transform

Apply `M_outer` (plus any inner entity translation described below) to:

- brush plane points / plane normals and distances, brush bounds and side vertices;
- patch control points (patch subdivision/rendering then follows normally);
- model transforms for `misc_model`.

Uniform positive scale preserves winding; no mirror/winding flip handling is needed for the outer transform.

### 5.3 Nested entity local transforms

Match NetRadiant's editor preview:

- **Compiler-only brush entities** (`func_group`, `func_trisoup`, `func_light`, `func_trim`, `_decal`): in Radiant, group entities apply only their `origin` key as a translation to their child geometry; their `angle`/`angles` do not rotate group geometry. Therefore compute:
  - `M_entity = M_outer * Translate(entity.origin)` (if an inner `origin` key exists; default zero)
  - transform the entity's brushes/patches by `M_entity`.
  - Keep the entity's preserved keys (then transform direction/length keys below where applicable).
- **`misc_model`**: compute its normal `misc_model` local matrix from its own `origin`, `angle`/`angles`, `modelscale`, `modelscale_vec` (including non-uniform inner `modelscale_vec` and its winding-flip behavior exactly as normal makebsp), then use:
  - `M_model = M_outer * M_inner`
  - import/bake the model using the same normal makebsp pipeline.
- **Point decal entities** (`misc_decal`, `misc_text_decal`): `origin` is transformed by `M_outer` as a point. Their projection direction keys (`angles`, `angle`) are oriented in prefab-local space and must rotate with the outer rotation. Length measurements use the outer uniform scale as described below.
- **Point light (`light`)**: transform `origin` by `M_outer` as a point. Its aim direction keys (`angles`/`angle`, `dir`) are oriented in prefab-local space and must rotate with the outer rotation, so the light keeps the same direction it had locally. A light aimed via `target` references an aim marker (`target_position`/`info_notnull`) transformed by the same `M_outer`, so the aim relationship is preserved; `target`/`targetname` are namespaced per Section 4. World-space length keys scale as described below.
- **Aim markers** (`target_position`, `info_notnull`): transform `origin` by `M_outer` as a point; rotate `angles`/`angle` if present; namespace `targetname`; then leave the entity for normal makebsp marker stripping.

### 5.4 Transform-sensitive preserved keys

Because keys are now preserved, makebsp must adjust values that are world-space directions or lengths for the outer uniform scale/rotation. Rule:

- Direction/rotation keys: compose/rotate by the outer rotation (`angles`, `angle` where they represent direction; `dir` on `func_light`/`light`).
- World-space length keys: multiply by outer `modelscale`.
- Angles in degrees (e.g. `shadeangle`), angular thresholds, colors, flags, choices, names, file paths, and dimensionless factors: unchanged.

Apply the rule to keys makebsp actually consumes, in particular:

- `func_light`: `angles`/`angle`/`dir` (direction); `radius`, `nudge`, `prestep`, `cutoff` (and other keys interpreted as world-space lengths in light processing; e.g. bevel/supersample style length keys) scale by `modelscale`. Do not scale intensity/color/flags/choices/angular values.
- `light` (point): `angles`/`angle`/`dir` (aim direction) rotate by the outer rotation; world-space length keys `radius`, `cutoff`, `prestep` (and other keys interpreted as world-space lengths) scale by `modelscale`. Do not scale intensity (`light`), color, `softness`/`backsplash`/`fadeout` (fractions), `haloscale`, `grid_*scale` multipliers, flags/choices/angular values.
- `_decal`: `angles`/`angle` direction; length keys such as `distance`/`depth` (and `patchSubdivision` if it is a world-space tessellation distance) scale.
- `misc_decal`: `angles`/`angle` direction; `width`, `height`, `distance`/`depth` scale; if `width`/`height` are omitted and `scale` drives proportional size, apply the outer uniform scale to the resulting size (avoid double-scaling if explicit width/height are present — follow the normal decal sizing branches in makebsp).
- `misc_text_decal`: `angles`/`angle` direction; `height`, `distance`/`depth`, `tracking` scale; `rotate`, `align`, `valign` unchanged.
- `func_group` / `func_trisoup`: surface override length keys such as `bevel_convexwidth`, `bevel_concavewidth`, `supersample` and lightmap sample size if interpreted as world distance should scale by uniform outer scale; angles/colors/flags unchanged.
- `misc_model`: handled through its normal local transform; outer scale multiplies via `M_outer * M_inner`.

If a key is not consumed by makebsp in normal processing, preserve it untouched; do not invent transformations for unused keys. `target`/`targetname`/group values are namespaced (Section 4) and not scaled/rotated.

## 6. Merging expanded content into the main map

Right after parsing the host map and before `ProcessMapEntities()`:

1. Snapshot/find all `misc_prefab` entities in `entities[0..num_entities-1]`.
2. For each `misc_prefab` instance (in host order):
   - resolve and parse its source (Section 2);
   - filter entities/classes/brushes (Section 3);
   - validate `func_trim` targets (Section 3.2);
   - assign fresh instance namespace prefix and rewrite names (Section 4);
   - compute `M_outer` and transform geometry/entities/keys (Section 5);
   - append kept prefab worldspawn primitives to the host worldspawn (`entities[0]`), and append kept prefab entities with their brushes/patches as new entries in `entities[]` / `num_entities`.
3. Remove/consume every original `misc_prefab` entity so it is not present for `ProcessMapEntities()` or in the compiled entity lump. Ensure any stored entity indices/pointers for host brushes/patches remain valid after removal/reindexing (or build the final entity array in one pass before processing).
4. Do not run normal processing on prefab content during import; after all instances are expanded, continue normal `LoadMapFile()` processing (`ProcessMapEntities`, etc.).

Because expansion happens before processing, normal makebsp logic must then handle the imported data with no special cases:

- imported brushes/patches in worldspawn behave like authored worldspawn geometry;
- `func_group`, `func_trisoup`, `func_light`, `light`, `_decal`, `misc_decal`, `misc_text_decal` follow their normal entity paths;
- `func_trim` registers its trim operator with its namespaced `target` and trims the matching namespaced internal `misc_model`;
- `misc_model` is baked normally with the composed transform;
- markers are consumed/stripped normally and do not appear in the final entity lump;
- `misc_prefab` itself never reaches output.

## 7. Explicit limitations / non-goals

- No nested prefabs: a `misc_prefab` inside a source is skipped with warning.
- No engine-spawned/gameplay entities inside prefabs; only the allowlist in Section 3.2.
- No `func_terrain` in prefabs.
- No cross-prefab or host↔prefab `target` connections; external targets are dropped on import. Host entities cannot address prefab-internal names.
- No non-uniform outer scale, outer `modelscale_vec`, or outer mirroring. Inner `misc_model` `modelscale_vec` is supported as normal.
- Namespaces are not saved and need not match between editor preview and makebsp compile; only per-instance internal consistency is required.
- No special prefab file syntax; sources are standard `.map` files and are never modified by import.
- Prefab source should be resolved from game/mod paths; no hardcoded `prefabs/` or `models/mapobjects/` directory.

## 8. Verification checklist for makebsp implementer

Test with NetRadiant's `wdm16` pairs (`models/mapobjects/wdm16/source/*.map` and matching `.ase` models) and custom fixtures:

1. Host map with a brush-only prefab: compile output geometry matches the source brushes transformed by `origin`/`angles`/`modelscale`; no `misc_prefab` entity in the BSP entity lump.
2. Multiple instances of the same prefab: each gets independent geometry and a different namespace; `decalgroup`/`smoothgroup`/`modelgroup` do not match across instances.
3. Rotated and uniformly scaled prefabs: geometry and `misc_model` transforms match; compare against the matching `.ase` reference model at the same transform (surface counts differ; `-map2ase` omits patches and all `SURF_NODRAW` shaders, including all `common/caulk` shaders).
4. `func_group`, `func_trisoup`, `func_light`, `light`, `_decal`, `misc_decal`, `misc_text_decal`, `misc_model`, `func_trim` inside prefabs all process as authored map content.
5. `func_trim` with internal target to a `misc_model` targetname trims only that prefab instance's model; blank/external target `func_trim` is skipped with warning.
6. `target_position`/`info_notnull` markers targeted by prefab light/decal are transformed/namespaced and stripped from output; external `target` keys are removed with warning.
7. Prefab keys like `func_group` surface overrides (`smooth`, `vertexcolor`, `samplesize`, `nosolid`), `func_trisoup` (`shadeangle`, `subdivide`), `func_light` light keys, `light` keys, decal keys, and `misc_model` keys are preserved (not filtered), with direction/length values adjusted for the outer transform where applicable.
8. All-caulk/all-fog brushes are removed; patches remain; `killtarget`/`target2+` keys are removed.
9. Prefab source containing `func_static`/doors/triggers, items, `info_player_*`, `target_location`, `func_terrain`, nested `misc_prefab`, or unknown classes: those entities are skipped with warnings.
10. Missing/malformed prefab source: compile logs a clear warning and continues without the prefab content; host map still compiles.
11. Load order: prefab expansion happens after main-map parse and before `ProcessMapEntities`; normal entity/surface/light/trim/decal/trisoup processing sees only expanded ordinary data.
