add_library(device_headers INTERFACE)
target_include_directories(device_headers INTERFACE "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(device_headers INTERFACE Threads::Threads)

add_library(serial SHARED serial/serialInterface.cpp serial/serialTermios.cpp)
target_link_libraries(serial PUBLIC device_headers)

add_library(finger SHARED finger/data_finger_impl.cpp finger/fingerlib/finger.cpp)
target_link_libraries(finger PUBLIC device_headers PRIVATE serial)

add_library(echo SHARED echo/data_echo_impl.cpp)
target_link_libraries(echo PUBLIC device_headers PkgConfig::GPIOD)

add_library(keyBoard SHARED keyBoard/data_keyboard_impl.cpp
            keyBoard/keypad_state.cpp keyBoard/pin_store.cpp)
target_link_libraries(keyBoard PUBLIC device_headers PkgConfig::GPIOD)

add_subdirectory(camera)
add_subdirectory(main)

# Keep private libraries next to each other, outside the system library path.
set(module_dir "${CMAKE_INSTALL_LIBDIR}/team12-mutex")
set_target_properties(finger PROPERTIES INSTALL_RPATH "$ORIGIN")
file(RELATIVE_PATH module_path "${CMAKE_INSTALL_FULL_BINDIR}"
     "${CMAKE_INSTALL_FULL_LIBDIR}/team12-mutex")
set_target_properties(mutex PROPERTIES INSTALL_RPATH "$ORIGIN/${module_path}")
install(TARGETS mutex RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(TARGETS serial finger echo keyBoard camera LIBRARY DESTINATION "${module_dir}")
