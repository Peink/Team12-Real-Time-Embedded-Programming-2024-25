add_library(camera SHARED
    src/camera.cpp
    src/data_camera_impl.cpp
    src/shm.cpp
    src/zmq_publisher.cpp
)
target_include_directories(camera PRIVATE ${OpenCV_INCLUDE_DIRS} "${CPPZMQ_INCLUDE_DIR}")
target_link_libraries(camera PUBLIC device_headers PRIVATE PkgConfig::ZMQ ${OpenCV_LIBS} rt)
