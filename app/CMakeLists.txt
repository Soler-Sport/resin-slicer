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
  SliceFileView.cpp
  PrinterDialog.cpp
  MainWindow.cpp
  MainWindowSupports.cpp
  ShortcutsDialog.cpp
  ViewCube.cpp
  SupportDiagram.cpp
  ParamHint.cpp
  QuickActions.cpp
  El3d5Client.cpp
  SendDialog.cpp
  ScaleXCore.cpp
  ScaleXClient.cpp
  ScaleXSendWindow.cpp
  ChituLink.cpp
  SetupWizard.cpp
  UpdateCore.cpp
  Updater.cpp
)
# the icon (app/resin_slicer.svg is its drawing; the .ico holds it pixel-drawn at 16-256 px)
if(WIN32)
  target_sources(resin_slicer PRIVATE resin_slicer.rc)
endif()
target_link_libraries(resin_slicer PRIVATE rs_core Qt6::Core Qt6::Gui Qt6::Widgets Qt6::OpenGLWidgets Qt6::Network Qt6::Svg)

# The page of the print manager inside the program: Edge WebView2, a part of Windows (app/webview2 is Microsoft's SDK
# 1.0.4402.50: the header and the loader that finds it), elsewhere Qt WebEngine.
if(WIN32)
  target_sources(resin_slicer PRIVATE WebPaneWin.cpp)
  target_link_libraries(resin_slicer PRIVATE shlwapi)
  add_custom_command(TARGET resin_slicer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/webview2/WebView2Loader.dll" "$<TARGET_FILE_DIR:resin_slicer>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/webview2/LICENSE.txt" "$<TARGET_FILE_DIR:resin_slicer>/WebView2Loader.license.txt")
else()
  find_package(Qt6 REQUIRED COMPONENTS WebEngineWidgets)
  target_sources(resin_slicer PRIVATE WebPaneQt.cpp)
  target_link_libraries(resin_slicer PRIVATE Qt6::WebEngineWidgets)
endif()

# Printers, supports and translations are data: ship them next to the executable (the app reads
# "<exe folder>/printers" etc.). A separate target that runs on every build, so an edit of a data file alone
# (a new translation) reaches the exe without relinking it.
add_custom_target(resin_slicer_data ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/printers" "$<TARGET_FILE_DIR:resin_slicer>/printers"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/supports" "$<TARGET_FILE_DIR:resin_slicer>/supports"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/lang" "$<TARGET_FILE_DIR:resin_slicer>/lang"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/lychee" "$<TARGET_FILE_DIR:resin_slicer>/lychee"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/feedback" "$<TARGET_FILE_DIR:resin_slicer>/feedback"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/fonts" "$<TARGET_FILE_DIR:resin_slicer>/fonts"
  COMMENT "Copying printer, support, language, font and feedback files")
add_dependencies(resin_slicer_data resin_slicer)

# Version shown in "About": the project version plus the short commit the build was made from (if git is available).
execute_process(COMMAND git -C "${CMAKE_SOURCE_DIR}" rev-parse --short HEAD
                OUTPUT_VARIABLE RS_GIT_REV OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT RS_GIT_REV)
  set(RS_GIT_REV "unknown")
endif()
# The commit date of the build (ISO 8601, as "date" in the nightly manifests): the nightly channel offers only
# later builds (app/UpdateCore.h).
execute_process(COMMAND git -C "${CMAKE_SOURCE_DIR}" show -s --format=%cI HEAD
                OUTPUT_VARIABLE RS_GIT_DATE OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
target_compile_definitions(resin_slicer PRIVATE RS_VERSION="${PROJECT_VERSION}" RS_GIT_REV="${RS_GIT_REV}"
                                                RS_GIT_DATE="${RS_GIT_DATE}")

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
