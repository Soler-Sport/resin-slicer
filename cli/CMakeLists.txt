add_executable(rs_cli main.cpp)
target_link_libraries(rs_cli PRIVATE rs_core)

# The printer list is data: ship the printer files next to the executable.
add_custom_command(TARGET rs_cli POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/printers" "$<TARGET_FILE_DIR:rs_cli>/printers"
  COMMENT "Copying printer files")
install(DIRECTORY "${CMAKE_SOURCE_DIR}/data/printers" DESTINATION bin)
