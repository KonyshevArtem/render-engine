#ifndef GRAPHICS_BACKEND_PIX_CAPTURE_H
#define GRAPHICS_BACKEND_PIX_CAPTURE_H

#ifdef RENDER_BACKEND_DX12

#include <filesystem>

namespace PixCapture
{
    // Loads WinPixGpuCapturer.dll from the latest PIX installation. Must be called before the D3D12 device is created
    void Load();
    bool IsLoaded();

    void CaptureNextFrame();
    // Returns true once for each requested capture after PIX has finished writing it
    bool PollFinishedCapture(std::filesystem::path& outPath);
    void OpenCapture(const std::filesystem::path& path);
}

#endif

#endif
