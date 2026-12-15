#ifndef RAYTRACED_SHADOWS_DENOISE_COMMON_H
#define RAYTRACED_SHADOWS_DENOISE_COMMON_H

#include "raytracing_denoise_common.h"

// History texture layout:
//   x: temporally accumulated shadow
//   y: temporally accumulated second moment, for the variance estimate
//   z: history length in frames, 0 for pixels without geometry
//   w: unused
// Depth for history validation comes from the previous frame's depth texture
#define HISTORY_SHADOW          x
#define HISTORY_MOMENT2         y
#define HISTORY_LENGTH          z

#endif
