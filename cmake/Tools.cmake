# Map compilers and data tools (option BUILD_TOOLS). They do not build on macOS at the moment.
# The source lists mirror the Makefile.

nr_executable( q3map2
	LINK crnlib ddslib etclib filematch l_net webplib PkgConfig::XML PkgConfig::GLIB nr_png nr_jpeg ZLIB::ZLIB nr_assimp
	SOURCES
		tools/quake3/common/cmdlib.cpp
		tools/quake3/common/qimagelib.cpp
		tools/quake3/common/inout.cpp
		tools/quake3/common/jpeg.cpp
		tools/quake3/common/md4.cpp
		tools/quake3/common/mutex.cpp
		tools/quake3/common/polylib.cpp
		tools/quake3/common/scriplib.cpp
		tools/quake3/common/threads.cpp
		tools/quake3/common/unzip.cpp
		tools/quake3/common/vfs.cpp
		tools/quake3/common/miniz.cpp
		tools/quake3/q3map2/autopk3.cpp
		tools/quake3/q3map2/brush.cpp
		tools/quake3/q3map2/bspfile_abstract.cpp
		tools/quake3/q3map2/bspfile_ibsp.cpp
		tools/quake3/q3map2/bspfile_rbsp.cpp
		tools/quake3/q3map2/bsp.cpp
		tools/quake3/q3map2/convert_ase.cpp
		tools/quake3/q3map2/convert_bsp.cpp
		tools/quake3/q3map2/convert_json.cpp
		tools/quake3/q3map2/convert_map.cpp
		tools/quake3/q3map2/convert_obj.cpp
		tools/quake3/q3map2/decals.cpp
		tools/quake3/q3map2/exportents.cpp
		tools/quake3/q3map2/facebsp.cpp
		tools/quake3/q3map2/fog.cpp
		tools/quake3/q3map2/games.cpp
		tools/quake3/q3map2/help.cpp
		tools/quake3/q3map2/image.cpp
		tools/quake3/q3map2/leakfile.cpp
		tools/quake3/q3map2/light_bounce.cpp
		tools/quake3/q3map2/lightmaps_ydnar.cpp
		tools/quake3/q3map2/light.cpp
		tools/quake3/q3map2/light_trace.cpp
		tools/quake3/q3map2/light_ydnar.cpp
		tools/quake3/q3map2/main.cpp
		tools/quake3/q3map2/map.cpp
		tools/quake3/q3map2/minimap.cpp
		tools/quake3/q3map2/mesh.cpp
		tools/quake3/q3map2/model.cpp
		tools/quake3/q3map2/patch.cpp
		tools/quake3/q3map2/path_init.cpp
		tools/quake3/q3map2/portals.cpp
		tools/quake3/q3map2/prtfile.cpp
		tools/quake3/q3map2/shaders.cpp
		tools/quake3/q3map2/surface_extra.cpp
		tools/quake3/q3map2/surface_foliage.cpp
		tools/quake3/q3map2/surface_fur.cpp
		tools/quake3/q3map2/surface_meta.cpp
		tools/quake3/q3map2/surface.cpp
		tools/quake3/q3map2/tjunction.cpp
		tools/quake3/q3map2/tree.cpp
		tools/quake3/q3map2/visflow.cpp
		tools/quake3/q3map2/vis.cpp
		tools/quake3/q3map2/writebsp.cpp
)
target_include_directories( q3map2 BEFORE PRIVATE tools/quake3/common )
if( WIN32 )
	target_link_options( q3map2 PRIVATE -Wl,--stack,4194304 )
	if( CMAKE_SIZEOF_VOID_P EQUAL 4 )
		target_link_options( q3map2 PRIVATE -Wl,--large-address-aware )
	endif()
endif()
target_compile_definitions( q3map2 PRIVATE ${NR_VERSION_DEFINITIONS} )

nr_executable( mbspc
	SOURCES
		tools/mbspc/botlib/be_aas_bspq3.c
		tools/mbspc/botlib/be_aas_cluster.c
		tools/mbspc/botlib/be_aas_move.c
		tools/mbspc/botlib/be_aas_optimize.c
		tools/mbspc/botlib/be_aas_reach.c
		tools/mbspc/botlib/be_aas_sample.c
		tools/mbspc/botlib/l_libvar.c
		tools/mbspc/botlib/l_precomp.c
		tools/mbspc/botlib/l_script.c
		tools/mbspc/botlib/l_struct.c
		tools/mbspc/mbspc/aas_areamerging.c
		tools/mbspc/mbspc/aas_cfg.c
		tools/mbspc/mbspc/aas_create.c
		tools/mbspc/mbspc/aas_edgemelting.c
		tools/mbspc/mbspc/aas_facemerging.c
		tools/mbspc/mbspc/aas_file.c
		tools/mbspc/mbspc/aas_gsubdiv.c
		tools/mbspc/mbspc/aas_map.c
		tools/mbspc/mbspc/aas_prunenodes.c
		tools/mbspc/mbspc/aas_store.c
		tools/mbspc/mbspc/be_aas_bspc.c
		tools/mbspc/mbspc/brushbsp.c
		tools/mbspc/mbspc/bspc.c
		tools/mbspc/mbspc/csg.c
		tools/mbspc/mbspc/faces.c
		tools/mbspc/mbspc/glfile.c
		tools/mbspc/mbspc/l_bsp_ent.c
		tools/mbspc/mbspc/l_bsp_hl.c
		tools/mbspc/mbspc/l_bsp_q1.c
		tools/mbspc/mbspc/l_bsp_q2.c
		tools/mbspc/mbspc/l_bsp_q3.c
		tools/mbspc/mbspc/l_bsp_sin.c
		tools/mbspc/mbspc/l_cmd.c
		tools/mbspc/mbspc/l_log.c
		tools/mbspc/mbspc/l_math.c
		tools/mbspc/mbspc/l_mem.c
		tools/mbspc/mbspc/l_poly.c
		tools/mbspc/mbspc/l_qfiles.c
		tools/mbspc/mbspc/l_threads.c
		tools/mbspc/mbspc/l_utils.c
		tools/mbspc/mbspc/leakfile.c
		tools/mbspc/mbspc/map.c
		tools/mbspc/mbspc/map_hl.c
		tools/mbspc/mbspc/map_q1.c
		tools/mbspc/mbspc/map_q2.c
		tools/mbspc/mbspc/map_q3.c
		tools/mbspc/mbspc/map_sin.c
		tools/mbspc/mbspc/nodraw.c
		tools/mbspc/mbspc/portals.c
		tools/mbspc/mbspc/prtfile.c
		tools/mbspc/mbspc/textures.c
		tools/mbspc/mbspc/tree.c
		tools/mbspc/mbspc/writebsp.c
		tools/mbspc/qcommon/cm_load.c
		tools/mbspc/qcommon/cm_patch.c
		tools/mbspc/qcommon/cm_test.c
		tools/mbspc/qcommon/cm_trace.c
		tools/mbspc/qcommon/md4.c
		tools/mbspc/qcommon/unzip.c
)
target_compile_definitions( mbspc PRIVATE NDEBUG BSPC BSPCINCLUDE )
target_compile_options( mbspc PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes> )

nr_executable( q2map
	LINK l_net PkgConfig::XML
	SOURCES
		tools/quake2/common/bspfile.c
		tools/quake2/common/cmdlib.c
		tools/quake2/common/inout.c
		tools/quake2/common/l3dslib.c
		tools/quake2/common/lbmlib.c
		tools/quake2/common/mathlib.c
		tools/quake2/common/md4.c
		tools/quake2/common/path_init.c
		tools/quake2/common/polylib.c
		tools/quake2/common/scriplib.c
		tools/quake2/common/threads.c
		tools/quake2/common/trilib.c
		tools/quake2/q2map/brushbsp.c
		tools/quake2/q2map/csg.c
		tools/quake2/q2map/faces.c
		tools/quake2/q2map/flow.c
		tools/quake2/q2map/glfile.c
		tools/quake2/q2map/leakfile.c
		tools/quake2/q2map/lightmap.c
		tools/quake2/q2map/main.c
		tools/quake2/q2map/map.c
		tools/quake2/q2map/nodraw.c
		tools/quake2/q2map/patches.c
		tools/quake2/q2map/portals.c
		tools/quake2/q2map/prtfile.c
		tools/quake2/q2map/qbsp.c
		tools/quake2/q2map/qrad.c
		tools/quake2/q2map/qvis.c
		tools/quake2/q2map/textures.c
		tools/quake2/q2map/trace.c
		tools/quake2/q2map/tree.c
		tools/quake2/q2map/writebsp.c
)
target_include_directories( q2map BEFORE PRIVATE tools/quake2/common )

nr_executable( qdata3
	LINK l_net PkgConfig::XML
	SOURCES
		tools/quake2/common/bspfile.c
		tools/quake2/common/cmdlib.c
		tools/quake2/common/inout.c
		tools/quake2/common/l3dslib.c
		tools/quake2/common/lbmlib.c
		tools/quake2/common/mathlib.c
		tools/quake2/common/md4.c
		tools/quake2/common/path_init.c
		tools/quake2/common/polylib.c
		tools/quake2/common/scriplib.c
		tools/quake2/common/threads.c
		tools/quake2/common/trilib.c
		tools/quake2/qdata/images.c
		tools/quake2/qdata/models.c
		tools/quake2/qdata/qdata.c
		tools/quake2/qdata/sprites.c
		tools/quake2/qdata/tables.c
		tools/quake2/qdata/video.c
)
target_include_directories( qdata3 BEFORE PRIVATE tools/quake2/common )

nr_executable( h2data
	LINK l_net PkgConfig::XML
	SOURCES
		tools/quake2/qdata_heretic2/common/bspfile.c
		tools/quake2/qdata_heretic2/common/cmdlib.c
		tools/quake2/qdata_heretic2/common/inout.c
		tools/quake2/qdata_heretic2/common/l3dslib.c
		tools/quake2/qdata_heretic2/common/lbmlib.c
		tools/quake2/qdata_heretic2/common/mathlib.c
		tools/quake2/qdata_heretic2/common/md4.c
		tools/quake2/qdata_heretic2/common/path_init.c
		tools/quake2/qdata_heretic2/common/qfiles.c
		tools/quake2/qdata_heretic2/common/scriplib.c
		tools/quake2/qdata_heretic2/common/threads.c
		tools/quake2/qdata_heretic2/common/token.c
		tools/quake2/qdata_heretic2/common/trilib.c
		tools/quake2/qdata_heretic2/qcommon/reference.c
		tools/quake2/qdata_heretic2/qcommon/resourcemanager.c
		tools/quake2/qdata_heretic2/qcommon/skeletons.c
		tools/quake2/qdata_heretic2/animcomp.c
		tools/quake2/qdata_heretic2/book.c
		tools/quake2/qdata_heretic2/fmodels.c
		tools/quake2/qdata_heretic2/images.c
		tools/quake2/qdata_heretic2/jointed.c
		tools/quake2/qdata_heretic2/models.c
		tools/quake2/qdata_heretic2/pics.c
		tools/quake2/qdata_heretic2/qdata.c
		tools/quake2/qdata_heretic2/qd_skeletons.c
		tools/quake2/qdata_heretic2/sprites.c
		tools/quake2/qdata_heretic2/svdcmp.c
		tools/quake2/qdata_heretic2/tables.c
		tools/quake2/qdata_heretic2/tmix.c
		tools/quake2/qdata_heretic2/video.c
)
target_include_directories( h2data BEFORE PRIVATE tools/quake2/qdata_heretic2/common tools/quake2/qdata_heretic2/qcommon
	tools/quake2/qdata_heretic2 tools/quake2/common )

# this warning only exists in GCC
if( CMAKE_CXX_COMPILER_ID STREQUAL "GNU" )
	foreach( tool mbspc q2map qdata3 h2data )
		target_compile_options( ${tool} PRIVATE -Wno-format-overflow )
	endforeach()
endif()
