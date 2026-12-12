foreach(required PLAYER FIRMWARE_DIR PRG_PATH EXPECTED_TEXT)
  if(NOT DEFINED ${required})
    message(FATAL_ERROR "desktop CLI regression is missing ${required}")
  endif()
endforeach()

execute_process(
  COMMAND "${PLAYER}" --firmware-dir "${FIRMWARE_DIR}" "${PRG_PATH}"
  RESULT_VARIABLE player_result
  OUTPUT_VARIABLE player_stdout
  ERROR_VARIABLE player_stderr
  TIMEOUT 15
)
if(NOT "${player_result}" MATCHES "^[0-9]+$")
  message(FATAL_ERROR
    "admiral64-play did not return a numeric exit status: ${player_result}")
endif()
if(player_result EQUAL 0)
  message(FATAL_ERROR "admiral64-play unexpectedly accepted the invalid input")
endif()
string(CONCAT player_output "${player_stdout}" "${player_stderr}")
string(FIND "${player_output}" "${EXPECTED_TEXT}" diagnostic_position)
if(diagnostic_position EQUAL -1)
  message(FATAL_ERROR
    "admiral64-play rejected input without '${EXPECTED_TEXT}': ${player_output}")
endif()
message(STATUS "admiral64-play emitted the expected refusal diagnostic")
