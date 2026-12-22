#include "graphics_backend_api_base.h"
#include "graphics_backend_api_opengl.h"
#include "graphics_backend_api_metal.h"
#include "graphics_backend_api_dx12.h"
#include "enums/texture_internal_format.h"
#include "enums/texture_type.h"
#include "enums/framebuffer_attachment.h"
#include "enums/cubemap_face.h"
#include "types/graphics_backend_texture.h"
#include "types/graphics_backend_sampler.h"
#include "types/graphics_backend_buffer.h"
#include "types/graphics_backend_geometry.h"
#include "types/graphics_backend_shader_object.h"
#include "types/graphics_backend_program.h"
#include "types/graphics_backend_program_descriptor.h"
#include "types/graphics_backend_buffer_view.h"
#include "types/graphics_backend_texture_view.h"
#include "enums/indices_data_type.h"
#include "arguments.h"
#include "debug.h"
#include "hash.h"

#include <functional>

namespace BaseBackendLocal
{
    template<typename T>
    void DeleteResources(std::vector<T>& deletedResources, std::mutex& mutex, const std::function<void(T&)>& deleteFunction)
    {
        // Other threads can add resources at any time, and delete functions can add more resources themselves,
        // so take the current ones and delete them without holding the lock. The ones added meanwhile are deleted next time
        std::vector<T> resources;
        {
            std::lock_guard<std::mutex> lock(mutex);
            resources.swap(deletedResources);
        }

        for (T& resource : resources)
            deleteFunction(resource);
    }
}

GraphicsBackendBase *GraphicsBackendBase::Create()
{
    const bool openGL = Arguments::Contains("-opengl");
    const bool dx12 = Arguments::Contains("-dx12");
    const bool metal = Arguments::Contains("-metal");

#ifdef RENDER_BACKEND_OPENGL
#if RENDER_ENGINE_WINDOWS
    if (openGL && !dx12)
#endif
    {
        return new GraphicsBackendOpenGL();
    }
#endif

#ifdef RENDER_BACKEND_METAL
    return new GraphicsBackendMetal();
#endif

#ifdef RENDER_BACKEND_DX12
    return new GraphicsBackendDX12();
#endif

    return nullptr;
}

void GraphicsBackendBase::Init(void* data)
{
    m_MainThreadId = std::this_thread::get_id();
}

void GraphicsBackendBase::InitNewFrame()
{
    m_DrawCallCount = 0;
}

void GraphicsBackendBase::IncrementFrameNumber()
{
    ++m_FrameCount;
}

uint64_t GraphicsBackendBase::GetFrameNumber() const
{
    return m_FrameCount;
}

void GraphicsBackendBase::DeleteTexture(const GraphicsBackendTexture& texture)
{
    std::lock_guard<std::mutex> lock(m_DeletedTexturesMutex);

    m_DeletedTextures.emplace_back(texture);
}

void GraphicsBackendBase::DeleteTextureView(const GraphicsBackendTextureView& textureView)
{
    std::lock_guard<std::mutex> lock(m_DeletedTextureViewsMutex);

    m_DeletedTextureViews.emplace_back(textureView);
}

void GraphicsBackendBase::DeleteSampler(const GraphicsBackendSampler& sampler)
{
    std::lock_guard<std::mutex> lock(m_DeletedSamplersMutex);

    m_DeletedSamplers.emplace_back(sampler);
}

void GraphicsBackendBase::DeleteBuffer(const GraphicsBackendBuffer& buffer)
{
    std::lock_guard<std::mutex> lock(m_DeletedBuffersMutex);

    m_DeletedBuffers.emplace_back(buffer);
}

void GraphicsBackendBase::DeleteBufferView(const GraphicsBackendBufferView& bufferView)
{
    std::lock_guard<std::mutex> lock(m_DeletedBufferViewsMutex);

    m_DeletedBufferViews.emplace_back(bufferView);
}

void GraphicsBackendBase::DeleteGeometry(const GraphicsBackendGeometry &geometry)
{
    std::lock_guard<std::mutex> lock(m_DeletedGeometriesMutex);
    m_DeletedGeometries.emplace_back(geometry);
}

void GraphicsBackendBase::DeleteShader(GraphicsBackendShaderObject shader)
{
    std::lock_guard<std::mutex> lock(m_DeletedShadersMutex);
    m_DeletedShaders.emplace_back(shader);
}

void GraphicsBackendBase::DeleteProgram(GraphicsBackendProgram program)
{
    std::lock_guard<std::mutex> lock(m_DeletedProgramsMutex);
    m_DeletedPrograms.emplace_back(program);
}

void GraphicsBackendBase::UseProgram(const GraphicsBackendProgram& program)
{
    m_CurrentProgram = program;
}

void GraphicsBackendBase::BindResources()
{
    auto RequiresBinding = [](uint32_t bindingMask, uint32_t dirtyMask, uint32_t binding)
        {
            const uint32_t bindingBit = 1 << binding;
            return (bindingMask & bindingBit) != 0 && (dirtyMask & bindingBit) != 0;
        };

    const GraphicsBackendProgram& program = m_CurrentProgram;

    for (const auto& pair: m_BoundTextures)
    {
        if (RequiresBinding(program.TextureBindings, m_BoundTexturesDirtyMask, pair.first))
        {
            BindTexture_Internal(pair.second, pair.first);
            m_BoundTexturesDirtyMask &= ~(1 << pair.first);
        }
    }

    for (const auto& pair : m_BoundRWTextures)
    {
        if (RequiresBinding(program.RWTextureBindings, m_BoundRWTexturesDirtyMask, pair.first))
        {
            BindRWTexture_Internal(pair.second, pair.first);
            m_BoundRWTexturesDirtyMask &= ~(1 << pair.first);
        }
    }

    for (const auto& pair: m_BoundSamplers)
    {
        if (RequiresBinding(program.SamplerBindings, m_BoundSamplersDirtyMask, pair.first))
        {
            BindSampler_Internal(pair.second, pair.first);
            m_BoundSamplersDirtyMask &= ~(1 << pair.first);
        }
    }

    for (const auto& pair: m_BoundBuffers)
    {
        const GraphicsBackendBufferView& view = pair.second;
        if (RequiresBinding(program.BufferBindings, m_BoundBuffersDirtyMask, pair.first))
        {
            BindBuffer_Internal(view, pair.first);
            m_BoundBuffersDirtyMask &= ~(1 << pair.first);
        }
    }

    for (const auto& pair: m_BoundConstantBuffers)
    {
        const BufferBindInfo& info = pair.second;
        if (RequiresBinding(program.ConstantBufferBindings, m_BoundConstantBuffersDirtyMask, pair.first))
        {
            BindConstantBuffer_Internal(info.Buffer, pair.first, info.Offset, info.Size);
            m_BoundConstantBuffersDirtyMask &= ~(1 << pair.first);
        }
    }

    for (const auto& pair : m_BoundRWBuffers)
    {
        const GraphicsBackendBufferView& view = pair.second;
        if (RequiresBinding(program.RWBufferBindings, m_BoundRWBuffersDirtyMask, pair.first))
        {
            BindRWBuffer_Internal(view, pair.first);
            m_BoundRWBuffersDirtyMask &= ~(1 << pair.first);
        }
    }

    for (const auto& pair : m_BoundTLASes)
    {
        const GraphicsBackendTLAS& tlas = pair.second;
        if (RequiresBinding(program.TLASBindings, m_BoundTLASesDirtyMask, pair.first))
        {
            BindTLAS_Internal(tlas, pair.first);
            m_BoundTLASesDirtyMask &= ~(1 << pair.first);
        }
    }
}

void GraphicsBackendBase::DeleteResources()
{
    // Resources are unbound here and not in the Delete functions, because those are called from any thread
    // and only the main thread can access bound resources.
    // Texture views keep their texture alive, so a texture is added after its views. Processing textures first guarantees that
    // views of a deleted texture are unbound in the same call
    BaseBackendLocal::DeleteResources<GraphicsBackendTexture>(m_DeletedTextures, m_DeletedTexturesMutex, [this](GraphicsBackendTexture& texture) { DeleteTexture_Internal(texture); });
    BaseBackendLocal::DeleteResources<GraphicsBackendTextureView>(m_DeletedTextureViews, m_DeletedTextureViewsMutex, [this](GraphicsBackendTextureView& textureView)
    {
        auto isDeleted = [&textureView](const auto& pair) { return pair.second.TextureView == textureView.TextureView; };
        std::erase_if(m_BoundTextures, isDeleted);
        std::erase_if(m_BoundRWTextures, isDeleted);
        DeleteTextureView_Internal(textureView);
    });
    BaseBackendLocal::DeleteResources<GraphicsBackendSampler>(m_DeletedSamplers, m_DeletedSamplersMutex, [this](GraphicsBackendSampler& sampler)
    {
        std::erase_if(m_BoundSamplers, [&sampler](const auto& pair) { return pair.second.Sampler == sampler.Sampler; });
        DeleteSampler_Internal(sampler);
    });
    BaseBackendLocal::DeleteResources<GraphicsBackendBuffer>(m_DeletedBuffers, m_DeletedBuffersMutex, [this](GraphicsBackendBuffer& buffer)
    {
        std::erase_if(m_BoundConstantBuffers, [&buffer](const auto& pair) { return pair.second.Buffer.Buffer == buffer.Buffer; });
        DeleteBuffer_Internal(buffer);
    });
    BaseBackendLocal::DeleteResources<GraphicsBackendBufferView>(m_DeletedBufferViews, m_DeletedBufferViewsMutex, [this](GraphicsBackendBufferView& bufferView)
    {
        auto isDeleted = [&bufferView](const auto& pair) { return pair.second.BufferView == bufferView.BufferView; };
        std::erase_if(m_BoundBuffers, isDeleted);
        std::erase_if(m_BoundRWBuffers, isDeleted);
        DeleteBufferView_Internal(bufferView);
    });
    BaseBackendLocal::DeleteResources<GraphicsBackendGeometry>(m_DeletedGeometries, m_DeletedGeometriesMutex, [this](GraphicsBackendGeometry& geometry) { DeleteGeometry_Internal(geometry); });
    BaseBackendLocal::DeleteResources<GraphicsBackendShaderObject>(m_DeletedShaders, m_DeletedShadersMutex, [this](GraphicsBackendShaderObject& shader) { DeleteShader_Internal(shader); });
    BaseBackendLocal::DeleteResources<GraphicsBackendProgram>(m_DeletedPrograms, m_DeletedProgramsMutex, [this](GraphicsBackendProgram& program) { DeleteProgram_Internal(program); });
    BaseBackendLocal::DeleteResources<GraphicsBackendBLAS>(m_DeletedBLASes, m_DeletedBLASesMutex, [this](GraphicsBackendBLAS& BLAS) { DeleteBLAS_Internal(BLAS); });
    BaseBackendLocal::DeleteResources<GraphicsBackendTLAS>(m_DeletedTLASes, m_DeletedTLASesMutex, [this](GraphicsBackendTLAS& TLAS)
    {
        std::erase_if(m_BoundTLASes, [&TLAS](const auto& pair) { return pair.second.TLAS == TLAS.TLAS; });
        DeleteTLAS_Internal(TLAS);
    });
}

void GraphicsBackendBase::BindTexture(const GraphicsBackendTextureView& textureView, uint32_t index)
{
    m_BoundTextures[index] = textureView;
    m_BoundTexturesDirtyMask |= 1 << index;
}

void GraphicsBackendBase::BindSampler(const GraphicsBackendSampler& sampler, uint32_t index)
{
    m_BoundSamplers[index] = sampler;
    m_BoundSamplersDirtyMask |= 1 << index;
}

void GraphicsBackendBase::BindTextureSampler(const GraphicsBackendTextureView& textureView, const GraphicsBackendSampler& sampler, uint32_t index)
{
    BindTexture(textureView, index);
    BindSampler(sampler, index);
}

void GraphicsBackendBase::BindRWTexture(const GraphicsBackendTextureView& textureView, uint32_t index)
{
    m_BoundRWTextures[index] = textureView;
    m_BoundRWTexturesDirtyMask |= 1 << index;
}

void GraphicsBackendBase::UploadImagePixels(const GraphicsBackendTexture& texture, int level, int width, int height, int depth, int imageSize, const void* pixelsData)
{
    UploadImagePixels(texture, level, CubemapFace::POSITIVE_X, width, height, depth, imageSize, pixelsData);
}

void GraphicsBackendBase::BindBuffer(const GraphicsBackendBufferView& bufferView, uint32_t index)
{
    m_BoundBuffers[index] = bufferView;
    m_BoundBuffersDirtyMask |= 1 << index;
}

void GraphicsBackendBase::BindConstantBuffer(const GraphicsBackendBuffer& buffer, uint32_t index, int offset, int size)
{
    m_BoundConstantBuffers[index] = BufferBindInfo{buffer, BufferType::CONSTANT_BUFFER, offset, size};
    m_BoundConstantBuffersDirtyMask |= 1 << index;
}

void GraphicsBackendBase::BindRWBuffer(const GraphicsBackendBufferView& bufferView, uint32_t index)
{
    m_BoundRWBuffers[index] = bufferView;
    m_BoundRWBuffersDirtyMask |= 1 << index;
}

GraphicsBackendProgram GraphicsBackendBase::CreateProgram(uint64_t programPtr, const GraphicsBackendProgramDescriptor& descriptor)
{
    GraphicsBackendProgram program{};
    program.Program = programPtr;
    program.Type = descriptor.Type;
    program.ThreadGroupSize = descriptor.ThreadGroupSize;
    program.BufferBindings = 0;
    program.TextureBindings = 0;
    program.SamplerBindings = 0;
    program.RWTextureBindings = 0;
    program.RWBufferBindings = 0;

    for (const auto& pair : *descriptor.Buffers)
    {
        const std::shared_ptr<GraphicsBackendBufferInfo>& buffer = pair.second;
        if (buffer->GetBufferType() == BufferType::CONSTANT_BUFFER)
            program.ConstantBufferBindings |= 1 << buffer->GetBinding();
        else if (buffer->GetReadWrite())
            program.RWBufferBindings |= 1 << buffer->GetBinding();
        else
            program.BufferBindings |= 1 << buffer->GetBinding();
    }

    for (const auto& pair : *descriptor.Textures)
    {
        const GraphicsBackendTextureInfo& texture = pair.second;
        if (texture.ReadWrite)
            program.RWTextureBindings |= 1 << texture.Binding;
        else
			program.TextureBindings |= 1 << texture.Binding;
    }

    for (const auto& pair : *descriptor.Samplers)
        program.SamplerBindings |= 1 << pair.second.Binding;

    for (const auto& pair : *descriptor.TLASes)
        program.TLASBindings |= 1 << pair.second.Binding;

    return program;
}

void GraphicsBackendBase::EndRenderPass()
{
    m_StencilDescriptor = {};
    m_DepthDescriptor = {};
    m_RasterizerDescriptor = {};
    m_BlendDescriptor = {};
}

void GraphicsBackendBase::SetStencilState(const GraphicsBackendStencilDescriptor& stencilDescriptor)
{
    m_StencilDescriptor = stencilDescriptor;
}

const GraphicsBackendStencilDescriptor& GraphicsBackendBase::GetStencilDescriptor() const
{
    return m_StencilDescriptor;
}

void GraphicsBackendBase::SetDepthState(const GraphicsBackendDepthDescriptor& depthDescriptor)
{
    m_DepthDescriptor = depthDescriptor;
}

const GraphicsBackendDepthDescriptor& GraphicsBackendBase::GetDepthState() const
{
    return m_DepthDescriptor;
}

void GraphicsBackendBase::SetRasterizerState(const GraphicsBackendRasterizerDescriptor& rasterizerDescriptor)
{
    m_RasterizerDescriptor = rasterizerDescriptor;
}

const GraphicsBackendRasterizerDescriptor& GraphicsBackendBase::GetRasterizerState() const
{
    return m_RasterizerDescriptor;
}

void GraphicsBackendBase::SetBlendState(const GraphicsBackendBlendDescriptor& blendDescriptor)
{
    m_BlendDescriptor = blendDescriptor;
}

const GraphicsBackendBlendDescriptor& GraphicsBackendBase::GetBlendState() const
{
    return m_BlendDescriptor;
}

bool GraphicsBackendBase::IsTexture3D(TextureType type)
{
    return type == TextureType::TEXTURE_2D_ARRAY || type == TextureType::TEXTURE_3D || type == TextureType::TEXTURE_CUBEMAP_ARRAY;
}

bool GraphicsBackendBase::IsCompressedTextureFormat(TextureInternalFormat format)
{
    switch (format)
    {
        case TextureInternalFormat::R8:
        case TextureInternalFormat::R8_SNORM:
        case TextureInternalFormat::R16:
        case TextureInternalFormat::R16_SNORM:
        case TextureInternalFormat::RG8:
        case TextureInternalFormat::RG8_SNORM:
        case TextureInternalFormat::RG16:
        case TextureInternalFormat::RG16_SNORM:
        case TextureInternalFormat::R3_G3_B2:
        case TextureInternalFormat::RGB4:
        case TextureInternalFormat::RGB5:
        case TextureInternalFormat::RGB8:
        case TextureInternalFormat::RGB8_SNORM:
        case TextureInternalFormat::RGB10:
        case TextureInternalFormat::RGB12:
        case TextureInternalFormat::RGB16:
        case TextureInternalFormat::RGBA2:
        case TextureInternalFormat::RGBA4:
        case TextureInternalFormat::RGB5_A1:
        case TextureInternalFormat::RGBA8:
        case TextureInternalFormat::RGBA8_SNORM:
        case TextureInternalFormat::RGB10_A2:
        case TextureInternalFormat::RGB10_A2UI:
        case TextureInternalFormat::RGBA12:
        case TextureInternalFormat::RGBA16:
        case TextureInternalFormat::R16F:
        case TextureInternalFormat::RG16F:
        case TextureInternalFormat::RGB16F:
        case TextureInternalFormat::RGBA16F:
        case TextureInternalFormat::R32F:
        case TextureInternalFormat::RG32F:
        case TextureInternalFormat::RGB32F:
        case TextureInternalFormat::RGBA32F:
        case TextureInternalFormat::R11F_G11F_B10F:
        case TextureInternalFormat::RGB9_E5:
        case TextureInternalFormat::R8I:
        case TextureInternalFormat::R8UI:
        case TextureInternalFormat::R16I:
        case TextureInternalFormat::R16UI:
        case TextureInternalFormat::R32I:
        case TextureInternalFormat::R32UI:
        case TextureInternalFormat::RG8I:
        case TextureInternalFormat::RG8UI:
        case TextureInternalFormat::RG16I:
        case TextureInternalFormat::RG16UI:
        case TextureInternalFormat::RG32I:
        case TextureInternalFormat::RG32UI:
        case TextureInternalFormat::RGB8I:
        case TextureInternalFormat::RGB8UI:
        case TextureInternalFormat::RGB16I:
        case TextureInternalFormat::RGB16UI:
        case TextureInternalFormat::RGB32I:
        case TextureInternalFormat::RGB32UI:
        case TextureInternalFormat::RGBA8I:
        case TextureInternalFormat::RGBA8UI:
        case TextureInternalFormat::RGBA16I:
        case TextureInternalFormat::RGBA16UI:
        case TextureInternalFormat::RGBA32I:
        case TextureInternalFormat::RGBA32UI:
        case TextureInternalFormat::DEPTH_32:
        case TextureInternalFormat::DEPTH_24:
        case TextureInternalFormat::DEPTH_16:
        case TextureInternalFormat::DEPTH_32_STENCIL_8:
        case TextureInternalFormat::DEPTH_24_STENCIL_8:
            return false;
        case TextureInternalFormat::BC1_RGB:
        case TextureInternalFormat::BC1_RGBA:
        case TextureInternalFormat::BC2:
        case TextureInternalFormat::BC3:
        case TextureInternalFormat::BC4:
        case TextureInternalFormat::BC5:
        case TextureInternalFormat::BC6H:
        case TextureInternalFormat::BC7:
        case TextureInternalFormat::ASTC_4X4:
        case TextureInternalFormat::ASTC_5X5:
        case TextureInternalFormat::ASTC_6X6:
        case TextureInternalFormat::ASTC_8X8:
        case TextureInternalFormat::ASTC_10X10:
        case TextureInternalFormat::ASTC_12X12:
            return true;
    }
}

int GraphicsBackendBase::GetBlockSize(TextureInternalFormat format)
{
    switch (format)
    {
        case TextureInternalFormat::BC1_RGB:
        case TextureInternalFormat::BC1_RGBA:
        case TextureInternalFormat::BC2:
        case TextureInternalFormat::BC3:
        case TextureInternalFormat::BC4:
        case TextureInternalFormat::BC5:
        case TextureInternalFormat::BC6H:
        case TextureInternalFormat::BC7:
        case TextureInternalFormat::ASTC_4X4:
            return 4;
        case TextureInternalFormat::ASTC_5X5:
            return 5;
        case TextureInternalFormat::ASTC_6X6:
            return 6;
        case TextureInternalFormat::ASTC_8X8:
            return 8;
        case TextureInternalFormat::ASTC_10X10:
            return 10;
        case TextureInternalFormat::ASTC_12X12:
            return 12;
        default:
            return 0;
    }
}

int GraphicsBackendBase::GetBlockBytes(TextureInternalFormat format)
{
    switch (format)
    {
        case TextureInternalFormat::BC1_RGB:
        case TextureInternalFormat::BC1_RGBA:
        case TextureInternalFormat::BC4:
            return 8;
        case TextureInternalFormat::BC2:
        case TextureInternalFormat::BC3:
        case TextureInternalFormat::BC5:
        case TextureInternalFormat::BC6H:
        case TextureInternalFormat::BC7:
        case TextureInternalFormat::ASTC_4X4:
        case TextureInternalFormat::ASTC_5X5:
        case TextureInternalFormat::ASTC_6X6:
        case TextureInternalFormat::ASTC_8X8:
        case TextureInternalFormat::ASTC_10X10:
        case TextureInternalFormat::ASTC_12X12:
            return 16;
        default:
            return 0;
    }
}

bool GraphicsBackendBase::IsDepthFormat(TextureInternalFormat format)
{
    return format == TextureInternalFormat::DEPTH_16 ||
            format == TextureInternalFormat::DEPTH_24 ||
            format == TextureInternalFormat::DEPTH_32 ||
            format == TextureInternalFormat::DEPTH_24_STENCIL_8 ||
            format == TextureInternalFormat::DEPTH_32_STENCIL_8;
}

bool GraphicsBackendBase::IsDepthAttachment(FramebufferAttachment attachment)
{
    return attachment == FramebufferAttachment::DEPTH_ATTACHMENT ||
            attachment == FramebufferAttachment::STENCIL_ATTACHMENT ||
            attachment == FramebufferAttachment::DEPTH_STENCIL_ATTACHMENT;
}

bool GraphicsBackendBase::IsMainThread() const
{
    return std::this_thread::get_id() == m_MainThreadId;
}

bool GraphicsBackendBase::IsBoundResourcesDirty() const
{
	return (m_BoundTexturesDirtyMask & m_CurrentProgram.TextureBindings) != 0 || 
        (m_BoundRWTexturesDirtyMask & m_CurrentProgram.RWTextureBindings) != 0 || 
        (m_BoundSamplersDirtyMask & m_CurrentProgram.SamplerBindings) != 0 ||
		(m_BoundBuffersDirtyMask & m_CurrentProgram.BufferBindings) != 0 ||
        (m_BoundRWBuffersDirtyMask & m_CurrentProgram.RWBufferBindings) != 0 || 
        (m_BoundConstantBuffersDirtyMask & m_CurrentProgram.ConstantBufferBindings) != 0;
}

size_t GraphicsBackendBase::GetDepthDescriptorHash(const GraphicsBackendDepthDescriptor& depthDescriptor)
{
    size_t hash = 0;
    hash = Hash::Combine(hash, std::hash<bool>{}(depthDescriptor.Enabled));
    hash = Hash::Combine(hash, std::hash<bool>{}(depthDescriptor.WriteDepth));
    hash = Hash::Combine(hash, std::hash<ComparisonFunction>{}(depthDescriptor.DepthFunction));
    return hash;
}

size_t GraphicsBackendBase::GetStencilOperationDescriptorHash(const GraphicsBackendStencilOperationDescriptor& stencilOperationDescriptor)
{
    size_t hash = 0;
    hash = Hash::Combine(hash, std::hash<StencilOperation>{}(stencilOperationDescriptor.FailOp));
    hash = Hash::Combine(hash, std::hash<StencilOperation>{}(stencilOperationDescriptor.DepthFailOp));
    hash = Hash::Combine(hash, std::hash<StencilOperation>{}(stencilOperationDescriptor.PassOp));
    hash = Hash::Combine(hash, std::hash<ComparisonFunction>{}(stencilOperationDescriptor.ComparisonFunction));
    return hash;
}

size_t GraphicsBackendBase::GetStencilDescriptorHash(const GraphicsBackendStencilDescriptor& stencilDescriptor)
{
    size_t hash = 0;
    hash = Hash::Combine(hash, std::hash<bool>{}(stencilDescriptor.Enabled));
    hash = Hash::Combine(hash, std::hash<uint8_t>{}(stencilDescriptor.ReadMask));
    hash = Hash::Combine(hash, std::hash<uint8_t>{}(stencilDescriptor.WriteMask));
    hash = Hash::Combine(hash, GetStencilOperationDescriptorHash(stencilDescriptor.FrontFaceOpDescriptor));
    hash = Hash::Combine(hash, GetStencilOperationDescriptorHash(stencilDescriptor.BackFaceOpDescriptor));
    return hash;
}

size_t GraphicsBackendBase::GetRasterizerDescriptorHash(const GraphicsBackendRasterizerDescriptor& rasterizerDescriptor)
{
    size_t hash = 0;
    hash = Hash::Combine(hash, std::hash<CullFace>{}(rasterizerDescriptor.Face));
    hash = Hash::Combine(hash, std::hash<CullFaceOrientation>{}(rasterizerDescriptor.Orientation));
    return hash;
}

size_t GraphicsBackendBase::GetBlendDescriptorHash(const GraphicsBackendBlendDescriptor& blendDescriptor)
{
    size_t hash = 0;
    hash = Hash::Combine(hash, std::hash<bool>{}(blendDescriptor.Enabled));
    hash = Hash::Combine(hash, std::hash<BlendFactor>{}(blendDescriptor.SourceFactor));
    hash = Hash::Combine(hash, std::hash<BlendFactor>{}(blendDescriptor.DestinationFactor));
    hash = Hash::Combine(hash, std::hash<ColorWriteMask>{}(blendDescriptor.ColorWriteMask));
    return hash;
}

std::string GraphicsBackendBase::GetShaderTypeName(ShaderType shaderType)
{
    switch (shaderType)
    {
    case ShaderType::VERTEX_SHADER:
        return "vs";
    case ShaderType::FRAGMENT_SHADER:
        return "ps";
    case ShaderType::COMPUTE_SHADER:
        return "cs";
    default:
        return "Unknown";
    }
}

uint32_t GraphicsBackendBase::GetFormatSize(TextureInternalFormat format)
{
    switch (format)
    {
        case TextureInternalFormat::R8:
        case TextureInternalFormat::R8_SNORM:
        case TextureInternalFormat::R3_G3_B2:
        case TextureInternalFormat::RGBA2:
        case TextureInternalFormat::R8I:
        case TextureInternalFormat::R8UI:
            return 1;

        case TextureInternalFormat::R16:
        case TextureInternalFormat::R16_SNORM:
        case TextureInternalFormat::RG8:
        case TextureInternalFormat::RG8_SNORM:
        case TextureInternalFormat::RGB4:
        case TextureInternalFormat::RGB5:
        case TextureInternalFormat::RGBA4:
        case TextureInternalFormat::RGB5_A1:
        case TextureInternalFormat::R16F:
        case TextureInternalFormat::R16I:
        case TextureInternalFormat::R16UI:
        case TextureInternalFormat::RG8I:
        case TextureInternalFormat::RG8UI:
            return 2;

        case TextureInternalFormat::RGB8:
        case TextureInternalFormat::RGB8_SNORM:
        case TextureInternalFormat::RGB8I:
        case TextureInternalFormat::RGB8UI:
            return 3;

        case TextureInternalFormat::RG16:
        case TextureInternalFormat::RG16_SNORM:
        case TextureInternalFormat::RGBA8:
        case TextureInternalFormat::RGBA8_SNORM:
        case TextureInternalFormat::RGB10_A2:
        case TextureInternalFormat::RGB10_A2UI:
        case TextureInternalFormat::RG16F:
        case TextureInternalFormat::R32F:
        case TextureInternalFormat::R11F_G11F_B10F:
        case TextureInternalFormat::RGB9_E5:
        case TextureInternalFormat::R32I:
        case TextureInternalFormat::R32UI:
        case TextureInternalFormat::RG16I:
        case TextureInternalFormat::RG16UI:
        case TextureInternalFormat::RGBA8I:
        case TextureInternalFormat::RGBA8UI:
        case TextureInternalFormat::BGRA8:
        case TextureInternalFormat::BGRA8_SNORM:
            return 4;

        case TextureInternalFormat::RGB16:
        case TextureInternalFormat::RGBA12:
        case TextureInternalFormat::RGB16F:
        case TextureInternalFormat::RGB16I:
        case TextureInternalFormat::RGB16UI:
            return 6;

        case TextureInternalFormat::RGBA16:
        case TextureInternalFormat::RGBA16F:
        case TextureInternalFormat::RG32F:
        case TextureInternalFormat::RG32I:
        case TextureInternalFormat::RG32UI:
        case TextureInternalFormat::RGBA16I:
        case TextureInternalFormat::RGBA16UI:
            return 8;

        case TextureInternalFormat::RGB32F:
        case TextureInternalFormat::RGB32I:
        case TextureInternalFormat::RGB32UI:
            return 12;

        case TextureInternalFormat::RGBA32F:
        case TextureInternalFormat::RGBA32I:
        case TextureInternalFormat::RGBA32UI:
            return 16;

        default:
            return 0;
    }
}

uint32_t GraphicsBackendBase::GetIndicesDataTypeSize(IndicesDataType dataType)
{
	switch (dataType)
	{
	case IndicesDataType::UNSIGNED_BYTE:
		return 1;
	case IndicesDataType::UNSIGNED_SHORT:
		return 2;
	case IndicesDataType::UNSIGNED_INT:
		return 4;
	default:
		return 0;
	}
}

bool GraphicsBackendBase::SupportsPixCapture() const
{
    return false;
}

void GraphicsBackendBase::CapturePixFrame()
{
}

bool GraphicsBackendBase::PollFinishedPixCapture(std::filesystem::path& outPath)
{
    return false;
}

void GraphicsBackendBase::OpenPixCapture(const std::filesystem::path& path)
{
}

bool GraphicsBackendBase::ReadbackBuffer(const GraphicsBackendBuffer& buffer, uint32_t offset, uint32_t size, void* outData)
{
    Debug::LogError("[GraphicsBackend] ReadbackBuffer is not supported by this backend");
    return false;
}

bool GraphicsBackendBase::SupportsRaytracing() const
{
    return false;
}

GraphicsBackendBLAS GraphicsBackendBase::CreateBLAS(const GraphicsBackendBLASDescriptor& descriptor, const std::string& name)
{
    return GraphicsBackendBLAS{};
}

GraphicsBackendTLAS GraphicsBackendBase::CreateTLAS(const std::vector<GraphicsBackendRaytracingInstanceDescriptor>& instanceDescriptors, const std::string& name)
{
    return GraphicsBackendTLAS{};
}

void GraphicsBackendBase::BindTLAS(const GraphicsBackendTLAS& TLAS, uint32_t index)
{
    m_BoundTLASes[index] = TLAS;
    m_BoundTLASesDirtyMask |= 1 << index;
}

void GraphicsBackendBase::DeleteBLAS(GraphicsBackendBLAS& BLAS)
{
    std::lock_guard<std::mutex> lock(m_DeletedBLASesMutex);
    m_DeletedBLASes.push_back(BLAS);
}

void GraphicsBackendBase::DeleteTLAS(GraphicsBackendTLAS& TLAS)
{
    std::lock_guard<std::mutex> lock(m_DeletedTLASesMutex);
    m_DeletedTLASes.emplace_back(TLAS);
}
