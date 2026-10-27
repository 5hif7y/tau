file(GLOB tau_test_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/test_*.c)

find_package(Threads REQUIRED)
find_package(Python3 COMPONENTS Interpreter QUIET)

add_library(tau_test_support STATIC support/test_server.c support/test_fixture.c)
target_include_directories(tau_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(tau_test_support PUBLIC
	TAU_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
target_link_libraries(tau_test_support PUBLIC tau_core tau_warnings Threads::Threads)

foreach(source ${tau_test_sources})
	get_filename_component(test_name ${source} NAME_WE)
	add_executable(${test_name} ${source})
	target_link_libraries(${test_name} PRIVATE tau_core tau_test_support tau_warnings)
	add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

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
endif()

add_test(NAME cli_prompts COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_prompts.sh
	$<TARGET_FILE:tau>)

add_test(NAME cli_skills COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_skills.sh
	$<TARGET_FILE:tau>)

add_test(NAME cli_json_bad_mode COMMAND tau --mode nope hi)
set_tests_properties(cli_json_bad_mode PROPERTIES WILL_FAIL TRUE)
