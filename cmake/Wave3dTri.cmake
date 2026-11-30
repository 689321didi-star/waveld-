add_library(wave3d_solver STATIC
    src/solver/z_slab_session.cu src/solver/elastic_propagator.cu src/solver/cpml.cu
    src/solver/free_surface.cu src/solver/fill.cu src/solver/forward_session.cpp src/solver/checkpoint.cpp src/solver/rtm.cu src/solver/surface_traction.cu)
target_include_directories(wave3d_solver PUBLIC include)
target_link_libraries(wave3d_solver PUBLIC CUDA::cudart)
target_compile_features(wave3d_solver PUBLIC cxx_std_17)
set_target_properties(wave3d_solver PROPERTIES CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED YES
    CUDA_RUNTIME_LIBRARY Shared)
add_library(wave3d_tri STATIC src/solver/tri_imaging.cu src/solver/tri_session.cpp)
target_link_libraries(wave3d_tri PUBLIC wave3d_solver)
set_target_properties(wave3d_tri PROPERTIES CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED YES
    CUDA_RUNTIME_LIBRARY Shared)
add_library(wave3d_tri_io STATIC src/tri/record_input.cpp src/tri/experiment_results.cpp
    src/workbench/model.cpp src/workbench/native_record.cpp src/workbench/record.cpp
    src/workbench/segy_output_task.cpp)
target_include_directories(wave3d_tri_io PUBLIC src)
target_link_libraries(wave3d_tri_io PUBLIC wave3d_tri)
add_executable(tri_m2_experiment src/tri/experiment_main.cpp src/tri/experiment_config.cpp
    src/tri/file_provenance.cpp)
target_link_libraries(tri_m2_experiment PRIVATE wave3d_tri_io)
file(GLOB_RECURSE tri_m2_revision_files CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/wave3d/*.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/solver/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/tri/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/*.hpp")
list(APPEND tri_m2_revision_files "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
    "${CMAKE_CURRENT_LIST_FILE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/model.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/native_record.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/record.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/segy_output_task.cpp")
list(SORT tri_m2_revision_files)
set(tri_m2_revision_input "")
foreach(input IN LISTS tri_m2_revision_files)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    file(SHA256 "${input}" input_hash)
    file(RELATIVE_PATH relative_input "${CMAKE_CURRENT_SOURCE_DIR}" "${input}")
    string(APPEND tri_m2_revision_input "${relative_input} ${input_hash}\n")
endforeach()
string(SHA256 tri_m2_revision "${tri_m2_revision_input}")
string(REPLACE ";" "," tri_m2_cuda_architectures "${CMAKE_CUDA_ARCHITECTURES}")
target_compile_definitions(tri_m2_experiment PRIVATE
    TRI_M2_SOURCE_REVISION="${tri_m2_revision}"
    TRI_M2_BUILD_CONFIGURATION="$<CONFIG>"
    TRI_M2_CUDA_ARCHITECTURES="${tri_m2_cuda_architectures}")
if(MSVC)
    foreach(target IN ITEMS wave3d_tri wave3d_tri_io tri_m2_experiment)
        target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
        target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endforeach()
endif()
option(WAVE3D_SOLVER_RESOURCE_REPORT "Print CUDA solver register/stack resource diagnostics" OFF)
if(WAVE3D_SOLVER_RESOURCE_REPORT)
    target_compile_options(wave3d_solver PRIVATE $<$<COMPILE_LANGUAGE:CUDA>:--ptxas-options=-v>)
endif()

if(WIN32)
    find_file(WAVE3D_CUDART_DLL NAMES cudart64_12.dll
        PATHS "${CUDAToolkit_BIN_DIR}" NO_DEFAULT_PATH REQUIRED)
endif()
function(wave3d_copy_cudart target)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}"
            "$<TARGET_FILE_DIR:${target}>" VERBATIM)
    endif()
endfunction()
wave3d_copy_cudart(tri_m2_experiment)

if(BUILD_TESTING)
    add_executable(tri_m2_session_test tests/tri_m2_session_test.cpp)
    target_link_libraries(tri_m2_session_test PRIVATE wave3d_tri_io)
    if(MSVC)
        target_compile_options(tri_m2_session_test PRIVATE /utf-8)
        target_compile_definitions(tri_m2_session_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    wave3d_copy_cudart(tri_m2_session_test)
    add_test(NAME tri_m2_session COMMAND tri_m2_session_test)
    set_tests_properties(tri_m2_session PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME tri_m2_workflow COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/tri_m2_workflow_test.py"
            $<TARGET_FILE:tri_m2_experiment> $<TARGET_FILE:tri_m2_session_test>)
        set_tests_properties(tri_m2_workflow PROPERTIES TIMEOUT 240 RUN_SERIAL TRUE)
    endif()
endif()
