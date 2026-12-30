# Unit, integration, property, adversarial and end-to-end tests.
#
# Every executable is registered as its own CTest test, so a failure names the suite
# that failed instead of collapsing into one aggregate result. The sanitizer and
# warnings policies applied to the library are applied to every test target as well.

add_library(resource_envelope_testkit STATIC support/main.cpp)
target_include_directories(resource_envelope_testkit PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(resource_envelope_testkit PUBLIC resource_envelope)
resource_envelope_apply_warnings(resource_envelope_testkit)
if(MSVC)
  # Iterator debugging stays on in the Debug build, so the Debug validation is genuinely
  # stronger than the Release validation. Only the debug runtime supports
  # _ITERATOR_DEBUG_LEVEL=2: Release, RelWithDebInfo and MinSizeRel use the release runtime,
  # where the Standard Library refuses that combination (C1189). The configuration is
  # selected per build, so a multi-configuration generator gets it right as well.
  target_compile_definitions(resource_envelope_testkit PUBLIC
    $<$<CONFIG:Debug>:_ITERATOR_DEBUG_LEVEL=2>)
endif()

set(RESOURCE_ENVELOPE_TEST_SOURCES
  core/test_quantity.cpp
  core/test_digest.cpp
  core/test_text.cpp
  core/test_time.cpp
  eval/test_evaluate.cpp
  integration/test_service_store.cpp
  adversarial/test_hostile_inputs.cpp
  property/test_canonical_invariants.cpp
  recovery/test_crash_recovery.cpp
  machine/test_state_machine.cpp
  binding/test_identity_binding.cpp
  cli/test_cli_end_to_end.cpp)

foreach(source ${RESOURCE_ENVELOPE_TEST_SOURCES})
  get_filename_component(name ${source} NAME_WE)
  get_filename_component(group ${source} DIRECTORY)
  set(target "re_test_${group}_${name}")
  add_executable(${target} ${source})
  target_link_libraries(${target} PRIVATE resource_envelope_testkit)
  resource_envelope_apply_warnings(${target})
  add_test(NAME ${group}.${name} COMMAND ${target})
  set_tests_properties(${group}.${name} PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endforeach()

# One program for each promise of the README.
foreach(subject IN ITEMS evaluation service store tool)
  set(target "test_contract_${subject}")
  add_executable(${target} contract/test_contract_${subject}.cpp)
  target_link_libraries(${target} PRIVATE resource_envelope_testkit)
  resource_envelope_apply_warnings(${target})
  add_test(NAME contract.${subject} COMMAND ${target})
  set_tests_properties(contract.${subject} PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endforeach()
if(TARGET test_contract_tool)
  target_compile_definitions(test_contract_tool PRIVATE RE_CLI_PATH="$<TARGET_FILE:resource-envelope>")
  add_dependencies(test_contract_tool resource-envelope)
endif()

# The command line suite drives the built tool as a child process, so it is told where that tool
# is. The path is a generator expression, so it always names the tool from the same build tree.
target_compile_definitions(re_test_cli_test_cli_end_to_end
  PRIVATE RE_CLI_PATH="$<TARGET_FILE:resource-envelope>")

