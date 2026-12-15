fv_add_proto_library(fvproto
  PROTOS fvoyager/v1/fvoyager.proto
  IMPORT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
add_library(fv::proto ALIAS fvproto)
