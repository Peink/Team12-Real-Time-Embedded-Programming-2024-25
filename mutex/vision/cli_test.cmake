# Synthetic PGM and missing samples must never be counted as identity matches.
string(REPEAT "0 " 4096 pixels)
file(WRITE "blank.pgm" "P2\n64 64\n255\n${pixels}\n")
file(WRITE "pairs.tsv" "label\tleft\tright\nsame\tblank.pgm\tblank.pgm\n"
                      "different\tmissing.pgm\tblank.pgm\n")
execute_process(COMMAND "${CLI}" evaluate "${YUNET}" "${SFACE}" 0.5 pairs.tsv
                RESULT_VARIABLE rc OUTPUT_VARIABLE output)
if(NOT rc EQUAL 3 OR NOT output MATCHES "pairs=2 scored=0" OR
   NOT output MATCHES "acquisition_failure count=2 denominator=2" OR
   NOT output MATCHES "false_accept count=0 denominator=0 rate=NA")
    message(FATAL_ERROR "Invalid acquisition accounting: ${rc} ${output}")
endif()
execute_process(COMMAND "${CLI}" compare "${YUNET}" "${SFACE}" nan blank.pgm blank.pgm
                RESULT_VARIABLE rc ERROR_QUIET)
if(NOT rc EQUAL 2)
    message(FATAL_ERROR "Non-finite threshold accepted")
endif()
execute_process(COMMAND "${CLI}" calibrate "${YUNET}" "${SFACE}" pairs.tsv
                RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_QUIET)
if(NOT rc EQUAL 3 OR NOT output MATCHES "same_acquisition_failure count=1 denominator=1")
    message(FATAL_ERROR "Calibration must report insufficient scored pairs")
endif()
execute_process(COMMAND "${CLI}" evaluate-quality "${YUNET}" "${SFACE}" 0.5 pairs.tsv
                RESULT_VARIABLE rc OUTPUT_VARIABLE output)
if(NOT rc EQUAL 3 OR NOT output MATCHES "pairs=2 scored=0")
    message(FATAL_ERROR "Unusable samples passed quality screening")
endif()
