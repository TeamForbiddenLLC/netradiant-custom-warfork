# Slang shaders. The entry points mirror the Makefile.

if( APPLE )
	set( NR_SHADER_TARGET metal )
	set( NR_SHADER_EXT metal )
else()
	set( NR_SHADER_TARGET spirv )
	set( NR_SHADER_EXT spv )
endif()

file( GLOB NR_DRAW_SHADERS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/libs/gfx/shaders/draw*.slang )

# nr_shader( <input> <output directory in install> <stage:entry,stage:entry...> [more dependencies...] )
function( nr_shader input directory entries )
	cmake_path( GET input STEM LAST_ONLY name )
	set( base ${NR_INSTALL_DIR}/${directory}/${name} )
	set( artifact ${base}.${NR_SHADER_EXT} )
	set( extra )
	if( APPLE )
		set( extra ${artifact}.meta ${artifact}.reflection-v1.json )
	endif()
	add_custom_command( OUTPUT ${artifact} BYPRODUCTS ${extra}
		COMMAND ${CMAKE_COMMAND} -E env SLANGC=${SLANGC}
			${NR_SH} libs/ri/compile-shader.sh ${NR_SHADER_TARGET} ${input} ${base} ${entries}
		DEPENDS ${CMAKE_SOURCE_DIR}/${input} ${CMAKE_SOURCE_DIR}/libs/ri/compile-shader.sh ${ARGN}
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
		COMMENT "Compiling shader ${name}"
		VERBATIM )
	set_property( GLOBAL APPEND PROPERTY NR_SHADERS ${artifact} )
endfunction()

set( S libs/gfx/shaders )
nr_shader( ${S}/ui.3d.slang shaders vertex:vsMain,fragment:psMain )
nr_shader( ${S}/draw.3d.slang shaders
	vertex:vsTriangle,vertex:vsLine,vertex:vsPoint,fragment:psTriangle,fragment:psTriangleDiscard,fragment:psLine,fragment:psLineDiscard,fragment:psPoint
	${NR_DRAW_SHADERS} )
foreach( name draw_occlusion draw_occlusion_ms )
	nr_shader( ${S}/${name}.3d.slang shaders vertex:vsOcclusionPoint,fragment:psPoint ${NR_DRAW_SHADERS} )
endforeach()
nr_shader( ${S}/draw_program.3d.slang shaders
	vertex:vsDepthFill,vertex:vsBump,vertex:vsSkybox,fragment:psDepthFill,fragment:psBump,fragment:psSkybox
	${NR_DRAW_SHADERS} )
foreach( name draw_copy draw_copy_ms )
	nr_shader( ${S}/${name}.3d.slang shaders vertex:vsMain,fragment:psMain ${NR_DRAW_SHADERS} )
endforeach()
if( BUILD_TESTING )
	nr_shader( libs/ri/test/smoke.3d.slang ri-smoke-shaders vertex:vsMain,fragment:psMain )
endif()

get_property( shaders GLOBAL PROPERTY NR_SHADERS )
add_custom_target( nr-shaders ALL DEPENDS ${shaders} )
add_dependencies( radiant nr-shaders )
