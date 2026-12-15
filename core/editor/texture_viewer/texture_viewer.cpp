#include "texture_viewer.h"

#include "texture/texture.h"
#include "types/graphics_backend_buffer_descriptor.h"
#include "vector2/vector2.h"
#include "vector3/vector3.h"
#include "resources/resources.h"

#include <algorithm>
#include <string>

std::string TextureViewer::s_SelectedTextureName;
Vector4I TextureViewer::s_ColorMask;
Vector2 TextureViewer::s_MinMaxValues;
bool TextureViewer::s_LinearizeDepth;
int TextureViewer::s_TextureSlice = 0;
int TextureViewer::s_TextureMip = 0;
std::function<void(const std::string&)> TextureViewer::s_TextureRegisteredCallback = nullptr;

std::vector<TextureResources> TextureViewer::s_SelectedTextureCopyMips;
GraphicsBackendTextureDescriptor TextureViewer::s_SelectedTextureCopyDescriptor{};
std::shared_ptr<Shader> TextureViewer::s_CopyShaders[2];
std::shared_ptr<RingBuffer> TextureViewer::s_DataBuffer = nullptr;
FileWatcher TextureViewer::s_FileWatcher;

void TextureViewer::RegisterTexture(const std::shared_ptr<TextureView>& textureView, const std::string& name)
{
	if (s_TextureRegisteredCallback)
		s_TextureRegisteredCallback(name);

	if (s_SelectedTextureName == name && textureView && textureView->GetTexture())
	{
		const bool filesChanged = s_FileWatcher.FilesChanged();
		if (!s_CopyShaders[0] || filesChanged)
		{
			if (!s_CopyShaders[0])
				s_FileWatcher.AddFile("core_resources/shaders/editor/texture_viewer/texture_viewer_copy.hlsl");

			s_CopyShaders[0] = Resources::LoadShader("core_resources/shaders/editor/texture_viewer/texture_viewer_copy", {}, filesChanged);
			s_CopyShaders[1] = Resources::LoadShader("core_resources/shaders/editor/texture_viewer/texture_viewer_copy", {"TEXTURE_2D_ARRAY"}, filesChanged);
		}

		const std::shared_ptr<Texture> texture = textureView->GetTexture();
		const GraphicsBackendTextureDescriptor& srcDesc = texture->GetTextureDescriptor();

		const std::shared_ptr<Shader> shader = s_CopyShaders[srcDesc.Type == TextureType::TEXTURE_2D_ARRAY ? 1 : 0];
		if (!shader || !shader->IsValid())
			return;

		struct
		{
			Vector2I Size;
			Vector2 MinMax;

			Vector4I ColorMask;

			uint32_t Mip;
			uint32_t Padding0;
			uint32_t TextureSlice;
			uint32_t ShouldLinearizeDepth;
		} data{};

		if (!s_DataBuffer)
		{
			// Constant buffer offsets must be 256-byte aligned, each mip dispatch takes one slot
			GraphicsBackendBufferDescriptor bufferDesc{};
			bufferDesc.AllowCPUWrites = true;
			bufferDesc.Size = 256 * 16;

			s_DataBuffer = std::make_shared<RingBuffer>(bufferDesc, "TextureViewer/Data");
		}

		// Copies are always plain 2D: the shader writes to RWTexture2D, slices are picked via TextureSlice
		GraphicsBackendTextureDescriptor copyDesc{};
		copyDesc.Type = TextureType::TEXTURE_2D;
		copyDesc.Width = srcDesc.Width;
		copyDesc.Height = srcDesc.Height;
		copyDesc.MipLevels = std::max(srcDesc.MipLevels, 1u);
		copyDesc.Format = GraphicsBackend::Current()->IsDepthFormat(srcDesc.Format) ? TextureInternalFormat::R32F : srcDesc.Format;
		copyDesc.Linear = srcDesc.Linear;
		copyDesc.ReadWrite = true;
		copyDesc.RenderTarget = false;

		if (s_SelectedTextureCopyMips.empty() || s_SelectedTextureCopyDescriptor != copyDesc)
		{
			s_SelectedTextureCopyDescriptor = copyDesc;
			s_SelectedTextureCopyMips.clear();
			s_SelectedTextureCopyMips.resize(copyDesc.MipLevels);

			for (uint32_t mip = 0; mip < copyDesc.MipLevels; ++mip)
			{
				GraphicsBackendTextureDescriptor mipDesc = copyDesc;
				mipDesc.Width = std::max(copyDesc.Width >> mip, 1u);
				mipDesc.Height = std::max(copyDesc.Height >> mip, 1u);
				mipDesc.MipLevels = 1;

				const std::string mipSuffix = " Mip" + std::to_string(mip);

				TextureResources& mipCopy = s_SelectedTextureCopyMips[mip];
				mipCopy.Texture = std::make_shared<Texture>(mipDesc, "Texture Viewer Copy" + mipSuffix);

				GraphicsBackendTextureViewDescriptor viewDesc{};
				viewDesc.Format = mipDesc.Format;
				mipCopy.View = std::make_shared<TextureView>(mipCopy.Texture, viewDesc, "Texture Viewer Copy View" + mipSuffix);

				viewDesc.ReadWrite = true;
				mipCopy.RWView = std::make_shared<TextureView>(mipCopy.Texture, viewDesc, "Texture Viewer Copy RW View" + mipSuffix);
			}
		}

		GraphicsBackend::Current()->BeginComputePass("Texture Viewer Copy");

		for (uint32_t mip = 0; mip < s_SelectedTextureCopyMips.size(); ++mip)
		{
			const TextureResources& mipCopy = s_SelectedTextureCopyMips[mip];

			data.Size = Vector2I(mipCopy.Texture->GetWidth(), mipCopy.Texture->GetHeight());
			data.ColorMask = s_ColorMask;
			data.MinMax = s_MinMaxValues;
			data.Mip = mip;
			data.TextureSlice = s_TextureSlice;
			data.ShouldLinearizeDepth = s_LinearizeDepth;

			const uint64_t offset = s_DataBuffer->SetData(&data, 0, sizeof(data));
			GraphicsBackend::Current()->BindConstantBuffer(s_DataBuffer->GetBackendBuffer(), 0, offset, sizeof(data));

			GraphicsBackend::Current()->BindTexture(textureView->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindRWTexture(mipCopy.RWView->GetBackendTextureView(), 0);

			GraphicsBackend::Current()->UseProgram(shader->GetProgram());
			GraphicsBackend::Current()->Dispatch(data.Size.x, data.Size.y, 1);
		}

		GraphicsBackend::Current()->EndComputePass();
	}
}

void TextureViewer::SetSelectedTextureName(const std::string& name)
{
	s_SelectedTextureName = name;
}

void TextureViewer::SetColorMask(Vector4I mask)
{
	s_ColorMask = mask;
}

void TextureViewer::SetMinMaxValues(Vector2 minMax)
{
	s_MinMaxValues = minMax;
}

void TextureViewer::SetLinearizeDepth(bool linearize)
{
	s_LinearizeDepth = linearize;
}

void TextureViewer::SetTextureSlice(int slice)
{
	s_TextureSlice = slice;
}

void TextureViewer::SetTextureMip(int mip)
{
	s_TextureMip = mip;
}

void TextureViewer::SetTextureRegisteredCallback(std::function<void(const std::string&)> callback)
{
	s_TextureRegisteredCallback = std::move(callback);
}

std::shared_ptr<TextureView> TextureViewer::GetSelectedTextureCopy()
{
	if (s_SelectedTextureCopyMips.empty())
		return nullptr;

	const int mip = std::clamp(s_TextureMip, 0, static_cast<int>(s_SelectedTextureCopyMips.size()) - 1);
	return s_SelectedTextureCopyMips[mip].View;
}

int TextureViewer::GetSelectedTextureMipCount()
{
	return static_cast<int>(s_SelectedTextureCopyMips.size());
}
