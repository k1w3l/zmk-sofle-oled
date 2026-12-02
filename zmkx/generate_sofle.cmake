# Included at the end of the top-level CMakeLists, after nanopb_generate_cpp.
# `include` is a builtin, so this still runs when a function defined in the
# module file is not visible in that directory.
if(NOT PROTOBUF_PROTOC_EXECUTABLE)
  message(FATAL_ERROR "zmkX: protoc was not found by nanopb")
endif()
if(NOT ZMKX_MSGS_DIR OR NOT ZMKX_SUBSYSTEM_SRC)
  message(FATAL_ERROR "zmkX: generate_sofle.cmake ran without its paths")
endif()

set(proto "${ZMKX_MSGS_DIR}/proto/zmk/sofle.proto")
set(options "${ZMKX_MSGS_DIR}/proto/zmk/sofle.options")
if(NOT EXISTS "${proto}" OR NOT EXISTS "${options}")
  message(FATAL_ERROR "zmkX: ${proto} was not patched into zmk-studio-messages")
endif()

set(out_dir "${CMAKE_BINARY_DIR}/proto/zmk")
set(src "${out_dir}/sofle.pb.c")
set(hdr "${out_dir}/sofle.pb.h")
set(gen "${CMAKE_BINARY_DIR}/nanopb/generator")
file(MAKE_DIRECTORY "${out_dir}")

add_custom_command(
  OUTPUT "${src}" "${hdr}"
  COMMAND "${PROTOBUF_PROTOC_EXECUTABLE}"
  ARGS -I${ZMKX_MSGS_DIR}
       -I${gen}
       -I${gen}/proto
       -I${CMAKE_BINARY_DIR}
       --plugin=protoc-gen-nanopb=${gen}/protoc-gen-nanopb
       --nanopb_opt=-I${ZMKX_MSGS_DIR}
       --nanopb_out=${CMAKE_BINARY_DIR}
       "${proto}"
  DEPENDS "${proto}" "${options}"
          "${gen}/nanopb_generator.py"
          "${gen}/proto/nanopb_pb2.py"
  COMMENT "Running nanopb on sofle.proto"
  VERBATIM
)
# This file runs in the app directory, but zmkx_sofle lives in the module's
# directory. Source properties are per directory, so set them where the target is.
set_source_files_properties("${src}" "${hdr}" DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TARGET_DIRECTORY zmkx_sofle PROPERTIES GENERATED TRUE)
set_source_files_properties("${ZMKX_SUBSYSTEM_SRC}" TARGET_DIRECTORY zmkx_sofle PROPERTIES OBJECT_DEPENDS "${hdr}")
add_custom_target(zmkx_sofle_pb DEPENDS "${src}" "${hdr}")
add_dependencies(zmkx_sofle zmkx_sofle_pb)
target_sources(zmkx_sofle PRIVATE "${src}" "${hdr}")
