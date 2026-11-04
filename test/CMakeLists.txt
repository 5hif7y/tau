file(GLOB tau_test_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/test_*.c)
if(NOT TAU_LUA_FOUND)
	list(REMOVE_ITEM tau_test_sources ${CMAKE_CURRENT_SOURCE_DIR}/test_lua_extension.c)
endif()

find_package(Threads REQUIRED)
find_package(Python3 COMPONENTS Interpreter QUIET)
find_program(NODE_EXECUTABLE node)
set(TAU_PI_RPC_CLIENT "" CACHE FILEPATH
	"Path to pi's modes/rpc/rpc-client.ts for the optional interop test")
if(NOT TAU_PI_RPC_CLIENT)
	set(_tau_pi_rpc_client_candidate
		"${CMAKE_CURRENT_SOURCE_DIR}/../../pi/packages/coding-agent/src/modes/rpc/rpc-client.ts")
	if(EXISTS "${_tau_pi_rpc_client_candidate}")
		set(TAU_PI_RPC_CLIENT "${_tau_pi_rpc_client_candidate}")
	endif()
endif()

add_library(tau_test_support STATIC support/test_server.c support/test_fixture.c)
target_include_directories(tau_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(tau_test_support PUBLIC
	TAU_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
target_link_libraries(tau_test_support PUBLIC tau_core tau_warnings Threads::Threads)

add_executable(tau_test_mcp_stdio_server support/mcp_stdio_server.c)
target_link_libraries(tau_test_mcp_stdio_server PRIVATE tau_core tau_warnings)

foreach(source ${tau_test_sources})
	get_filename_component(test_name ${source} NAME_WE)
	add_executable(${test_name} ${source})
	target_link_libraries(${test_name} PRIVATE tau_core tau_test_support tau_warnings)
	if(test_name STREQUAL "test_extension" OR test_name STREQUAL "test_lua_extension")
		target_link_libraries(${test_name} PRIVATE tau_ext)
	endif()
	if(test_name STREQUAL "test_mcp")
		target_compile_definitions(${test_name} PRIVATE
			TAU_TEST_MCP_STDIO_SERVER="$<TARGET_FILE:tau_test_mcp_stdio_server>")
		add_dependencies(${test_name} tau_test_mcp_stdio_server)
	endif()
	add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

if(UNIX)
	add_library(tau_test_extension MODULE fixtures/extensions/sample_c.c)
	target_include_directories(tau_test_extension PRIVATE ${PROJECT_SOURCE_DIR}/include)
	set_target_properties(tau_test_extension PROPERTIES PREFIX "")
	if(APPLE)
		target_link_options(tau_test_extension PRIVATE -undefined dynamic_lookup)
	endif()
	add_dependencies(test_extension tau_test_extension)
	target_compile_definitions(test_extension PRIVATE
		TAU_TEST_EXTENSION_MODULE="$<TARGET_FILE:tau_test_extension>")
	set_target_properties(test_extension PROPERTIES ENABLE_EXPORTS ON)
endif()

if(TAU_LUA_FOUND)
	add_test(NAME cli_lua_extension COMMAND tau --print --no-session --model faux/faux
		--faux-text "lua extension loaded"
		--extension ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/extensions/sample.lua hi)
	set_tests_properties(cli_lua_extension PROPERTIES
		PASS_REGULAR_EXPRESSION "lua extension loaded")
else()
	add_test(NAME cli_lua_extension_unsupported COMMAND tau --print --no-session
		--model faux/faux --faux-text "unused"
		--extension ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/extensions/sample.lua hi)
	set_tests_properties(cli_lua_extension_unsupported PROPERTIES WILL_FAIL TRUE)
endif()

if(UNIX)
	add_test(NAME cli_c_extension COMMAND tau --print --no-session --model faux/faux
		--faux-text "c extension loaded" --extension $<TARGET_FILE:tau_test_extension> hi)
	set_tests_properties(cli_c_extension PROPERTIES
		PASS_REGULAR_EXPRESSION "c extension loaded")
endif()

add_test(NAME cli_version COMMAND tau --version)
set_tests_properties(cli_version PROPERTIES PASS_REGULAR_EXPRESSION "tau ${PROJECT_VERSION}")

add_test(NAME cli_help COMMAND tau --help)
set_tests_properties(cli_help PROPERTIES PASS_REGULAR_EXPRESSION "Usage:")

add_test(NAME cli_unknown COMMAND tau --does-not-exist)
set_tests_properties(cli_unknown PROPERTIES WILL_FAIL TRUE)

add_test(NAME cli_models_list COMMAND tau models list)
set_tests_properties(cli_models_list PROPERTIES PASS_REGULAR_EXPRESSION "anthropic/claude-sonnet-4-5")

add_test(NAME cli_models_unknown COMMAND tau models nope)
set_tests_properties(cli_models_unknown PROPERTIES WILL_FAIL TRUE)

add_test(NAME cli_models_search COMMAND tau models list claude)
set_tests_properties(cli_models_search PROPERTIES PASS_REGULAR_EXPRESSION
	"anthropic/claude-sonnet-4-5")

add_test(NAME cli_models_search_fuzzy COMMAND tau models list gpt5)
set_tests_properties(cli_models_search_fuzzy PROPERTIES PASS_REGULAR_EXPRESSION
	"openai/gpt-5")

add_test(NAME cli_models_search_empty COMMAND tau models list zzz)
set_tests_properties(cli_models_search_empty PROPERTIES FAIL_REGULAR_EXPRESSION
	"anthropic/")

add_test(NAME cli_models_local COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_models_local.sh
	$<TARGET_FILE:tau>)

add_test(NAME cli_print_faux COMMAND tau --print hello --model faux/faux --faux-text "hello from faux")
set_tests_properties(cli_print_faux PROPERTIES PASS_REGULAR_EXPRESSION "hello from faux")

add_test(NAME cli_print_usage COMMAND tau --print)
set_tests_properties(cli_print_usage PROPERTIES WILL_FAIL TRUE)

add_test(NAME cli_json_faux COMMAND tau --mode json --no-session --model faux/faux
	--faux-text "json hello" hi)
set_tests_properties(cli_json_faux PROPERTIES PASS_REGULAR_EXPRESSION "\"type\":\"session\"")

add_test(NAME cli_json_events COMMAND tau --mode json --no-session --model faux/faux
	--faux-text "json hello" hi)
set_tests_properties(cli_json_events PROPERTIES PASS_REGULAR_EXPRESSION "\"type\":\"agent_end\"")

add_test(NAME cli_print_image COMMAND tau --print --no-session --model faux/faux
	--faux-text "image hello" @${CMAKE_CURRENT_SOURCE_DIR}/fixtures/images/1x1.png)
set_tests_properties(cli_print_image PROPERTIES PASS_REGULAR_EXPRESSION "image hello")

add_test(NAME cli_json_image_attachment COMMAND tau --mode json --no-session --model faux/faux
	--faux-text "image hello" @${CMAKE_CURRENT_SOURCE_DIR}/fixtures/images/1x1.png describe)
set_tests_properties(cli_json_image_attachment PROPERTIES
	PASS_REGULAR_EXPRESSION "\"mimeType\":\"image/png\"")

add_test(NAME cli_json_text_attachment COMMAND tau --mode json --no-session --model faux/faux
	--faux-text "text hello" @${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai/anthropic_text.sse summarize)
set_tests_properties(cli_json_text_attachment PROPERTIES
	PASS_REGULAR_EXPRESSION "anthropic_text.sse")

add_test(NAME cli_attachment_missing COMMAND tau --print --no-session --model faux/faux
	@${CMAKE_CURRENT_SOURCE_DIR}/fixtures/does-not-exist.txt)
set_tests_properties(cli_attachment_missing PROPERTIES WILL_FAIL TRUE)

add_test(NAME cli_attachment_rpc COMMAND tau --mode rpc --no-session --model faux/faux
	@${CMAKE_CURRENT_SOURCE_DIR}/fixtures/images/1x1.png)
set_tests_properties(cli_attachment_rpc PROPERTIES WILL_FAIL TRUE)

add_test(NAME cli_json_tools COMMAND tau --mode json --no-session --model faux/faux
	--tools read,write --exclude-tools write --faux-text "tools hello" hi)
set_tests_properties(cli_json_tools PROPERTIES PASS_REGULAR_EXPRESSION "\"type\":\"agent_end\"")

add_test(NAME cli_json_session COMMAND tau --mode json --session
	${CMAKE_CURRENT_BINARY_DIR}/cli-json-session.jsonl --model faux/faux --faux-text "stored" hi)
set_tests_properties(cli_json_session PROPERTIES PASS_REGULAR_EXPRESSION "\"type\":\"session\"")

add_test(NAME cli_session_flags COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_session.sh
	$<TARGET_FILE:tau>)

add_test(NAME cli_settings COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_settings.sh
	$<TARGET_FILE:tau>)

add_test(NAME cli_trust COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_trust.sh
	$<TARGET_FILE:tau>)

add_test(NAME cli_mcp COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_mcp.sh
	$<TARGET_FILE:tau> $<TARGET_FILE:tau_test_mcp_stdio_server>)
set_tests_properties(cli_mcp PROPERTIES TIMEOUT 30)

add_test(NAME cli_compaction COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_compaction.sh
	$<TARGET_FILE:tau>)

add_test(NAME cli_rpc COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_rpc.sh
	$<TARGET_FILE:tau>)

if(Python3_Interpreter_FOUND)
	add_test(NAME cli_rpc_python COMMAND ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/rpc_client.py $<TARGET_FILE:tau>)
	add_test(NAME cli_rpc_concurrency COMMAND ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/rpc_concurrency.py $<TARGET_FILE:tau>)
	add_test(NAME cli_rpc_bash_abort COMMAND ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/rpc_bash_abort.py $<TARGET_FILE:tau>)
	add_test(NAME cli_rpc_bash_context COMMAND ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/rpc_bash_context.py $<TARGET_FILE:tau>)
	if(TAU_LUA_FOUND)
		add_test(NAME cli_rpc_extension_ui COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/rpc_extension_ui.py $<TARGET_FILE:tau>)
		set_tests_properties(cli_rpc_extension_ui PROPERTIES TIMEOUT 60)
		add_test(NAME cli_rpc_extension_commands COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/rpc_extension_commands.py $<TARGET_FILE:tau>)
		set_tests_properties(cli_rpc_extension_commands PROPERTIES TIMEOUT 60)
	endif()
endif()

if(NODE_EXECUTABLE AND TAU_PI_RPC_CLIENT AND EXISTS "${TAU_PI_RPC_CLIENT}")
	execute_process(COMMAND ${NODE_EXECUTABLE} -e
		"process.exit(Number(process.versions.node.split('.')[0]) >= 22 ? 0 : 1)"
		RESULT_VARIABLE _tau_node_strip_result OUTPUT_QUIET ERROR_QUIET)
	if(_tau_node_strip_result EQUAL 0)
		add_test(NAME cli_rpc_pi_client COMMAND ${NODE_EXECUTABLE} --experimental-strip-types
			${CMAKE_CURRENT_SOURCE_DIR}/rpc_pi_client.mjs $<TARGET_FILE:tau>
			${TAU_PI_RPC_CLIENT})
		set_tests_properties(cli_rpc_pi_client PROPERTIES TIMEOUT 60)
	endif()
endif()

add_test(NAME cli_prompts COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_prompts.sh
	$<TARGET_FILE:tau>)

add_test(NAME cli_skills COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_skills.sh
	$<TARGET_FILE:tau>)

add_test(NAME cli_json_bad_mode COMMAND tau --mode nope hi)
set_tests_properties(cli_json_bad_mode PROPERTIES WILL_FAIL TRUE)
