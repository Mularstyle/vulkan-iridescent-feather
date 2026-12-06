cmake_minimum_required(VERSION 3.25)
project(VulkanIridescentFeather VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
include(CTest)
option(FEATHER_GPU_TESTS "Enable desktop/Vulkan integration tests" OFF)
find_package(Vulkan 1.3 REQUIRED)
include(cmake/Dependencies.cmake)

add_library(feather-numerics src/core/numeric.cpp src/core/spectral.cpp src/core/thinfilm.cpp
  src/core/brdf.cpp src/core/scene.cpp src/core/pfm.cpp src/core/sample_basis.cpp)
target_include_directories(feather-numerics PUBLIC src)
add_executable(feather-data tools/data_main.cpp)
target_link_libraries(feather-data PRIVATE feather-numerics)
add_executable(feather-reference tools/reference_main.cpp)
target_link_libraries(feather-reference PRIVATE feather-numerics)
add_executable(feather-compare tools/compare_main.cpp)
target_link_libraries(feather-compare PRIVATE feather-numerics)
# GLSL -> SPIR-V at build time; embedded into the viewer as uint32 arrays (glslc -mfmt=num).
find_program(FEATHER_GLSLC NAMES glslc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)
set(FEATHER_SHADER_OUT ${CMAKE_CURRENT_BINARY_DIR}/shaders)
set(FEATHER_SHADER_INCS)
foreach(shader fullscreen.vert feather.frag)
  set(out ${FEATHER_SHADER_OUT}/${shader}.inc)
  add_custom_command(OUTPUT ${out}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${FEATHER_SHADER_OUT}
    COMMAND ${FEATHER_GLSLC} --target-env=vulkan1.3 -O -Werror -mfmt=num -o ${out} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}
    COMMENT "glslc ${shader}" VERBATIM)
  list(APPEND FEATHER_SHADER_INCS ${out})
endforeach()
add_custom_target(feather-shaders DEPENDS ${FEATHER_SHADER_INCS})
add_executable(feather-viewer src/app/main.cpp src/app/options.cpp src/renderer/viewer.cpp src/renderer/feather_pass.cpp)
add_dependencies(feather-viewer feather-shaders)
target_include_directories(feather-viewer PRIVATE src ${FEATHER_SHADER_OUT})
target_compile_definitions(feather-viewer PRIVATE FEATHER_BUILD_TYPE="$<CONFIG>")
target_link_libraries(feather-viewer PRIVATE feather-numerics glfw vk-bootstrap::vk-bootstrap Vulkan::Vulkan)
foreach(target feather-numerics feather-data feather-reference feather-compare feather-viewer)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endforeach()

if(BUILD_TESTING)
  add_executable(feather-core-tests tests/core_tests.cpp src/app/options.cpp)
  target_link_libraries(feather-core-tests PRIVATE feather-numerics)
  add_test(NAME core COMMAND feather-core-tests)
  set_tests_properties(core PROPERTIES LABELS cpu TIMEOUT 10)
  add_executable(feather-brdf-tests tests/brdf_tests.cpp)
  target_link_libraries(feather-brdf-tests PRIVATE feather-numerics)
  if(MSVC)
    target_compile_options(feather-brdf-tests PRIVATE /W4 /permissive-)
  endif()
  add_test(NAME brdf COMMAND feather-brdf-tests)
  set_tests_properties(brdf PROPERTIES LABELS cpu TIMEOUT 60)
  add_test(NAME reference_smoke COMMAND feather-reference --out ${CMAKE_CURRENT_BINARY_DIR}/Testing/reference/smoke.pfm
    --width 64 --height 36 --threads 2)
  set_tests_properties(reference_smoke PROPERTIES LABELS cpu TIMEOUT 30)
  add_test(NAME export_basis COMMAND ${CMAKE_COMMAND} -DREFERENCE=$<TARGET_FILE:feather-reference>
    -DOUT=${CMAKE_CURRENT_BINARY_DIR}/Testing/export/basis.json -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/export_basis.cmake)
  set_tests_properties(export_basis PROPERTIES LABELS cpu TIMEOUT 60)
  add_test(NAME generator COMMAND ${CMAKE_COMMAND}
    -DGENERATOR=$<TARGET_FILE:feather-data> -DOUT=${CMAKE_CURRENT_BINARY_DIR}/Testing/generated
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/generator_smoke.cmake)
  set_tests_properties(generator PROPERTIES LABELS cpu TIMEOUT 15)
  if(WIN32)
    find_program(FEATHER_POWERSHELL NAMES pwsh powershell REQUIRED)
    add_test(NAME environment_without_flip COMMAND ${FEATHER_POWERSHELL} -NoProfile -NonInteractive
      -File ${CMAKE_CURRENT_SOURCE_DIR}/tests/environment_smoke.ps1
      -Source ${CMAKE_CURRENT_SOURCE_DIR}/scripts/Enter-DevEnvironment.ps1
      -OutputRoot ${CMAKE_CURRENT_BINARY_DIR}/Testing/environment)
    set_tests_properties(environment_without_flip PROPERTIES LABELS cpu TIMEOUT 30)
  endif()
  if(FEATHER_GPU_TESTS)
    add_test(NAME viewer_smoke COMMAND feather-viewer --frames 90 --exercise-window --validation)
    set_tests_properties(viewer_smoke PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 30)
    add_test(NAME viewer_bad_gpu COMMAND feather-viewer --frames 1 --gpu-name definitely-not-a-real-gpu)
    set_tests_properties(viewer_bad_gpu PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 15 WILL_FAIL TRUE)
    add_test(NAME gpu_cpu_parity COMMAND ${CMAKE_COMMAND}
      -DVIEWER=$<TARGET_FILE:feather-viewer> -DREFERENCE=$<TARGET_FILE:feather-reference>
      -DCOMPARE=$<TARGET_FILE:feather-compare> -DOUT=${CMAKE_CURRENT_BINARY_DIR}/Testing/gpu_parity
      -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/gpu_parity.cmake)
    set_tests_properties(gpu_cpu_parity PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 120)
  endif()
endif()
