# CMake build, next to the Makefile that upstream uses. See COMPILING.
# The result is a complete editor in <build directory>/install; the install/ of the Makefile is not touched.
cmake_minimum_required( VERSION 3.25 )

set( CMAKE_C_FLAGS_DEBUG "-Og -ggdb" CACHE STRING "Flags of the C compiler for debug builds" )
set( CMAKE_CXX_FLAGS_DEBUG "-Og -ggdb" CACHE STRING "Flags of the C++ compiler for debug builds" )

project( NetRadiant VERSION 1.6.0 LANGUAGES C CXX )
set( NR_Q3MAP_VERSION 2.5.17n )

if( MSVC )
	message( FATAL_ERROR "MSVC is not supported, use GCC or Clang (MSYS2 on Windows)" )
endif()
if( NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES )
	set( CMAKE_BUILD_TYPE Release CACHE STRING "Debug or Release" FORCE )
endif()

if( APPLE )
	option( BUILD_TOOLS "Build the map compilers (they do not build on macOS at the moment)" OFF )
else()
	option( BUILD_TOOLS "Build the map compilers" ON )
endif()
set( DOWNLOAD_GAMEPACKS no CACHE STRING "What the target 'gamepacks' downloads: no, yes, all or allinone" )
set_property( CACHE DOWNLOAD_GAMEPACKS PROPERTY STRINGS no yes all allinone )
set( RADIANT_ABOUTMSG "MakeRadiant is a fork of NetRadiant-Custom, tailored for makebsp/makelight workflows."
	CACHE STRING "Text in the about dialog" )
include( CTest )

set( CMAKE_CXX_STANDARD 20 )
set( CMAKE_CXX_STANDARD_REQUIRED ON )
set( CMAKE_CXX_EXTENSIONS OFF )
set( CMAKE_CXX_SCAN_FOR_MODULES OFF )
set( CMAKE_POSITION_INDEPENDENT_CODE ON )
set( CMAKE_EXPORT_COMPILE_COMMANDS ON )

# dependencies

set( NR_DEPS_DIR ${CMAKE_SOURCE_DIR}/build/_deps CACHE PATH "Downloaded and prebuilt dependencies, shared by all presets" )
find_package( PkgConfig REQUIRED )
pkg_check_modules( GLIB REQUIRED IMPORTED_TARGET glib-2.0 )
pkg_check_modules( XML REQUIRED IMPORTED_TARGET libxml-2.0 )
find_package( ZLIB REQUIRED )
find_program( NR_SH NAMES sh bash REQUIRED DOC "Shell for the build scripts" )
include( cmake/Slang.cmake )
include( cmake/Vendor.cmake )

# names and version

if( WIN32 )
	set( NR_EXE exe )
else()
	execute_process( COMMAND uname -m OUTPUT_VARIABLE NR_EXE OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY )
endif()

set( NR_RADIANT_VERSION ${PROJECT_VERSION}n )
find_package( Git QUIET )
if( GIT_FOUND )
	execute_process( COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
		OUTPUT_VARIABLE NR_GIT_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET )
	if( NR_GIT_VERSION )
		string( APPEND NR_RADIANT_VERSION -git-${NR_GIT_VERSION} )
		string( APPEND NR_Q3MAP_VERSION -git-${NR_GIT_VERSION} )
		# configure again after a commit or checkout
		execute_process( COMMAND ${GIT_EXECUTABLE} rev-parse --git-path logs/HEAD
			WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
			OUTPUT_VARIABLE NR_GIT_LOG OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET )
		cmake_path( ABSOLUTE_PATH NR_GIT_LOG BASE_DIRECTORY ${CMAKE_SOURCE_DIR} )
		if( EXISTS "${NR_GIT_LOG}" )
			set_property( DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NR_GIT_LOG}" )
		endif()
	endif()
endif()

set( NR_VERSION_DEFINITIONS
	"RADIANT_VERSION=\"${NR_RADIANT_VERSION}\""
	"RADIANT_MAJOR_VERSION=\"${PROJECT_VERSION_MINOR}\"" # yes: 1.6.0 has the major version 6
	"RADIANT_MINOR_VERSION=\"${PROJECT_VERSION_PATCH}\""
	"RADIANT_ABOUTMSG=\"${RADIANT_ABOUTMSG}\""
	"RADIANT_EXECUTABLE=\"${NR_EXE}\""
	"Q3MAP_VERSION=\"${NR_Q3MAP_VERSION}\"" )

# flags of all targets

add_library( nr_common INTERFACE )
target_include_directories( nr_common INTERFACE libs include )
target_compile_options( nr_common INTERFACE
	-W -Wall -Wcast-align -Wcast-qual -Wno-unused-parameter -Wno-unused-function -fno-strict-aliasing
	$<$<COMPILE_LANGUAGE:CXX>:-Wreorder>
	$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
	$<$<COMPILE_LANGUAGE:CXX>:-fno-rtti> )
target_link_options( nr_common INTERFACE $<$<CONFIG:Release>:-s> )
if( WIN32 )
	target_compile_definitions( nr_common INTERFACE WIN32 _WIN32 _inline=inline )
	target_compile_options( nr_common INTERFACE $<$<COMPILE_LANGUAGE:C,CXX>:-mms-bitfields> )
	target_link_libraries( nr_common INTERFACE ws2_32 user32 gdi32 ole32 )
else()
	target_compile_definitions( nr_common INTERFACE POSIX XWINDOWS )
	if( NOT APPLE )
		find_package( Threads REQUIRED )
		target_link_libraries( nr_common INTERFACE Threads::Threads )
	endif()
endif()

# helpers for the lists in cmake/

set( NR_INSTALL_DIR ${CMAKE_BINARY_DIR}/install )

# nr_library( <name> [LINK <library>...] SOURCES <file>... )
function( nr_library name )
	cmake_parse_arguments( PARSE_ARGV 1 arg "" "" "LINK;SOURCES" )
	add_library( ${name} STATIC ${arg_SOURCES} )
	target_link_libraries( ${name} PRIVATE nr_common ${arg_LINK} )
endfunction()

# nr_executable( <name> [LINK <library>...] SOURCES <file>... ) builds install/<name>.<architecture>
function( nr_executable name )
	cmake_parse_arguments( PARSE_ARGV 1 arg "" "" "LINK;SOURCES" )
	add_executable( ${name} ${arg_SOURCES} )
	target_link_libraries( ${name} PRIVATE ${arg_LINK} nr_common )
	set_target_properties( ${name} PROPERTIES
		SUFFIX .${NR_EXE}
		RUNTIME_OUTPUT_DIRECTORY ${NR_INSTALL_DIR} )
	if( WIN32 )
		if( EXISTS ${CMAKE_SOURCE_DIR}/icons/${name}.ico )
			file( CONFIGURE OUTPUT icons/${name}.rc CONTENT "1 ICON \"${CMAKE_SOURCE_DIR}/icons/${name}.ico\"\n" )
			enable_language( RC )
			target_sources( ${name} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/icons/${name}.rc )
		endif()
	else()
		add_custom_command( TARGET ${name} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E create_symlink ${name}.${NR_EXE} ${NR_INSTALL_DIR}/${name} VERBATIM )
	endif()
endfunction()

# nr_module( <name> DIRECTORY <modules|plugins> [LINK <library>...] SOURCES <file>... )
function( nr_module name )
	cmake_parse_arguments( PARSE_ARGV 1 arg "" "DIRECTORY" "LINK;SOURCES" )
	add_library( ${name} SHARED ${arg_SOURCES} )
	target_link_libraries( ${name} PRIVATE ${arg_LINK} nr_common )
	set_target_properties( ${name} PROPERTIES
		PREFIX ""
		LIBRARY_OUTPUT_DIRECTORY ${NR_INSTALL_DIR}/${arg_DIRECTORY}
		RUNTIME_OUTPUT_DIRECTORY ${NR_INSTALL_DIR}/${arg_DIRECTORY}
		ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/implib )
	if( WIN32 )
		target_link_options( ${name} PRIVATE -Wl,--add-stdcall-alias )
	endif()
	# the editor finds these when it runs, but should be complete after 'cmake --build --target radiant'
	add_dependencies( radiant ${name} )
endfunction()

include( cmake/Libs.cmake )
include( cmake/Radiant.cmake )
include( cmake/Shaders.cmake )
include( cmake/Data.cmake )
if( BUILD_TOOLS )
	include( cmake/Tools.cmake )
endif()
if( BUILD_TESTING )
	include( cmake/Tests.cmake )
endif()
