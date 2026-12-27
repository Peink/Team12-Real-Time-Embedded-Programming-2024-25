# Compile this exact driver against a clean historical source tree and HEAD.
# Deliberately link no real GPIO functions into either executable.
set(TEAM12_BASELINE "" CACHE PATH "Path to the 4343b47 mutex source directory")
function(add_replay name root)
    add_executable(${name} EXCLUDE_FROM_ALL keypad_replay.cpp
        "${root}/modules/keyBoard/data_keyboard_impl.cpp"
        "${root}/modules/keyBoard/keypad_state.cpp"
        "${root}/modules/keyBoard/pin_store.cpp"
        "${root}/modules/echo/data_echo_impl.cpp")
    target_include_directories(${name} PRIVATE "${root}/include" ${GPIOD_INCLUDE_DIRS})
    target_link_libraries(${name} PRIVATE Threads::Threads)
endfunction()
add_replay(replay_after "${PROJECT_SOURCE_DIR}")
target_compile_definitions(replay_after PRIVATE TEAM12_HAS_STOP=1 TEAM12_WITH_TIMING=1)
set(TEAM12_V3 "" CACHE PATH "Path to the v3.0.0 mutex source directory")
if(TEAM12_V3)
    add_replay(replay_v3 "${TEAM12_V3}")
    target_compile_definitions(replay_v3 PRIVATE TEAM12_HAS_STOP=1)
endif()
if(TEAM12_BASELINE)
    add_replay(replay_before "${TEAM12_BASELINE}")
endif()
