# Each case must fail before a network socket or camera subscriber is created.
string(REPEAT "0 " 4096 pixels)
file(WRITE "live-blank.pgm" "P2\n64 64\n255\n${pixels}\n")
function(expect_invalid expected)
    execute_process(COMMAND "${VIEW}" "${YUNET}" --verify "${SFACE}"
                    live-blank.pgm ${ARGN}
                    RESULT_VARIABLE rc ERROR_VARIABLE err TIMEOUT 8)
    if(NOT "${rc}" STREQUAL "2" OR NOT err MATCHES "${expected}")
        message(FATAL_ERROR "Unexpected live validation response (${rc}) ${err}")
    endif()
endfunction()
foreach(bad IN ITEMS nan inf -1 0 1.01 0.5x)
    expect_invalid("Usage" "${bad}")
endforeach()
foreach(bad IN ITEMS -1 0 301 60s)
    expect_invalid("Usage" 0.5 --session-seconds "${bad}")
endforeach()
expect_invalid("Reference rejected: no face" 0.5)
expect_invalid("Reference rejected: no face" 1 --session-seconds 300)
