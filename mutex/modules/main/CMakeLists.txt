add_executable(mutex
    src/main.cpp
    src/audio_player.cpp
    src/node_impl.cpp
    src/mutex_loader.cpp
    src/mutex_node_factory.cpp
)
target_link_libraries(mutex PRIVATE finger keyBoard echo camera)
