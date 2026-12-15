# fv_add_proto_library(<target> PROTOS <file.proto>... [IMPORT_DIR <dir>])
#
# Generates C++ code with protoc and builds it into a static library.
# Written by hand instead of using protobuf_generate(), whose availability and
# signature differ between protobuf's own CMake config and CMake's FindProtobuf.

function(fv_add_proto_library target)
  cmake_parse_arguments(ARG "" "IMPORT_DIR" "PROTOS" ${ARGN})
  if(NOT ARG_IMPORT_DIR)
    set(ARG_IMPORT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  endif()

  set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
  file(MAKE_DIRECTORY "${out_dir}")

  set(generated)
  foreach(proto IN LISTS ARG_PROTOS)
    get_filename_component(proto_abs "${proto}" ABSOLUTE)
    file(RELATIVE_PATH proto_rel "${ARG_IMPORT_DIR}" "${proto_abs}")
    string(REGEX REPLACE "\\.proto$" "" stem "${proto_rel}")
    set(cc "${out_dir}/${stem}.pb.cc")
    set(h  "${out_dir}/${stem}.pb.h")
    add_custom_command(
      OUTPUT "${cc}" "${h}"
      COMMAND protobuf::protoc --cpp_out=${out_dir} -I${ARG_IMPORT_DIR} ${proto_abs}
      DEPENDS "${proto_abs}"
      COMMENT "protoc ${proto_rel}"
      VERBATIM)
    list(APPEND generated "${cc}" "${h}")
  endforeach()

  add_library(${target} STATIC ${generated})
  target_include_directories(${target} PUBLIC "${out_dir}")
  target_link_libraries(${target} PUBLIC fv::protobuf)
endfunction()
