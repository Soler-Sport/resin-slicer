add_library(rs_core STATIC
  src/mesh.cpp
  src/primitives.cpp
  src/mesh_io.cpp
  src/inflate.cpp
  src/mesh_io_3mf.cpp
  src/slicer.cpp
  src/orient.cpp
  src/raster.cpp
  src/vuf.cpp
  src/md5.cpp
  src/goo_writer.cpp
  src/goo_reader.cpp
  src/preview.cpp
  src/profile.cpp
  src/job.cpp
  src/crypto.cpp
  src/ctb.cpp
  src/json.cpp
  src/catalog.cpp
  src/supports.cpp
  src/chitubox_machines.cpp
  src/chitubox_project.cpp
  src/calibration.cpp
  src/lychee_project.cpp
  src/msgpack.cpp
  src/meshtools.cpp
  src/selfintersect.cpp
  src/meshcut.cpp
  src/boolean.cpp
  src/islands.cpp
)
target_include_directories(rs_core PUBLIC include)
target_link_libraries(rs_core PUBLIC Threads::Threads)

if(RS_WITH_OCCT AND OpenCASCADE_FOUND)
  message(STATUS "OpenCASCADE ${OpenCASCADE_VERSION}: STEP import on")
  target_sources(rs_core PRIVATE src/mesh_io_step.cpp)
  target_include_directories(rs_core PRIVATE ${OpenCASCADE_INCLUDE_DIR})
  target_link_libraries(rs_core PRIVATE TKDESTEP TKXSBase TKMesh TKBRep TKTopAlgo TKMath TKernel)
  target_compile_definitions(rs_core PUBLIC RS_WITH_OCCT)
  if(WIN32)
  # The DLLs the STEP reader loads (TKDESTEP pulls TKXCAF, which pulls the visualisation kits and their 3rdparty
  # DLLs, copied into the OCCT bin folder); next to the programs, so they run and package.ps1 packs them.
  set(RS_OCCT_DLLS TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo TKTopAlgo TKShHealing TKMesh TKPrim TKBO
      TKHLR TKXSBase TKDE TKDESTEP TKCDF TKLCAF TKCAF TKVCAF TKXCAF TKService TKV3d
      tbb12 jemalloc freetype FreeImage openvr_api avcodec-57 avformat-57 avutil-55 swscale-4)
  list(TRANSFORM RS_OCCT_DLLS PREPEND "${OpenCASCADE_BINARY_DIR}/")
  list(TRANSFORM RS_OCCT_DLLS APPEND ".dll")
  add_custom_command(TARGET rs_core POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/bin"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RS_OCCT_DLLS} "${CMAKE_BINARY_DIR}/bin")
  endif()
endif()
