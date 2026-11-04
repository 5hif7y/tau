cmake_minimum_required(VERSION 3.20)

project(tau VERSION 0.1.0 LANGUAGES C)

include(GNUInstallDirs)

option(TAU_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(TAU_WERROR "Treat warnings as errors" ON)
option(TAU_BUILD_TESTS "Build the test suite" ON)
option(TAU_WITH_LUA "Build the optional Lua 5.4 extension host" ON)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

if(TAU_SANITIZE)
	add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all -g)
	add_link_options(-fsanitize=address,undefined)
endif()

add_library(tau_warnings INTERFACE)
target_compile_definitions(tau_warnings INTERFACE _POSIX_C_SOURCE=200809L)
if(APPLE)
	# macOS hides mkdtemp() and other Darwin extensions behind this macro even
	# when _POSIX_C_SOURCE requests POSIX.1-2008.
	target_compile_definitions(tau_warnings INTERFACE _DARWIN_C_SOURCE)
endif()
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
	target_compile_options(tau_warnings INTERFACE
		-Wall
		-Wextra
		-Wpedantic
		-Wshadow
		-Wstrict-prototypes
		-Wmissing-prototypes
		-Wpointer-arith
		-Wcast-qual
		-Wwrite-strings
	)
	if(TAU_WERROR)
		target_compile_options(tau_warnings INTERFACE -Werror)
	endif()
endif()

find_package(CURL REQUIRED)
find_package(Threads REQUIRED)
set(TAU_LUA_FOUND FALSE)
if(TAU_WITH_LUA)
	find_package(Lua 5.4 EXACT QUIET)
	if(LUA_FOUND)
		set(TAU_LUA_FOUND TRUE)
		message(STATUS "Lua extension host enabled: ${LUA_VERSION_STRING}")
	else()
		message(STATUS "Lua 5.4 not found; Lua extension host disabled")
	endif()
endif()

add_library(tau_yyjson STATIC third_party/yyjson/yyjson.c)
target_include_directories(tau_yyjson SYSTEM PUBLIC
	$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/yyjson>)
set_target_properties(tau_yyjson PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)

add_library(tau_utf8proc STATIC third_party/utf8proc/utf8proc.c)
target_include_directories(tau_utf8proc SYSTEM PUBLIC
	$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/utf8proc>)
set_target_properties(tau_utf8proc PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)

add_library(tau_stb STATIC
	third_party/stb/stb_image_impl.c
	third_party/stb/stb_image_resize2_impl.c
	third_party/stb/stb_image_write_impl.c)
target_include_directories(tau_stb SYSTEM PUBLIC
	$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb>)
set_target_properties(tau_stb PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
# Upstream stb intentionally relies on two's-complement signed shifts in its
# JPEG writer. Keep AddressSanitizer enabled for the vendored code, but do not
# let UBSan turn that known upstream behavior into a test failure.
if(TAU_SANITIZE AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
	target_compile_options(tau_stb PRIVATE -fno-sanitize=undefined)
endif()
if(UNIX AND NOT APPLE)
	target_link_libraries(tau_stb PUBLIC m)
endif()

add_library(tau_core STATIC
	src/agent/agent.c
	src/agent/loop.c
	src/agent/tool_job.c
	src/agent/types.c
	src/ai/anthropic.c
	src/api/client.c
	src/coding/attachments.c
	src/coding/bash_exec.c
	src/coding/compaction.c
	src/coding/events.c
	src/coding/export_html.c
	src/coding/image.c
	src/coding/prompts.c
	src/coding/resources.c
	src/coding/session.c
	src/coding/skills.c
	src/coding/settings.c
	src/coding/models_config.c
	src/coding/tools.c
	src/coding/trust.c
	src/coding/usage.c
	src/ai/auth.c
	src/ai/faux.c
	src/ai/model.c
	src/ai/openai.c
	src/ai/openai_responses.c
	src/ai/provider.c
	src/ai/retry.c
	src/ai/types.c
	src/core/arena.c
	src/core/base64.c
	src/core/buf.c
	src/core/err.c
	src/core/http.c
	src/core/json.c
	src/core/log.c
	src/core/map.c
	src/core/sched.c
	src/core/sha256.c
	src/core/sse.c
	src/core/str.c
	src/core/stream.c
	src/core/utf8.c
	src/core/uuid.c
	src/core/vec.c
	src/mcp/mcp.c
	src/platform/posix/fs.c
	src/platform/posix/path.c
	src/platform/posix/proc.c
	src/platform/posix/random.c
	src/platform/posix/signal.c
	src/platform/posix/thread.c
	src/platform/posix/time.c
	src/platform/stdout_writer.c
)
target_include_directories(tau_core PUBLIC
	$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
	$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
	$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(tau_core PUBLIC tau_yyjson tau_utf8proc tau_stb CURL::libcurl Threads::Threads)
target_link_libraries(tau_core PRIVATE $<BUILD_INTERFACE:tau_warnings>)

add_library(tau_ext STATIC
	src/ext/extension.c
	src/ext/lua_host.c
)
target_include_directories(tau_ext PUBLIC
	$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
	$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
	$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(tau_ext PUBLIC tau_core ${CMAKE_DL_LIBS})
target_link_libraries(tau_ext PRIVATE $<BUILD_INTERFACE:tau_warnings>)
if(TAU_LUA_FOUND)
	target_compile_definitions(tau_ext PRIVATE TAU_HAVE_LUA=1)
	target_include_directories(tau_ext PRIVATE ${LUA_INCLUDE_DIR})
	if(TARGET Lua::Lua)
		target_link_libraries(tau_ext PUBLIC Lua::Lua)
	else()
		target_link_libraries(tau_ext PUBLIC ${LUA_LIBRARIES})
	endif()
endif()

add_executable(tau src/cli/main.c src/cli/rpc.c)
target_link_libraries(tau PRIVATE tau_core tau_ext tau_warnings)
set_target_properties(tau PROPERTIES ENABLE_EXPORTS ON)
target_compile_definitions(tau PRIVATE TAU_VERSION="${PROJECT_VERSION}")

if(TAU_BUILD_TESTS)
	enable_testing()
	add_subdirectory(test)
	add_custom_target(tau_test
		COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure
		WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
		USES_TERMINAL
	)
endif()

install(TARGETS tau_core tau_ext tau_yyjson tau_utf8proc tau_stb
	EXPORT tauTargets
	ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
	LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
	RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
	INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY include/tau DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT tauTargets
	FILE tauTargets.cmake
	NAMESPACE tau::
	DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/tau)

include(CMakePackageConfigHelpers)
configure_package_config_file(
	${CMAKE_CURRENT_SOURCE_DIR}/cmake/tauConfig.cmake.in
	${CMAKE_CURRENT_BINARY_DIR}/tauConfig.cmake
	INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/tau)
write_basic_package_version_file(
	${CMAKE_CURRENT_BINARY_DIR}/tauConfigVersion.cmake
	VERSION ${PROJECT_VERSION}
	COMPATIBILITY SameMajorVersion)
install(FILES
	${CMAKE_CURRENT_BINARY_DIR}/tauConfig.cmake
	${CMAKE_CURRENT_BINARY_DIR}/tauConfigVersion.cmake
	DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/tau)
