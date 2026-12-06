# GPU shader parity: the Vulkan float32 render must match the CPU double render at the SAME spectral grid.
# Inputs: VIEWER, REFERENCE, COMPARE (executables), OUT (scratch directory).
file(REMOVE_RECURSE "${OUT}")
execute_process(COMMAND "${VIEWER}" --benchmark "${OUT}" --width 160 --height 90 --warmup 1 --frames 3
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
message("${out}")
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "Viewer benchmark failed (${rc}): ${err}")
endif()
if(NOT out MATCHES "Validation errors: 0")
  message(FATAL_ERROR "Validation errors reported")
endif()
foreach(n 8 16 32 50)
  execute_process(COMMAND "${REFERENCE}" --samples ${n} --width 160 --height 90 --threads 2 --out "${OUT}/cpu_n${n}.pfm"
                  RESULT_VARIABLE rc OUTPUT_QUIET)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "CPU reference N=${n} failed")
  endif()
  execute_process(COMMAND "${COMPARE}" "${OUT}/gpu_n${n}.pfm" "${OUT}/cpu_n${n}.pfm" --max-rel-rmse 1e-4
                  RESULT_VARIABLE rc OUTPUT_VARIABLE cmp)
  message("N=${n}: ${cmp}")
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "GPU and CPU differ at N=${n}: ${cmp}")
  endif()
endforeach()
