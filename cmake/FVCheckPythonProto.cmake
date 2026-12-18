# Fails when the committed Python protobuf code is out of date with the .proto
# (ctest python.proto_current). Script mode:
#
#   cmake -DPROTOC=<protoc> -DPROTO_DIR=<import dir> -DPROTO=<file.proto>
#         -DPB2=<committed _pb2.py> -DWORK_DIR=<scratch dir>
#         -P FVCheckPythonProto.cmake
#
# Runs the build's protoc (any version) and compares only the serialized
# file descriptor embedded in the code (AddSerializedFile(b'...')): that is
# the .proto's content and does not depend on the protoc version, unlike the
# rest of the file. python/tools/generate_proto.py regenerates the committed
# file with its pinned protoc.

foreach(_var PROTOC PROTO_DIR PROTO PB2 WORK_DIR)
  if(NOT DEFINED ${_var})
    message(FATAL_ERROR "FVCheckPythonProto: ${_var} is not set")
  endif()
endforeach()

# The serialized descriptor of a generated _pb2.py, as written in the source.
function(_fv_serialized_descriptor file out_var)
  file(READ "${file}" _text)
  set(_start_marker "AddSerializedFile(b'")
  string(FIND "${_text}" "${_start_marker}" _start)
  if(_start EQUAL -1)
    message(FATAL_ERROR "FVCheckPythonProto: no AddSerializedFile(b'...') in ${file}")
  endif()
  string(LENGTH "${_start_marker}" _len)
  math(EXPR _start "${_start} + ${_len}")
  string(SUBSTRING "${_text}" ${_start} -1 _rest)
  string(FIND "${_rest}" "')" _end)
  if(_end EQUAL -1)
    message(FATAL_ERROR "FVCheckPythonProto: unterminated AddSerializedFile in ${file}")
  endif()
  string(SUBSTRING "${_rest}" 0 ${_end} _blob)
  set(${out_var} "${_blob}" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
execute_process(
  COMMAND "${PROTOC}" "-I${PROTO_DIR}" "--python_out=${WORK_DIR}" "${PROTO}"
  RESULT_VARIABLE _rc
  ERROR_VARIABLE _err)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "FVCheckPythonProto: protoc failed (${_rc}): ${_err}")
endif()

file(RELATIVE_PATH _rel "${PROTO_DIR}" "${PROTO}")
string(REGEX REPLACE "\\.proto$" "_pb2.py" _rel "${_rel}")

_fv_serialized_descriptor("${WORK_DIR}/${_rel}" _expected)
_fv_serialized_descriptor("${PB2}" _committed)

if(NOT "${_expected}" STREQUAL "${_committed}")
  message(FATAL_ERROR
    "${PB2}\n"
    "is out of date with ${PROTO}.\n"
    "Regenerate it with: python python/tools/generate_proto.py")
endif()
message(STATUS "${PB2} matches ${PROTO}")
