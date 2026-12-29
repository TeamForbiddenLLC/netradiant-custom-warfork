# Files the editor needs beside the binaries.

file( WRITE ${CMAKE_BINARY_DIR}/version/RADIANT_MAJOR "${PROJECT_VERSION_MINOR}\n" )
file( WRITE ${CMAKE_BINARY_DIR}/version/RADIANT_MINOR "${PROJECT_VERSION_PATCH}\n" )

file( GLOB_RECURSE data CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/setup/data/tools/* ${CMAKE_SOURCE_DIR}/docs/* )
set( stamp ${CMAKE_BINARY_DIR}/data.stamp )
add_custom_command( OUTPUT ${stamp}
	COMMAND ${CMAKE_COMMAND} -E make_directory ${NR_INSTALL_DIR}/gamepacks/games
	COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/setup/data/tools ${NR_INSTALL_DIR}
	COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/docs ${NR_INSTALL_DIR}/docs
	COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_BINARY_DIR}/version ${NR_INSTALL_DIR}
	COMMAND ${CMAKE_COMMAND} -E touch ${stamp}
	DEPENDS ${data}
	COMMENT "Copying the data of the editor"
	VERBATIM )
add_custom_target( nr-data ALL DEPENDS ${stamp} )
add_dependencies( radiant nr-data )

# game packs: the tracked overlays, and downloads into games/ if DOWNLOAD_GAMEPACKS says so
if( NOT DOWNLOAD_GAMEPACKS MATCHES "^(no|yes|all|allinone)$" )
	message( FATAL_ERROR "DOWNLOAD_GAMEPACKS must be no, yes, all or allinone" )
endif()
if( NOT DOWNLOAD_GAMEPACKS STREQUAL "no" )
	find_program( WGET wget REQUIRED DOC "Downloads the game packs" )
endif()
add_custom_target( gamepacks
	COMMAND ${CMAKE_COMMAND} -E make_directory ${NR_INSTALL_DIR}/gamepacks/games
	COMMAND ${CMAKE_COMMAND} -E env DOWNLOAD_GAMEPACKS=${DOWNLOAD_GAMEPACKS}
		${NR_SH} install-gamepacks.sh ${NR_INSTALL_DIR}/gamepacks
	WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
	USES_TERMINAL VERBATIM )

# 'cmake --build ... --target install-dlls' copies the MinGW libraries beside the editor
if( WIN32 )
	cmake_path( GET CMAKE_CXX_COMPILER PARENT_PATH mingw_bin )
	add_custom_target( install-dlls
		COMMAND ${CMAKE_COMMAND} -DINSTALL_DIR=${NR_INSTALL_DIR} -DMINGW_BIN=${mingw_bin}
			-DCMAKE_OBJDUMP=${CMAKE_OBJDUMP} -P ${CMAKE_SOURCE_DIR}/cmake/InstallDlls.cmake
		VERBATIM )
	add_dependencies( install-dlls radiant )
endif()
