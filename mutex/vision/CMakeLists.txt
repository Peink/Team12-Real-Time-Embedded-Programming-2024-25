# Enabled explicitly. The lock and the original Qt viewer have no dependency
# on these binaries, the ONNX files or the face modules.
find_package(OpenCV 4.5.4 REQUIRED COMPONENTS core imgproc imgcodecs objdetect dnn)
option(TEAM12_FACE_VIEW "Build the standalone local Qt 5.15 face preview" ON)
option(TEAM12_FETCH_MODELS "Download pinned test weights from OpenCV Zoo" OFF)
set(TEAM12_MODEL_DIR "${CMAKE_CURRENT_BINARY_DIR}/models" CACHE PATH "Private local ONNX directory")
add_library(face_pipeline STATIC vision.cpp live.cpp)
target_include_directories(face_pipeline PUBLIC ${OpenCV_INCLUDE_DIRS})
target_link_libraries(face_pipeline PUBLIC ${OpenCV_LIBS})
add_executable(team12_face_verify offline.cpp)
target_link_libraries(team12_face_verify PRIVATE face_pipeline)

if(TEAM12_FACE_VIEW)
    find_package(Threads REQUIRED)
    find_package(Qt5 5.15 REQUIRED COMPONENTS Widgets)
    if(NOT TARGET PkgConfig::ZMQ)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(ZMQ REQUIRED IMPORTED_TARGET libzmq)
    endif()
    find_path(CPPZMQ_INCLUDE_DIR zmq.hpp)
    if(NOT CPPZMQ_INCLUDE_DIR)
        message(FATAL_ERROR "Missing cppzmq headers")
    endif()
    add_executable(team12_face_view view.cpp)
    target_link_libraries(team12_face_view PRIVATE face_pipeline Qt5::Widgets
                          Threads::Threads PkgConfig::ZMQ)
    target_include_directories(team12_face_view PRIVATE
        "${PROJECT_SOURCE_DIR}/modules/camera" "${CPPZMQ_INCLUDE_DIR}")
endif()

function(resolve_weight path revision digest result)
    get_filename_component(name "${path}" NAME)
    set(local "${TEAM12_MODEL_DIR}/${name}")
    if(TEAM12_FETCH_MODELS AND NOT EXISTS "${local}")
        file(MAKE_DIRECTORY "${TEAM12_MODEL_DIR}")
        file(DOWNLOAD
             "https://media.githubusercontent.com/media/opencv/opencv_zoo/${revision}/${path}"
             "${local}.part" TLS_VERIFY ON TIMEOUT 120
             EXPECTED_HASH "SHA256=${digest}")
        file(RENAME "${local}.part" "${local}")
    endif()
    if(EXISTS "${local}")
        file(SHA256 "${local}" actual)
        if(NOT actual STREQUAL digest)
            message(FATAL_ERROR "Unexpected checksum for ${name}")
        endif()
        set(${result} "${local}" PARENT_SCOPE)
    endif()
endfunction()

# FaceDetectorYN switched output names in OpenCV 4.8.
if(OpenCV_VERSION VERSION_LESS "4.8")
    resolve_weight("models/face_detection_yunet/face_detection_yunet_2022mar.onnx"
        "7e062e54cf5410c09b795ff71b4a255e58498c79"
        "50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7" yunet)
else()
    resolve_weight("models/face_detection_yunet/face_detection_yunet_2023mar.onnx"
        "779ffc85a86986d8e23d1d442e316d07825f230e"
        "8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4" yunet)
endif()
resolve_weight("models/face_recognition_sface/face_recognition_sface_2021dec.onnx"
        "7e062e54cf5410c09b795ff71b4a255e58498c79"
        "0ba9fbfa01b5270c96627c4ef784da859931e02f04419c829e83484087c34e79" sface)

if(BUILD_TESTING)
    add_executable(face_session_test session_test.cpp)
    add_test(NAME face_session COMMAND face_session_test)
    add_executable(face_quality_test quality_test.cpp)
    target_link_libraries(face_quality_test PRIVATE face_pipeline)
    add_test(NAME face_quality COMMAND face_quality_test)
    if(sface)
        add_test(NAME face_live_features COMMAND face_quality_test "${sface}")
        set_tests_properties(face_live_features PROPERTIES TIMEOUT 30)
    endif()
    if(yunet AND TEAM12_FACE_VIEW)
        add_test(NAME face_view COMMAND team12_face_view "${yunet}" --self-test)
        set_tests_properties(face_view PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
    add_executable(face_scoring_test scoring_test.cpp)
    add_test(NAME face_scoring COMMAND face_scoring_test)
    add_executable(face_model_test model_test.cpp)
    target_link_libraries(face_model_test PRIVATE face_pipeline)
    if(yunet AND sface)
        add_test(NAME face_models COMMAND face_model_test "${yunet}" "${sface}")
        set_tests_properties(face_models PROPERTIES TIMEOUT 90)
        add_test(NAME face_cli COMMAND ${CMAKE_COMMAND}
            "-DCLI=$<TARGET_FILE:team12_face_verify>"
            "-DYUNET=${yunet}" "-DSFACE=${sface}" -P
            "${CMAKE_CURRENT_SOURCE_DIR}/cli_test.cmake")
        if(TEAM12_FACE_VIEW)
            add_test(NAME face_live_cli COMMAND ${CMAKE_COMMAND}
                "-DVIEW=$<TARGET_FILE:team12_face_view>"
                "-DYUNET=${yunet}" "-DSFACE=${sface}" -P
                "${CMAKE_CURRENT_SOURCE_DIR}/live_cli_test.cmake")
            set_tests_properties(face_live_cli PROPERTIES TIMEOUT 45
                ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        endif()
    else()
        message(STATUS "Face model tests require both pinned weights in TEAM12_MODEL_DIR")
    endif()
endif()
