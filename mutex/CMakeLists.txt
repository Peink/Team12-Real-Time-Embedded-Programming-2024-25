cmake_minimum_required(VERSION 3.16)
project(mutex VERSION 4.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall)
endif()

option(BUILD_DEVICE "Build the Linux smart lock and its device modules" ON)
option(TEAM12_BUILD_VISION "Build the optional standalone OpenCV applications" OFF)
include(CTest)

if(TEAM12_BUILD_VISION)
    add_subdirectory(vision)
endif()

if(BUILD_DEVICE)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "The device needs Linux. Use -DBUILD_DEVICE=OFF for portable tests.")
    endif()
    include(GNUInstallDirs)
    find_package(Threads REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GPIOD REQUIRED IMPORTED_TARGET libgpiod)
    if(GPIOD_VERSION VERSION_LESS "1.0" OR NOT GPIOD_VERSION VERSION_LESS "2")
        message(FATAL_ERROR "Device backend requires libgpiod 1.x, found ${GPIOD_VERSION}. "
            "Use -DBUILD_DEVICE=OFF for portable tests and standalone vision.")
    endif()
    pkg_check_modules(ZMQ REQUIRED IMPORTED_TARGET libzmq)
    find_path(CPPZMQ_INCLUDE_DIR zmq.hpp HINTS ${ZMQ_INCLUDE_DIRS})
    if(NOT CPPZMQ_INCLUDE_DIR)
        message(FATAL_ERROR "Missing zmq.hpp. Install the cppzmq development headers.")
    endif()
    find_package(OpenCV 4 REQUIRED COMPONENTS core imgproc imgcodecs)
    add_subdirectory(modules)
endif()

if(BUILD_TESTING)
    find_package(Threads REQUIRED)
    add_executable(runtime_trace_test tests/runtime_trace_test.cpp)
    target_include_directories(runtime_trace_test PRIVATE include)
    target_link_libraries(runtime_trace_test PRIVATE Threads::Threads)
    add_test(NAME runtime_trace COMMAND runtime_trace_test)
    add_executable(statistics_test tests/statistics_test.cpp)
    target_include_directories(statistics_test PRIVATE bench)
    add_test(NAME statistics COMMAND statistics_test)
    add_executable(team12_replay_report bench/replay_report.cpp)
    add_test(NAME replay_report COMMAND team12_replay_report --self-test)
    add_executable(team12_trace_report bench/trace_report.cpp)
    add_test(NAME trace_report COMMAND team12_trace_report --self-test)

    add_executable(video_packet_test tests/video_packet_test.cpp)
    add_test(NAME video_packet COMMAND video_packet_test)

    add_executable(capture_timing_test tests/capture_timing_test.cpp)
    add_test(NAME capture_timing COMMAND capture_timing_test)

    add_executable(audio_queue_test tests/audio_queue_test.cpp)
    target_include_directories(audio_queue_test PRIVATE modules/main/src)
    add_test(NAME audio_queue COMMAND audio_queue_test)

    add_executable(dispatch_test tests/dispatch_test.cpp)
    target_include_directories(dispatch_test PRIVATE include)
    add_test(NAME dispatch COMMAND dispatch_test)

    add_executable(unlock_events_test tests/unlock_events_test.cpp)
    target_include_directories(unlock_events_test PRIVATE include modules/main/src)
    add_test(NAME unlock_events COMMAND unlock_events_test)
    set_tests_properties(unlock_events PROPERTIES TIMEOUT 5)

    # Portable targets never link a physical actuator. The driver test
    # substitutes the libgpiod C interface, including on a real Pi.
    foreach(check gpio_lock access_gpio access_loader)
        add_executable(${check}_test tests/${check}_test.cpp tests/fake_gpio/lock_fixture.cpp
                       modules/main/src/gpio_lock.cpp)
        target_include_directories(${check}_test PRIVATE tests/fake_gpio include modules/main/src)
        target_link_libraries(${check}_test PRIVATE Threads::Threads)
        add_test(NAME ${check} COMMAND ${check}_test)
        set_tests_properties(${check} PROPERTIES TIMEOUT 10)
    endforeach()
    target_sources(access_gpio_test PRIVATE modules/main/src/access_controller.cpp)
    target_compile_definitions(access_gpio_test PRIVATE TEAM12_GPIO_LOCK=1)
    target_sources(access_loader_test PRIVATE modules/main/src/access_controller.cpp
                   modules/main/src/mutex_loader.cpp)
    target_compile_definitions(access_loader_test PRIVATE TEAM12_GPIO_LOCK=1)

    add_executable(access_controller_test tests/access_controller_test.cpp
                   modules/main/src/access_controller.cpp)
    target_include_directories(access_controller_test PRIVATE include modules/main/src)
    target_link_libraries(access_controller_test PRIVATE Threads::Threads)
    add_test(NAME access_controller COMMAND access_controller_test)
    set_tests_properties(access_controller PROPERTIES TIMEOUT 10)

    add_executable(loader_test tests/loader_test.cpp modules/main/src/mutex_loader.cpp
                   modules/main/src/access_controller.cpp)
    target_include_directories(loader_test PRIVATE include modules/main/src)
    target_link_libraries(loader_test PRIVATE Threads::Threads)
    add_test(NAME loader_order COMMAND loader_test)
    set_tests_properties(loader_order PROPERTIES ENVIRONMENT
        "TEAM12_TIMING_CSV=;TEAM12_LOCK_MODE=off;TEAM12_ALERT_SOCKET=")

    add_executable(fingerprint_test tests/fingerprint_test.cpp)
    target_include_directories(fingerprint_test PRIVATE modules/finger)
    add_test(NAME fingerprint COMMAND fingerprint_test)

    add_executable(keypad_test tests/keypad_test.cpp modules/keyBoard/keypad_state.cpp)
    target_include_directories(keypad_test PRIVATE include)
    add_test(NAME keypad_state COMMAND keypad_test)

    add_executable(keypad_matrix_test tests/keypad_matrix_test.cpp)
    target_include_directories(keypad_matrix_test PRIVATE include)
    add_test(NAME keypad_matrix COMMAND keypad_matrix_test)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(team12_monitor bench/system_monitor.cpp)
        target_link_libraries(team12_monitor PRIVATE Threads::Threads)
        add_test(NAME system_monitor COMMAND team12_monitor self 2 100)
        set_tests_properties(system_monitor PROPERTIES PASS_REGULAR_EXPRESSION "process,")
        add_executable(pin_store_test tests/pin_store_test.cpp modules/keyBoard/pin_store.cpp)
        target_include_directories(pin_store_test PRIVATE include)
        target_link_options(pin_store_test PRIVATE
            -Wl,--wrap=write -Wl,--wrap=close -Wl,--wrap=fsync -Wl,--wrap=rename)
        add_test(NAME pin_store COMMAND pin_store_test)
    endif()

    if(BUILD_DEVICE)
        add_executable(serial_test tests/serial_test.cpp)
        target_link_libraries(serial_test PRIVATE serial)
        add_test(NAME serial_binary COMMAND serial_test)
        set_tests_properties(serial_binary PROPERTIES TIMEOUT 5)

        # Compile the adapters directly so the tests can replace hardware I/O
        # without adding test hooks to the shipping shared libraries.
        add_executable(keypad_adapter_test tests/keypad_adapter_test.cpp
            modules/keyBoard/data_keyboard_impl.cpp modules/keyBoard/keypad_state.cpp
            modules/keyBoard/pin_store.cpp)
        target_link_libraries(keypad_adapter_test PRIVATE device_headers PkgConfig::GPIOD)
        target_link_options(keypad_adapter_test PRIVATE -Wl,--wrap=gpiod_chip_open_by_name)
        add_test(NAME keypad_adapter COMMAND keypad_adapter_test)

        add_executable(keypad_scan_test tests/keypad_scan_test.cpp
            modules/keyBoard/data_keyboard_impl.cpp modules/keyBoard/keypad_state.cpp
            modules/keyBoard/pin_store.cpp)
        target_link_libraries(keypad_scan_test PRIVATE device_headers)
        target_include_directories(keypad_scan_test PRIVATE ${GPIOD_INCLUDE_DIRS})
        add_test(NAME keypad_scan COMMAND keypad_scan_test)

        add_executable(erase_warning_test tests/erase_warning_test.cpp
            modules/echo/data_echo_impl.cpp)
        target_link_libraries(erase_warning_test PRIVATE device_headers)
        target_include_directories(erase_warning_test PRIVATE ${GPIOD_INCLUDE_DIRS})
        add_test(NAME erase_warning COMMAND erase_warning_test)
        set_tests_properties(keypad_adapter keypad_scan erase_warning PROPERTIES TIMEOUT 10)

        add_executable(finger_runtime_test tests/finger_runtime_test.cpp
            modules/finger/data_finger_impl.cpp modules/finger/fingerlib/finger.cpp
            modules/serial/serialTermios.cpp modules/serial/serialInterface.cpp)
        target_link_libraries(finger_runtime_test PRIVATE device_headers)
        target_link_options(finger_runtime_test PRIVATE -Wl,--wrap=write)
        add_test(NAME finger_runtime COMMAND finger_runtime_test)
        set_tests_properties(finger_runtime PROPERTIES TIMEOUT 20)

        add_executable(camera_test tests/camera_test.cpp modules/camera/src/camera.cpp)
        target_link_libraries(camera_test PRIVATE device_headers ${OpenCV_LIBS})
        target_include_directories(camera_test PRIVATE ${OpenCV_INCLUDE_DIRS})
        target_link_options(camera_test PRIVATE -Wl,--wrap=open -Wl,--wrap=ioctl
            -Wl,--wrap=mmap -Wl,--wrap=munmap -Wl,--wrap=poll -Wl,--wrap=close)
        add_test(NAME camera_buffers COMMAND camera_test)
        set_tests_properties(camera_buffers PROPERTIES TIMEOUT 15)
        add_subdirectory(bench)
    endif()
endif()
