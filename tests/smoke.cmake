# Renders an internal page with no network and checks that a PNG came out.
# Run by ctest: cmake -DEXE=<minibrowser> -DOUT=<png> -DPAGE=<url> -P smoke.cmake
file(REMOVE "${OUT}")
execute_process(COMMAND "${EXE}" --screenshot "${OUT}" "${PAGE}"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output TIMEOUT 60)
message("${output}")
if(NOT result EQUAL 0)
  message(FATAL_ERROR "minibrowser exited with ${result}")
endif()
if(NOT EXISTS "${OUT}")
  message(FATAL_ERROR "no screenshot was written")
endif()
file(SIZE "${OUT}" size)
if(size LESS 1000)
  message(FATAL_ERROR "the screenshot is only ${size} bytes")
endif()
