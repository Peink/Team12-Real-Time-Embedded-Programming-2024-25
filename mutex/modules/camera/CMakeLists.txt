add_library(camera SHARED
    src/camera.cpp
    src/data_camera_impl.cpp
    src/shm.cpp
    src/zmq_publisher.cpp
)
# The factory also includes the public camera, OpenCV and ZeroMQ types.
target_include_directories(camera PUBLIC ${OpenCV_INCLUDE_DIRS} "${CPPZMQ_INCLUDE_DIR}")
target_link_libraries(camera PUBLIC device_headers PkgConfig::ZMQ ${OpenCV_LIBS} PRIVATE rt)
