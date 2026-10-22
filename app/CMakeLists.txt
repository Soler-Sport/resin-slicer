set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Network)

qt_add_executable(resin_slicer WIN32
  main.cpp
  AppState.cpp
  Scene.cpp
  Viewport.cpp
  LayerView.cpp
  SlicePage.cpp
  PrinterDialog.cpp
  MainWindow.cpp
  El3d5Client.cpp
  SendDialog.cpp
)
target_link_libraries(resin_slicer PRIVATE rs_core Qt6::Core Qt6::Gui Qt6::Widgets Qt6::OpenGLWidgets Qt6::Network)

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
