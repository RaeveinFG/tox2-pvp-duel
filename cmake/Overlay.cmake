include_guard(GLOBAL)

include("${CMAKE_SOURCE_DIR}/cmake/ui_font.cmake")

# Dear ImGui comes from a pinned submodule and is built from its core files plus the Vulkan backend
# and, on Windows, the Win32 backend or, on macOS, the Cocoa bridge (no demo window). Vulkan entry
# points resolve through volk, so the backend must not include <vulkan/vulkan.h> prototypes. Nothing
# is fetched or generated at configure time.
function(tox2_overlay_add_imgui)
  if(NOT EXISTS ${CMAKE_SOURCE_DIR}/externals/imgui/LICENSE.txt)
    message(FATAL_ERROR
      "TOX2: externals/imgui is missing or empty. Run: git submodule update --init")
  endif()

  set(imgui_dir ${CMAKE_SOURCE_DIR}/externals/imgui)
  add_library(imgui STATIC
    ${imgui_dir}/imgui.cpp
    ${imgui_dir}/imgui_draw.cpp
    ${imgui_dir}/imgui_tables.cpp
    ${imgui_dir}/imgui_widgets.cpp
    ${imgui_dir}/backends/imgui_impl_vulkan.cpp)
  target_include_directories(imgui SYSTEM PUBLIC ${imgui_dir} ${imgui_dir}/backends)
  target_compile_definitions(imgui PUBLIC
    IMGUI_IMPL_VULKAN_USE_VOLK
    IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
  target_compile_options(imgui PRIVATE ${TOX2_ARCH_FLAGS})
  target_link_libraries(imgui PUBLIC volk)
  if(WIN32)
    target_sources(imgui PRIVATE ${imgui_dir}/backends/imgui_impl_win32.cpp)
    # The game window has no IME and the overlay takes no gamepad input.
    target_compile_definitions(imgui PUBLIC
      IMGUI_IMPL_WIN32_DISABLE_GAMEPAD
      IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS)
    target_link_libraries(imgui PRIVATE dwmapi gdi32)
  elseif(APPLE)
    # imgui_impl_osx.mm is not a source of its own: the bridge includes it to reach the backend's static
    # event handler. The backend needs ARC, and it links GameController unconditionally.
    target_sources(imgui PRIVATE ${CMAKE_SOURCE_DIR}/runtime/src/overlay/imgui_osx_bridge.mm)
    set_source_files_properties(${CMAKE_SOURCE_DIR}/runtime/src/overlay/imgui_osx_bridge.mm
      PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    target_link_libraries(imgui PUBLIC "-framework Cocoa" "-framework GameController")
  endif()
endfunction()

# The number that stands for the sources of this build (tools/source_number.py), as a source of `target`. The script runs
# at every build and leaves its file alone when no source changed.
function(tox2_overlay_add_source_number target)
  find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
  set(number_file "${CMAKE_BINARY_DIR}/source_number/source_number.cpp")
  set(arguments --out "${number_file}")
  if(NOT TOX2_PPU_GENERATED_DIR STREQUAL "")
    cmake_path(ABSOLUTE_PATH TOX2_PPU_GENERATED_DIR BASE_DIRECTORY "${CMAKE_SOURCE_DIR}"
               OUTPUT_VARIABLE generated_dir)
    list(APPEND arguments --generated "${generated_dir}")
  endif()
  add_custom_target(${target}_source_number
    COMMAND ${Python3_EXECUTABLE} -B "${CMAKE_SOURCE_DIR}/tools/source_number.py" ${arguments}
    BYPRODUCTS "${number_file}"
    COMMENT "Checking the number of the sources"
    VERBATIM)
  target_sources(${target} PRIVATE "${number_file}")
  add_dependencies(${target} ${target}_source_number)
endfunction()

# The overlay libraries. Call after tox2_render_add(), which defines volk and tox2_render and enables
# testing. tox2_render stays free of ImGui; only this library links it.
function(tox2_overlay_add)
  tox2_overlay_add_imgui()

  add_library(tox2_overlay STATIC
    runtime/src/overlay/arte_names.cpp
    runtime/src/overlay/chase_mark.cpp
    runtime/src/overlay/debug_overlay.cpp
    runtime/src/overlay/game_look.cpp
    runtime/src/overlay/local_vs_model.cpp
    runtime/src/overlay/local_vs_screen.cpp
    runtime/src/overlay/name_entry.cpp
    runtime/src/overlay/online_identity.cpp
    runtime/src/overlay/online_lobby.cpp
    runtime/src/overlay/online_menu.cpp
    runtime/src/overlay/online_screens.cpp
    runtime/src/overlay/overlay_model.cpp
    runtime/src/overlay/overlay_panels.cpp
    runtime/src/overlay/overlay_sources.cpp
    runtime/src/overlay/save_dialog_overlay.cpp
    runtime/src/overlay/start_screen.cpp
    runtime/src/overlay/tc_counter.cpp
    runtime/src/overlay/training_page.cpp
    runtime/src/overlay/training_panels.cpp
    runtime/src/overlay/training_screens.cpp
    runtime/src/overlay/ui_font.cpp
    runtime/src/pvp_menu/pvp_menu.cpp)
  if(WIN32)
    target_sources(tox2_overlay PRIVATE runtime/src/overlay/overlay_platform_win32.cpp)
  elseif(APPLE)
    target_sources(tox2_overlay PRIVATE runtime/src/overlay/overlay_platform_macos.mm)
    target_link_libraries(tox2_overlay PRIVATE "-framework Cocoa")
  endif()
  tox2_overlay_add_source_number(tox2_overlay)
  target_compile_options(tox2_overlay PRIVATE ${TOX2_ARCH_FLAGS} -Wall -Wextra)
  target_include_directories(tox2_overlay PUBLIC ${CMAKE_SOURCE_DIR}/runtime/src)
  target_link_libraries(tox2_overlay PUBLIC imgui tox2_render)

  # Needs no GPU for the model tests; the Vulkan parts skip without a device.
  add_executable(tox2_overlay_tests runtime/tests/overlay_test.cpp)
  target_compile_options(tox2_overlay_tests PRIVATE ${TOX2_ARCH_FLAGS} -Wall -Wextra)
  target_link_libraries(tox2_overlay_tests PRIVATE tox2_overlay)

  add_test(NAME overlay_core COMMAND tox2_overlay_tests)
  set_tests_properties(overlay_core PROPERTIES
    PASS_REGULAR_EXPRESSION "overlay tests: [0-9]+ passed, 0 failed")

  # The Local VS select's logic only: no ImGui, no GPU, no game.
  add_executable(tox2_local_vs_tests runtime/tests/local_vs_test.cpp runtime/src/overlay/local_vs_model.cpp
    runtime/src/core/chase_look.cpp)
  target_compile_options(tox2_local_vs_tests PRIVATE ${TOX2_ARCH_FLAGS} -Wall -Wextra)
  target_include_directories(tox2_local_vs_tests PRIVATE ${CMAKE_SOURCE_DIR}/runtime/src)
  # The release of the game (core/region.h), without linking the core.
  set(core_definitions $<TARGET_PROPERTY:tox2_runtime_core,INTERFACE_COMPILE_DEFINITIONS>)
  target_compile_definitions(tox2_local_vs_tests PRIVATE ${core_definitions})
  add_test(NAME local_vs COMMAND tox2_local_vs_tests)
  set_tests_properties(local_vs PROPERTIES PASS_REGULAR_EXPRESSION "local vs tests: [0-9]+ passed, 0 failed")

  # Two online lobbies against each other, without a network.
  add_executable(tox2_online_lobby_tests runtime/tests/online_lobby_test.cpp runtime/src/overlay/online_lobby.cpp
    runtime/src/overlay/local_vs_model.cpp runtime/src/core/packed_bytes.cpp)
  target_link_libraries(tox2_online_lobby_tests PRIVATE zlibstatic)
  target_compile_options(tox2_online_lobby_tests PRIVATE ${TOX2_ARCH_FLAGS} -Wall -Wextra)
  target_include_directories(tox2_online_lobby_tests PRIVATE ${CMAKE_SOURCE_DIR}/runtime/src)
  target_compile_definitions(tox2_online_lobby_tests PRIVATE ${core_definitions})
  add_test(NAME online_lobby COMMAND tox2_online_lobby_tests)
  set_tests_properties(online_lobby PROPERTIES
    PASS_REGULAR_EXPRESSION "online lobby tests: [0-9]+ passed, 0 failed")

  add_executable(tox2_online_menu_tests runtime/tests/online_menu_test.cpp runtime/src/overlay/online_menu.cpp
    runtime/src/overlay/name_entry.cpp)
  target_link_libraries(tox2_online_menu_tests PRIVATE tox2_runtime_core)
  target_compile_options(tox2_online_menu_tests PRIVATE ${TOX2_ARCH_FLAGS} -Wall -Wextra)
  target_include_directories(tox2_online_menu_tests PRIVATE ${CMAKE_SOURCE_DIR}/runtime/src)
  add_test(NAME online_menu COMMAND tox2_online_menu_tests)
  set_tests_properties(online_menu PROPERTIES
    PASS_REGULAR_EXPRESSION "online menu tests: [0-9]+ passed, 0 failed")

  # The training settings and their page, without drawing.
  add_executable(tox2_training_tests runtime/tests/training_test.cpp runtime/src/overlay/training_page.cpp)
  target_link_libraries(tox2_training_tests PRIVATE tox2_runtime_core)
  target_compile_options(tox2_training_tests PRIVATE ${TOX2_ARCH_FLAGS} -Wall -Wextra)
  target_include_directories(tox2_training_tests PRIVATE ${CMAKE_SOURCE_DIR}/runtime/src)
  add_test(NAME training COMMAND tox2_training_tests)
  set_tests_properties(training PROPERTIES PASS_REGULAR_EXPRESSION "training tests: [0-9]+ passed, 0 failed")

  # The TC gauge of a guest fighter and its display, without the game and a GPU.
  add_executable(tox2_tc_counter_tests runtime/tests/tc_counter_test.cpp)
  target_compile_options(tox2_tc_counter_tests PRIVATE ${TOX2_ARCH_FLAGS} -Wall -Wextra)
  target_link_libraries(tox2_tc_counter_tests PRIVATE tox2_overlay)
  add_test(NAME tc_counter COMMAND tox2_tc_counter_tests)
  set_tests_properties(tc_counter PROPERTIES PASS_REGULAR_EXPRESSION "tc counter tests: [0-9]+ passed, 0 failed")

  # The Versus pages in the game's look, with made-up pieces: no GPU, none of the game's files.
  add_executable(tox2_game_look_tests runtime/tests/game_look_test.cpp)
  target_compile_options(tox2_game_look_tests PRIVATE ${TOX2_ARCH_FLAGS} -Wall -Wextra)
  target_link_libraries(tox2_game_look_tests PRIVATE tox2_overlay)
  add_test(NAME game_look COMMAND tox2_game_look_tests)
  set_tests_properties(game_look PROPERTIES PASS_REGULAR_EXPRESSION "game look tests: [0-9]+ passed, 0 failed")

  # Paints the Versus pages in the game's look into a picture, without a GPU. It needs the game's files of the player's
  # own install, so it is no test: tox2_menu_preview <usrdir> <page> <picture.png> [width height].
  add_executable(tox2_menu_preview EXCLUDE_FROM_ALL runtime/tests/menu_preview.cpp)
  target_compile_options(tox2_menu_preview PRIVATE ${TOX2_ARCH_FLAGS} -Wall -Wextra)
  target_link_libraries(tox2_menu_preview PRIVATE tox2_overlay)

  # Fallback font of the save dialog, copied next to the executables.
  tox2_ui_fonts_add()
endfunction()
