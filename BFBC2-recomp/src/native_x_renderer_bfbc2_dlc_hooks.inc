// Battlefield: Bad Company 2 (GameDlc.xex, game.xex#83200e28): the XDK Direct3D entry points
// NativeXRenderer hooks. GameDlc links the same XDK Direct3D library at its own addresses.

#include <native_x_renderer/hooks.h>

// Draws
NATIVE_X_RENDERER_HOOK(82B61570, DrawIndexedVertices)
NATIVE_X_RENDERER_HOOK(82B61180, DrawVertices)
NATIVE_X_RENDERER_HOOK(82B61138, DrawVerticesUP)
NATIVE_X_RENDERER_HOOK(82B60CA0, BeginVertices)

// Render targets, clears, resolves, tiling, predication, viewport, scissor
NATIVE_X_RENDERER_HOOK(82B56428, SetRenderTarget)
NATIVE_X_RENDERER_HOOK(82B56778, SetDepthStencilSurface)
NATIVE_X_RENDERER_HOOK(82B57F28, ClearF)
NATIVE_X_RENDERER_HOOK(82B5A330, Resolve)
NATIVE_X_RENDERER_HOOK(82B582E0, BeginTiling)
NATIVE_X_RENDERER_HOOK(82B58658, EndTiling)
NATIVE_X_RENDERER_HOOK(82B58170, SetPredication)
NATIVE_X_RENDERER_HOOK(82B56310, SetViewport)
NATIVE_X_RENDERER_HOOK(82B56218, SetScissorRect)

// Shaders, vertex input, textures, constants
NATIVE_X_RENDERER_HOOK(82B59768, SetVertexShader)
NATIVE_X_RENDERER_HOOK(82B593C0, SetPixelShader)
NATIVE_X_RENDERER_HOOK(82B59938, SetVertexDeclaration)
NATIVE_X_RENDERER_HOOK(82B56CB8, SetStreamSource)
NATIVE_X_RENDERER_HOOK(82B56390, SetIndices)
NATIVE_X_RENDERER_HOOK(82B53670, SetTexture)
NATIVE_X_RENDERER_HOOK(82B58F88, SetVertexShaderConstantF)
NATIVE_X_RENDERER_HOOK(82B59060, SetPixelShaderConstantF)

// Resources
NATIVE_X_RENDERER_HOOK(82B532A8, TextureUnlock)
NATIVE_X_RENDERER_HOOK(82B6FF60, FlushCpuRange)

// Command buffer, queries, frame
NATIVE_X_RENDERER_HOOK(82B5C278, KickSegment)
NATIVE_X_RENDERER_HOOK(82B5B9B8, NewSegment)
NATIVE_X_RENDERER_HOOK(82B59AC0, SetShaderGPRAllocation)
NATIVE_X_RENDERER_HOOK(82B63358, QueryIssue)
NATIVE_X_RENDERER_HOOK(82B635E0, QueryGetData)
NATIVE_X_RENDERER_HOOK(82B50310, Swap)
NATIVE_X_RENDERER_HOOK(82B50850, Present)

// Command buffers recorded on job threads and run on the main device
NATIVE_X_RENDERER_HOOK(82B628D0, RunCommandBuffer)
