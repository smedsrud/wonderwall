# Runs PROGRAM and passes only if it is stopped before it exits normally:
# the hardened standard library ends it on an out-of-range access.
execute_process(COMMAND "${PROGRAM}" RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(result STREQUAL "0")
    message(FATAL_ERROR "not stopped: ${out}${err}")
endif()
message(STATUS "stopped as it should be (${result})")
