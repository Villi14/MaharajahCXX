set(BINARY ${CMAKE_PROJECT_NAME})

file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS LIST_DIRECTORIES false *.cpp)

list(FILTER ENGINE_SOURCES EXCLUDE REGEX ".*/main\\.cpp$")

# Browser module (mah_wasm_*) for the web game, built by tools/build_wasm.sh.
# The engine reports errors without exceptions (parse_fen returns std::expected), so
# the module is built without exception support and with LTO.
# The search keeps a move list per ply on the stack (MaharajahC uses globals), which
# overflows Emscripten's default 64 KB stack; 1 MB covers max_ply plies with room.
# -msimd128 -msse2: Emscripten maps the SSE2 NNUE code onto wasm SIMD (551 kN/s vs 130
# scalar in Node, 2026-10-04); every current browser has it (Safari since 16.4).
# maharajah_engine_nosimd is the scalar build for the rest: the iPhone 6s stops at iOS 15,
# the oldest system the module has to start on (MIN_SAFARI_VERSION).
if(EMSCRIPTEN)
  set(MAHARAJAH_WASM_EXPORTS
    _mah_wasm_init _mah_wasm_set_position_fen _mah_wasm_apply_move _mah_wasm_game_status
    _mah_wasm_get_fen _mah_wasm_best_move_depth _mah_wasm_best_move_time
    _mah_wasm_set_difficulty_level _mah_wasm_analyze_time)
  list(JOIN MAHARAJAH_WASM_EXPORTS "," MAHARAJAH_WASM_EXPORTS)

  function(add_maharajah_wasm target)
    add_executable(${target} ${ENGINE_SOURCES})
    target_compile_options(${target} PRIVATE -flto ${ARGN})
    target_link_options(${target} PRIVATE
      -flto
      -sALLOW_MEMORY_GROWTH=1
      -sINITIAL_MEMORY=67108864
      -sSTACK_SIZE=1048576
      -sMODULARIZE=1
      -sEXPORT_ES6=1
      -sEXPORT_NAME=createMaharajahEngine
      -sENVIRONMENT=web,node
      -sNO_EXIT_RUNTIME=1
      "-sEXPORTED_FUNCTIONS=[${MAHARAJAH_WASM_EXPORTS}]"
      "-sEXPORTED_RUNTIME_METHODS=[cwrap]")
    set_target_properties(${target} PROPERTIES SUFFIX ".js")
  endfunction()

  add_maharajah_wasm(maharajah_engine -msimd128 -msse2)
  add_maharajah_wasm(maharajah_engine_nosimd)
  target_link_options(maharajah_engine_nosimd PRIVATE -sMIN_SAFARI_VERSION=150000)
  return()
endif()

find_package(Threads REQUIRED)

add_library(${BINARY}STATIC STATIC ${ENGINE_SOURCES})
target_link_libraries(${BINARY}STATIC PUBLIC Threads::Threads)

add_executable(${BINARY} main.cpp)
target_link_libraries(${BINARY} PRIVATE ${BINARY}STATIC)

# C interface (mah_*) for app integrations
option(MAHARAJAH_BUILD_FFI "Build the maharajah_ffi shared library" ON)
if(MAHARAJAH_BUILD_FFI)
  add_library(maharajah_ffi SHARED ${ENGINE_SOURCES})
  target_link_libraries(maharajah_ffi PRIVATE Threads::Threads)
  set_target_properties(maharajah_ffi PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  if(ANDROID)
    target_link_options(maharajah_ffi PRIVATE "-Wl,-z,max-page-size=16384")
  endif()
endif()
