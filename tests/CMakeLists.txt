add_executable(rs_tests test_core.cpp)
target_link_libraries(rs_tests PRIVATE rs_core)
target_include_directories(rs_tests PRIVATE ${CMAKE_SOURCE_DIR}/core/src)
# The native-slicer sample used for byte-level regression lives next to the Python tools.
target_compile_definitions(rs_tests PRIVATE RS_SAMPLE_DIR="${CMAKE_SOURCE_DIR}/..")
add_test(NAME rs_tests COMMAND rs_tests)

# The scene model of the GUI (selection, undo, gizmo transformations) is tested without any widgets.
if(RS_BUILD_APP)
  find_package(Qt6 COMPONENTS Core QUIET)
  if(Qt6_FOUND)
    add_executable(rs_scene_tests test_scene.cpp ${CMAKE_SOURCE_DIR}/app/Scene.cpp)
    set_target_properties(rs_scene_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(rs_scene_tests PRIVATE rs_core Qt6::Core)
    target_include_directories(rs_scene_tests PRIVATE ${CMAKE_SOURCE_DIR}/app)
    add_test(NAME rs_scene_tests COMMAND rs_scene_tests)
  endif()
endif()
