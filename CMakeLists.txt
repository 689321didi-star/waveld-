cmake_minimum_required(VERSION 3.20)
project(wave3d_v2 LANGUAGES C CXX)

# Select the GPU here: "5060" or "2080ti".
# A preset or -DWAVE3D_GPU=... takes precedence over this default.
if(NOT DEFINED WAVE3D_GPU)
    set(WAVE3D_GPU "5060")
endif()

option(WAVE3D_ENABLE_CUDA "Enable CUDA/OpenGL interoperability" ON)
option(WAVE3D_APP_FP32_PROPAGATION "Explicitly link the application to the experimental FP32 solver" OFF)
if(WAVE3D_ENABLE_CUDA)
    # GPU selection is authoritative, including when reconfiguring an old tree.
    if(WAVE3D_GPU STREQUAL "5060")
        set(CMAKE_CUDA_ARCHITECTURES 120 CACHE STRING "CUDA architecture selected by WAVE3D_GPU" FORCE)
    elseif(WAVE3D_GPU STREQUAL "2080ti")
        set(CMAKE_CUDA_ARCHITECTURES 75 CACHE STRING "CUDA architecture selected by WAVE3D_GPU" FORCE)
    else()
        message(FATAL_ERROR "WAVE3D_GPU must be 5060 or 2080ti; got '${WAVE3D_GPU}'")
    endif()
    message(STATUS "Wave3D GPU: ${WAVE3D_GPU}; CUDA architecture: ${CMAKE_CUDA_ARCHITECTURES}")
    enable_language(CUDA)
    find_package(CUDAToolkit 12.8 REQUIRED)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(BUILD_TESTING "Build local tests (requires the ignored tests directory)" OFF)
include(CTest)
option(WAVE3D_TRI_ONLY "Build headless TRI and its CUDA backend without workbench dependencies" OFF)
if(WAVE3D_TRI_ONLY)
    if(NOT WAVE3D_ENABLE_CUDA)
        message(FATAL_ERROR "WAVE3D_TRI_ONLY requires WAVE3D_ENABLE_CUDA=ON")
    endif()
    include(cmake/Wave3dTri.cmake)
    return()
endif()

set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
if(UNIX AND NOT APPLE)
    option(WAVE3D_USE_X11 "Build GLFW with X11 instead of Wayland" OFF)
    if(WAVE3D_USE_X11)
        set(GLFW_BUILD_X11 ON CACHE BOOL "" FORCE)
        set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
    else()
        set(GLFW_BUILD_X11 OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_WAYLAND ON CACHE BOOL "" FORCE)
    endif()
endif()
add_subdirectory(third_party/glfw)

find_package(OpenGL REQUIRED)
# Fixed, vendored sources; neither graphical build reads the reference projects.
add_library(wave3d_glew STATIC third_party/glew/src/glew.c)
target_include_directories(wave3d_glew SYSTEM PUBLIC third_party/glew/include)
target_compile_definitions(wave3d_glew PUBLIC GLEW_STATIC GLEW_NO_GLU)
target_link_libraries(wave3d_glew PUBLIC OpenGL::GL)
set_target_properties(wave3d_glew PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(wave3d_glm INTERFACE)
target_include_directories(wave3d_glm SYSTEM INTERFACE third_party/glm)
add_library(wave3d_graphics STATIC src/graphics/gl.cpp src/graphics/scalar_target.cpp)
target_include_directories(wave3d_graphics PUBLIC src include)
target_compile_definitions(wave3d_graphics PUBLIC GLFW_INCLUDE_NONE)
target_link_libraries(wave3d_graphics PUBLIC wave3d_glew wave3d_glm glfw OpenGL::GL)
target_compile_features(wave3d_graphics PUBLIC cxx_std_17)
if(UNIX AND NOT APPLE AND WAVE3D_USE_X11)
    find_package(X11 REQUIRED)
endif()

add_library(wave3d_ui_deps STATIC
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/imgui_impl_glfw.cpp
    third_party/imgui/imgui_impl_opengl3.cpp
    third_party/implot/implot.cpp
    third_party/implot/implot_items.cpp
)
target_include_directories(wave3d_ui_deps PUBLIC third_party/imgui third_party/implot)
target_link_libraries(wave3d_ui_deps PUBLIC glfw OpenGL::GL)
if(UNIX AND NOT APPLE AND WAVE3D_USE_X11)
    target_link_libraries(wave3d_ui_deps PUBLIC X11::X11)
elseif(UNIX AND NOT APPLE)
    target_compile_definitions(wave3d_ui_deps PRIVATE IMGUI_IMPL_GLFW_NO_X11)
endif()

# Pinned, offline UI extensions; upstream revisions/licenses are recorded in
# third_party/ui_extensions.lock.json. All use this project's single ImGui.
add_library(wave3d_ui_extensions STATIC
    third_party/imgui_toggle/imgui_toggle.cpp
    third_party/imgui_toggle/imgui_toggle_palette.cpp
    third_party/imgui_toggle/imgui_toggle_presets.cpp
    third_party/imgui_toggle/imgui_toggle_renderer.cpp
    third_party/imgui-knobs/imgui-knobs.cpp
    third_party/ImGuizmo/src/ImGuizmo.cpp
    third_party/ImGuizmo/src/GraphEditor.cpp
    third_party/ImGuizmo/src/ImCurveEdit.cpp
    third_party/ImGuizmo/src/ImGradient.cpp
    third_party/ImGuizmo/src/ImSequencer.cpp
    third_party/ImGuizmo/src/ImVectorEditor.cpp
)
target_include_directories(wave3d_ui_extensions SYSTEM PUBLIC
    third_party/imspinner
    third_party/imgui_toggle
    third_party/imgui-knobs
    third_party/ImGuizmo/src
)
target_link_libraries(wave3d_ui_extensions PUBLIC wave3d_ui_deps)
target_compile_features(wave3d_ui_extensions PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(wave3d_ui_extensions PRIVATE /utf-8)
    target_compile_definitions(wave3d_ui_extensions PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

add_executable(wave3d-v2
    src/main.cpp
    src/memory_plan.cpp
    src/workbench/application.cpp
    src/workbench/scientific_plot_exporter.cpp
    src/workbench/model.cpp src/workbench/model_segy.cpp src/workbench/record.cpp src/workbench/native_record.cpp src/workbench/controller.cpp src/workbench/segy_output_task.cpp src/workbench/gpu_devices.cpp src/graphics/partition_preview.cpp
    src/presentation/AppTheme.cpp src/presentation/AppLanguage.cpp
    src/presentation/ResourcePaths.cpp src/presentation/HomeScreen.cpp
)

option(WAVE3D_UI_DEV_TOOLS "Enable explicitly requested native ImGui Demo/Style Editor tools" OFF)
add_custom_command(TARGET wave3d-v2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/tools/scientific_plot" "$<TARGET_FILE_DIR:wave3d-v2>/scientific_plot"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:wave3d-v2>/assets/fonts" "$<TARGET_FILE_DIR:wave3d-v2>/assets/licenses"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/fontawesome/fa-solid-900.ttf" "$<TARGET_FILE_DIR:wave3d-v2>/assets/fonts/fa-solid-900.ttf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/fontawesome/LICENSE.txt" "$<TARGET_FILE_DIR:wave3d-v2>/assets/licenses/fontawesome-LICENSE.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/fontawesome/OFL.txt" "$<TARGET_FILE_DIR:wave3d-v2>/assets/licenses/fontawesome-OFL.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/lumix_theme/LICENSE" "$<TARGET_FILE_DIR:wave3d-v2>/assets/licenses/lumix-LICENSE.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/ImGuizmo/LICENSE" "$<TARGET_FILE_DIR:wave3d-v2>/assets/licenses/ImGuizmo-LICENSE.txt"
    VERBATIM)
if(WAVE3D_UI_DEV_TOOLS)
    target_sources(wave3d-v2 PRIVATE third_party/imgui/imgui_demo.cpp)
    target_compile_definitions(wave3d-v2 PRIVATE WAVE3D_UI_DEV_TOOLS=1)
endif()

if(WAVE3D_ENABLE_CUDA)
    include(cmake/Wave3dTri.cmake)
    target_sources(wave3d-v2 PRIVATE src/cuda_interop.cu src/solver_demo.cpp)
    target_compile_definitions(wave3d-v2 PRIVATE WAVE3D_ENABLE_CUDA=1)
    if(WAVE3D_APP_FP32_PROPAGATION)
        target_link_libraries(wave3d-v2 PRIVATE CUDA::cudart wave3d_solver_fp32)
    else()
        target_link_libraries(wave3d-v2 PRIVATE CUDA::cudart wave3d_solver)
    endif()
    set_target_properties(wave3d-v2 PROPERTIES CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED YES
        CUDA_RUNTIME_LIBRARY Shared)
    if(WIN32)
        add_custom_command(TARGET wave3d-v2 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}"
                "$<TARGET_FILE_DIR:wave3d-v2>"
            VERBATIM)
    endif()
endif()
target_include_directories(wave3d-v2 PRIVATE src include src/presentation)
if(MSVC)
    target_compile_options(wave3d-v2 PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
    target_compile_definitions(wave3d-v2 PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(wave3d-v2 PRIVATE comdlg32 shell32 ole32)
endif()
target_link_libraries(wave3d-v2 PRIVATE wave3d_ui_deps wave3d_ui_extensions wave3d_graphics)

if(MSVC)
    target_compile_options(wave3d-v2 PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4>)
else()
    target_compile_options(wave3d-v2 PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic>)
endif()

if(BUILD_TESTING)
    # Headless presentation checks submit CPU draw lists without a GL/CUDA context.
    add_executable(ui_presentation_test tests/ui_presentation_test.cpp
        src/presentation/AppLanguage.cpp src/presentation/ResourcePaths.cpp)
    target_include_directories(ui_presentation_test PRIVATE src src/presentation include)
    target_link_libraries(ui_presentation_test PRIVATE wave3d_ui_deps)
    if(MSVC)
        target_compile_options(ui_presentation_test PRIVATE /utf-8 /W4)
        target_compile_definitions(ui_presentation_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME ui_presentation_unit COMMAND ui_presentation_test)
    set_tests_properties(ui_presentation_unit PROPERTIES TIMEOUT 30)
    add_executable(cpu_task_test tests/cpu_task_test.cpp)
    target_include_directories(cpu_task_test PRIVATE src)
    foreach(operation_test IN ITEMS model_operation record_operation background_data)
        add_executable(${operation_test}_test tests/${operation_test}_test.cpp
            src/workbench/model.cpp src/workbench/record.cpp src/workbench/native_record.cpp)
        target_include_directories(${operation_test}_test PRIVATE src include)
        if(MSVC)
            target_compile_options(${operation_test}_test PRIVATE /utf-8 /W4)
            target_compile_definitions(${operation_test}_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME ${operation_test}_unit COMMAND ${operation_test}_test)
    endforeach()
    add_test(NAME cpu_task_unit COMMAND cpu_task_test)
    add_executable(camera_test tests/camera_test.cpp)
    target_include_directories(camera_test PRIVATE src)
    target_link_libraries(camera_test PRIVATE wave3d_glm)
    if(MSVC)
        target_compile_options(camera_test PRIVATE /utf-8 /W4)
        target_compile_definitions(camera_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME camera_unit COMMAND camera_test)
    add_executable(perspective_camera_test tests/perspective_camera_test.cpp)
    target_include_directories(perspective_camera_test PRIVATE src)
    target_link_libraries(perspective_camera_test PRIVATE wave3d_glm)
    if(MSVC)
        target_compile_options(perspective_camera_test PRIVATE /utf-8 /W4)
        target_compile_definitions(perspective_camera_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME perspective_camera_unit COMMAND perspective_camera_test)
    add_executable(volume_output_test tests/volume_output_test.cpp)
    target_include_directories(volume_output_test PRIVATE src)
    if(MSVC)
        target_compile_options(volume_output_test PRIVATE /utf-8 /W4)
        target_compile_definitions(volume_output_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME volume_output_unit COMMAND volume_output_test)
    add_executable(slice_layout_test tests/slice_layout_test.cpp)
    target_include_directories(slice_layout_test PRIVATE src include)
    if(MSVC)
        target_compile_options(slice_layout_test PRIVATE /utf-8 /W4)
        target_compile_definitions(slice_layout_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME slice_layout_unit COMMAND slice_layout_test)
    add_executable(runtime_clock_test tests/runtime_clock_test.cpp)
    target_include_directories(runtime_clock_test PRIVATE src)
    if(MSVC)
        target_compile_options(runtime_clock_test PRIVATE /utf-8 /W4)
        target_compile_definitions(runtime_clock_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME runtime_clock_unit COMMAND runtime_clock_test)
    add_executable(segy_codec_test tests/segy_codec_test.cpp src/workbench/record.cpp)
    target_include_directories(segy_codec_test PRIVATE src include)
    if(MSVC)
        target_compile_options(segy_codec_test PRIVATE /utf-8 /W4)
        target_compile_definitions(segy_codec_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME segy_codec_unit COMMAND segy_codec_test)
    add_executable(native_record_test tests/native_record_test.cpp src/workbench/native_record.cpp)
    target_include_directories(native_record_test PRIVATE src include)
    if(MSVC)
        target_compile_options(native_record_test PRIVATE /utf-8 /W4)
        target_compile_definitions(native_record_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME native_record_unit COMMAND native_record_test)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME native_record_python COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_w3dr_reader.py $<TARGET_FILE:native_record_test>)
        set_tests_properties(native_record_python PROPERTIES ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    endif()
    foreach(unit IN ITEMS output_sampling trace_preview vti_stream)
        add_executable(${unit}_test tests/${unit}_test.cpp)
        target_include_directories(${unit}_test PRIVATE src include)
        if(MSVC)
            target_compile_options(${unit}_test PRIVATE /utf-8 /W4)
            target_compile_definitions(${unit}_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME ${unit}_unit COMMAND ${unit}_test)
    endforeach()
    add_executable(workbench_integration tests/workbench_integration.cpp
        src/workbench/model.cpp src/workbench/record.cpp src/workbench/native_record.cpp src/workbench/controller.cpp
        src/workbench/segy_output_task.cpp src/memory_plan.cpp)
    target_include_directories(workbench_integration PRIVATE include src)
    if(MSVC)
        target_compile_options(workbench_integration PRIVATE /utf-8 /W4)
        target_compile_definitions(workbench_integration PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(WAVE3D_ENABLE_CUDA)
        target_sources(workbench_integration PRIVATE src/workbench/gpu_devices.cpp)
        target_compile_definitions(workbench_integration PRIVATE WAVE3D_ENABLE_CUDA=1)
        target_link_libraries(workbench_integration PRIVATE wave3d_solver)
    endif()
    add_test(NAME workbench_io_and_session COMMAND workbench_integration)
    add_test(NAME validation_example_configs COMMAND workbench_integration --check-configs
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/validation/01_uniform_p.w3d"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/validation/02_uniform_s.w3d"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/validation/03_free_surface.w3d"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/validation/04_cpml.w3d"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/validation/05_two_layer.w3d"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/validation/06_ellipsoid.w3d")
    set_tests_properties(workbench_io_and_session PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    add_test(NAME workspace_layout_resize COMMAND wave3d-v2 --layout-resize-test)
    set_tests_properties(workspace_layout_resize PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE)
endif()
if(BUILD_TESTING AND WAVE3D_ENABLE_CUDA)
    add_executable(spatial_order_validation tests/spatial_order_validation.cpp)
    add_executable(elastic_rtm_experiment tests/elastic_rtm_experiment.cpp src/memory_plan.cpp)
    target_link_libraries(elastic_rtm_experiment PRIVATE wave3d_solver)
    if(Python3_Interpreter_FOUND)
        add_test(NAME elastic_rtm_workflow COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/rtm_workflow_test.py $<TARGET_FILE:elastic_rtm_experiment>)
        set_tests_properties(elastic_rtm_workflow PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
    endif()
    if(WIN32)
        add_custom_command(TARGET elastic_rtm_experiment POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:elastic_rtm_experiment>" VERBATIM)
    endif()
    add_executable(rtm_primitives_test tests/rtm_primitives_test.cpp)
    target_link_libraries(rtm_primitives_test PRIVATE wave3d_solver)
    add_test(NAME rtm_primitives COMMAND rtm_primitives_test)
    add_executable(tri_m0_experiment tests/tri_m0_experiment.cpp)
    target_link_libraries(tri_m0_experiment PRIVATE wave3d_solver)
    if(WIN32)
        add_custom_command(TARGET tri_m0_experiment POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:tri_m0_experiment>" VERBATIM)
    endif()
    add_test(NAME tri_m0_controls COMMAND tri_m0_experiment --controls)
    add_test(NAME tri_m0_event COMMAND tri_m0_experiment --event)
    set_tests_properties(tri_m0_controls tri_m0_event PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    add_executable(tri_m1_experiment tests/tri_m1_experiment.cpp tests/tri_m1_record.cpp)
    target_link_libraries(tri_m1_experiment PRIVATE wave3d_tri_io)

    # This workspace may have no Git metadata. The fingerprint follows the
    # project source inputs even when editing a file does not change its name.
    file(GLOB_RECURSE tri_m1_revision_files CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/include/wave3d/*.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/solver/*"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/*.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/tri_m[01]*")
    list(APPEND tri_m1_revision_files "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/model.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/native_record.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/record.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/segy_output_task.cpp")
    list(SORT tri_m1_revision_files)
    set(tri_m1_revision_input "")
    foreach(input IN LISTS tri_m1_revision_files)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
        file(SHA256 "${input}" input_hash)
        file(RELATIVE_PATH relative_input "${CMAKE_CURRENT_SOURCE_DIR}" "${input}")
        string(APPEND tri_m1_revision_input "${relative_input} ${input_hash}\n")
    endforeach()
    string(SHA256 tri_m1_revision "${tri_m1_revision_input}")
    string(REPLACE ";" "," tri_m1_cuda_architectures "${CMAKE_CUDA_ARCHITECTURES}")
    target_compile_definitions(tri_m1_experiment PRIVATE
        TRI_M1_SOURCE_REVISION="${tri_m1_revision}"
        TRI_M1_BUILD_CONFIGURATION="$<CONFIG>"
        TRI_M1_CUDA_ARCHITECTURES="${tri_m1_cuda_architectures}")

    add_executable(tri_m1_numerical_test tests/tri_m1_numerical_test.cpp)
    target_link_libraries(tri_m1_numerical_test PRIVATE wave3d_tri)
    if(MSVC)
        target_compile_options(tri_m1_experiment PRIVATE /utf-8)
        target_compile_definitions(tri_m1_experiment PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(WIN32)
        add_custom_command(TARGET tri_m1_experiment POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:tri_m1_experiment>" VERBATIM)
        add_custom_command(TARGET tri_m1_numerical_test POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:tri_m1_numerical_test>" VERBATIM)
    endif()
    add_test(NAME tri_m1_numerical COMMAND tri_m1_numerical_test)
    add_test(NAME tri_m1_integration COMMAND tri_m1_experiment --integration)
    set_tests_properties(tri_m1_numerical tri_m1_integration PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    add_executable(checkpoint_test tests/checkpoint_test.cpp)
    target_link_libraries(checkpoint_test PRIVATE wave3d_solver)
    if(WIN32)
        add_custom_command(TARGET checkpoint_test POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:checkpoint_test>" VERBATIM)
    endif()
    add_test(NAME solver_checkpoint COMMAND checkpoint_test)
    set_tests_properties(solver_checkpoint PROPERTIES TIMEOUT 240 RUN_SERIAL TRUE)
    target_link_libraries(spatial_order_validation PRIVATE wave3d_solver)
    if(WIN32)
        add_custom_command(TARGET spatial_order_validation POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:spatial_order_validation>" VERBATIM)
    endif()
    add_test(NAME spatial_orders COMMAND spatial_order_validation)
    set_tests_properties(spatial_orders PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
    add_executable(surface_source_diagnostics tests/surface_source_diagnostics.cpp)
    target_link_libraries(surface_source_diagnostics PRIVATE wave3d_solver)
    if(WIN32)
        add_custom_command(TARGET surface_source_diagnostics POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:surface_source_diagnostics>" VERBATIM)
    endif()
    add_test(NAME surface_source_geometry COMMAND surface_source_diagnostics)
    add_executable(surface_load_physics tests/surface_load_physics.cu)
    target_link_libraries(surface_load_physics PRIVATE wave3d_solver)
    set_target_properties(surface_load_physics PROPERTIES CUDA_STANDARD 17 CUDA_RUNTIME_LIBRARY Shared)
    if(WIN32)
        add_custom_command(TARGET surface_load_physics POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:surface_load_physics>" VERBATIM)
    endif()
    add_test(NAME surface_load_plane COMMAND surface_load_physics)
    foreach(order IN ITEMS 4 8)
        add_test(NAME surface_load_order_${order} COMMAND surface_load_physics --order ${order})
        set_tests_properties(surface_load_order_${order} PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    endforeach()
    add_test(NAME surface_load_session COMMAND surface_load_physics --session-check)
    set_tests_properties(surface_load_session PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    set_tests_properties(surface_load_plane PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    add_executable(receiver_archive_test tests/receiver_archive_test.cpp)
    target_link_libraries(receiver_archive_test PRIVATE wave3d_solver)
    if(MSVC)
        target_compile_options(receiver_archive_test PRIVATE /utf-8 /W4)
        target_compile_definitions(receiver_archive_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(WIN32)
        add_custom_command(TARGET receiver_archive_test POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}"
                "$<TARGET_FILE_DIR:receiver_archive_test>" VERBATIM)
    endif()
    add_test(NAME receiver_archive_suffix COMMAND receiver_archive_test)
    set_tests_properties(receiver_archive_suffix PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    add_executable(solver_profile tests/solver_profile.cpp
        src/workbench/model.cpp src/workbench/record.cpp src/workbench/native_record.cpp)
    target_include_directories(solver_profile PRIVATE src include)
    target_compile_definitions(solver_profile PRIVATE WAVE3D_ENABLE_CUDA=1)
    target_link_libraries(solver_profile PRIVATE wave3d_solver wave3d_graphics CUDA::cudart)
    if(MSVC)
        target_compile_options(solver_profile PRIVATE /utf-8 /W4)
        target_compile_definitions(solver_profile PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(WIN32)
        add_custom_command(TARGET solver_profile POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}"
                "$<TARGET_FILE_DIR:solver_profile>" VERBATIM)
    endif()
    add_test(NAME solver_profile_stages COMMAND solver_profile)
    set_tests_properties(solver_profile_stages PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    add_executable(acquisition_workflow_test tests/acquisition_workflow_test.cpp
        src/workbench/model.cpp src/workbench/record.cpp src/workbench/native_record.cpp src/workbench/controller.cpp)
    target_include_directories(acquisition_workflow_test PRIVATE src include)
    target_sources(acquisition_workflow_test PRIVATE src/workbench/gpu_devices.cpp)
    target_compile_definitions(acquisition_workflow_test PRIVATE WAVE3D_ENABLE_CUDA=1)
    target_link_libraries(acquisition_workflow_test PRIVATE wave3d_solver)
    if(MSVC)
        target_compile_options(acquisition_workflow_test PRIVATE /utf-8 /W4)
        target_compile_definitions(acquisition_workflow_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(WIN32)
        add_custom_command(TARGET acquisition_workflow_test POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}"
                "$<TARGET_FILE_DIR:acquisition_workflow_test>" VERBATIM)
    endif()
    add_test(NAME acquisition_workflow COMMAND acquisition_workflow_test)
    set_tests_properties(acquisition_workflow PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    add_executable(physics_benchmark tests/physics_benchmark.cpp)
    target_link_libraries(physics_benchmark PRIVATE wave3d_solver)
    if(MSVC)
        target_compile_options(physics_benchmark PRIVATE /utf-8 /W4)
        target_compile_definitions(physics_benchmark PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(WIN32)
        add_custom_command(TARGET physics_benchmark POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}"
                "$<TARGET_FILE_DIR:physics_benchmark>" VERBATIM)
    endif()
    add_test(NAME physics_metrics_unit COMMAND physics_benchmark --metrics-self-test)
    foreach(physical_case IN ITEMS arrival free-surface cpml)
        add_test(NAME physics_${physical_case} COMMAND physics_benchmark --run ${physical_case})
        set_tests_properties(physics_${physical_case} PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
    endforeach()
    add_test(NAME cuda_gl_roundtrip COMMAND wave3d-v2 --interop-test)
    add_test(NAME solver_ui_smoke COMMAND wave3d-v2 --solver-smoke)
    add_test(NAME solver_precision_metadata COMMAND wave3d-v2 --solver-precision)
    if(WAVE3D_APP_FP32_PROPAGATION)
        set_tests_properties(solver_precision_metadata PROPERTIES PASS_REGULAR_EXPRESSION "propagation_precision=1")
    else()
        set_tests_properties(solver_precision_metadata PROPERTIES PASS_REGULAR_EXPRESSION "propagation_precision=0")
    endif()
    add_test(NAME workspace_ui_smoke COMMAND wave3d-v2 --workspace-smoke)
    add_test(NAME cuda_gl_solver_views COMMAND wave3d-v2 --view-test)
    add_test(NAME cuda_gl_scalar_views COMMAND wave3d-v2 --scalar-test)
    set_tests_properties(cuda_gl_scalar_views PROPERTIES TIMEOUT 120)
    add_test(NAME workspace_performance_resources COMMAND wave3d-v2 --performance-test)
    set_tests_properties(workspace_performance_resources PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
    add_test(NAME workspace_soak COMMAND wave3d-v2 --soak-test)
    set_tests_properties(workspace_soak PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
    add_test(NAME workspace_display_controls COMMAND wave3d-v2 --display-controls-test)
    add_test(NAME workspace_background_operations COMMAND wave3d-v2 --background-test)
    add_test(NAME workspace_ui_alignment COMMAND wave3d-v2 --ui-alignment-test)
    add_test(NAME workspace_rendering_performance COMMAND wave3d-v2 --rendering-performance-test)
    set_tests_properties(workspace_rendering_performance PROPERTIES TIMEOUT 360 RUN_SERIAL TRUE)
    set_tests_properties(workspace_ui_alignment PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    set_tests_properties(workspace_background_operations PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    set_tests_properties(cuda_gl_roundtrip PROPERTIES TIMEOUT 60)
    set_tests_properties(solver_ui_smoke PROPERTIES TIMEOUT 60)
    set_tests_properties(workspace_ui_smoke PROPERTIES TIMEOUT 60)
    set_tests_properties(cuda_gl_solver_views PROPERTIES TIMEOUT 60)
    set_tests_properties(workspace_display_controls PROPERTIES TIMEOUT 60)
endif()

set(WAVE3D_V2_REFERENCE_ROOT "" CACHE PATH "Read-only V2 project for optional independent S3DM reader verification")
if(BUILD_TESTING AND WAVE3D_V2_REFERENCE_ROOT)
    target_include_directories(workbench_integration PRIVATE "${WAVE3D_V2_REFERENCE_ROOT}/docs/examples")
    target_compile_definitions(workbench_integration PRIVATE WAVE3D_S3DM_REFERENCE_READER=1)
endif()

option(WAVE3D_BUILD_FP32_EXPERIMENT "Build isolated FP32 propagation experiment (production stays FP64)" OFF)
if(WAVE3D_APP_FP32_PROPAGATION AND NOT WAVE3D_BUILD_FP32_EXPERIMENT)
    message(FATAL_ERROR "Explicit FP32 application requires WAVE3D_BUILD_FP32_EXPERIMENT=ON")
endif()
if(WAVE3D_BUILD_FP32_EXPERIMENT)
    if(NOT BUILD_TESTING OR NOT WAVE3D_ENABLE_CUDA)
        message(FATAL_ERROR "FP32 experiment requires BUILD_TESTING and WAVE3D_ENABLE_CUDA")
    endif()
    add_library(wave3d_solver_fp32 STATIC
        src/solver/elastic_propagator.cu src/solver/cpml.cu
        src/solver/free_surface.cu src/solver/fill.cu src/solver/forward_session.cpp src/solver/checkpoint.cpp src/solver/rtm.cu src/solver/surface_traction.cu)
    target_include_directories(wave3d_solver_fp32 PUBLIC include)
    target_compile_definitions(wave3d_solver_fp32 PRIVATE WAVE3D_EXPERIMENTAL_FP32_PROPAGATION=1)
    target_link_libraries(wave3d_solver_fp32 PUBLIC CUDA::cudart)
    target_compile_features(wave3d_solver_fp32 PUBLIC cxx_std_17)
    set_target_properties(wave3d_solver_fp32 PROPERTIES CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED YES CUDA_RUNTIME_LIBRARY Shared)
    if(WAVE3D_SOLVER_RESOURCE_REPORT)
        target_compile_options(wave3d_solver_fp32 PRIVATE $<$<COMPILE_LANGUAGE:CUDA>:--ptxas-options=-v>)
    endif()
    foreach(variant IN ITEMS baseline fp32)
        if(variant STREQUAL "baseline")
            set(experiment_solver wave3d_solver)
        else()
            set(experiment_solver wave3d_solver_fp32)
        endif()
        add_executable(fp32_experiment_${variant} tests/fp32_propagation_experiment.cpp)
        target_compile_definitions(fp32_experiment_${variant} PRIVATE WAVE3D_EXPERIMENT_VARIANT="${variant}")
        target_link_libraries(fp32_experiment_${variant} PRIVATE ${experiment_solver})
        if(MSVC)
            target_compile_options(fp32_experiment_${variant} PRIVATE /utf-8 /W4)
            target_compile_definitions(fp32_experiment_${variant} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        if(WIN32)
            add_custom_command(TARGET fp32_experiment_${variant} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}"
                    "$<TARGET_FILE_DIR:fp32_experiment_${variant}>" VERBATIM)
        endif()
    endforeach()
    add_executable(physics_benchmark_fp32 tests/physics_benchmark.cpp)
    add_executable(spatial_order_validation_fp32 tests/spatial_order_validation.cpp)
    add_executable(elastic_rtm_experiment_fp32 tests/elastic_rtm_experiment.cpp src/memory_plan.cpp)
    target_link_libraries(elastic_rtm_experiment_fp32 PRIVATE wave3d_solver_fp32)
    if(Python3_Interpreter_FOUND)
        add_test(NAME fp32_elastic_rtm_workflow COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/rtm_workflow_test.py $<TARGET_FILE:elastic_rtm_experiment_fp32>)
        set_tests_properties(fp32_elastic_rtm_workflow PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
    endif()
    if(WIN32)
        add_custom_command(TARGET elastic_rtm_experiment_fp32 POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:elastic_rtm_experiment_fp32>" VERBATIM)
    endif()
    add_executable(rtm_primitives_test_fp32 tests/rtm_primitives_test.cpp)
    target_link_libraries(rtm_primitives_test_fp32 PRIVATE wave3d_solver_fp32)
    add_test(NAME fp32_rtm_primitives COMMAND rtm_primitives_test_fp32)
    add_executable(checkpoint_test_fp32 tests/checkpoint_test.cpp)
    target_link_libraries(checkpoint_test_fp32 PRIVATE wave3d_solver_fp32)
    if(WIN32)
        add_custom_command(TARGET checkpoint_test_fp32 POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:checkpoint_test_fp32>" VERBATIM)
    endif()
    add_test(NAME fp32_solver_checkpoint COMMAND checkpoint_test_fp32)
    set_tests_properties(fp32_solver_checkpoint PROPERTIES TIMEOUT 240 RUN_SERIAL TRUE)
    target_link_libraries(spatial_order_validation_fp32 PRIVATE wave3d_solver_fp32)
    if(WIN32)
        add_custom_command(TARGET spatial_order_validation_fp32 POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:spatial_order_validation_fp32>" VERBATIM)
    endif()
    add_test(NAME fp32_spatial_orders COMMAND spatial_order_validation_fp32)
    set_tests_properties(fp32_spatial_orders PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
    add_executable(surface_load_physics_fp32 tests/surface_load_physics.cu)
    target_link_libraries(surface_load_physics_fp32 PRIVATE wave3d_solver_fp32)
    set_target_properties(surface_load_physics_fp32 PROPERTIES CUDA_STANDARD 17 CUDA_RUNTIME_LIBRARY Shared)
    if(WIN32)
        add_custom_command(TARGET surface_load_physics_fp32 POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WAVE3D_CUDART_DLL}" "$<TARGET_FILE_DIR:surface_load_physics_fp32>" VERBATIM)
    endif()
    add_test(NAME fp32_surface_load_plane COMMAND surface_load_physics_fp32)
    foreach(order IN ITEMS 4 8)
        add_test(NAME fp32_surface_load_order_${order} COMMAND surface_load_physics_fp32 --order ${order})
        set_tests_properties(fp32_surface_load_order_${order} PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    endforeach()
    add_test(NAME fp32_surface_load_session COMMAND surface_load_physics_fp32 --session-check)
    set_tests_properties(fp32_surface_load_plane fp32_surface_load_session PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    target_link_libraries(physics_benchmark_fp32 PRIVATE wave3d_solver_fp32)
    if(MSVC)
        target_compile_options(physics_benchmark_fp32 PRIVATE /utf-8 /W4)
        target_compile_definitions(physics_benchmark_fp32 PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(WIN32)
        add_custom_command(TARGET physics_benchmark_fp32 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}"
                "$<TARGET_FILE_DIR:physics_benchmark_fp32>" VERBATIM)
    endif()
    foreach(physical_case IN ITEMS arrival free-surface cpml)
        add_test(NAME fp32_physics_${physical_case} COMMAND physics_benchmark_fp32 --run ${physical_case})
        set_tests_properties(fp32_physics_${physical_case} PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
    endforeach()
    if(Python3_Interpreter_FOUND)
        add_test(NAME fp32_analysis_metrics COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fp32_analysis_test.py")
    endif()
endif()

set(WAVE3D_REFERENCE_ROOT "" CACHE PATH "Read-only old Wave3D source for optional numerical comparison")
if(BUILD_TESTING AND WAVE3D_ENABLE_CUDA AND WAVE3D_REFERENCE_ROOT)
    # Compile an independent, unmodified numerical baseline under a separate
    # namespace. Generated copies live only in the Windows build tree.
    set(reference_generated "${CMAKE_CURRENT_BINARY_DIR}/reference-generated")
    file(GLOB_RECURSE reference_headers RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/wave3d/*.hpp")
    foreach(header IN LISTS reference_headers)
        if(EXISTS "${WAVE3D_REFERENCE_ROOT}/include/${header}")
            file(READ "${WAVE3D_REFERENCE_ROOT}/include/${header}" body)
            string(REPLACE "wave3d" "wave3d_reference" body "${body}")
            string(REPLACE "wave3d/" "wave3d_reference/" target_header "${header}")
            get_filename_component(parent "${reference_generated}/${target_header}" DIRECTORY)
            file(MAKE_DIRECTORY "${parent}")
            file(CONFIGURE OUTPUT "${reference_generated}/${target_header}" CONTENT "${body}" @ONLY)
        endif()
    endforeach()
    set(reference_sources "")
    foreach(source elastic_propagator cpml free_surface)
        file(READ "${WAVE3D_REFERENCE_ROOT}/cuda/${source}.cu" body)
        string(REPLACE "wave3d" "wave3d_reference" body "${body}")
        file(CONFIGURE OUTPUT "${reference_generated}/${source}.cu" CONTENT "${body}" @ONLY)
        list(APPEND reference_sources "${reference_generated}/${source}.cu")
    endforeach()
    add_library(wave3d_reference STATIC ${reference_sources})
    target_include_directories(wave3d_reference PUBLIC "${reference_generated}")
    target_link_libraries(wave3d_reference PUBLIC CUDA::cudart)
    set_target_properties(wave3d_reference PROPERTIES CUDA_STANDARD 17 CUDA_RUNTIME_LIBRARY Shared)
    add_executable(solver_memory_regression tests/solver_memory_regression.cpp)
    target_link_libraries(solver_memory_regression PRIVATE wave3d_solver wave3d_reference)
    if(WIN32)
        add_custom_command(TARGET solver_memory_regression POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WAVE3D_CUDART_DLL}"
                "$<TARGET_FILE_DIR:solver_memory_regression>" VERBATIM)
    endif()
    add_test(NAME solver_memory_reference COMMAND solver_memory_regression)
    set_tests_properties(solver_memory_reference PROPERTIES TIMEOUT 300)
endif()

