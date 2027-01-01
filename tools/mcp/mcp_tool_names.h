#pragma once

// Tool-name constants shared by the MCP shim (tools/mcp/netradiant_mcp.cpp)
// and the in-editor bridge (radiant/mcpserver.cpp). Handler registration in
// the bridge uses these constants, so a typo is a compile error instead of a
// runtime mismatch. Descriptions/schemas live in mcp_tool_catalog.h
// (shim only).

namespace McpTools {

// Phase 1: discovery & state (read-only), commands, undo/redo.
inline constexpr char kGetEditorInfo[]       = "get_editor_info";
inline constexpr char kGetSelectionSummary[] = "get_selection_summary";
inline constexpr char kGetSelected[]         = "get_selected";
inline constexpr char kGetSceneSummary[]     = "get_scene_summary";
inline constexpr char kQueryScene[]          = "query_scene";
inline constexpr char kGetEntity[]           = "get_entity";
inline constexpr char kListEntityClasses[]   = "list_entity_classes";
inline constexpr char kGetEntityClass[]      = "get_entity_class";
inline constexpr char kSearchShaders[]       = "search_shaders";
inline constexpr char kGetConsoleTail[]      = "get_console_tail";
inline constexpr char kGetUndoDepth[]        = "get_undo_depth";
inline constexpr char kGetCamera[]           = "get_camera";
inline constexpr char kGetGridSize[]         = "get_grid_size";
inline constexpr char kListBuilds[]          = "list_builds";
inline constexpr char kGetWorldspawn[]       = "get_worldspawn";
inline constexpr char kListCommands[]        = "list_commands";
inline constexpr char kUndo[]                = "undo";
inline constexpr char kRedo[]                = "redo";
inline constexpr char kExecuteCommand[]      = "execute_command";
inline constexpr char kClearUndo[]           = "clear_undo";

// Phase 2: selection & modes.
inline constexpr char kSelectInstance[]      = "select_instance";
inline constexpr char kSelectByKeyValue[]    = "select_by_key_value";
inline constexpr char kSelectByShader[]      = "select_by_shader";
inline constexpr char kSelectFaces[]         = "select_faces";
inline constexpr char kClearSelection[]      = "clear_selection";
inline constexpr char kSelectAll[]           = "select_all";
inline constexpr char kSetSelectionMode[]    = "set_selection_mode";

// Phase 2: entities.
inline constexpr char kCreateEntity[]        = "create_entity";
inline constexpr char kCreateBrushEntity[]   = "create_brush_entity";
inline constexpr char kSetEntityKeyvalues[]  = "set_entity_keyvalues";
inline constexpr char kSetEntityClassname[]  = "set_entity_classname";
inline constexpr char kConnectEntities[]     = "connect_entities";
inline constexpr char kSetSpawnflags[]       = "set_spawnflags";
inline constexpr char kDeleteInstances[]     = "delete_instances";
inline constexpr char kDuplicateInstances[]  = "duplicate_instances";

// Phase 2: brushes, patches, geometry.
inline constexpr char kCreateBrushCuboid[]     = "create_brush_cuboid";
inline constexpr char kCreateBrushFromPlanes[] = "create_brush_from_planes";
inline constexpr char kCreatePatch[]           = "create_patch";
inline constexpr char kTransformSelection[]    = "transform_selection";
inline constexpr char kCsgSubtract[]           = "csg_subtract";
inline constexpr char kCsgMerge[]              = "csg_merge";
inline constexpr char kCsgIntersect[]          = "csg_intersect";
inline constexpr char kGetBrush[]              = "get_brush";
inline constexpr char kGetPatch[]              = "get_patch";
inline constexpr char kSetPatchShader[]        = "set_patch_shader";
inline constexpr char kSetPatchSubdivisions[]  = "set_patch_subdivisions";
inline constexpr char kValidateMap[]           = "validate_map";

// Phase 2: textures & UV.
inline constexpr char kSetTexture[]          = "set_texture";
inline constexpr char kGetTexture[]          = "get_texture";
inline constexpr char kFitTexture[]          = "fit_texture";
inline constexpr char kSetTexdef[]           = "set_texdef";

// Phase 3: map file I/O.
inline constexpr char kExportMapText[]       = "export_map_text";
inline constexpr char kLoadMap[]             = "load_map";
inline constexpr char kNewMap[]              = "new_map";
inline constexpr char kSaveMap[]             = "save_map";
inline constexpr char kSaveMapAs[]           = "save_map_as";

// Phase 3: build & compile loop.
inline constexpr char kRunBuild[]            = "run_build";
inline constexpr char kWaitBuild[]           = "wait_build";
inline constexpr char kGetBuildOutput[]      = "get_build_output";
inline constexpr char kGetBuildStatus[]      = "get_build_status";
inline constexpr char kCancelBuild[]         = "cancel_build";

// Phase 3: view & capture.
inline constexpr char kSetCamera[]           = "set_camera";
inline constexpr char kScreenshot[]          = "screenshot";

// Phase 4: Surface Inspector UV editing (patch points + whole-figure transforms).
inline constexpr char kGetPatchUv[]          = "get_patch_uv";
inline constexpr char kSetPatchUv[]          = "set_patch_uv";
inline constexpr char kTransformPatchUv[]    = "transform_patch_uv";
inline constexpr char kTransformFaceUv[]     = "transform_face_uv";
inline constexpr char kNaturalizePatchUv[]   = "naturalize_patch_uv";
inline constexpr char kLookAt[]              = "look_at";
inline constexpr char kGetMapFeedback[]      = "get_map_feedback";
inline constexpr char kHighlightFeedback[]   = "highlight_feedback";
inline constexpr char kSetMcpDeveloperMode[] = "set_mcp_developer_mode";

// Trisoup tools (catalog entries are __has_include-guarded in the shim).
inline constexpr char kGetTrisoup[]            = "get_trisoup";
inline constexpr char kSelectTrisoupVertices[] = "select_trisoup_vertices";
inline constexpr char kSelectTrisoupFaces[]    = "select_trisoup_faces";
inline constexpr char kSelectTrisoupEdges[]    = "select_trisoup_edges";
inline constexpr char kTrisoupAutoUV[]         = "trisoup_auto_uv";
inline constexpr char kSetTrisoupUVs[]         = "set_trisoup_uvs";
inline constexpr char kTransformTrisoupUVs[]   = "transform_trisoup_uvs";
inline constexpr char kSetTrisoupFlags[]       = "set_trisoup_flags";

} // namespace McpTools
