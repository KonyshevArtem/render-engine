#include "material.h"
#include "shader/shader.h"
#include "texture/texture.h"
#include "graphics_buffer/graphics_buffer_wrapper.h"
#include "global_constants.h"

#include <utility>

Material::Material(std::shared_ptr<Shader> shader, const std::string& name) :
    m_Name(name),
    m_Shader(std::move(shader))
{
    if (m_Shader && m_Shader->IsValid())
		m_PerMaterialDataBufferWrapper = std::make_shared<GraphicsBufferWrapper>(m_Shader, GlobalConstants::PerMaterialDataBufferName, name);
}

std::shared_ptr<Material> Material::Copy()
{
    std::shared_ptr<Material> material = std::shared_ptr<Material>(new Material());
    material->m_Name = m_Name;
    material->m_Shader = m_Shader;
    material->m_RenderQueue = m_RenderQueue;
    material->m_Textures = m_Textures;
    if (m_PerMaterialDataBufferWrapper)
		material->m_PerMaterialDataBufferWrapper = m_PerMaterialDataBufferWrapper->Copy();
    return material;
}

void Material::SetTexture(const std::string& name, std::shared_ptr<Texture> texture)
{
    if (!m_Shader || !m_Shader->IsValid())
        return;

    const std::unordered_map<std::string, GraphicsBackendTextureInfo>& shaderTextures = m_Shader->GetTextures();
    auto it = shaderTextures.find(name);
    if (it == shaderTextures.end())
        return;

    TextureResources textureResources{};
	textureResources.Texture = texture;

    m_Textures[it->second.Binding] = textureResources;
    ++m_TexturesVersion;
    if (!texture)
	    return;

    GraphicsBackendTextureViewDescriptor viewDesc{};
	viewDesc.Format = texture->GetTextureDescriptor().Format;

	m_Textures[it->second.Binding].View = std::make_shared<TextureView>(texture, viewDesc, name + "_View");

    SetVector(name + "_ST", {0, 0, 1, 1});

    int width = texture->GetWidth();
    int height = texture->GetHeight();
    SetVector(name + "_TexelSize", {static_cast<float>(width), static_cast<float>(height), 1.0f / width, 1.0f / height});
}

void Material::SetVector(const std::string &name, const Vector4 &value)
{
    SetDataToConstantBuffer(name, &value, sizeof(Vector4));
}

void Material::SetFloat(const std::string &name, float value)
{
    SetDataToConstantBuffer(name, &value, sizeof(float));
}

void Material::SetMatrix(const std::string &name, const Matrix4x4 &value)
{
    SetDataToConstantBuffer(name, &value, sizeof(Matrix4x4));
}

void Material::SetInt(const std::string &name, int value)
{
    SetDataToConstantBuffer(name, &value, sizeof(int));
}

void Material::SetDataToConstantBuffer(const std::string &name, const void *data, uint64_t size)
{
    if (m_PerMaterialDataBufferWrapper)
		m_PerMaterialDataBufferWrapper->TrySetVariable(name, data, size);
}

std::shared_ptr<GraphicsBuffer> Material::GetPerMaterialDataBuffer(uint32_t& bindingIndex) const
{
	return m_PerMaterialDataBufferWrapper ? m_PerMaterialDataBufferWrapper->GetBuffer(bindingIndex) : nullptr;
}
