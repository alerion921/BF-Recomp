// Battlefield: Bad Company 2 (Splash.xex): the XDK Direct3D entry points NativeXRenderer hooks.
// Splash.xex links its own copy of the XDK Direct3D library; these are the matching functions.

#include <native_x_renderer/hooks.h>

// Draws
NATIVE_X_RENDERER_HOOK(82E26A40, DrawVerticesUP)
NATIVE_X_RENDERER_HOOK(82E265A8, BeginVertices)

// Render targets, clears, resolves, predication, viewport, scissor
NATIVE_X_RENDERER_HOOK(82E24BE8, SetRenderTarget)
NATIVE_X_RENDERER_HOOK(82E24F38, SetDepthStencilSurface)
NATIVE_X_RENDERER_HOOK(82E263C0, ClearF)
NATIVE_X_RENDERER_HOOK(82E33AA0, Resolve)
NATIVE_X_RENDERER_HOOK(82E2BE30, SetPredication)
NATIVE_X_RENDERER_HOOK(82E24AB8, SetViewport)
NATIVE_X_RENDERER_HOOK(82E241F0, SetScissorRect)

// Shaders, vertex input, textures, constants
NATIVE_X_RENDERER_HOOK(82E1BF08, SetVertexShader)
NATIVE_X_RENDERER_HOOK(82E1BD48, SetPixelShader)
NATIVE_X_RENDERER_HOOK(82E1C0D8, SetVertexDeclaration)
NATIVE_X_RENDERER_HOOK(82E24408, SetIndices)
NATIVE_X_RENDERER_HOOK(82E19EF0, SetTexture)
NATIVE_X_RENDERER_HOOK(82E1B9B0, SetVertexShaderConstantF)
NATIVE_X_RENDERER_HOOK(82E1BA88, SetPixelShaderConstantF)

// Resources
NATIVE_X_RENDERER_HOOK(82E17F30, TextureUnlock)
NATIVE_X_RENDERER_HOOK(82E38B10, FlushCpuRange)

// Command buffer, queries, frame
NATIVE_X_RENDERER_HOOK(82E291D0, KickSegment)
NATIVE_X_RENDERER_HOOK(82E28898, NewSegment)
NATIVE_X_RENDERER_HOOK(82E1C260, SetShaderGPRAllocation)
NATIVE_X_RENDERER_HOOK(82E210A8, Swap)
NATIVE_X_RENDERER_HOOK(82E214D8, Present)
