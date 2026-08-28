#include <th/render/offscreen.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>

namespace th::render {

namespace {

// WGL_ARB_create_context attributes
constexpr int kContextMajorVersionArb = 0x2091;
constexpr int kContextMinorVersionArb = 0x2092;
constexpr int kContextProfileMaskArb = 0x9126;
constexpr int kContextCoreProfileBitArb = 0x0001;

// GL enums reached through the opengl32.dll exports; glad is loaded later by
// the renderer, so this file resolves the few calls it needs by hand
constexpr unsigned kGlVendor = 0x1F00;
constexpr unsigned kGlRenderer = 0x1F01;
constexpr unsigned kGlVersion = 0x1F02;
constexpr unsigned kGlMajorVersion = 0x821B;
constexpr unsigned kGlMinorVersion = 0x821C;

using CreateContextAttribsFn = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
using GetStringFn = const unsigned char*(WINAPI*)(unsigned);
using GetIntegervFn = void(WINAPI*)(unsigned, int*);

constexpr const wchar_t* kWindowClass = L"TowerHeartOffscreenContext";

bool registerWindowClass()
{
    static const bool registered = [] {
        WNDCLASSW wc = {};
        wc.style = CS_OWNDC;
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kWindowClass;
        return RegisterClassW(&wc) != 0;
    }();
    return registered;
}

std::string glString(GetStringFn getString, unsigned name)
{
    const unsigned char* text = getString ? getString(name) : nullptr;
    return text ? reinterpret_cast<const char*>(text) : "?";
}

} // namespace

OffscreenContext::~OffscreenContext()
{
    if (m_context) {
        if (wglGetCurrentContext() == static_cast<HGLRC>(m_context)) {
            wglMakeCurrent(nullptr, nullptr);
        }
        wglDeleteContext(static_cast<HGLRC>(m_context));
    }
    if (m_dc) {
        ReleaseDC(static_cast<HWND>(m_window), static_cast<HDC>(m_dc));
    }
    if (m_window) {
        DestroyWindow(static_cast<HWND>(m_window));
    }
}

Result<std::unique_ptr<OffscreenContext>> OffscreenContext::create(int major, int minor)
{
    if (!registerWindowClass()) {
        return Error("failed to register the hidden window class");
    }
    std::unique_ptr<OffscreenContext> ctx(new OffscreenContext());
    HWND window = CreateWindowExW(0, kWindowClass, L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
    if (!window) {
        return Error("failed to create the hidden window");
    }
    ctx->m_window = window;
    HDC dc = GetDC(window);
    if (!dc) {
        return Error("failed to get a device context for the hidden window");
    }
    ctx->m_dc = dc;

    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_SUPPORT_OPENGL | PFD_DRAW_TO_WINDOW;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    const int format = ChoosePixelFormat(dc, &pfd);
    if (format == 0 || !SetPixelFormat(dc, format, &pfd)) {
        return Error("no OpenGL pixel format is available (is a GPU driver installed?)");
    }

    // wglCreateContextAttribsARB can only be resolved while some context is
    // current, so a legacy context comes first
    HGLRC legacy = wglCreateContext(dc);
    if (!legacy) {
        return Error("failed to create a legacy OpenGL context");
    }
    if (!wglMakeCurrent(dc, legacy)) {
        wglDeleteContext(legacy);
        return Error("failed to make the legacy OpenGL context current");
    }

    HMODULE gl = GetModuleHandleW(L"opengl32.dll");
    const auto getString = reinterpret_cast<GetStringFn>(GetProcAddress(gl, "glGetString"));
    const std::string legacyVersion = glString(getString, kGlVersion);
    const std::string legacyVendor = glString(getString, kGlVendor);

    const auto createContextAttribs =
        reinterpret_cast<CreateContextAttribsFn>(wglGetProcAddress("wglCreateContextAttribsARB"));
    if (!createContextAttribs) {
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(legacy);
        return Error("the driver cannot create core profile contexts (OpenGL " + legacyVersion + " by " + legacyVendor +
                     ")");
    }

    const int attribs[] = {kContextMajorVersionArb,   major, kContextMinorVersionArb, minor, kContextProfileMaskArb,
                           kContextCoreProfileBitArb, 0};
    HGLRC context = createContextAttribs(dc, nullptr, attribs);
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(legacy);
    if (!context) {
        return Error("OpenGL " + std::to_string(major) + "." + std::to_string(minor) +
                     " core profile is not supported (the driver reports OpenGL " + legacyVersion + " by " +
                     legacyVendor + ")");
    }
    ctx->m_context = context;
    if (!wglMakeCurrent(dc, context)) {
        return Error("failed to make the core profile context current");
    }

    ctx->m_glVersion = glString(getString, kGlVersion);
    ctx->m_vendor = glString(getString, kGlVendor);
    ctx->m_gpuName = glString(getString, kGlRenderer);
    if (const auto getIntegerv = reinterpret_cast<GetIntegervFn>(GetProcAddress(gl, "glGetIntegerv"))) {
        getIntegerv(kGlMajorVersion, &ctx->m_major);
        getIntegerv(kGlMinorVersion, &ctx->m_minor);
    }
    return ctx;
}

bool OffscreenContext::makeCurrent()
{
    return m_context && wglMakeCurrent(static_cast<HDC>(m_dc), static_cast<HGLRC>(m_context)) != 0;
}

void OffscreenContext::doneCurrent()
{
    wglMakeCurrent(nullptr, nullptr);
}

ProcLoader OffscreenContext::procLoader() const
{
    return [](const char* name) -> void* {
        // wglGetProcAddress covers everything above GL 1.1 and returns
        // sentinel values for the rest, which lives in opengl32.dll itself
        void* address = reinterpret_cast<void*>(wglGetProcAddress(name));
        const auto sentinel = reinterpret_cast<std::intptr_t>(address);
        if (sentinel == 0 || sentinel == 1 || sentinel == 2 || sentinel == 3 || sentinel == -1) {
            address = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"opengl32.dll"), name));
        }
        return address;
    };
}

} // namespace th::render
