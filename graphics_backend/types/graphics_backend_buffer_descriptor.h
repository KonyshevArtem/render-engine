#ifndef RENDER_ENGINE_GRAPHICS_BACKEND_BUFFER_DESCRIPTOR_H
#define RENDER_ENGINE_GRAPHICS_BACKEND_BUFFER_DESCRIPTOR_H

#include <cstdint>

struct GraphicsBackendBufferDescriptor
{
    uint32_t Size = 0;
    bool AllowCPUWrites = false;
    bool AllowGPUWrites = false;
    // The buffer can be read back to the CPU with ReadbackBuffer. GPU can only copy into it
    bool AllowCPUReads = false;
};

#endif //RENDER_ENGINE_GRAPHICS_BACKEND_BUFFER_DESCRIPTOR_H
