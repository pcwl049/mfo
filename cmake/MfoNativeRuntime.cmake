# Adapt only the isolated build source; never edit the SDK checkout.
set(app "${MOKUFU_SOURCE_DIR}/src/app.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${app}")
file(READ "${app}" runtime)
function(mfo_replace from to)
  string(FIND "${runtime}" "${from}" index)
  if(index EQUAL -1)
    message(FATAL_ERROR "Mokufu changed: MFO adaptation needs review")
  endif()
  string(REPLACE "${from}" "${to}" runtime "${runtime}")
  set(runtime "${runtime}" PARENT_SCOPE)
endfunction()
mfo_replace([=[    const bool wantDesktop = std::exchange(nextDesktopRequest, std::nullopt).value_or(cfg.desktopBackdrop);]=]
  [=[    const bool wantDesktop = false; // SDK screen capture prohibited for MFO.
    nextDesktopRequest.reset();]=])
mfo_replace([=[    glfwDefaultWindowHints();]=] [=[
    glfwDefaultWindowHints();
    const bool mfo_live = ::host::native_backdrop_requested();
    if (mfo_live) { glfwWindowHint(GLFW_ALPHA_BITS, 8); glfwWindowHint(GLFW_TRANSPARENT_FRAMEBUFFER, GLFW_TRUE); }
]=])
mfo_replace([=[    auto frame = [window, cfg, ui, reload,]=]
  [=[    auto frame = [window, cfg, ui, reload, mfo_live,]=])
mfo_replace([=[        glClearColor(bg.x, bg.y, bg.z, bg.w);]=] [=[
        const bool acrylic = mfo_live && ::host::update_native_backdrop(
            glfwGetWin32Window(window),
            glfwGetWindowAttrib(window, GLFW_TRANSPARENT_FRAMEBUFFER) == GLFW_TRUE);
        // DWM interprets the backbuffer as premultiplied alpha.
        if (mfo_live) {
            // Paint the entire client including the caption. Even a WGL path that
            // discards alpha presents a light surface; DWM can supply the remainder.
            const float a = acrylic ? .89f : 1.f;
            glClearColor(a * (250.f/255.f), a * (246.f/255.f), a * (248.f/255.f), a);
        }
        else glClearColor(bg.x, bg.y, bg.z, bg.w);
]=])
mfo_replace([=[        glass::render(w, h, static_cast<float>(ImGui::GetTime()));]=]
  [=[        if (!mfo_live) glass::render(w, h, static_cast<float>(ImGui::GetTime()));]=])
mfo_replace([=[        if (!glass::available())]=] [=[        if (!mfo_live && !glass::available())]=])
set(output "${CMAKE_CURRENT_BINARY_DIR}/MfoMokufuApp.cpp")
file(CONFIGURE OUTPUT "${output}" CONTENT "#define NOMINMAX\n#define WIN32_LEAN_AND_MEAN\n#include <windows.h>\nnamespace host { bool native_backdrop_requested(); bool update_native_backdrop(HWND, bool); }\n@runtime@" @ONLY)
get_target_property(sources mokufu SOURCES)
# Strip caption-wide artwork only; native hit tests and caption controls remain intact.
set(chrome "${MOKUFU_SOURCE_DIR}/src/window.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${chrome}")
file(READ "${chrome}" runtime)
mfo_replace([=[    // Blend seamlessly into the unified window glass backdrop when glass is on.
    if (!glass::available()) {
        dl->AddRectFilled(p_min, p_max, t.color.surface);
        dl->AddLine(ImVec2(p_min.x, p_max.y - 0.5f), ImVec2(p_max.x, p_max.y - 0.5f),
                    t.color.border, 1.0f);
    }

    const float mid_y = p_min.y + kTitleBarHeight * 0.5f;
    dl->AddCircleFilled(ImVec2(p_min.x + 20.0f, mid_y), 4.0f, t.color.accent, 32);
    const char* label = title ? title : "";
    const ImVec2 label_size = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(p_min.x + 32.0f, mid_y - label_size.y * 0.5f), t.color.textMuted, label);]=]
  [=[    (void)title; // MFO shares the window canvas across the caption.]=])
set(chrome_output "${CMAKE_CURRENT_BINARY_DIR}/MfoMokufuWindow.cpp")
file(CONFIGURE OUTPUT "${chrome_output}" CONTENT "@runtime@" @ONLY)
list(REMOVE_ITEM sources src/app.cpp src/window.cpp)
list(TRANSFORM sources PREPEND "${MOKUFU_SOURCE_DIR}/" REGEX "^[^/$<][^:]*$")
set_property(TARGET mokufu PROPERTY SOURCES "${sources};${output};${chrome_output}")
target_include_directories(mokufu PRIVATE "${MOKUFU_SOURCE_DIR}/src")
