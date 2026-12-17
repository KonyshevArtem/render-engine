#include "engine_framework.h"
#include "engine_view.h"
#include "graphics/graphics.h"
#include "input/input.h"
#include "scene/scene.h"
#include "time/time.h" // NOLINT(modernize-deprecated-headers)
#include "graphics_backend_api.h"
#include "editor/profiler/profiler.h"
#include "imgui_wrapper.h"
#include "file_system.h"
#include "arguments.h"
#include "../scripts/game_components_register.h"
#include "core_components_register.h"
#include "resources/resources.h"
#include "worker/worker.h"
#include "ui/ui_manager.h"
#include "developer_console/developer_console.h"

EngineView* engineView = nullptr;

bool ImGuiHasInput()
{
    return engineView && engineView->CaptureKeyboard();
}

void PrepareFrame(int width, int height)
{
    Profiler::Marker marker("Prepare Frame");

    Time::Update();
    Input::Update(!ImGuiHasInput());
    DeveloperConsole::Instance->Update();
    UIManager::Update(width, height);
    Scene::Update();

    Graphics::Prepare(width, height);
}

void RenderFrame()
{
    Graphics::Render();
}

void CleanupFrame()
{
    Profiler::Marker marker("Cleanup Frame");

    Input::CleanUp();
}

void EngineFramework::Initialize(void* fileSystemData, void* graphicsBackendInitData, char** argv, int argc)
{
    Arguments::Init(argv, argc);

    CoreComponents::Register();
    GameComponents::Register();

    FileSystem::Init(fileSystemData);
    GraphicsBackend::Init(graphicsBackendInitData);
    ImGuiWrapper::Init();
    Worker::Init();

    engineView = new EngineView();

    Graphics::Init();
    Time::Init();

#if RENDER_ENGINE_WINDOWS
    float uiHeight = 1080;
#else
    float uiHeight = 720;
#endif
    UIManager::Initialize(uiHeight);

    DeveloperConsole::Init();

    std::string scenePath = "core_resources/scenes/test_scene.scene";
    if (Arguments::Contains("-scene"))
        scenePath = Arguments::Get("-scene");
    Scene::Init();
    Scene::Load(scenePath);

    GraphicsBackend::Current()->Flush();
    GraphicsBackend::Current()->Present();
}

void EngineFramework::TickMainLoop(int width, int height)
{
    if (engineView)
    {
        GraphicsBackend::Current()->IncrementFrameNumber();

        Profiler::BeginNewFrame();
        Profiler::Marker _("EngineFramework::TickMainLoop");

        {
            Profiler::Marker _("GraphicsBackend::InitNewFrame");
            GraphicsBackend::Current()->InitNewFrame();
        }

        // Render at the size the main game window had last frame, if the game is shown inside one
        engineView->GetRenderSize(width, height);
        PrepareFrame(width, height);

        {
            Profiler::Marker _("ImGuiWrapper::NewFrame");
            ImGuiWrapper::NewFrame();
        }

        {
            Profiler::Marker _("GraphicsBackend::WaitForPreviousFrame");
            GraphicsBackend::Current()->WaitForPreviousFrame();
        }

        RenderFrame();
        CleanupFrame();

        engineView->Render();

        {
            Profiler::Marker _("GraphicsBackend::Flush");
            GraphicsBackend::Current()->Flush();
        }

        {
            Profiler::Marker _("ImGuiWrapper::Render");
            Profiler::GPUMarker gpuMarker("ImGuiWrapper::Render");
            ImGuiWrapper::Render();
        }

        {
            Profiler::Marker _("GraphicsBackend::Present");
            GraphicsBackend::Current()->Present();
        }
    }
}

bool EngineFramework::ShouldCloseWindow()
{
    return engineView && engineView->ShouldCloseWindow();
}

void EngineFramework::Shutdown()
{
    delete engineView;

    Scene::Unload();
    Resources::UnloadAllResources();

    Worker::Shutdown();
    ImGuiWrapper::Shutdown();
    Graphics::Shutdown();
}

void EngineFramework::ProcessMouseClick(int mouseButton, bool pressed)
{
    const Input::MouseButton button = static_cast<Input::MouseButton>(mouseButton);

    // Clicks on editor windows don't reach the game. Releases do, if the press did, so buttons don't get stuck
    if (pressed && engineView && engineView->CaptureMouse())
        return;
    if (!pressed && !Input::GetMouseButton(button))
        return;

    Input::HandleMouseClick(button, pressed);
}

void EngineFramework::ProcessMouseMove(float x, float y)
{
    const Vector2 position = engineView ? engineView->ToGamePosition(x, y) : Vector2(x, y);
    Input::HandleMouseMove(position.x, position.y);
}

void EngineFramework::ProcessKeyPress(char key, bool pressed)
{
        Input::HandleKeyboardInput(key, pressed);
}

void EngineFramework::ProcessCharInput(wchar_t ch)
{
        Input::HandleCharInput(ch);
}

void EngineFramework::ProcessSpecialKey(int keyId, bool pressed)
{
        Input::HandleSpecialKeyInput(keyId, pressed);
}

void EngineFramework::ProcessTouchDown(unsigned long touchId, float x, float y)
{
    Input::HandleTouch(Input::TouchState::DOWN, touchId, x, y);
}

void EngineFramework::ProcessTouchMove(unsigned long touchId, float x, float y)
{
    Input::HandleTouch(Input::TouchState::MOVE, touchId, x, y);
}

void EngineFramework::ProcessTouchUp(unsigned long touchId)
{
    Input::HandleTouch(Input::TouchState::UP, touchId, 0, 0);
}
