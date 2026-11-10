add_library(rs_core STATIC
  src/mesh.cpp
  src/primitives.cpp
  src/mesh_io.cpp
  src/inflate.cpp
  src/mesh_io_3mf.cpp
  src/slicer.cpp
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
  src/meshcut.cpp
  src/boolean.cpp
)
target_include_directories(rs_core PUBLIC include)
target_link_libraries(rs_core PUBLIC Threads::Threads)
