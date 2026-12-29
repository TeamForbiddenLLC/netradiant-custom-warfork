# Copies the MinGW libraries that the editor, its modules and the tools need. Run by the target install-dlls.
cmake_minimum_required( VERSION 3.25 )
set( CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM windows+pe )
set( CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL objdump )
set( CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND ${CMAKE_OBJDUMP} )

file( GLOB executables ${INSTALL_DIR}/*.exe )
file( GLOB modules ${INSTALL_DIR}/modules/*.dll ${INSTALL_DIR}/plugins/*.dll )
file( GET_RUNTIME_DEPENDENCIES
	EXECUTABLES ${executables}
	LIBRARIES ${modules}
	DIRECTORIES ${MINGW_BIN}
	RESOLVED_DEPENDENCIES_VAR resolved
	UNRESOLVED_DEPENDENCIES_VAR unresolved
	PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-"
	POST_EXCLUDE_REGEXES "[/\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\]" )
foreach( library ${resolved} )
	cmake_path( GET library PARENT_PATH directory )
	if( NOT directory STREQUAL INSTALL_DIR )
		file( COPY ${library} DESTINATION ${INSTALL_DIR} )
	endif()
endforeach()
if( unresolved )
	message( WARNING "Not found: ${unresolved}" )
endif()
