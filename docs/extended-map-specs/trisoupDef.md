# trisoupDef format specification

Status: **version 1**. Reference implementation: MakeRadiant's mapq3 map format
(`radiant/trisoup.cpp`, `include/itrisoup.h`, `plugins/mapq3/plugin.cpp`,
`plugins/mapq3/write.cpp`). The compiler reader notes in section 5 are guidance for
implementing a reader in a compiler such as MakeBSP; they are not implemented in the
bundled makebsp yet.

Goal: a map-file primitive definition in the style of `brushDef`/`patchDef2`,
whose mesh body is as close to Wavefront OBJ as a native round-trippable format
allows, so that implementing a reader takes minutes with any OBJ-flavoured
parser as a starting point. There is no `.mtl` file; the shader travels inside
the definition.

Scope: the Quake 3 family text `.map` format (the format `mapq3` reads and
writes). Other map/prefab formats are out of scope for v1.

## 1. Container

A trisoup is a primitive block inside an entity, exactly like `patchDef2`:

```text
{
trisoupDef
{
<shader> <contents> <surfaceFlags> <collisionType>
//@$& trisoupDef 1
<mesh body>
}
}
```

- `<shader>` is a single unquoted token (no spaces). Shaders under the
  `textures/` directory use the compact form `brushDef` and `patchDef2` write:
  the engine texture name **without** the `GlobalTexturePrefix_get()` prefix
  (normally `textures/`), for example `concrete/baseblue0060`. Shaders that
  live elsewhere in the game directory (for example a model shader such as
  `models/mapmodels/container-crate/skin`) are written **verbatim** as full
  game-relative names. Readers resolve the token as follows: `NULL` means the
  default/empty shader (`texdef_name_default()`), exactly as in
  `brushDef`/`patchDef2` (writers emit `NULL` for the default shader); a
  token already starting with the texture prefix is used as-is; a token for
  which a shader definition or loose texture exists at that game path is
  used as-is; otherwise the reader prepends the texture prefix (the legacy
  bare-name form). Writers therefore strip the prefix only for shaders under
  `textures/`, and write external shader names unchanged.
- `<contents>`, `<surfaceFlags>`, `<collisionType>` are three decimal signed
  integer tokens (same token syntax as the three integers on a `brushDef`
  face after its shader name; `patchDef2` carries the same triple as the last
  three numbers of its `( width height contents surfaceFlags value )` line).
  The editor stores and writes them verbatim; there is no derivation on
  export. No extra tokens may follow the three integers on the header line
  (a trailing token is a parse error).
  - contents: override mask, 0 by default (compiler uses the shader's
    contents). Existing brushDef-style consumers honour only the
    `CONTENTS_DETAIL` bit (`0x08000000`); the rest of the token is ignored.
  - surfaceFlags: reserved for trisoups; default 0; stored and written
    verbatim, currently ignored by consumers (shader-derived surface flags
    remain authoritative). This slot is kept so trisoupDef has the same flag
    triple as brushDef.
  - collisionType: makebsp `modelCategory_t` value:
    0=None, 1=Object, 2=Wrap, 3=Terrain, 4=Extrude, 5=ObjectDetail,
    6=WrapDetail. New trisoups default to and are written as Extrude (4).
    **0 is a valid value (None), not an "unset" sentinel.** The ordering is
    append-only in both editor and makebsp. Non-integer tokens are a parse
    error; an integer outside 0..6 is read as Extrude (4) with a warning
    (the unknown value is lost on re-save). "Auto" collision heuristics are a
    compiler-side concept for imports without explicit metadata; trisoupDef
    v1 always carries an explicit type.
- Immediately after the header line, writers emit a version cheat-comment on
  its own line: `//@$& trisoupDef 1` (the signature is the literal five
  characters `/`, `/`, `@`, `$`, `&` — there is no backslash; see section 3).
  Readers accept version 1; if the line is missing they assume version 1;
  any other version number is rejected with an error instead of being
  misparsed, and a second version line in the same primitive is also a parse
  error.
- Layer assignment uses the standard map-writer cheat comment, emitted by the
  generic writer *outside* the primitive block and before its outer `{`:
  `//@$& layer <index>` on its own line exactly as for brushes and patches
  (the generic writer also emits its usual `// brush <n>` comment line above
  it). The Radiant map importer assigns the layer through the existing layers
  parser; the trisoupDef body parser never sees these lines, and other
  compilers skip them as ordinary `//` comments.
- Vertices are stored in map/world coordinates, in the same space `patchDef2`
  control points are written to the file (Z-up, map units) — there is **no
  OBJ-style Y-up conversion**. An entity `origin` key is a rotation pivot and
  is *not* baked out of the coordinates: like brushes and patches, the
  compiler converts to entity-local space by subtracting the origin
  (`AdjustBrushesForOrigin` in makebsp), and the engine transforms the
  submodel back. This keeps trisoupDef usable inside moving entities
  (`func_mover` etc.) exactly like the other primitives.

## 2. Mesh body (OBJ-flavoured)

The body is exactly **one mesh** in version 1 (multiple meshes are a possible
future version extension). A mesh is:

```text
o <name>
usemtl <shader>
v <x> <y> <z>
vt <u> <v>
vn <x> <y> <z>
f <corner> <corner> <corner> [<corner> ...]
// trisoupDef expansion (not part of OBJ: per-face diagonal, winding overrides, UV metadata)
//@$& trisoup-face <index> [<key=value> ...]
```

The body is **line-oriented**: every record occupies exactly one line; the
map tokeniser drops newlines, so readers delimit variable-length records
(`f`, `trisoup-face`) and skipped statements at the line boundary
(`getLine()` / `Tokeniser_skipToNextLine`) just like the layer parser does.
Blank lines are ignored.

Writers emit records in the canonical order shown: `o`, `usemtl`, all `v`, all
`vt`, all `vn`, all `f`, then the sparse extension block. Readers may tolerate
some equivalent arrangements: the editor reader accepts index lists after some
faces (an entry only exists for faces that follow the list it references),
accepts missing or differently placed `o`/`usemtl`, and collects extension
lines wherever they appear, applying them once the whole mesh has been read.
They must not allow a face to reference an index list entry that has not been
defined yet.

Rules:

- `o` starts the mesh. Writers emit exactly `o trisoup`; `<name>` is
  informational and ignored by readers. A missing `o` is tolerated as the
  single mesh; a second `o` is a parse error in v1 readers (future multi-mesh
  files must bump the version).
- `usemtl <shader>` repeats the header shader token and is **informational
  dead data** for reader convenience: writers must emit it identical to the
  header (including `NULL`), and readers ignore `usemtl` entirely (even if
  missing, repeated, or different — the header line is authoritative).
- `v` has exactly three finite float components; `vt` exactly two; `vn`
  exactly three finite, non-zero components. Additional trailing components
  are not part of v1; readers reject malformed record lines.
- `v`, `vt`, `vn` are indexed lists, 1-based, exactly as in OBJ. Writers
  never emit relative (negative) or zero indices; readers reject them.
- Writers emit vertices in stored order, including orphan vertices not
  referenced by any face. Writers emit all `v`/`vt`/`vn` lists before any
  `f`; readers require indices to refer only to already-defined entries.
- Writers emit **polygon faces** (triangles, quads and convex n-gons as
  stored loops), not triangulated. Triangulation is derived at render/compile
  time (see section 4).
- Face corner tokens are `v`, `v/vt`, `v//vn`, or `v/vt/vn`, chosen per face
  by what that face has:
  - no UVs -> no `vt` part,
  - no explicit normals -> no `vn` part.
  Within one face every corner must use the same presence pattern; a face
  with explicit normals gives every corner a `v`+`vn` reference, and with
  UVs every corner a `vt` reference. Mixed or malformed forms such as
  `v/vt/`, `v//`, or a single corner missing `vt` while another has it are
  rejected.
- A face has at least three corners (3+); a repeated vertex index within one
  face is rejected. Writers store loops as authored; face indices refer to
  the face's order in the mesh.
- Distinct vertex indices may have the same position. The file does not weld
  or infer topology from position equality; topology is exactly the shared
  `v` indices referenced by face loops. Zero-area faces/triangles are valid
  in the file (e.g. coincident unwelded vertices) and consumers must tolerate
  them without failing the whole primitive; they may skip or default-normal
  such triangles internally.
- `vt` entries are the deduplicated set of the mesh's UVs (writers may merge
  exact duplicate UV pairs). Readers only follow the face `vt` indices.
- `vn` entries are the deduplicated set of the mesh's explicit corner normals
  (writers merge exact duplicates). Normals are unit length: writers emit
  them as stored/normalized; readers require finite non-zero vectors and
  normalize them to unit length on load.
- Numbers are decimal floats (scientific notation such as `1e-07` is
  accepted by both writers and readers). Writers must emit enough precision
  to round-trip `float` values exactly, e.g. `%.9g`.
  *Implementation note:* `SimpleTokenWriter::writeFloat` formats with fixed
  `%10.10lf` and truncates values below `1e-10` to `0`; the trisoupDef writer
  should therefore emit a `%.9g` token directly (or use equivalent
  round-trip formatting) instead of `writeFloat` for coordinates, UVs and
  normals.
- Comments: readers skip `//` comments (the map tokeniser handles them) and
  `#`-to-end-of-line comments (OBJ style) line-wise. Writers emit only `//`
  comments, never `#`. Unknown statements inside a mesh, including unknown
  cheat-comment statements (section 3), are skipped line-wise for forward
  compatibility; future extensions must therefore be single-line records.

### Multiple meshes

Not in version 1: a `trisoupDef` contains exactly one mesh; a second `o`
statement is a parse error in v1 readers. The editor primitive is a single
mesh with one shader and one flag triple, so nothing is lost; per-mesh
materials can return in a future version that bumps the version line.

## 3. trisoup extensions (non-OBJ data)

OBJ has no standard place for quad diagonals, per-triangle winding overrides,
or UV-generation metadata. These travel in a dedicated block at the end of the
mesh (after all `f` records, before the inner closing `}`), keeping the OBJ
body contiguous. Each entry is a **cheat comment**: the line starts with
`//@$&`, the signature Radiant's script tokeniser treats specially
(`libs/script/scripttokeniser.h`, `m_specialCommentSig "@$&"` — the same
convention as `layerdef`, `layer` and `editor_hidecolor` in the mapq3 plugin).
Map readers use `NewMapTokeniser` (`special=false`, `specialComments=true`):
the signature has no space inside it, and the tokens after it are ordinary
whitespace-delimited tokens (`=` and `,` stay inside their tokens). Other map
compilers see an ordinary `//` comment and skip the line; Radiant's tokeniser
emits the tokens after the signature, so the editor parser reads them as
data. The block is introduced by a plain human-readable comment line
(`// trisoupDef expansion (not part of OBJ: ...)`), which every reader skips.

```text
// trisoupDef expansion (not part of OBJ: per-face diagonal, winding overrides, UV metadata)
//@$& trisoup-face <index> [diagonal=<0|1>] [uv_mode=<mode>] [uv_axis=<int>] [uv_scale=<u>,<v>] [reversed=<0|1>,<0|1>,...]
```

Extension lines are **sparse**:

- Writers emit the header comment line and a `trisoup-face` line **only for
  faces whose metadata differs from the defaults below**. A face with all
  default metadata gets no line; an OBJ-imported or freshly hand-written mesh
  may therefore have no extension block at all.
- When a line is present, writers should emit only the keys whose values differ
  from the defaults, in the canonical key order shown. Readers must still
  accept lines with omitted default keys, present default keys, unknown keys,
  or no key=value fields at all.
- `<index>` is mandatory on every `trisoup-face` line. It is the 1-based index
  of the face within its mesh (the same order as the `f` records). Sparse
  lines are not required to be contiguous: if a file has lines for faces 1 and
  5 only, faces 2, 3 and 4 use the defaults.
- Defaults for any absent line or key: `diagonal=0`,
  `uv_mode=unset`, `uv_axis=0`, `uv_scale=1,1`, `reversed` absent (all fan
  triangles normal). Unknown key=value tokens on a `trisoup-face` line are
  ignored for forward compatibility.
- `diagonal` is the stored quad diagonal: `0` = corners 1–3,
  `1` = corners 2–4 (1-based corner terms). It is meaningful only for
  4-corner faces and is ignored for other corner counts (writers omit 0 for
  non-quads; readers treat it as 0 there).
- `uv_mode` is one of `unset`, `planar_face`, `planar_axis`, `atlas`,
  `custom`:
  - `unset`: no generated UVs (grey fallback if `vt` is absent; new faces of
    an atlas/unset primitive stay without UVs);
  - `planar_face`: planar projection aligned to each face's own normal;
  - `planar_axis`: world-axis projection along `uv_axis`;
  - `atlas`: reserved for atlas packing (parsed and preserved; no backend
    yet, new faces stay unset);
  - `custom`: hand-edited UVs; kept as-is by automatic UV regeneration and
    texture changes.
  Readers treat an unknown mode string as `unset` with a warning.
- `uv_axis` is `0`/`1`/`2` (X/Y/Z) for `planar_axis`, otherwise `0`. The
  "auto/dominant normal axis" choice is resolved per face when generating UVs
  and is never stored as a sentinel (`0xFF`); stored faces always carry a
  concrete axis 0..2. Readers range-check to 0..2 (out-of-range falls back to
  0 with a warning); `planar_axis` faces are expected to carry a concrete
  axis. `uv_scale` is the pair `<u>,<v>` of positive finite scale
  multipliers (same meaning as `TriSoupFace::m_uvScaleU/V`: factors applied
  along with texture size and the default texture scale; `1,1` is default);
  non-positive/non-finite values fall back to 1,1 on load.
- `reversed` is present only when at least one derived fan triangle of the
  face has its winding flipped; it lists exactly one `0`/`1` per derived fan
  triangle in tessellation order (see section 4). It is **not** related to UV
  scale signs (stored UV scales are always positive): it records the
  per-triangle winding override that preserves the intended rendered
  orientation when the stored loop/face operations make a raw fan triangle
  point the other way (non-planar faces, split/slice children, winding
  preservation through topology edits, etc.). The field must contain exactly
  `triangleCount` bits; a malformed or wrong-length mask is ignored with a
  warning (treated as absent). Flipping a triangle swaps its 2nd and 3rd
  corner indices only; per-corner `vt`/`vn` stay attached to their loop
  corners/vertex references.
- Extension lines are non-fatal and are applied in file order after the mesh
  has been parsed. Out-of-range or missing face index, malformed key=value
  token, duplicate entry, or wrong mask length: the entry or key is ignored
  with a warning. Keys are tracked independently, so for duplicate lines the
  last valid value per key wins. An invalid value for a key is ignored and
  leaves that key's previous value (or the default if none was set), except
  where a fallback is stated explicitly above: unknown `uv_mode` -> `unset`
  with a warning; invalid/out-of-range `uv_axis` -> `0` with a warning;
  non-positive or non-finite `uv_scale` -> `1,1` with a warning (a malformed
  `uv_scale` string is ignored instead). After an entry is applied, `uv_axis`
  is reset to `0` unless the face's final `uv_mode` is `planar_axis`; an
  `uv_axis` written for any other mode is therefore ignored. This keeps
  minimal/forward-compatible readers loading geometry even if the metadata
  block is damaged.
- Minimal readers skip every `//@$&` line and still load correct geometry,
  UVs, normals, shader and flags — they only lose diagonal choice, winding
  overrides and UV metadata (all derived or defaulted).

Stable IDs are **not** stored. On load, the editor reassigns vertex and face
IDs from one shared sequential counter in file order: vertices get
`0..V-1` in `v` order (including orphans) and faces get `V..V+F-1` in `f`
order, with `nextId = V+F`. File order is the stored order (writers emit
vertices in stored order including orphans, faces in stored order).

## 4. Semantics for consumers

- Winding: loops are stored as authored in Radiant orientation — clockwise
  when viewed from the rendered front (outside) of the face, the same
  convention as brush windings in the map file and in the compiler
  (`BaseWindingForPlane` rectangles) and patch tessellation triangles. With
  the right-hand cross product of consecutive loop points
  `(p1-p0) x (p2-p0)`, the rendered/front/flat shading normal is therefore
  its negation, `(p2-p0) x (p1-p0)` normalized (with per-triangle `reversed`
  flips applied). This is opposite to OBJ's CCW-front convention: see the
  deviation list. Explicit `vn` normals always win for shading; winding only
  matters for derivation/culling.
- Tessellation (1-based corners within the loop, triangles in this exact
  order):
  - 3 corners: `(1,2,3)`
  - 4 corners, `diagonal=0`: `(1,2,3)`, `(1,3,4)` — apex corner 1
  - 4 corners, `diagonal=1`: `(2,3,4)`, `(2,4,1)` — apex corner 2, diagonal
    corners 2–4
  - n corners (n >= 5): `(1,i,i+1)` for `i = 2 .. n-1` — fan apex corner 1
  - A `reversed` mask bit at position `k` (1-based triangle order above)
    swaps corners 2 and 3 of that triangle, reversing its winding. Absent
    mask = no flips. Loops are simple convex polygons in practice; fan
    tessellation assumes convexity (concave n-gons are not supported).
- Explicit `vn` indices are the per-corner shading normals. Faces without
  `vn` are flat: consumers derive the face normal from the winding above
  (normalizing the rendered triangle normal; zero-area faces have no usable
  normal). `vn` normals are in the same Z-up coordinate space, are not
  flipped by `reversed`, and are not required to match the winding-derived
  normal.
- `vt` is per-corner and stored raw in the editor's UV convention, in
  texture-repeat units (1.0 = one tile), with **no V flip and no axis swap**
  relative to `TriSoupFace::m_uvs` / Q3 patch UVs (positive V points the same
  way as in Radiant). This differs from common OBJ V-up conventions; see the
  deviation list.
- A reader must accept: faces with 3+ corners, mixed `vt`/`vn` presence
  across faces, orphan vertices, untextured faces (no `vt` anywhere), meshes
  with zero faces or zero vertices, coincident distinct `v` entries,
  missing `o`/`usemtl`/extension block, `#` and `//` comment lines, CRLF/blank
  lines, and unknown single-line statements (skipped line-wise, OBJ style).
- A reader must reject with a load error (not crash): malformed `v`/`vt`/
  `vn`/`f` lines, malformed/overflowing numbers, zero or non-finite `vn`
  vectors, face indices out of range, non-positive or zero indices, repeated
  vertex index within one face, fewer than 3 corners, inconsistent corner
  reference patterns, a second `o`, unsupported version numbers, and
  non-integer flag tokens. Out-of-range collisionType integers fall back to
  Extrude (4) with a warning rather than failing the load. Extension-line
  problems are non-fatal as described in section 3.

## 5. MakeBSP / compiler parser notes

This section is implementation guidance for a compiler such as makebsp. The
normative file semantics are sections 1–4 above.

### Grammar sketch (after `{ trisoupDef`)

```text
trisoupDefBlock := "trisoupDef" "{" header version? body "}" "}"
header           := SHADER INT INT INT
version          := SPECIAL_COMMENT_DATA "trisoupDef" INT
body             := oLine? usemtlLine? vLine* vtLine* vnLine*
                    fLine* extensionBlock?
oLine            := "o" STRING
usemtlLine       := "usemtl" STRING
vLine            := "v" FLOAT FLOAT FLOAT
vtLine           := "vt" FLOAT FLOAT
vnLine           := "vn" FLOAT FLOAT FLOAT
fLine            := "f" CORNER CORNER CORNER [CORNER ...]
extensionBlock   := expansionHeaderComment trisoupFaceLine*
expansionHeaderComment := "//" TEXT
trisoupFaceLine  := SPECIAL_COMMENT_DATA "trisoup-face" INT extensionKey*
extensionKey     := "diagonal=" INT
                  | "uv_mode=" NAME
                  | "uv_axis=" INT
                  | "uv_scale=" FLOAT "," FLOAT
                  | "reversed=" BITMASK
CORNER           := POS_INT
                  | POS_INT "/" POS_INT
                  | POS_INT "//" POS_INT
                  | POS_INT "/" POS_INT "/" POS_INT
BITMASK          := BIT ("," BIT)*
BIT              := "0" | "1"
```

`SPECIAL_COMMENT_DATA` is a source line beginning with `//@$&`. In Radiant's
map tokeniser its tokens are emitted as data. In a compiler tokeniser that
treats all `//` lines as ordinary comments, these lines are skipped unless
the parser adds special handling. A compiler that skips them can still parse
geometry from `v`/`vt`/`vn`/`f`, but it loses diagonal choices, per-triangle
reversals and UV metadata; that is a fidelity fallback, not the intended full
parser.

### Braces and map entity integration

- In `ParseMapEntity`, add a `trisoupDef` branch where `patchDef2`/`brushDef`
  are recognised. By that point the outer `{` and the keyword `trisoupDef`
  have already been consumed, just like `patchDef2`. The branch must be
  checked before the old/legacy brush fallback so a `trisoupDef` keyword is not
  mistaken for an old-format brush and does not set `g_bBrushPrimit`.
- The trisoup parser should then consume the inner `{` itself, parse the
  body, and consume both closing braces at the end (inner primitive block and
  outer primitive wrapper), matching `ParsePatch`'s brace handling.
- Generic map-level `//@$& layer` comments appear outside the primitive block
  and can be skipped by the ordinary compiler comment handling.

### Line-oriented tokenisation

- Use line-aware parsing inside the `trisoupDef` body. With makebsp's scriplib,
  a good pattern is:
  - `GetToken(qtrue)` to start each statement line;
  - `GetToken(qfalse)` for the fixed/expected tokens on that line so incomplete
    records error at the newline;
  - `TokenAvailable()` to read a variable-length `f` corner list and to reject
    extra tokens on fixed-count records.
- Do **not** use `Parse1DMatrix`/`Parse2DMatrix` for `trisoupDef` body records:
  OBJ-style `v`/`vt`/`vn`/`f` lines have no parentheses. The parentheses around
  brush/patch control points are a different primitive convention.
- `o` and `usemtl` lines have one argument; their remaining tokens on the line
  can be ignored/skipped. For `v`, `vt`, `vn`, read the exact count and reject
  extra tokens before the end of the line; likewise reject extra tokens on the
  header line after the third integer.
- A parser that wants to accept OBJ-style `#` comments must explicitly skip
  lines whose first token begins with `#`; standard map scriplib does not treat
  `#` as a comment.
- For `//@$&` lines inside a `trisoupDef`, either add a trisoup-local special
  comment scanner or preprocess those lines. The scanner should trigger on a
  line whose first non-whitespace characters are exactly `//@$&`, strip only
  that prefix, and tokenize the rest of the line normally. This preserves the
  ordinary `//` comment behaviour for all other lines.

### Parsing records

- Header line:
  - Shader token: unquoted. Resolve it with the rule in section 1: use the
    token verbatim when it already starts with `textures/` or when
    `ShaderExists(token)` is true (a script definition or loose image at
    that game path, e.g. `models/mapmodels/container-crate/skin`); otherwise
    compose `textures/<token>`. Then `ShaderInfoForShader(resolved)`.
    `NULL` follows the existing patch/brush default/unknown-shader path rather
    than being treated as a real texture name.
  - Three integers: parse decimal signed integer tokens (a non-integer token
    is a parse error, not a fallback). `contents` only needs
    to honour `CONTENTS_DETAIL` for v1 compatibility. `surfaceFlags` is stored
    but currently ignored. `collisionType` maps directly to `modelCategory_t`:
    0=MC_NONE, 1=MC_OBJECT, 2=MC_WRAP, 3=MC_TERRAIN, 4=MC_EXTRUDE,
    5=MC_OBJECTDETAIL, 6=MC_WRAPDETAIL. Out-of-range values fall back to 4 with
    a warning. A full consumer should treat this as the primitive's authored
    collision type and set the equivalent of `has_collision_type_override`;
    0 should suppress collision like existing `collisiontype none` handling.
- Version line: optional in files but emitted by our writer. If a parser
  recognises the special comment, it should accept `trisoupDef 1`; a missing
  line means v1; an unsupported version and a duplicate version line should
  both be an error.
- Lists:
  - Keep separate arrays for positions (`v`), UVs (`vt`), and normals (`vn`).
    Face tokens are `v`, `v/vt`, `v//vn`, or `v/vt/vn`.
  - Split each corner token on `/`: 1 part means position only; 2 parts means
    position+UV; 3 parts means position+UV+normal; `v//vn` is the only valid
    empty-middle form. Reject other forms.
  - Face indices in `f` are 1-based into the lists read so far; reject zero or
    negative indices. Convert to zero-based arrays internally.
  - Reject a face with fewer than 3 corners or repeated position indices in
    the same face. Duplicate positions with different indices are allowed.
- Extensions:
  - Allocate per-face metadata defaults as faces are parsed. A later
    `trisoup-face` line applies by face index; lines are applied in file order
    after all faces are known, keys are independent, and the last valid value
    per key wins. Duplicate valid lines therefore override per key, while an
    invalid value for a key is ignored (warning) and leaves that key's
    previous value. Unknown keys are ignored.
  - Out-of-range face index, malformed key, malformed `reversed` mask length,
    or bad axis/scale values should warn and ignore that entry/key (or use
    the explicit fallbacks in section 3: unknown `uv_mode` -> `unset`,
    out-of-range `uv_axis` -> `0`, non-positive/non-finite `uv_scale` -> `1,1`)
    while continuing to load geometry.
  - If a compiler skips all special comments, it can still load geometry with
    `diagonal=0`, `reversed` absent, and all UV metadata at defaults; this is
    acceptable for minimal loading but not full trisoupDef fidelity.

### Emitting triangles and draw surfaces

- For each parsed polygon face in file order, tessellate using the exact table
  in section 4, applying `diagonal` for quads and `reversed` by swapping the
  2nd and 3rd triangle corners after the fan order is built. Preserve face and
  triangle order where practical for deterministic compile output.
- Entity origin adjustment: subtract the entity origin from vertex positions
  before collision/render output, the same way brushes/patches are adjusted.
  Normals are vectors: they are not translated by origin subtraction. If a
  future consumer applies rotation, rotate normals with the same rotation; v1
  only defines the origin pivot.
- Output vertices per triangle corner:
  - `xyz`: shared position from `v`, origin-adjusted.
  - `st`: `vt` values if the face has UVs, otherwise `(0, 0)`. `vt` is already
    in Q3/Radiant tile units (1.0 = one texture tile), like patch control
    points; do not flip or scale it.
  - `normal`: if the face has explicit `vn`, copy the referenced normal and
    normalize it; do not feed authored normals into generic auto-smoothing.
    If the face has no explicit `vn`, derive a flat normal from the final
    triangle order `(a,b,c)` as
    `normalize((P[c]-P[a]) x (P[b]-P[a]))`. If that cross product is zero,
    emit/choose a harmless fallback or skip the degenerate triangle, but do not
    fail the map solely because of zero-area input.
- Consumers may emit one draw surface per polygon face or one triangle-soup
  surface per primitive, as long as the triangle indices, UVs, normals,
  shader, contents detail flag and collision type match the parsed data.

### Parser test cases worth implementing

A makebsp trisoupDef test should cover at least:

1. Untextured triangle/quad mesh with no `vt`, no `vn`, no extension block.
2. Textured planar quad with `vt`, no `vn`.
3. Mesh with explicit per-face `vn` and `v/vt/vn` corners.
4. Quad with sparse extension line `diagonal=1`.
5. Face with `reversed=0,1` or `reversed=1,0,1` (triangle-count dependent).
6. Orphan vertex (`v` line not referenced by any `f`).
7. Zero-face trisoupDef (valid; produces no triangles).
8. `NULL` shader and non-`NULL` shader.
9. Collision types 0..6, plus an out-of-range value fallback.
10. Missing version line, correct version line, unsupported version line.
11. Unknown statement/key ignored line-wise; damaged extension entry ignored
    with geometry still loading.
12. Entity with `origin`: positions shift, normals do not.

## 6. Example

```text
{
trisoupDef
{
concrete/baseblue0060 0 0 4
//@$& trisoupDef 1
o trisoup
usemtl concrete/baseblue0060
v -64 64 0
v 64 64 0
v 64 -64 0
v -64 -64 0
vt 0.25 0.25
vt 0.25 -0.25
vt -0.25 -0.25
vt -0.25 0.25
vn 0 0 1
f 1/1/1 2/2/1 3/3/1 4/4/1
// trisoupDef expansion (not part of OBJ: per-face diagonal, winding overrides, UV metadata)
//@$& trisoup-face 1 uv_mode=planar_axis uv_axis=2
}
}
```

The loop is clockwise viewed from +Z (the rendered front normal is +Z), so
`vn 0 0 1` agrees with the winding. UV values assume a 512×512 texture with
the default texture scale 0.5 and the default `uv_scale=1,1`, and demonstrate
that `vt` follows the editor convention (here `u = y / 256`,
`v = -x / 256`; no V flip). The extension line is sparse: `diagonal=0` and
`uv_scale=1,1` are omitted because they are defaults.

## 7. Deliberate deviations from OBJ (summary)

1. Z-up map/world coordinates, no axis conversion, entity origin is a pivot
   (compiler subtracts it, like brushes/patches).
2. Exactly one mesh in v1 (OBJ allows many; ours is a single primitive).
3. Header line carries shader + 3 flag ints (container style), with `usemtl`
   repeating the shader informationally (dead data for readers); Q3-style
   shader naming (`textures/`-compact or verbatim external game paths, see
   section 1) with `NULL` for the default shader.
4. `//@$&` cheat-comment extension block for diagonal/winding/UV metadata
   (same signature as layerdef/layer/editor_hidecolor), preceded by a plain
   `//` human comment; sparse writer emission (only faces with non-default
   metadata get a line).
5. Face winding is Radiant-clockwise from the front (OBJ is CCW-front).
6. Positive indices only; all index lists precede faces.
7. `vt` values are stored raw in the editor/Q3 UV convention (no V flip or
   axis swap; OBJ viewers usually expect V-up).
8. Line-oriented single-line records: no line continuation or multi-line
   `f` statements; unknown statements are skipped line-wise.
9. Polygon faces only (triangles/quads/convex n-gons as stored loops, fan
   tessellated at render/compile time); no OBJ smoothing groups, vertex
   colours, free-form curves, or per-face materials.

Everything else — `o`, `usemtl`, `v`, `vt`, `vn`, `f v/vt/vn` polygon loops —
follows OBJ, so an OBJ parser adapted to these points reads trisoupDef.
