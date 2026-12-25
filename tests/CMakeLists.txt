add_executable(reflet_cli_tests test_cli.cpp)
target_link_libraries(reflet_cli_tests PRIVATE reflet_cli_base)
target_compile_definitions(reflet_cli_tests PRIVATE
  REFLET_CLI_BIN_PATH="$<TARGET_FILE:reflet>"
)

if(MSVC)
  target_compile_options(reflet_cli_tests PRIVATE /W4 /EHsc /utf-8)
else()
  target_compile_options(reflet_cli_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_test(NAME reflet_cli_tests COMMAND reflet_cli_tests)
