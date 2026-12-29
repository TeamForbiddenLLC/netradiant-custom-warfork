# Test programs. Build them, then run 'ctest --preset debug'.

nr_executable( ri-smoke
	LINK ri nr_ri_headers
	SOURCES
		libs/ri/test/smoke.cpp
)
add_dependencies( ri-smoke nr-shaders nr-data )

nr_executable( ui-test
	LINK ui ri nr_ri_headers
	SOURCES
		libs/ui/test/demo.cpp
		libs/ui/test/test.cpp
)
add_dependencies( ui-test nr-shaders nr-data )

nr_executable( shell-test
	LINK ui ri nr_ri_headers nr_sdl
	SOURCES
		libs/shell/shell.cpp
		libs/shell/test.cpp
)
add_dependencies( shell-test nr-shaders nr-data )

nr_executable( gfx-test
	LINK gfx ui ri nr_ri_headers
	SOURCES
		libs/gfx/test/test.cpp
)
add_dependencies( gfx-test nr-shaders nr-data )

nr_executable( ui-demo
	LINK ui ri nr_ri_headers nr_sdl
	SOURCES
		libs/shell/shell.cpp
		libs/ui/test/demo.cpp
		libs/ui/test/demo_main.cpp
)
add_dependencies( ui-demo nr-shaders nr-data )

target_compile_options( ri-smoke PRIVATE -Wno-cast-qual )

# the programs want the directory with a trailing slash
add_test( NAME ri-smoke COMMAND ri-smoke ${NR_INSTALL_DIR}/ri-smoke-shaders/ )
foreach( test ui-test shell-test gfx-test )
	add_test( NAME ${test} COMMAND ${test} ${NR_INSTALL_DIR}/ )
endforeach()
# counts the ticks of a 10 ms timer: fails now and then, also when built with the Makefile, and more often on a busy computer
set_tests_properties( shell-test PROPERTIES RUN_SERIAL TRUE )
