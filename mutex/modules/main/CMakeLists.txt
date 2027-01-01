add_executable(mutex
    src/main.cpp
    src/access_controller.cpp
    src/gpio_lock.cpp
    src/audio_player.cpp
    src/node_impl.cpp
    src/mutex_loader.cpp
    src/mutex_node_factory.cpp
)
target_compile_definitions(mutex PRIVATE TEAM12_GPIO_LOCK=1)
target_link_libraries(mutex PRIVATE finger keyBoard echo camera PkgConfig::GPIOD)
