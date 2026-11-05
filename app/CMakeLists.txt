set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Network Svg)

qt_add_executable(resin_slicer WIN32
  main.cpp
  AppState.cpp
  Scene.cpp
  ProjectFile.cpp
  Viewport.cpp
  LayerView.cpp
  SlicePage.cpp
  PrinterDialog.cpp
  MainWindow.cpp
  ShortcutsDialog.cpp
  ViewCube.cpp
  QuickActions.cpp
  El3d5Client.cpp
  SendDialog.cpp
  ScaleXCore.cpp
  ScaleXClient.cpp
  ScaleXSendWindow.cpp
)
target_link_libraries(resin_slicer PRIVATE rs_core Qt6::Core Qt6::Gui Qt6::Widgets Qt6::OpenGLWidgets Qt6::Network Qt6::Svg)

# The printer list is data: ship the printer files next to the executable (the app reads "<exe folder>/printers").
add_custom_command(TARGET resin_slicer POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/printers" "$<TARGET_FILE_DIR:resin_slicer>/printers"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/supports" "$<TARGET_FILE_DIR:resin_slicer>/supports"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/lang" "$<TARGET_FILE_DIR:resin_slicer>/lang"
  COMMENT "Copying printer and support files")

# Version shown in "About": the project version plus the short commit the build was made from (if git is available).
execute_process(COMMAND git -C "${CMAKE_SOURCE_DIR}" rev-parse --short HEAD
                OUTPUT_VARIABLE RS_GIT_REV OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT RS_GIT_REV)
  set(RS_GIT_REV "unknown")
endif()
target_compile_definitions(resin_slicer PRIVATE RS_VERSION="${PROJECT_VERSION}" RS_GIT_REV="${RS_GIT_REV}")

# Console front end for the network driver (scripting, tests against the simulator).
qt_add_executable(rs_send send_cli.cpp El3d5Client.cpp)
target_link_libraries(rs_send PRIVATE Qt6::Core Qt6::Network)

# Copy the Qt runtime next to the executable so it starts from the build folder.
find_program(WINDEPLOYQT windeployqt HINTS "${Qt6_DIR}/../../../bin")
if(WIN32 AND WINDEPLOYQT)
  add_custom_command(TARGET resin_slicer POST_BUILD
    COMMAND "${WINDEPLOYQT}" --no-translations --no-system-d3d-compiler --no-opengl-sw
            "$<TARGET_FILE:resin_slicer>"
    COMMENT "Deploying Qt runtime")
endif()
