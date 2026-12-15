#ifndef GLOBAL_DEFINES_H
#define GLOBAL_DEFINES_H

// Keep in-sync with core/global_constants.h

#define SHADOW_CASCADE_COUNT       4
#define MAX_POINT_LIGHT_SOURCES    3
#define MAX_SPOT_LIGHT_SOURCES     3

#define PI 3.14159265359

#if defined(OPENGL_SHADER) || defined(GLES_SHADER)
    #define SCREEN_UV_UPSIDE_DOWN 0
#elif defined(METAL_SHADER) || defined(DX12_SHADER)
    #define SCREEN_UV_UPSIDE_DOWN 1
#endif

#define REFLECTION_CUBE                        t4
#define REFLECTION_CUBE_SAMPLER                s4
#define DIRECTIONAL_SHADOW_MAP                 t5
#define DIRECTIONAL_SHADOW_MAP_SAMPLER         s5
#define PUNCTUAL_LIGHT_SHADOW_ATLAS            t6
#define PUNCTUAL_LIGHT_SHADOW_ATLAS_SAMPLER    s6
#define RAYTRACED_SHADOW_MASK                  DIRECTIONAL_SHADOW_MAP
#define PROBES_LIGHT_ATLAS                     t3
#define PROBES_ATLAS_SAMPLER                   s3
#define PROBES_DISTANCES_ATLAS                 t7
#define PROBES_BLUE_NOISE                      t8
#define RAYTRACED_REFLECTIONS_TEXTURE          t9
#define RAYTRACED_DIFFUSE_TEXTURE              t10

#define PROBE_DATA      b4
#define LIGHTING_DATA   b5
#define CAMERA_DATA     b6
#define SHADOW_DATA     b7

#define INSTANCING_MATRICES_ENTRIES_DATA   t6, space1
#define TRANSFORM_MATRICES_DATA            t7, space1

#define RT_SCENE                t0, space3
#define RT_MATERIALS            t4, space1
#define RT_PER_INSTANCE_DATA    t5, space1
#define RT_BILINEAR_SAMPLER     s7

// Both point at the same descriptors; index with BindlessIndex of a buffer or texture view
#define BINDLESS_BUFFERS   t0, space2
#define BINDLESS_TEXTURES  t0, space4

#endif //GLOBAL_DEFINES_H
