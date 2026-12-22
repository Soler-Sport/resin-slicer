add_executable(rs_tests test_core.cpp)
target_link_libraries(rs_tests PRIVATE rs_core)
target_include_directories(rs_tests PRIVATE ${CMAKE_SOURCE_DIR}/core/src)
if(RS_WITH_OCCT AND OpenCASCADE_FOUND)  # the STEP test writes its own file with OpenCASCADE
  target_include_directories(rs_tests PRIVATE ${OpenCASCADE_INCLUDE_DIR})
  target_link_libraries(rs_tests PRIVATE TKDESTEP TKPrim TKXSBase TKBRep TKernel)
endif()
# The native-slicer sample used for byte-level regression lives next to the Python tools.
target_compile_definitions(rs_tests PRIVATE RS_SAMPLE_DIR="${CMAKE_SOURCE_DIR}/.." RS_DATA_DIR="${CMAKE_SOURCE_DIR}/data")
# Slice files that printed right on the printer (tests/data/golden/README.md): the format tests compare with them.
target_compile_definitions(rs_tests PRIVATE RS_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/golden")
# One binary, several ctest entries (parallel under ctest -j); rs_tests_groups fails if a group is missing or empty.
set(RS_TEST_GROUPS supports mesh slicing io)
foreach(g ${RS_TEST_GROUPS})
  add_test(NAME rs_tests_${g} COMMAND rs_tests ${g})
endforeach()
add_test(NAME rs_tests_groups COMMAND rs_tests --covers ${RS_TEST_GROUPS})

# Олежка must stay as close to people as it is: its matched F1 (rs_cli lysgate) on Lychee projects kept out of the
# training. Runs when the build is configured with -DRS_LYS_EVAL=<list of .lys, one a line> (the projects are not in
# the repository). The floor: 0.705 measured on build_m/lys_eval_test_2026.txt with the model as shipped, less a margin.
# (That model was trained on those projects too, as the learned presets before it: a guard, not a fair score.)
set(RS_LYS_EVAL "" CACHE FILEPATH "Lychee projects kept out of the training of Олежка, one path a line")
set(RS_OLEG_MIN_F1 0.68 CACHE STRING "the least matched F1 of Олежка on RS_LYS_EVAL")
if(RS_LYS_EVAL)
  add_test(NAME oleg_metric COMMAND rs_cli lysgate ${RS_LYS_EVAL} oleg ${RS_OLEG_MIN_F1})
  set_tests_properties(oleg_metric PROPERTIES TIMEOUT 1800)
endif()

# Timing of the heavy stages on a large model, run by hand (not part of the tests).
add_executable(rs_bench bench.cpp)
target_link_libraries(rs_bench PRIVATE rs_core)

# The scene model of the GUI (selection, undo, gizmo transformations) is tested without any widgets.
if(RS_BUILD_APP)
  find_package(Qt6 COMPONENTS Core QUIET)
  if(Qt6_FOUND)
    add_executable(rs_scene_tests test_scene.cpp ${CMAKE_SOURCE_DIR}/app/Scene.cpp ${CMAKE_SOURCE_DIR}/app/ProjectFile.cpp)
    set_target_properties(rs_scene_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(rs_scene_tests PRIVATE rs_core Qt6::Core)
    target_include_directories(rs_scene_tests PRIVATE ${CMAKE_SOURCE_DIR}/app)
    target_compile_definitions(rs_scene_tests PRIVATE RS_DATA_DIR="${CMAKE_SOURCE_DIR}/data")
    add_test(NAME rs_scene_tests COMMAND rs_scene_tests)

    # printer files, print profiles and user printers, on temporary folders (never the user's real settings)
    add_executable(rs_state_tests test_state.cpp ${CMAKE_SOURCE_DIR}/app/AppState.cpp ${CMAKE_SOURCE_DIR}/app/ScaleXCore.cpp)
    target_link_libraries(rs_state_tests PRIVATE rs_core Qt6::Core)
    target_include_directories(rs_state_tests PRIVATE ${CMAKE_SOURCE_DIR}/app)
    target_compile_definitions(rs_state_tests PRIVATE RS_DATA_DIR="${CMAKE_SOURCE_DIR}/data")
    add_test(NAME rs_state_tests COMMAND rs_state_tests)

    # the rules of sending to ScaleX LAN Manager (printer states, names, warehouse composition, temp folder) and the
    # talk with ChituManager
    find_package(Qt6 COMPONENTS Network QUIET)
    add_executable(rs_scalex_tests test_scalex.cpp ${CMAKE_SOURCE_DIR}/app/ScaleXCore.cpp ${CMAKE_SOURCE_DIR}/app/ChituLink.cpp)
    target_link_libraries(rs_scalex_tests PRIVATE Qt6::Core Qt6::Network)
    target_include_directories(rs_scalex_tests PRIVATE ${CMAKE_SOURCE_DIR}/app)
    target_compile_definitions(rs_scalex_tests PRIVATE RS_DATA_DIR="${CMAKE_SOURCE_DIR}/data")
    add_test(NAME rs_scalex_tests COMMAND rs_scalex_tests)

    # what counts as an update: version order, the GitLab releases answer and the nightly manifest
    add_executable(rs_update_tests test_update.cpp ${CMAKE_SOURCE_DIR}/app/UpdateCore.cpp)
    target_link_libraries(rs_update_tests PRIVATE Qt6::Core)
    target_include_directories(rs_update_tests PRIVATE ${CMAKE_SOURCE_DIR}/app)
    target_compile_definitions(rs_update_tests PRIVATE RS_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
    add_test(NAME rs_update_tests COMMAND rs_update_tests)

    # the interface texts: the same keys in every language, every key of the code there, none unused
    add_executable(rs_lang_tests test_lang.cpp)
    target_link_libraries(rs_lang_tests PRIVATE Qt6::Core)
    target_include_directories(rs_lang_tests PRIVATE ${CMAKE_SOURCE_DIR}/app)
    target_compile_definitions(rs_lang_tests PRIVATE RS_DATA_DIR="${CMAKE_SOURCE_DIR}/data" RS_APP_DIR="${CMAKE_SOURCE_DIR}/app")
    add_test(NAME rs_lang_tests COMMAND rs_lang_tests)

    # input helpers of the GUI on real widgets, drawn off-screen
    find_package(Qt6 COMPONENTS Widgets QUIET)
    add_executable(rs_widget_tests test_widgets.cpp ${CMAKE_SOURCE_DIR}/app/QuickActions.cpp
                   ${CMAKE_SOURCE_DIR}/app/ParamHint.cpp ${CMAKE_SOURCE_DIR}/app/SupportDiagram.cpp)
    set_target_properties(rs_widget_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(rs_widget_tests PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
    target_include_directories(rs_widget_tests PRIVATE ${CMAKE_SOURCE_DIR}/app)
    target_compile_definitions(rs_widget_tests PRIVATE RS_DATA_DIR="${CMAKE_SOURCE_DIR}/data")
    add_test(NAME rs_widget_tests COMMAND rs_widget_tests)
    # the off-screen platform is not deployed next to the exe: take it from the Qt installation
    get_filename_component(RS_QT_PLATFORMS "${Qt6_DIR}/../../../plugins/platforms" ABSOLUTE)
    set_tests_properties(rs_widget_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM_PLUGIN_PATH=${RS_QT_PLATFORMS}" TIMEOUT 60)
  endif()
endif()
