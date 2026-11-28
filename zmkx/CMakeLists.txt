if(CONFIG_ZMKX)
  zephyr_library_named(zmkx_sofle)
  zephyr_include_directories(include)
  zephyr_library_sources(
    src/sofle_state.c
    src/sofle_meta.c
    src/sofle_turn.c
    src/sofle_macro.c
    src/sofle_oled.c
  )

  if(CONFIG_ZMK_STUDIO_RPC)
    zephyr_library_sources(src/sofle_subsystem.c)
    zephyr_include_directories(${CMAKE_BINARY_DIR}/proto)

    if(DEFINED ZEPHYR_ZMK_STUDIO_MESSAGES_MODULE_DIR)
      set(_zmkx_msgs "${ZEPHYR_ZMK_STUDIO_MESSAGES_MODULE_DIR}")
    else()
      get_filename_component(_zmkx_msgs "${ZEPHYR_BASE}/../modules/msgs/zmk-studio-messages" ABSOLUTE)
    endif()

    execute_process(
      COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/patch_studio.py
              --messages ${_zmkx_msgs}
              --source ${CMAKE_CURRENT_LIST_DIR}/proto
      RESULT_VARIABLE _zmkx_patch
    )
    if(NOT _zmkx_patch EQUAL 0)
      message(FATAL_ERROR "zmkX failed to patch zmk-studio-messages")
    endif()

    function(zmkx_link_sofle_pb)
      set(_pb "${CMAKE_BINARY_DIR}/proto/zmk/sofle.pb.c")
      if(NOT EXISTS "${_pb}")
        message(FATAL_ERROR "zmkX: nanopb did not generate ${_pb}")
      endif()
      target_sources(zmkx_sofle PRIVATE "${_pb}")
    endfunction()

    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL zmkx_link_sofle_pb)
  endif()
endif()
