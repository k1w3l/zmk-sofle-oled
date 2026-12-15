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
    src/sofle_tapdance.c
    src/sofle_oled.c
    src/sofle_light.c
  )

  # Animação importada (zmkx/oled_anims/<id>/). O nice_oled a desenha com
  # NICE_OLED_WIDGET_ANIMATION_PERIPHERAL_ZMKX (widgets/animation.c), que lê três
  # símbolos. Este bloco define-os. O .c inclui lvgl.h: compila nesta biblioteca.
  if(NOT "${CONFIG_ZMKX_OLED_ANIM}" STREQUAL "")
    string(TOLOWER "${CONFIG_ZMKX_OLED_ANIM}" _zmkx_anim_id)
    if(NOT _zmkx_anim_id MATCHES "^[a-z0-9_]+$")
      message(FATAL_ERROR "zmkX: CONFIG_ZMKX_OLED_ANIM='${CONFIG_ZMKX_OLED_ANIM}' tem de ser só [a-z0-9_]")
    endif()
    set(_zmkx_anim_dir "${CMAKE_CURRENT_LIST_DIR}/oled_anims/${_zmkx_anim_id}")
    if(NOT EXISTS "${_zmkx_anim_dir}/${_zmkx_anim_id}.c" OR NOT EXISTS "${_zmkx_anim_dir}/${_zmkx_anim_id}.h")
      message(FATAL_ERROR "zmkX: animação '${_zmkx_anim_id}' não existe em ${_zmkx_anim_dir}/ (importe com scripts/oled-anim.py ou corrija CONFIG_ZMKX_OLED_ANIM)")
    endif()
    string(TOUPPER "${_zmkx_anim_id}" _zmkx_anim_up)
    file(STRINGS "${_zmkx_anim_dir}/${_zmkx_anim_id}.h" _zmkx_anim_fps_line REGEX "ZMKX_OLED_${_zmkx_anim_up}_FPS")
    if("${_zmkx_anim_fps_line}" STREQUAL "")
      message(FATAL_ERROR "zmkX: ${_zmkx_anim_id}.h não define ZMKX_OLED_${_zmkx_anim_up}_FPS")
    endif()
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/zmkx_oled_custom.c" CONTENT "/* Gerado pelo CMake do zmkX (CONFIG_ZMKX_OLED_ANIM=@_zmkx_anim_id@). Não editar. */
#include <stdint.h>
#include \"@_zmkx_anim_dir@/@_zmkx_anim_id@.h\"

const lv_img_dsc_t **zmkx_oled_custom_imgs = zmkx_oled_@_zmkx_anim_id@_imgs;
const uint16_t zmkx_oled_custom_frames = ZMKX_OLED_@_zmkx_anim_up@_FRAMES;
/* ms = frames * 1000 / fps, fps do .h */
const uint32_t zmkx_oled_custom_ms = (uint32_t)ZMKX_OLED_@_zmkx_anim_up@_FRAMES * 1000U / ZMKX_OLED_@_zmkx_anim_up@_FPS;
")
    zephyr_library_sources("${_zmkx_anim_dir}/${_zmkx_anim_id}.c")
    zephyr_library_sources("${CMAKE_CURRENT_BINARY_DIR}/zmkx_oled_custom.c")
  endif()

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
