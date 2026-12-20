#include "scene_parser.h"
#include "file_system.h"
#include "component/component.h"
#include "nlohmann/json.hpp"
#include "json_common/json_common.h"
#include "resources/resources.h"

namespace SceneParser
{
    struct ComponentInfo
    {
        std::string Name;
        nlohmann::json Data;
    };

    struct GameObjectInfo
    {
        std::string Name;
        bool Active = true;
        Vector3 Position;
        Quaternion Rotation;
        Vector3 Scale;
        std::vector<ComponentInfo> Components;
    };

    struct SceneSettings
    {
        std::string Skybox;
    };

    struct SceneInfo
    {
        SceneSettings Settings;
        std::vector<GameObjectInfo> GameObjects;
    };

    void from_json(const nlohmann::json& json, ComponentInfo& info)
    {
        json.at("Name").get_to(info.Name);
        json.at("Data").get_to(info.Data);
    }

    void from_json(const nlohmann::json& json, GameObjectInfo& info)
    {
        json.at("Name").get_to(info.Name);
        if (json.contains("Active"))
            json.at("Active").get_to(info.Active);
        json.at("Position").get_to(info.Position);
        json.at("Rotation").get_to(info.Rotation);
        json.at("Scale").get_to(info.Scale);
        if (json.contains("Components"))
            json.at("Components").get_to(info.Components);
    }

    void from_json(const nlohmann::json& json, SceneSettings& settings)
    {
        if (json.contains("Skybox"))
            json.at("Skybox").get_to(settings.Skybox);
    }

    void from_json(const nlohmann::json& json, SceneInfo& info)
    {
        if (json.contains("Settings"))
            json.at("Settings").get_to(info.Settings);
        json.at("GameObjects").get_to(info.GameObjects);
    }

    std::shared_ptr<Scene> Parse(const std::filesystem::path& path)
    {
        std::string sceneText = FileSystem::ReadFile(FileSystem::GetBuildResourcesPath() / path);
        nlohmann::json sceneJson = nlohmann::json::parse(sceneText);

        SceneInfo sceneInfo;
        sceneJson.get_to(sceneInfo);

        std::shared_ptr<Scene> scene = std::make_shared<Scene>();

        scene->SetLoading(true);
        std::shared_ptr<Worker::Task> loadingTask = Worker::CreateTask([scene](){ scene->SetLoading(false); }, Worker::Priority::LOADING);

        for (const GameObjectInfo& info : sceneInfo.GameObjects)
        {
            std::shared_ptr<GameObject> go = GameObject::Create(info.Name, scene);
            go->Active = info.Active;

            go->SetLocalPosition(info.Position);
            go->SetLocalRotation(info.Rotation);
            go->SetLocalScale(info.Scale);

            for (const ComponentInfo& componentInfo: info.Components)
            {
                std::shared_ptr<Worker::Task> componentTask = Component::CreateComponentAsync(componentInfo.Name, componentInfo.Data, [go](std::shared_ptr<Component> component)
                                                                                              { go->AddComponent(component); });
                loadingTask->AddDependency(componentTask);
            }
        }

        if (!sceneInfo.Settings.Skybox.empty())
        {
            std::shared_ptr<Worker::Task> skyboxTask = Resources::LoadAsync<Texture>(sceneInfo.Settings.Skybox, [scene](std::shared_ptr<Texture> skybox)
                                                                                     { scene->SetSkybox(skybox); });
            loadingTask->AddDependency(skyboxTask);
        }

        loadingTask->Schedule();

        return scene;
    }
}
