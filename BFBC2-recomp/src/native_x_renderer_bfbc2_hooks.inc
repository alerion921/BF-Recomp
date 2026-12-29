// Battlefield: Bad Company 2 (Game.xex): the XDK Direct3D entry points NativeXRenderer hooks.
// Compiled into the gameplay module that contains the recompiled functions they replace.
// Not compiled into GameDlc: that variant has its own shifted function addresses.

#include <native_x_renderer/hooks.h>

// Draws
NATIVE_X_RENDERER_HOOK(82B6FDA0, DrawIndexedVertices)
NATIVE_X_RENDERER_HOOK(82B6F9B0, DrawVertices)
NATIVE_X_RENDERER_HOOK(82B6F968, DrawVerticesUP)
NATIVE_X_RENDERER_HOOK(82B6F4D0, BeginVertices)

// Render targets, clears, resolves, tiling, predication, viewport, scissor
NATIVE_X_RENDERER_HOOK(82B55C78, SetRenderTarget)
NATIVE_X_RENDERER_HOOK(82B55FC8, SetDepthStencilSurface)
NATIVE_X_RENDERER_HOOK(82B6EDE0, ClearF)
NATIVE_X_RENDERER_HOOK(82B56D10, Resolve)
NATIVE_X_RENDERER_HOOK(82B638E0, BeginTiling)
NATIVE_X_RENDERER_HOOK(82B63C58, EndTiling)
NATIVE_X_RENDERER_HOOK(82B63770, SetPredication)
NATIVE_X_RENDERER_HOOK(82B55B60, SetViewport)
NATIVE_X_RENDERER_HOOK(82B55A68, SetScissorRect)

// Shaders, vertex input, textures, constants
NATIVE_X_RENDERER_HOOK(82B6B478, SetVertexShader)
NATIVE_X_RENDERER_HOOK(82B6B0D0, SetPixelShader)
NATIVE_X_RENDERER_HOOK(82B6B648, SetVertexDeclaration)
NATIVE_X_RENDERER_HOOK(82B56508, SetStreamSource)
NATIVE_X_RENDERER_HOOK(82B55BE0, SetIndices)
NATIVE_X_RENDERER_HOOK(82B52EC0, SetTexture)
NATIVE_X_RENDERER_HOOK(82B6AC98, SetVertexShaderConstantF)
NATIVE_X_RENDERER_HOOK(82B6AD70, SetPixelShaderConstantF)

// Resources
NATIVE_X_RENDERER_HOOK(82B52AF8, TextureUnlock)
NATIVE_X_RENDERER_HOOK(82B6A770, FlushCpuRange)

// Command buffer, queries, frame
NATIVE_X_RENDERER_HOOK(82B59D48, KickSegment)
NATIVE_X_RENDERER_HOOK(82B59488, NewSegment)
NATIVE_X_RENDERER_HOOK(82B6B7D0, SetShaderGPRAllocation)
NATIVE_X_RENDERER_HOOK(82B65DE0, QueryIssue)
NATIVE_X_RENDERER_HOOK(82B66068, QueryGetData)
NATIVE_X_RENDERER_HOOK(82B50310, Swap)
NATIVE_X_RENDERER_HOOK(82B50850, Present)

// Command buffers recorded on job threads and run on the main device
NATIVE_X_RENDERER_HOOK(82B65018, RunCommandBuffer)
