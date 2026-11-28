if(CONFIG_ZMKX)
  zephyr_library_named(zmkx_sofle)
  # drivers/behavior.h and dt-bindings/zmk live in the app include tree.
  # That path is private to the app target, so this library needs it too.
  zephyr_include_directories(
    include
    ${APPLICATION_SOURCE_DIR}/include
  )
  zephyr_library_sources(
    src/sofle_state.c
    src/sofle_meta.c
    src/sofle_turn.c
    src/sofle_macro.c
    src/sofle_oled.c
  )

  if(CONFIG_ZMK_STUDIO_RPC)
    zephyr_library_sources(src/sofle_subsystem.c)
    # Generated headers are <proto/zmk/sofle.pb.h> under the build directory.
    zephyr_include_directories(${CMAKE_BINARY_DIR})

    if(DEFINED ZEPHYR_ZMK_STUDIO_MESSAGES_MODULE_DIR)
      set(_zmkx_msgs "${ZEPHYR_ZMK_STUDIO_MESSAGES_MODULE_DIR}")
    else()
      get_filename_component(_zmkx_msgs "${ZEPHYR_BASE}/../modules/msgs/zmk-studio-messages" ABSOLUTE)
    endif()

    # Patch before zmk/app/CMakeLists.txt runs nanopb_generate_cpp on studio.proto.
    execute_process(
      COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/patch_studio.py
              --messages ${_zmkx_msgs}
              --source ${CMAKE_CURRENT_LIST_DIR}/proto
      RESULT_VARIABLE _zmkx_patch
    )
    if(NOT _zmkx_patch EQUAL 0)
      message(FATAL_ERROR "zmkX failed to patch zmk-studio-messages")
    endif()

    # nanopb_generate_cpp is an add_custom_command, so the .pb.c does not exist
    # at configure time. The app lists studio.proto explicitly and does not
    # emit sofle.pb.c for the import. Generate that file once the app has
    # included nanopb, at the end of zmk/app/CMakeLists.txt.
    function(zmkx_generate_sofle_pb msgs)
      list(APPEND CMAKE_MODULE_PATH ${ZEPHYR_BASE}/modules/nanopb)
      include(nanopb)
      set(NANOPB_GENERATE_CPP_STANDALONE OFF)
      nanopb_generate_cpp(sofle_srcs sofle_hdrs RELPATH "${msgs}"
        "${msgs}/proto/zmk/sofle.proto")
      target_sources(zmkx_sofle PRIVATE ${sofle_srcs} ${sofle_hdrs})
    endfunction()

    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL zmkx_generate_sofle_pb "${_zmkx_msgs}")
  endif()
endif()
