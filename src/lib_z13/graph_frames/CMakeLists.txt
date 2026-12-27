project(graph_frames)

find_package(Eigen3 REQUIRED NO_MODULE)

z13_add_library(
  ${PROJECT_NAME} STATIC
  OPTIMIZE_IN_DEBUG
  SOURCES
  src/gravity_field.cpp
  PUBLIC
  Eigen3::Eigen
  PRIVATE
  zodiac13::components
)
