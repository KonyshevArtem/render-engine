#ifdef RENDER_BACKEND_DX12

#include "pix_capture.h"
#include "debug.h"
#include "helpers/dx12_helpers.h"
#include "file_system.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <vector>

namespace PixCapture
{
    HMODULE s_CapturerModule = nullptr;
    std::vector<std::filesystem::path> s_PendingCaptures;

    std::filesystem::path GetCapturesPath()
    {
        return FileSystem::GetSpecialFolderPath(SpecialFolder::DOCUMENTS) / "RenderEngine" / "PixCaptures";
    }

    void Load()
    {
        s_CapturerModule = PIXLoadLatestWinPixGpuCapturerLibrary();
        if (s_CapturerModule)
        {
            Debug::LogInfo("[GraphicsBackend] PIX GPU capturer loaded");

            // Hides the PIX overlay in the top left corner of the window
            const HRESULT result = PIXSetHUDOptions(PIX_HUD_SHOW_ON_NO_WINDOWS);
            if (FAILED(result))
                Debug::LogErrorFormat("[GraphicsBackend] Failed to hide PIX HUD (HRESULT 0x{:08X})", static_cast<uint32_t>(result));
        }
        else
            Debug::LogErrorFormat("[GraphicsBackend] Failed to load PIX GPU capturer (error {}). Is PIX installed?", GetLastError());
    }

    bool IsLoaded()
    {
        return s_CapturerModule != nullptr;
    }

    void CaptureNextFrame()
    {
        if (!IsLoaded())
            return;

        const auto time = std::chrono::zoned_time{ std::chrono::current_zone(), std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()) };
        const std::filesystem::path path = GetCapturesPath() / std::format("Capture_{:%Y-%m-%d_%H-%M-%S}.wpix", time);
        std::filesystem::create_directories(path.parent_path());

        const HRESULT result = PIXGpuCaptureNextFrames(path.wstring().c_str(), 1);
        if (SUCCEEDED(result))
        {
            s_PendingCaptures.push_back(path);
            Debug::LogInfoFormat("[GraphicsBackend] PIX capture of the next frame will be saved to: {}", path.string());
        }
        else
            Debug::LogErrorFormat("[GraphicsBackend] Failed to start PIX capture (HRESULT 0x{:08X})", static_cast<uint32_t>(result));
    }

    bool IsCaptureWritten(const std::filesystem::path& path)
    {
        if (!std::filesystem::exists(path))
            return false;

        // PIX keeps the file open while writing it, so exclusive access means it's done
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;

        CloseHandle(file);
        return true;
    }

    bool PollFinishedCapture(std::filesystem::path& outPath)
    {
        for (auto it = s_PendingCaptures.begin(); it != s_PendingCaptures.end(); ++it)
        {
            if (IsCaptureWritten(*it))
            {
                outPath = *it;
                s_PendingCaptures.erase(it);
                Debug::LogInfoFormat("[GraphicsBackend] PIX capture saved to: {}", outPath.string());
                return true;
            }
        }

        return false;
    }

    void OpenCapture(const std::filesystem::path& path)
    {
        // Opens the capture in the application associated with .wpix files, which is PIX
        PIXOpenCaptureInUI(path.c_str());
    }
}

#endif
