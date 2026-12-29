# Static libraries. The source lists mirror the Makefile: after changing one, run cmake/check-sources.py

# headers of the render interface and everything built on it
add_library( nr_ri_headers INTERFACE )
target_include_directories( nr_ri_headers INTERFACE
	libs/ri/include libs/ri/compat libs/ri/extern/spirv_reflect libs/ri/extern/stb
	libs/ri/extern/vulkan-headers/include )
target_compile_options( nr_ri_headers INTERFACE -Wno-missing-field-initializers )

# like the Makefile, take all files but the other backends
file( GLOB NR_RI_SOURCES RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS libs/ri/src/*.cpp )
list( FILTER NR_RI_SOURCES EXCLUDE REGEX "/(RIPogoBuffer|RIProgramHelpers|RID3D12[^/]*|RIMTL[^/]*)\\.cpp$" )
list( APPEND NR_RI_SOURCES
	libs/ri/compat/compat.cpp
	libs/ri/src/RIFormat.c
	libs/ri/extern/spirv_reflect/graphics/spirv_reflect.c )

if( APPLE )
	list( APPEND NR_RI_SOURCES
		libs/ri/src/RIMTL.cpp
		libs/ri/src/RIMTLAccelStructure.cpp
		libs/ri/src/RIMTLCommands.cpp
		libs/ri/src/RIMTLProgram.cpp )
	file( GLOB NR_METAL_C_SOURCES RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS libs/ri/extern/metal-c/src/*.c )
	list( APPEND NR_RI_SOURCES ${NR_METAL_C_SOURCES} )
	target_compile_definitions( nr_ri_headers INTERFACE DEVICE_SUPPORT_MTL )
	target_include_directories( nr_ri_headers INTERFACE libs/ri/extern/metal-c/include )
else()
	list( APPEND NR_RI_SOURCES libs/ri/extern/volk/volk.c )
	target_include_directories( nr_ri_headers INTERFACE libs/ri/extern/volk libs/ri/extern/vma )
	if( WIN32 )
		target_compile_definitions( nr_ri_headers INTERFACE VK_USE_PLATFORM_WIN32_KHR )
	else()
		target_compile_definitions( nr_ri_headers INTERFACE VK_USE_PLATFORM_XLIB_KHR )
	endif()
endif()

nr_library( ri LINK nr_ri_headers SOURCES ${NR_RI_SOURCES} )
target_compile_options( ri PRIVATE -Wno-cast-qual )
if( APPLE )
	target_link_libraries( ri PUBLIC "-framework Metal" "-framework QuartzCore" "-framework Foundation" objc )
else()
	target_link_libraries( ri PUBLIC ${CMAKE_DL_LIBS} )
endif()

nr_library( ui
	LINK nr_ri_headers
	SOURCES
		libs/gfx/device.cpp
		libs/microui/microui.c
		libs/ui/atlas.cpp
		libs/ui/keys.cpp
		libs/ui/renderer.cpp
		libs/ui/textedit.cpp
		libs/ui/ui.cpp
		libs/ui/widgets.cpp
)

nr_library( gfx
	LINK nr_ri_headers
	SOURCES
		libs/gfx/draw_ri.cpp
)

nr_library( gtkutil
	LINK PkgConfig::GLIB nr_ri_headers nr_sdl
	SOURCES
		libs/gtkutil/accelerator.cpp
		libs/gtkutil/clipboard.cpp
		libs/gtkutil/filechooser.cpp
		libs/gtkutil/menu.cpp
		libs/gtkutil/messagebox.cpp
		libs/gtkutil/toolbar.cpp
		libs/gtkutil/xorrectangle.cpp
)

nr_library( xmllib
	LINK PkgConfig::XML PkgConfig::GLIB
	SOURCES
		libs/xml/ixml.cpp
		libs/xml/xmlelement.cpp
		libs/xml/xmlparser.cpp
		libs/xml/xmltextags.cpp
		libs/xml/xmlwriter.cpp
)

nr_library( commandlib
	SOURCES
		libs/commandlib.cpp
)

nr_library( filematch
	SOURCES
		libs/filematch.c
)

nr_library( mathlib
	SOURCES
		libs/mathlib/bbox.c
		libs/mathlib/line.c
		libs/mathlib/m4x4.c
		libs/mathlib/mathlib.c
		libs/mathlib/ray.c
)

nr_library( l_net
	SOURCES
		libs/l_net/l_net.c
		libs/l_net/l_net_wins.c
)

nr_library( quickhull
	SOURCES
		libs/quickhull/QuickHull.cpp
)

nr_library( crnlib
	SOURCES
		libs/crnlib/crnlib.cpp
)

nr_library( ddslib
	SOURCES
		libs/ddslib/ddslib.c
)

nr_library( etclib
	SOURCES
		libs/etclib.c
)

nr_library( webplib
	SOURCES
		libs/webplib/webplib.cpp
)
