cmake_minimum_required(VERSION 3.16)
project(evolution-reply-from-to VERSION 1.0.0 LANGUAGES C)

find_package(PkgConfig REQUIRED)
pkg_check_modules(EVOLUTION REQUIRED IMPORTED_TARGET evolution-shell-3.0 evolution-mail-3.0)
pkg_check_modules(CAMEL REQUIRED IMPORTED_TARGET camel-1.2 libedataserver-1.2)

# Evolution loads modules only from its system module directory.
pkg_get_variable(EVOLUTION_MODULEDIR evolution-shell-3.0 moduledir)
if(NOT EVOLUTION_MODULEDIR)
	message(FATAL_ERROR "pkg-config gives no moduledir for evolution-shell-3.0")
endif()
message(STATUS "Evolution ${EVOLUTION_evolution-shell-3.0_VERSION}, module directory ${EVOLUTION_MODULEDIR}")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
add_compile_options(-Wall -Wextra -Werror)
add_compile_definitions(G_LOG_DOMAIN="evolution-reply-from-to")

# Pure logic without GTK: shared by the module and the unit tests.
add_library(rft-pick STATIC src/rft-pick.c src/rft-config.c)
set_target_properties(rft-pick PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(rft-pick PUBLIC src)
target_link_libraries(rft-pick PUBLIC PkgConfig::CAMEL)

add_library(module-reply-from-to MODULE
	src/module.c
	src/rft-account.c
	src/rft-config-page.c
	src/rft-reply.c)
# Evolution expects module-*.so; CMake would add a "lib" prefix otherwise.
set_target_properties(module-reply-from-to PROPERTIES PREFIX "")
target_link_libraries(module-reply-from-to PRIVATE rft-pick PkgConfig::EVOLUTION)

install(TARGETS module-reply-from-to LIBRARY DESTINATION "${EVOLUTION_MODULEDIR}")

enable_testing()
add_executable(test-pick tests/test-pick.c)
target_link_libraries(test-pick PRIVATE rft-pick)
add_test(NAME pick COMMAND test-pick)
# Each run gets its own config dir, so tests never touch the user's file.
set_tests_properties(pick PROPERTIES ENVIRONMENT "XDG_CONFIG_HOME=${CMAKE_BINARY_DIR}/test-config")

# Integration test driver: a GTK module loaded into Evolution via
# GTK_MODULES; run with tests/integration/run-tests.py.
pkg_check_modules(JSONGLIB REQUIRED IMPORTED_TARGET json-glib-1.0)
add_library(rft-test-driver MODULE tests/integration/rft-test-driver.c)
set_target_properties(rft-test-driver PROPERTIES PREFIX "")
target_compile_definitions(rft-test-driver PRIVATE EVOLUTION_MODULEDIR="${EVOLUTION_MODULEDIR}")
target_link_libraries(rft-test-driver PRIVATE PkgConfig::EVOLUTION PkgConfig::JSONGLIB)
