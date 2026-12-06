# GPU shader parity: the Vulkan float32 render must match the CPU double render at the SAME spectral grid,
# for both reflectance models (single Airy film and multilayer).
# Inputs: VIEWER, REFERENCE, COMPARE (executables), OUT (scratch directory).
file(REMOVE_RECURSE "${OUT}")
foreach(model airy multilayer)
  set(dir "${OUT}/${model}")
  execute_process(COMMAND "${VIEWER}" --benchmark "${dir}" --model ${model} --width 160 --height 90 --warmup 1 --frames 3
                  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  message("${out}")
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "Viewer benchmark (${model}) failed (${rc}): ${err}")
  endif()
  if(NOT out MATCHES "Validation errors: 0")
    message(FATAL_ERROR "Validation errors reported (${model})")
  endif()
  foreach(n 8 16 32 50)
    execute_process(COMMAND "${REFERENCE}" --model ${model} --samples ${n} --width 160 --height 90 --threads 2
                            --out "${dir}/cpu_n${n}.pfm"
                    RESULT_VARIABLE rc OUTPUT_QUIET)
    if(NOT rc EQUAL 0)
      message(FATAL_ERROR "CPU reference ${model} N=${n} failed")
    endif()
    execute_process(COMMAND "${COMPARE}" "${dir}/gpu_n${n}.pfm" "${dir}/cpu_n${n}.pfm" --max-rel-rmse 1e-4
                    RESULT_VARIABLE rc OUTPUT_VARIABLE cmp)
    message("${model} N=${n}: ${cmp}")
    if(NOT rc EQUAL 0)
      message(FATAL_ERROR "GPU and CPU differ (${model}) at N=${n}: ${cmp}")
    endif()
  endforeach()
endforeach()
