add_executable(rs_tests test_core.cpp)
target_link_libraries(rs_tests PRIVATE rs_core)
target_include_directories(rs_tests PRIVATE ${CMAKE_SOURCE_DIR}/core/src)
# The native-slicer sample used for byte-level regression lives next to the Python tools.
target_compile_definitions(rs_tests PRIVATE RS_SAMPLE_DIR="${CMAKE_SOURCE_DIR}/..")
add_test(NAME rs_tests COMMAND rs_tests)
