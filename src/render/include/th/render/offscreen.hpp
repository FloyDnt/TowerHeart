#pragma once

#include <th/core/result.hpp>
#include <th/render/renderer.hpp>

#include <memory>
#include <string>

namespace th::render {

/// OpenGL core profile context on a hidden native window (Win32/WGL), for
/// rendering without a UI: tests and thumbnail generation. Creation is
/// expected to fail on machines without a capable GPU driver, so it reports
/// failure as a Result instead of throwing.
class OffscreenContext
{
public:
    ~OffscreenContext();
    OffscreenContext(const OffscreenContext&) = delete;
    OffscreenContext& operator=(const OffscreenContext&) = delete;

    /// Creates a context of at least the requested core profile version.
    /// On success the context is current on the calling thread.
    [[nodiscard]] static Result<std::unique_ptr<OffscreenContext>> create(int major = 4, int minor = 5);

    [[nodiscard]] bool makeCurrent();
    void doneCurrent();

    /// Entry point resolver for Renderer::initialize.
    [[nodiscard]] ProcLoader procLoader() const;

    [[nodiscard]] const std::string& glVersion() const { return m_glVersion; }
    [[nodiscard]] const std::string& vendor() const { return m_vendor; }
    [[nodiscard]] const std::string& gpuName() const { return m_gpuName; }
    [[nodiscard]] int major() const { return m_major; }
    [[nodiscard]] int minor() const { return m_minor; }

private:
    OffscreenContext() = default;

    // native handles as opaque pointers so this header stays free of windows.h
    void* m_window = nullptr;  // HWND
    void* m_dc = nullptr;      // HDC
    void* m_context = nullptr; // HGLRC
    std::string m_glVersion;
    std::string m_vendor;
    std::string m_gpuName;
    int m_major = 0;
    int m_minor = 0;
};

} // namespace th::render
