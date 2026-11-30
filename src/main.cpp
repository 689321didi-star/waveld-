#include "memory_plan.hpp"

#include "graphics/gl.hpp"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "implot.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <memory>
#include <stdexcept>
#ifdef WAVE3D_ENABLE_CUDA
#include "cuda_interop.hpp"
#include "solver_demo.hpp"
#endif

#ifdef _WIN32
// Ask hybrid-graphics laptops to create the GL context on the discrete GPU.
extern "C" __declspec(dllexport) unsigned long NvOptimusEnablement = 1;
extern "C" __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
#endif

namespace {

constexpr int kPreviewSize = 384;

#ifdef WAVE3D_ENABLE_CUDA
// CUDA registration is released before the shared PBO and its GL context.
class InteropPreview {
    wave3d::graphics::PixelBuffer buffer_;
    wave3d::graphics::RgbaTexture texture_;
    std::unique_ptr<wave3d::CudaInterop> cuda_;
    void release() noexcept {
        cuda_.reset(); // Unregister before deleting the GL buffer/context.
        buffer_.reset();texture_.reset();
    }
public:
    InteropPreview() {
        try {
            buffer_.allocate(kPreviewSize*kPreviewSize*4+sizeof(unsigned int));
            texture_.allocate(kPreviewSize,kPreviewSize);
            cuda_=std::make_unique<wave3d::CudaInterop>(buffer_.id());
        } catch (...) { release(); throw; }
    }
    ~InteropPreview() { release(); }
    InteropPreview(const InteropPreview&) = delete;
    InteropPreview& operator=(const InteropPreview&) = delete;
    GLuint id() const { return texture_.id(); }
    void update(float phase, bool diagnostic = false) {
        cuda_->write(kPreviewSize, kPreviewSize, phase, diagnostic);
        upload();
    }
    void update_slice(const wave3d::cuda::DeviceElasticWavefieldConstView& field, int axis, float fraction) {
        cuda_->write_slice(kPreviewSize, kPreviewSize, field, axis, fraction, 1.0f);
        upload();
    }
    void upload() {
        texture_.upload(buffer_); // GPU PBO -> texture; no host image.
    }
    void verify() {
        update(0, true);
        std::vector<unsigned char> pixels(kPreviewSize * kPreviewSize * 4);
        glBindTexture(GL_TEXTURE_2D,texture_.id());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        if (glGetError() != GL_NO_ERROR) throw std::runtime_error("GL verification readback failed");
        for (int y = 0; y < kPreviewSize; ++y) for (int x = 0; x < kPreviewSize; ++x) {
            const auto i = (y * kPreviewSize + x) * 4;
            if (pixels[i] != x % 251 || pixels[i+1] != y % 251 ||
                pixels[i+2] != (x+y) % 251 || pixels[i+3] != 255)
                throw std::runtime_error("CUDA -> PBO -> GL texture pixel mismatch");
        }
        std::puts("CUDA -> PBO -> GL texture: all 147456 RGBA pixels verified.");
    }
};
#endif

struct AppState {
    bool interop = false;
    bool real_solver = false, reset_solver = false;
    std::size_t solver_steps = 0, solver_total = 0, actual_device_bytes = 0;
    std::vector<double> trace_times, trace_values;
    std::string cuda_device;
    wave3d::GridSettings grid;
    int slice_axis = 2;
    float slice = 0.50f;
    float source_x = 0.48f;
    float source_y = 0.48f;
    float frequency = 18.0f;
    float amplitude = 1.0f;
    float preview_time = 0.08f;
    bool playing = true;
    bool show_grid = true;
    int frames = 0;
};

std::string format_bytes(std::uint64_t bytes) {
    char output[64];
    if (bytes >= (1ull << 30)) {
        std::snprintf(output, sizeof(output), "%.2f GiB", static_cast<double>(bytes) / (1ull << 30));
    } else if (bytes >= (1ull << 20)) {
        std::snprintf(output, sizeof(output), "%.1f MiB", static_cast<double>(bytes) / (1ull << 20));
    } else {
        std::snprintf(output, sizeof(output), "%.1f KiB", static_cast<double>(bytes) / 1024.0);
    }
    return output;
}

void label_value(const char* label, const std::string& value) {
    ImGui::TextDisabled("%s", label);
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - 115.0f));
    ImGui::TextUnformatted(value.c_str());
}

void slider_int(const char* label, int& value, int minimum, int maximum) {
    ImGui::PushID(label);
    ImGui::TextDisabled("%s", label);
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderInt("##value", &value, minimum, maximum);
    ImGui::PopID();
}

void slider_float(const char* label, float& value, float minimum, float maximum, const char* format) {
    ImGui::PushID(label);
    ImGui::TextDisabled("%s", label);
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##value", &value, minimum, maximum, format);
    ImGui::PopID();
}

void apply_style() {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.ChildRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.PopupRounding = 5.0f;
    style.WindowPadding = ImVec2(12, 12);
    style.FramePadding = ImVec2(8, 4);
    style.ItemSpacing = ImVec2(8, 4);
    style.FontScaleMain = 1.06f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.075f, 0.095f, 0.13f, 1.0f);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0.105f, 0.13f, 0.17f, 1.0f);
    style.Colors[ImGuiCol_FrameBg] = ImVec4(0.16f, 0.20f, 0.25f, 1.0f);
    style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.20f, 0.27f, 0.34f, 1.0f);
    style.Colors[ImGuiCol_Button] = ImVec4(0.14f, 0.38f, 0.53f, 1.0f);
    style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.18f, 0.48f, 0.64f, 1.0f);
    style.Colors[ImGuiCol_ButtonActive] = ImVec4(0.12f, 0.32f, 0.46f, 1.0f);
    style.Colors[ImGuiCol_Header] = ImVec4(0.14f, 0.38f, 0.53f, 0.55f);
    style.Colors[ImGuiCol_SliderGrab] = ImVec4(0.27f, 0.70f, 0.83f, 1.0f);
    style.Colors[ImGuiCol_CheckMark] = ImVec4(0.36f, 0.77f, 0.87f, 1.0f);
    style.Colors[ImGuiCol_PlotLines] = ImVec4(0.32f, 0.77f, 0.87f, 1.0f);
}

class PreviewTexture {
public:
    PreviewTexture() : pixels_(kPreviewSize * kPreviewSize * 4) {
        texture_.allocate(kPreviewSize,kPreviewSize);
    }

    ~PreviewTexture()=default;
    PreviewTexture(const PreviewTexture&) = delete;
    PreviewTexture& operator=(const PreviewTexture&) = delete;
    GLuint id() const { return texture_.id(); }

    void update(const AppState& state) {
        const float depth_offset = std::abs(state.slice - 0.5f) * 0.32f;
        const float source_phase = state.preview_time * (0.45f + state.frequency / 70.0f);
        const float radius = source_phase;
        for (int y = 0; y < kPreviewSize; ++y) {
            for (int x = 0; x < kPreviewSize; ++x) {
                const float u = static_cast<float>(x) / (kPreviewSize - 1);
                const float v = static_cast<float>(y) / (kPreviewSize - 1);
                const float source_u = state.slice_axis == 2 ? state.source_y : state.source_x;
                const float source_v = state.slice_axis == 0 ? state.source_y : 0.48f;
                const float dx = u - source_u;
                const float dy = v - source_v;
                const float d = std::sqrt(dx * dx + dy * dy + depth_offset * depth_offset);
                const float wave = std::sin((d - radius) * (32.0f + state.frequency * 0.7f))
                    * std::exp(-std::pow((d - radius) * 15.0f, 2.0f)) * state.amplitude;
                const float layer = state.slice_axis == 0 ? 0.0f
                    : 0.06f * std::sin(v * 42.0f + 0.6f * std::sin(u * 8.0f));
                const float grid = state.show_grid && (x % 32 == 0 || y % 32 == 0) ? 0.10f : 0.0f;
                const float positive = std::clamp(wave, 0.0f, 1.0f);
                const float negative = std::clamp(-wave, 0.0f, 1.0f);
                const auto clamp_byte = [](float c) {
                    return static_cast<std::uint8_t>(std::clamp(c, 0.0f, 255.0f));
                };
                const auto i = static_cast<std::size_t>((y * kPreviewSize + x) * 4);
                pixels_[i + 0] = clamp_byte(23.0f + 214.0f * positive + grid * 255.0f + layer * 120.0f);
                pixels_[i + 1] = clamp_byte(43.0f + 148.0f * positive + 92.0f * negative + grid * 255.0f + layer * 120.0f);
                pixels_[i + 2] = clamp_byte(62.0f + 33.0f * positive + 177.0f * negative + grid * 255.0f + layer * 120.0f);
                pixels_[i + 3] = 255;
            }
        }
        texture_.upload(pixels_.data());
    }

private:
    wave3d::graphics::RgbaTexture texture_;
    std::vector<std::uint8_t> pixels_;
};

void draw_setup(AppState& state) {
    ImGui::TextColored(ImVec4(0.40f, 0.78f, 0.88f, 1.0f), "MODEL & RUN SETUP");
    ImGui::Separator();
    if (state.real_solver) {
        ImGui::TextWrapped("Fixed 3D elastic case: 32 x 24 x 32, 10 m spacing, 12th-order staggered grid.");
        ImGui::TextWrapped("Vp 2500 m/s, Vs 1250 m/s, density 2200 kg/m3. Free top, 8-cell CPML.");
        ImGui::TextWrapped("35 Hz isotropic source; 16 three-component receivers. dt = 0.25 ms.");
        ImGui::Text("Step %zu / %zu", state.solver_steps, state.solver_total);
        if (ImGui::Button(state.playing ? "Pause simulation" : "Run simulation", ImVec2(-1,0))) state.playing = !state.playing;
        if (ImGui::Button("Restart fixed case", ImVec2(-1,0))) state.reset_solver = true;
        ImGui::TextWrapped("Slice: cell-centred Vz, automatic color scale. Trace: receiver 8, Vz (raw m/s).");
        return;
    }
    ImGui::TextDisabled("Physical grid (cells)");
    slider_int("X", state.grid.nx, 32, 800);
    slider_int("Y", state.grid.ny, 16, 600);
    slider_int("Z", state.grid.nz, 32, 800);
    ImGui::Spacing();
    slider_int("PML cells", state.grid.pml, 4, 40);
    ImGui::Checkbox("Free surface at top", &state.grid.free_surface);
    ImGui::Separator();
    ImGui::TextDisabled("Acquisition");
    slider_int("Receivers", state.grid.receivers, 1, 5000);
    slider_int("Time steps", state.grid.steps, 100, 10000);
    ImGui::Separator();
    ImGui::TextDisabled("Preview source");
    slider_float("Position X", state.source_x, 0.05f, 0.95f, "%.2f");
    slider_float("Position Y", state.source_y, 0.05f, 0.95f, "%.2f");
    slider_float("Frequency", state.frequency, 5.0f, 60.0f, "%.0f Hz");
    slider_float("Amplitude", state.amplitude, 0.1f, 2.0f, "%.2f");
    ImGui::Spacing();
    if (ImGui::Button(state.playing ? "Pause preview" : "Play preview", ImVec2(-1, 0))) {
        state.playing = !state.playing;
    }
    if (ImGui::Button("Reset preview", ImVec2(-1, 0))) {
        state.preview_time = 0.08f;
    }
}

void draw_viewport(AppState& state, GLuint texture) {
    ImGui::TextColored(ImVec4(0.40f, 0.78f, 0.88f, 1.0f), "WAVEFIELD VIEWPORT");
    ImGui::SameLine();
    ImGui::TextDisabled(state.real_solver ? "  3D elastic Vz (m/s)" : state.interop ? "  CUDA-GL diagnostic (not a solver)" : "  renderer preview");
    ImGui::Separator();
    ImGui::SetNextItemWidth(105);
    ImGui::Combo("Slice axis", &state.slice_axis, "X-Y\0X-Z\0Y-Z\0");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150);
    ImGui::SliderFloat("Depth", &state.slice, 0.0f, 1.0f, "%.2f");
    if (!state.real_solver) {
        ImGui::SameLine();
        ImGui::Checkbox("Grid", &state.show_grid);
    }

    const ImVec2 available = ImGui::GetContentRegionAvail();
    const float plot_height = 140.0f;
    const float image_side = std::max(50.0f, std::min(available.x - 8.0f, available.y - plot_height - 20.0f));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (available.x - image_side) * 0.5f));
    ImGui::Image(ImTextureRef(static_cast<ImTextureID>(texture)), ImVec2(image_side, image_side));
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(state.real_solver ? "Real 3D solver slice through shared PBO. Solver fields are unchanged by rendering."
                             : state.interop ? "CUDA-generated image via shared OpenGL PBO. Not a numerical solution."
                                      : "Procedural wave preview; numerical solver is not connected yet.");
    }

    std::array<double, 256> times{};
    std::array<double, 256> amplitudes{};
    for (std::size_t i = 0; i < times.size(); ++i) {
        times[i] = static_cast<double>(i) / 255.0;
        const double t = times[i];
        const double pulse = std::exp(-std::pow((t - state.preview_time * 0.7) * 13.0, 2.0));
        amplitudes[i] = state.amplitude * pulse * std::sin(t * (48.0 + state.frequency));
    }
    if (ImPlot::BeginPlot(state.real_solver ? "Receiver 8 Vz (m/s)" : "Preview signal", ImVec2(-1, plot_height), ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes("Time (s)", state.real_solver ? "m/s" : "Amplitude", ImPlotAxisFlags_NoTickLabels,
            state.real_solver ? ImPlotAxisFlags_AutoFit : 0);
        ImPlot::SetupAxisLimits(ImAxis_X1, 0, state.real_solver ? 0.256 : 1, ImGuiCond_Always);
        if (state.real_solver) {
            if (!state.trace_values.empty()) ImPlot::PlotLine("Vz", state.trace_times.data(), state.trace_values.data(), int(state.trace_values.size()));
        } else {
            ImPlot::SetupAxisLimits(ImAxis_Y1, -2.2, 2.2, ImGuiCond_Always);
            ImPlot::PlotLine("pulse", times.data(), amplitudes.data(), static_cast<int>(times.size()));
        }
        ImPlot::EndPlot();
    }
}

void draw_resources(const AppState& state) {
    const wave3d::MemoryPlan plan = wave3d::estimate_memory(state.grid);
    ImGui::TextColored(ImVec4(0.40f, 0.78f, 0.88f, 1.0f), "GPU MEMORY PLAN");
    ImGui::Separator();
    ImGui::TextDisabled("Allocated volume");
    ImGui::Text("%llu cells", static_cast<unsigned long long>(plan.allocated_cells));
    ImGui::Spacing();
    label_value("9 wavefields", format_bytes(plan.wavefields));
    label_value("Coefficients (upper bound)", format_bytes(plan.coefficients));
    label_value("Compact CPML", format_bytes(plan.cpml_compact));
    label_value("Display PBO + texture", format_bytes(plan.display_slice));
    label_value("Receiver GPU block", format_bytes(plan.receiver_traces));
    label_value("Profiles + acquisition", format_bytes(plan.solver_auxiliary));
    label_value("Receiver host history", format_bytes(plan.receiver_history_host));
    ImGui::Separator();
    label_value("Planned total", format_bytes(plan.total_device));
    ImGui::Spacing();
    const auto saving = plan.cpml_full_volume - plan.cpml_compact;
    ImGui::TextColored(ImVec4(0.54f, 0.84f, 0.69f, 1.0f),
                       "CPML slab saving: %s", format_bytes(saving).c_str());
    ImGui::TextWrapped("Planning upper bound; identical read-only coefficient arrays share storage. Driver overhead and runtime reserve are additional.");
    if (state.real_solver) label_value("Actual solver arrays", format_bytes(state.actual_device_bytes));
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.40f, 0.78f, 0.88f, 1.0f), "ENGINE STATUS");
    ImGui::Text("UI: running");
    ImGui::Text("OpenGL: active");
    ImGui::Text("CUDA solver: %s", state.real_solver ? "3D fixed case" : "available via --solver-demo");
    ImGui::TextWrapped("CUDA-GL interop: %s", state.interop ? state.cuda_device.c_str() : "disabled at build time");
    ImGui::Spacing();
    ImGui::TextWrapped(state.real_solver ? "Real wavefield and unmodified receiver samples. GPU record block: at most 256 steps; full history stays on host."
        : "The image and plot are renderer previews. Launch --solver-demo for a small real 3D case.");
}

void draw_ui(AppState& state, GLuint texture, const char* gl_renderer) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::SetNextWindowViewport(viewport->ID);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
        | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
    ImGui::Begin("Wave3D V2 Workspace", nullptr, flags);
    if (ImGui::BeginMenuBar()) {
        ImGui::TextColored(ImVec4(0.43f, 0.82f, 0.90f, 1.0f), "WAVE3D  V2");
        ImGui::Separator();
        ImGui::TextDisabled("Model  /  Acquisition  /  Preview  /  Resources");
        ImGui::EndMenuBar();
    }
    ImGui::TextDisabled("New GLFW + ImGui + ImPlot + OpenGL workspace");
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - 315.0f));
    ImGui::TextDisabled("GL: %.38s", gl_renderer);
    ImGui::Separator();

    const float available = ImGui::GetContentRegionAvail().x;
    const float left = std::clamp(available * 0.22f, 250.0f, 320.0f);
    const float right = std::clamp(available * 0.23f, 265.0f, 340.0f);
    const float middle = std::max(260.0f, available - left - right - 18.0f);
    const float height = ImGui::GetContentRegionAvail().y - 32.0f;
    ImGui::BeginChild("Setup", ImVec2(left, height), ImGuiChildFlags_Borders);
    draw_setup(state);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("Viewport", ImVec2(middle, height), ImGuiChildFlags_Borders);
    draw_viewport(state, texture);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("Resources", ImVec2(0, height), ImGuiChildFlags_Borders);
    draw_resources(state);
    ImGui::EndChild();
    ImGui::TextDisabled("Frame %d | %s", state.frames, state.real_solver ? "CUDA 3D elastic solver" : "Diagnostic preview");
    ImGui::End();
}

void glfw_error(int code, const char* description) {
    std::fprintf(stderr, "GLFW error %d: %s\n", code, description);
}

bool save_capture(const char* path, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
    std::FILE* file = nullptr;
#ifdef _WIN32
    if (fopen_s(&file, path, "wb") != 0) return false;
#else
    file = std::fopen(path, "wb");
#endif
    if (!file) return false;
    std::fprintf(file, "P6\n%d %d\n255\n", width, height);
    for (int y = height - 1; y >= 0; --y) {
        const auto* row = pixels.data() + static_cast<std::size_t>(y) * width * 3;
        if (std::fwrite(row, 1, static_cast<std::size_t>(width) * 3, file)
            != static_cast<std::size_t>(width) * 3) {
            std::fclose(file);
            return false;
        }
    }
    return std::fclose(file) == 0;
}

} // namespace

int legacy_main(int argc, char** argv) {
    const bool solver_smoke = argc > 1 && std::strcmp(argv[1], "--solver-smoke") == 0;
    const bool solver_capture = argc == 3 && std::strcmp(argv[1], "--solver-capture") == 0;
    const bool solver_demo = solver_smoke || solver_capture || (argc > 1 && std::strcmp(argv[1], "--solver-demo") == 0);
    const bool interop_test = argc > 1 && std::strcmp(argv[1], "--interop-test") == 0;
#ifndef WAVE3D_ENABLE_CUDA
    if (interop_test || solver_demo) {
        std::fprintf(stderr, "Interop test requires -DWAVE3D_ENABLE_CUDA=ON.\n");
        return 2;
    }
#endif
    const bool capture = solver_capture || (argc == 3 && std::strcmp(argv[1], "--capture") == 0);
    const bool smoke = solver_smoke || interop_test || capture || (argc > 1 && std::strcmp(argv[1], "--smoke") == 0);
    const int smoke_frames = solver_demo ? 12 : 8;
    if (argc > 1 && std::strcmp(argv[1], "--memory") == 0) {
        const auto plan = wave3d::estimate_memory({});
        std::printf("cells=%llu total=%llu cpml=%llu cpml_full=%llu\n",
                    static_cast<unsigned long long>(plan.allocated_cells),
                    static_cast<unsigned long long>(plan.total_device),
                    static_cast<unsigned long long>(plan.cpml_compact),
                    static_cast<unsigned long long>(plan.cpml_full_volume));
        return 0;
    }

    glfwSetErrorCallback(glfw_error);
    if (!glfwInit()) {
        std::fprintf(stderr, "Could not initialize GLFW. A desktop OpenGL session is required.\n");
        return 1;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    if (smoke) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* window = glfwCreateWindow(1440, 850, "Wave3D V2", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    try{(void)wave3d::graphics::initialize_gl();}
    catch(const std::exception& error){std::fprintf(stderr,"Graphics: %s\n",error.what());glfwDestroyWindow(window);glfwTerminate();return 1;}
    glfwSwapInterval(smoke ? 0 : 1);
    const auto* gl_renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const auto* gl_version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const auto* gl_vendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    std::printf("OpenGL vendor: %s\n", gl_vendor ? gl_vendor : "unknown");
    std::printf("OpenGL: %s | %s\n", gl_renderer ? gl_renderer : "unknown",
                gl_version ? gl_version : "unknown");

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    apply_style();
    if (!ImGui_ImplGlfw_InitForOpenGL(window, true)) {
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }
    if (!ImGui_ImplOpenGL3_Init("#version 330")) {
        ImGui_ImplGlfw_Shutdown();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    AppState state;
    int exit_code = 0;
    try {
#ifdef WAVE3D_ENABLE_CUDA
        state.cuda_device = wave3d::select_cuda_gl_device();
        state.interop = true;
        InteropPreview interop_preview;
        if (interop_test) interop_preview.verify();
        std::unique_ptr<wave3d::SolverDemo> solver;
        if (solver_demo) {
            solver = std::make_unique<wave3d::SolverDemo>();
            state.real_solver = true;
            state.grid = {32,24,32,6,8,16,1024,true};
            state.actual_device_bytes = solver->session().owned_device_bytes();
            state.solver_total = solver->session().total_steps();
            std::printf("Solver persistent CUDA arrays: %zu bytes\n", state.actual_device_bytes);
        }
#else
        PreviewTexture preview;
#endif
        double last_time = glfwGetTime();
        double last_preview_update = -1.0;
        while (!glfwWindowShouldClose(window)) {
            glfwPollEvents();
            const double now = glfwGetTime();
            const float dt = static_cast<float>(std::min(now - last_time, 0.1));
            last_time = now;
            if (state.playing) {
                state.preview_time += dt * 0.23f;
                if (state.preview_time > 1.55f) state.preview_time = 0.08f;
            }
            if (smoke || now - last_preview_update >= 1.0 / 30.0) {
#ifdef WAVE3D_ENABLE_CUDA
                if (solver) {
                    if (state.reset_solver) {
                        solver.reset(); // Release old GPU state before rebuilding.
                        solver = std::make_unique<wave3d::SolverDemo>();
                        state.reset_solver = false;
                        state.trace_times.clear(); state.trace_values.clear();
                    }
                    auto& session = solver->session();
                    if (state.playing && !session.finished()) (void)session.advance(smoke ? 32 : 8);
                    state.solver_steps = session.completed_steps();
                    const auto samples = session.archived_receiver_steps();
                    if (samples != state.trace_times.size()) {
                        const auto& vz = session.receiver_history(2);
                        state.trace_times.resize(samples); state.trace_values.resize(samples);
                        for (std::size_t i = 0; i < samples; ++i) {
                            state.trace_times[i] = (double(i) + 1.0) * session.dt_s();
                            state.trace_values[i] = vz[7 * session.total_steps() + i];
                        }
                    }
                    interop_preview.update_slice(session.device_wavefield_view(), state.slice_axis, state.slice);
                } else interop_preview.update(state.preview_time);
#else
                preview.update(state);
#endif
                last_preview_update = now;
            }
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
#ifdef WAVE3D_ENABLE_CUDA
            draw_ui(state, interop_preview.id(), gl_renderer ? gl_renderer : "unknown");
#else
            draw_ui(state, preview.id(), gl_renderer ? gl_renderer : "unknown");
#endif
            ImGui::Render();
            int width = 0;
            int height = 0;
            glfwGetFramebufferSize(window, &width, &height);
            glViewport(0, 0, width, height);
            glClearColor(0.06f, 0.08f, 0.11f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            if (capture && state.frames == smoke_frames - 1 && !save_capture(argv[2], width, height)) {
                throw std::runtime_error(std::string("Could not save UI capture to ") + argv[2]);
            }
            glfwSwapBuffers(window);
            if (smoke && ++state.frames >= smoke_frames) break;
            if (!smoke) ++state.frames;
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Wave3D: %s\n", error.what());
        exit_code = 1;
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    if (smoke && exit_code == 0) std::printf("UI smoke test passed (%d frames).\n", smoke_frames);
    return exit_code;
}
