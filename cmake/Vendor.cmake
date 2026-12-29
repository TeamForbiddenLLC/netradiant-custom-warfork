# Third party libraries: nr_sdl, nr_png, nr_jpeg and nr_assimp.
# By default they are built from libs/extern (git submodules) and libs/assimp (a copy with our fixes), each with
# its own CMake files, as static release libraries. That happens once while configuring, for all presets, and
# again when the source or the options change. GLib, libxml2 and zlib always come from the system.

option( NR_VENDORED "Build SDL, libpng, libjpeg-turbo and assimp from the sources in libs/" ON )

foreach( name sdl png jpeg assimp )
	add_library( nr_${name} INTERFACE )
endforeach()
target_compile_options( nr_assimp INTERFACE "-DASSIMP_INCLUDE(x)=<x>" )

if( NOT NR_VENDORED )
	pkg_check_modules( SDL REQUIRED IMPORTED_TARGET sdl3 )
	pkg_check_modules( PNG REQUIRED IMPORTED_TARGET libpng )
	pkg_check_modules( ASSIMP REQUIRED IMPORTED_TARGET assimp )
	find_package( JPEG REQUIRED )
	target_link_libraries( nr_sdl INTERFACE PkgConfig::SDL )
	target_link_libraries( nr_png INTERFACE PkgConfig::PNG )
	target_link_libraries( nr_jpeg INTERFACE JPEG::JPEG )
	target_link_libraries( nr_assimp INTERFACE PkgConfig::ASSIMP )
	return()
endif()

function( nr_vendor_run log )
	execute_process( COMMAND ${ARGN} OUTPUT_FILE ${log} ERROR_FILE ${log} RESULT_VARIABLE code )
	if( NOT code EQUAL 0 )
		file( READ ${log} text )
		string( LENGTH "${text}" length )
		if( length GREATER 4000 )
			math( EXPR start "${length} - 4000" )
			string( SUBSTRING "${text}" ${start} -1 text )
		endif()
		message( FATAL_ERROR "${text}\nThe whole log is ${log}" )
	endif()
endfunction()

# nr_vendor( <name> <source directory> <CMake argument>... ) builds the library and sets <name>_PREFIX
function( nr_vendor name source )
	set( source ${CMAKE_SOURCE_DIR}/${source} )
	if( NOT EXISTS ${source}/CMakeLists.txt )
		message( FATAL_ERROR "${source} is empty. Run: git submodule update --init" )
	endif()
	set( args
		-DCMAKE_BUILD_TYPE=Release
		-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
		-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
		-DCMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}
		-DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
		-DCMAKE_POSITION_INDEPENDENT_CODE=ON
		-DCMAKE_INSTALL_LIBDIR=lib
		-DBUILD_SHARED_LIBS=OFF
		${ARGN} )

	# the commit of a submodule, or the tree of a directory in this repository
	execute_process( COMMAND ${GIT_EXECUTABLE} rev-parse HEAD:./
		WORKING_DIRECTORY ${source} OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET )
	execute_process( COMMAND ${GIT_EXECUTABLE} diff HEAD -- .
		WORKING_DIRECTORY ${source} OUTPUT_VARIABLE changes ERROR_QUIET )
	string( SHA256 key "${revision};${changes};${args};${CMAKE_C_COMPILER_VERSION};${CMAKE_CXX_COMPILER_VERSION}" )
	string( SUBSTRING ${key} 0 12 key )
	set( prefix ${NR_DEPS_DIR}/${name}-${key} )
	set( work ${NR_DEPS_DIR}/${name}-build )

	file( LOCK ${NR_DEPS_DIR}/${name}.lock GUARD FUNCTION )
	# named .a so that the clean of the Makefile, which deletes the libraries, deletes it too
	if( NOT EXISTS ${prefix}/complete.a )
		message( STATUS "Building ${name}, once" )
		file( REMOVE_RECURSE ${work} ${prefix} )
		file( MAKE_DIRECTORY ${work} )
		nr_vendor_run( ${work}/configure.log ${CMAKE_COMMAND} -S ${source} -B ${work} -G Ninja
			-DCMAKE_INSTALL_PREFIX=${prefix} ${args} )
		nr_vendor_run( ${work}/build.log ${CMAKE_COMMAND} --build ${work} --target install )
		file( REMOVE_RECURSE ${work} )
		file( TOUCH ${prefix}/complete.a )
	endif()
	set( ${name}_PREFIX ${prefix} PARENT_SCOPE )
endfunction()

find_package( Git REQUIRED )
nr_vendor( sdl libs/extern/SDL
	-DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF )
nr_vendor( png libs/extern/libpng
	-DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_FRAMEWORK=OFF -DPNG_TESTS=OFF -DPNG_TOOLS=OFF )
nr_vendor( jpeg libs/extern/libjpeg-turbo
	-DENABLE_SHARED=OFF -DENABLE_STATIC=ON -DWITH_TURBOJPEG=OFF -DWITH_TOOLS=OFF -DWITH_TESTS=OFF )
# assimp: the same importers as with ASSIMP_INTERNAL=yes in the Makefile. Its files treat warnings as errors
# and turn off M3D, hence the flags
nr_vendor( assimp libs/assimp
	-DCMAKE_C_FLAGS=-w "-DCMAKE_CXX_FLAGS=-w -UASSIMP_BUILD_NO_M3D_IMPORTER"
	-DASSIMP_BUILD_IFC_IMPORTER=OFF
	-DASSIMP_NO_EXPORT=ON -DASSIMP_BUILD_ZLIB=OFF -DASSIMP_INSTALL_PDB=OFF
	-DASSIMP_BUILD_TESTS=OFF -DASSIMP_BUILD_ASSIMP_TOOLS=OFF -DASSIMP_BUILD_SAMPLES=OFF )

find_package( SDL3 REQUIRED CONFIG PATHS ${sdl_PREFIX} NO_DEFAULT_PATH )
target_link_libraries( nr_sdl INTERFACE SDL3::SDL3-static )
target_include_directories( nr_png SYSTEM INTERFACE ${png_PREFIX}/include )
find_library( NR_PNG_LIBRARY NAMES png16 libpng16 PATHS ${png_PREFIX}/lib NO_DEFAULT_PATH NO_CACHE REQUIRED )
target_link_libraries( nr_png INTERFACE ${NR_PNG_LIBRARY} ZLIB::ZLIB )
target_include_directories( nr_jpeg SYSTEM INTERFACE ${jpeg_PREFIX}/include )
find_library( NR_JPEG_LIBRARY NAMES jpeg PATHS ${jpeg_PREFIX}/lib NO_DEFAULT_PATH NO_CACHE REQUIRED )
target_link_libraries( nr_jpeg INTERFACE ${NR_JPEG_LIBRARY} )
target_include_directories( nr_assimp SYSTEM INTERFACE ${assimp_PREFIX}/include )
find_library( NR_ASSIMP_LIBRARY NAMES assimp PATHS ${assimp_PREFIX}/lib NO_DEFAULT_PATH NO_CACHE REQUIRED )
target_link_libraries( nr_assimp INTERFACE ${NR_ASSIMP_LIBRARY} ZLIB::ZLIB )
