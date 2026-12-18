#if RENDER_ENGINE_EDITOR

#include "hierarchy.h"
#include "gameObject/gameObject.h"

std::unordered_set<std::shared_ptr<GameObject>> &Hierarchy::GetSelectedGameObjects()
{
    static std::unordered_set<std::shared_ptr<GameObject>> selectedGameObjects;
    return selectedGameObjects;
}

void Hierarchy::SelectGameObject(const std::shared_ptr<GameObject>& gameObject, bool additive)
{
    std::unordered_set<std::shared_ptr<GameObject>>& selectedGameObjects = GetSelectedGameObjects();

    if (!additive)
    {
        selectedGameObjects.clear();
        if (gameObject)
            selectedGameObjects.insert(gameObject);
        return;
    }

    if (!gameObject)
        return;

    if (selectedGameObjects.contains(gameObject))
        selectedGameObjects.erase(gameObject);
    else
        selectedGameObjects.insert(gameObject);
}

#endif
