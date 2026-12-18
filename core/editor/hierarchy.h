#if RENDER_ENGINE_EDITOR

#ifndef RENDER_ENGINE_HIERARCHY
#define RENDER_ENGINE_HIERARCHY

#include <memory>
#include <unordered_set>

class GameObject;

namespace Hierarchy
{
    std::unordered_set<std::shared_ptr<GameObject>> &GetSelectedGameObjects();

    // Selects a clicked gameObject: replaces the selection, or with additive toggles it in the selection (Ctrl+click).
    // A null gameObject is a click on empty space and clears the selection unless additive
    void SelectGameObject(const std::shared_ptr<GameObject>& gameObject, bool additive);
};

#endif

#endif
