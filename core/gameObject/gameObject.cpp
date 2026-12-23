#include "gameObject.h"
#include "scene/scene.h"
#include "vector4/vector4.h"
#include "component/component.h"
#include "renderer/renderer.h"
#if RENDER_ENGINE_EDITOR
#include "editor/hierarchy.h"
#endif
#include <limits>

std::shared_ptr<GameObject> GameObject::Create(const std::string &name, std::shared_ptr<Scene> scene)
{
    scene = scene ? scene : Scene::Current;
    if (!scene)
        return nullptr;

    auto ptr = std::shared_ptr<GameObject>(new GameObject(name, scene));
    scene->GetRootGameObjects().push_back(ptr);
    return ptr;
}

int RemoveGameObjectFromCollection(GameObject *_go, std::vector<std::shared_ptr<GameObject>> &_collection)
{
    for (int i = 0; i < _collection.size(); ++i)
    {
        auto &gameObject = _collection[i];
        if (gameObject.get() == _go)
        {
            _collection.erase(_collection.begin() + i);
            return i;
        }
    }

    return 0;
}

void GameObject::Destroy()
{
    auto parent = GetParent();
    if (!parent && m_Scene.expired())
        return;

#if RENDER_ENGINE_EDITOR
    auto &selectedGameObjects = Hierarchy::GetSelectedGameObjects();
    for (auto &go : selectedGameObjects)
    {
        if (this == go.get())
        {
            Hierarchy::GetSelectedGameObjects().erase(go);
            break;
        }
    }
#endif

    auto &collection = parent ? parent->Children : m_Scene.lock()->GetRootGameObjects();
    RemoveGameObjectFromCollection(this, collection);
}

// Local scale along one axis that makes the axis as long in world space as it was before.
// _unscaledAxis is the world axis of the gameObject with a local scale of 1.
float CalcLocalScaleForAxis(const Vector4 &_oldAxis, const Vector4 &_unscaledAxis, float _fallback)
{
    const Vector3 oldAxis        = _oldAxis;
    const Vector3 unscaledAxis   = _unscaledAxis;
    const float   unscaledLength = unscaledAxis.Length();

    // the new parent is flattened along this axis, so no local scale can restore the world one
    if (unscaledLength < std::numeric_limits<float>::epsilon())
        return _fallback;

    const float scale = oldAxis.Length() / unscaledLength;
    return Vector3::Dot(oldAxis, unscaledAxis) < 0 ? -scale : scale; // keep mirroring
}

GameObject::GameObject(std::string name, std::shared_ptr<Scene> scene) :
    Name(std::move(name)),
    m_Scene(scene)
{
    static int uniqueIdCounter = 0;

    m_UniqueId = uniqueIdCounter++;
}

std::shared_ptr<GameObject> GameObject::GetParent() const
{
    return !m_Parent.expired() ? m_Parent.lock() : nullptr;
}

void GameObject::SetParent(const std::shared_ptr<GameObject> &newParent, int _index)
{
    if (newParent.get() == this || IsParent(newParent))
        return;

    auto oldParent = GetParent();
    if (oldParent == newParent && _index < 0)
        return;

    auto thisPtr = shared_from_this(); // make pointer copy before removing gameObject from children
    auto pos = GetPosition();
    auto rot = GetRotation();
    const Matrix4x4 oldLocalToWorld = GetLocalToWorldMatrix();

    auto &oldCollection = oldParent ? oldParent->Children : m_Scene.lock()->GetRootGameObjects();
    int oldIndex = RemoveGameObjectFromCollection(this, oldCollection);
    if (oldParent == newParent && _index > oldIndex)
    {
        --_index;
    }

    m_Parent = newParent;

    auto &newCollection = newParent ? newParent->Children : m_Scene.lock()->GetRootGameObjects();
    if (_index < 0 || _index >= newCollection.size())
    {
        newCollection.push_back(thisPtr);
    }
    else
    {
        auto it = newCollection.begin() + _index;
        newCollection.insert(it, thisPtr);
    }

    // only the order among siblings has changed
    if (oldParent == newParent)
        return;

    SetPosition(pos);
    SetRotation(rot);

    // World scale is measured from the matrices, because a product of local scales is wrong
    // when the gameObject is rotated relative to a non-uniformly scaled parent
    const Vector3 oldLocalScale = m_LocalScale;
    SetLocalScale(Vector3::One());
    const Matrix4x4 &unscaled = GetLocalToWorldMatrix();
    SetLocalScale({
            CalcLocalScaleForAxis(oldLocalToWorld * Vector4(1, 0, 0, 0), unscaled * Vector4(1, 0, 0, 0), oldLocalScale.x),
            CalcLocalScaleForAxis(oldLocalToWorld * Vector4(0, 1, 0, 0), unscaled * Vector4(0, 1, 0, 0), oldLocalScale.y),
            CalcLocalScaleForAxis(oldLocalToWorld * Vector4(0, 0, 1, 0), unscaled * Vector4(0, 0, 1, 0), oldLocalScale.z),
    });
}

void GameObject::AddComponent(std::shared_ptr<Component> component)
{
    m_Components.push_back(component);
    component->m_GameObject = shared_from_this();

    std::shared_ptr<Renderer> renderer = std::dynamic_pointer_cast<Renderer>(component);
    if (renderer)
        m_Renderer = renderer;
}

// global
void GameObject::SetPosition(const Vector3 &_position)
{
    auto parent = GetParent();
    if (!parent)
        SetLocalPosition(_position);
    else
        SetLocalPosition(parent->GetWorldToLocalMatrix() * _position.ToVector4(1));
}

void GameObject::SetRotation(const Quaternion &_rotation)
{
    auto parent = GetParent();
    if (!parent)
        SetLocalRotation(_rotation);
    else
        SetLocalRotation(parent->GetRotation().Inverse() * _rotation);
}

Vector3 GameObject::GetPosition()
{
    return GetLocalToWorldMatrix().GetPosition();
}

Quaternion GameObject::GetRotation()
{
    ValidateTransform();
    return m_Rotation;
}

Vector3 GameObject::GetLossyScale()
{
    auto parent = GetParent();
    return parent ? parent->GetLossyScale() * m_LocalScale : m_LocalScale;
}

// local

const Matrix4x4 &GameObject::GetLocalToWorldMatrix()
{
    ValidateTransform();
    return m_LocalToWorldMatrix;
}

const Matrix4x4 &GameObject::GetWorldToLocalMatrix()
{
    ValidateTransform();
    return m_WorldToLocalMatrix;
}

void GameObject::SetLocalPosition(const Vector3 &_position)
{
    m_LocalPosition = _position;
    InvalidateTransform();
}

void GameObject::SetLocalRotation(const Quaternion &_rotation)
{
    m_LocalRotation = _rotation;
    InvalidateTransform();
}

void GameObject::SetLocalScale(const Vector3 &_scale)
{
    m_LocalScale = _scale;
    InvalidateTransform();
}

void GameObject::InvalidateTransform()
{
    m_DirtyTransform = true;

    std::shared_ptr<Renderer> renderer = GetRenderer();
    if (renderer)
        renderer->SetTransformDirty(true);

    for (const auto &child: Children)
    {
        if (child)
            child->InvalidateTransform();
    }
}

void GameObject::ValidateTransform()
{
    if (!m_DirtyTransform)
        return;

    m_DirtyTransform     = false;
    m_LocalToWorldMatrix = Matrix4x4::TRS(m_LocalPosition, m_LocalRotation, m_LocalScale);

    auto parent = GetParent();
    if (parent)
        m_LocalToWorldMatrix = parent->GetLocalToWorldMatrix() * m_LocalToWorldMatrix;

    m_WorldToLocalMatrix = m_LocalToWorldMatrix.Invert();

    m_Rotation = parent ? parent->GetRotation() * m_LocalRotation : m_LocalRotation;
}

// helpers
bool GameObject::IsActiveInHierarchy() const
{
    if (!Active)
        return false;

    const std::shared_ptr<GameObject> parent = GetParent();
    return !parent || parent->IsActiveInHierarchy();
}

bool GameObject::IsParent(const std::shared_ptr<GameObject> &_child) const
{
    if (!_child)
        return false;

    auto parent = _child->GetParent();
    if (!parent)
        return false;

    if (parent.get() == this)
        return true;

    return IsParent(parent);
}