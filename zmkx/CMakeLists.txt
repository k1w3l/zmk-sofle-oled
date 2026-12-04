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
    src/sofle_light.c
  )

  # Idempotent fixes to zmk (zmkx/patches/*.patch). Runs on every configure, and
  # outside CONFIG_ZMK_STUDIO_RPC so both halves get them (the fire effect is in
  # rgb_underglow.c, which the right half also builds).
  get_filename_component(_zmk_root "${APPLICATION_SOURCE_DIR}/.." ABSOLUTE)
  # zmk-nice-oled is the nice_oled module (module.yml name "nice!oled", so Zephyr sets
  # ZEPHYR_NICE_OLED_MODULE_DIR). Its patches sit in patches/nice_oled/.
  if(DEFINED ZEPHYR_NICE_OLED_MODULE_DIR)
    set(_zmkx_nice_oled "${ZEPHYR_NICE_OLED_MODULE_DIR}")
  else()
    get_filename_component(_zmkx_nice_oled "${_zmk_root}/../zmk-nice-oled" ABSOLUTE)
  endif()
  execute_process(
    COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/apply_zmk_patches.py
            --zmk ${_zmk_root}
            --nice-oled ${_zmkx_nice_oled}
            --patches ${CMAKE_CURRENT_LIST_DIR}/patches
    RESULT_VARIABLE _zmkx_zmk_patch
  )
  if(NOT _zmkx_zmk_patch EQUAL 0)
    message(FATAL_ERROR "zmkX failed to apply its patches to zmk")
  endif()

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

    # nanopb_generate_cpp runs later in zmk/app/CMakeLists.txt and owns the
    # generator copy. Schedule sofle.pb.c after that, via include(): a function
    # defined here is not visible in the top-level directory at the end.
    set(ZMKX_MSGS_DIR "${_zmkx_msgs}" CACHE INTERNAL "zmk-studio-messages checkout")
    set(ZMKX_SUBSYSTEM_SRC "${CMAKE_CURRENT_LIST_DIR}/src/sofle_subsystem.c" CACHE INTERNAL "sofle RPC source")
    set(ZMKX_GENERATE_SOFLE "${CMAKE_CURRENT_LIST_DIR}/generate_sofle.cmake" CACHE INTERNAL "sofle.pb.c generator")
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL include "${ZMKX_GENERATE_SOFLE}")
  endif()
endif()
