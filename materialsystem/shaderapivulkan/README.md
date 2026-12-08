# Native Vulkan renderer

Waf builds `libshaderapivulkan.so` with the Source interfaces `IShaderDeviceMgr`, `IShaderDevice`, `IShaderShadow`, and `IHardwareConfigInternal`. The hardware config reports the selected adapter's image and sampler limits, BC compression, anisotropy, and device-local heap size. The smoke application loads these interfaces through the library factory, creates an SDL Vulkan window or a headless Vulkan surface, and builds its geometry through `CMeshBuilder`. The game still selects `shaderapidx9`.

## Build and run

Use the normal Linux client build prerequisites, Vulkan development headers and loader (1.3.239 or later), VMA 3.3, and DXC with SPIR-V support. Add the directory containing `vk_mem_alloc.h` to `VMA_INCLUDE_DIR` if it is outside the compiler's include path. Vulkan Validation Layers are required for `--validate`.

```sh
VMA_INCLUDE_DIR=/path/to/VulkanMemoryAllocator/include ./waf configure -T release --enable-vulkan
./waf build --targets=vulkan_smoke
./build/materialsystem/shaderapivulkan/vulkan_smoke --validate --frames 120
```

Waf uses DXC to precompile base variants of the legacy unlit shaders and the shared `vertexlit_and_unlit_generic` pair used by the DX9 `UnlitGeneric` material. The SPIR-V files are beside the executable and use the original static and dynamic combo indices. Pass `--shared-unlit` to draw the base-texture variants of the shared pair with and without vertex color. This path supplies material modulation and light scale through the original fragment constant registers.

Pass `--lightmapped` to exercise the base `LightmappedGeneric` pair with the original VS 2.0 and PS 2.b combo indices. It uses separate base and lightmap coordinates, binds the lightmap through `TEXTURE_LIGHTMAP` in sampler 1, and samples a procedural LDR lightmap whose region changes between draws. The second viewport shows the shared `UnlitGeneric` path.

Pass `--vertexlit` to exercise the shared `VertexLitGeneric` shader pair with uncompressed normals and ambient-cube lighting. The vertex shader reads the original six ambient cube registers, uses dynamic combo 2, and passes its diffuse lighting to pixel static combo 24.

For a machine without a display, add `--headless` and use a driver that supports `VK_EXT_headless_surface`. The headless run releases the swapchain and changes the drawable size and VSync preference halfway through. Pass `--vtf /path/to/texture.vtf` to exercise a 2D game texture in the same draw. With `--validate`, the application enables synchronization validation and returns a failing status if the validation layer reports an error.

## Engine audit

| Area | Existing path | Vulkan integration |
| --- | --- | --- |
| Window and backend selection | `launcher/launcher.cpp` calls `SetShaderAPI`. `appframework/sdlmgr.cpp` creates an OpenGL context when `DX_TO_GL_ABSTRACTION` is set. | Select the backend before window creation and choose SDL window flags at runtime. Keep backend-specific context and presentation work outside shared window sizing and input code. |
| Module interfaces | `CMaterialSystem::Connect` loads `IShaderDeviceMgr`, `IHardwareConfigInternal`, `IShaderAPI`, `IShaderDevice`, and `IShaderShadow` from the module factory. `CMaterialSystem::SetMode` sends the window and display parameters through `IShaderAPI`. | Implement the existing factories and device lifetime before exposing a game launch option. Keep the public interface layout consistent across targets, including entries conditional on `DX_TO_GL_ABSTRACTION`. |
| Static and dynamic render state | `CShaderSystem` calls material code with `IShaderShadow` while building snapshots and with `IShaderDynamicAPI` while drawing. The DX9 backend applies snapshots through `CTransitionTable`. | Intern static snapshots and use them with shader variant IDs, vertex layouts and attachment formats to look up pipelines. Translate per-draw constants, texture bindings and other dynamic state at draw time. |
| Meshes and threading | `CMatQueuedRenderContext` defers dynamic mesh uploads and draws to its hardware context and is replayed by `CMaterialSystem`. `studiorender` uses that path plus static meshes, vertex-compressed streams, and flex and color stream overrides. | Preserve queue ordering, mesh overrides, and buffer offsets at the existing render context boundary. Retire transient allocations using the graphics timeline. Start with one owner for recording and submission. Profile draw preparation before making command pools per worker or batching draws. |
| Shader code and combos | `shaderlib` provides the material-facing API. `fxc_prep.pl` generates combo indices for C++ and the FXC build. `CShaderManager` in `vertexshaderdx8.cpp` resolves compiled variants, and `ExecuteCommandBuffer` in `shaderapidx8.cpp` interprets shader commands. | Retain shader names, combo ranges, ordering and skip rules. Introduce a separate SPIR-V variant store keyed by the same indices. Port D3D9 sampler declarations, register constants and input/output semantics in the HLSL. Preserve stage-specific register numbering when mapping constants to Vulkan descriptors. |
| First materials | `UnlitGeneric` shares `vertexlitgeneric_dx9_helper.cpp` with `VertexLitGeneric`. `LightmappedGeneric` has a separate helper and addressable lightmap bindings. | Port the shared unlit path first, then lightmapped world geometry and vertex-lit models. Verify sRGB conversions, alpha testing, fog, lightmap modulation, and opaque and translucent ordering against the legacy backend. |
| Assets | BSP and MDL data reaches the renderer through meshes and materials. VMT parameters are resolved before shader dispatch, and textures are decoded by the existing VTF and texture code. | Implement vertex and texture uploads at the graphics boundary so the existing loaders and material parameters remain the source of asset data. |

## Frame and resource lifetime

Two frame slots own primary command pools and acquire semaphores. A timeline value protects a slot until its prior graphics submission completes. Each swapchain image owns its presentation wait semaphore because a graphics timeline does not establish that WSI consumed it. When available, `VK_EXT_swapchain_maintenance1` provides presentation fences for retiring swapchain resources. Devices without the extension use the conventional idle wait on replacement and shutdown. [Khronos swapchain semaphore guidance](https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html)

Pass `--offscreen` to render into a device-local color attachment per frame slot. That path uses the same formats and depth/stencil attachment as the direct back buffer path. It copies into the acquired swapchain image before presentation, with the acquire semaphore wait scoped to the copy stage. A surface must support transfer destination usage for this option. Both paths recreate their attachments when the swapchain is resized.

The smoke pipeline uses dynamic rendering, a depth/stencil attachment per frame slot, and a device-local VMA vertex and index buffer. It uses `ComputeVertexDesc` from the material system for vertex stream offsets and a Vulkan implementation of `IShaderShadow` for static pipeline state. The original DX9 module uses the same vertex-description code. Static geometry is uploaded to device-local buffers. Dynamic geometry uses host-visible Vulkan buffers. Each frame retains the geometry allocations it references until its timeline submission completes.

The texture uploader accepts one 2D frame of an `IVTFTexture` and copies all of its mip levels. It preserves compatible BC1–3 blocks when the device supports BC textures and can use the engine's image conversion for other byte color formats. The same allocation supplies linear and sRGB views, selected by the material's sampler state.

The texture registry resolves Source texture handles and standard texture IDs against the enabled material samplers. It accepts both VTF data and raw pixel regions with a source row stride. An update between draws records its transfer at that point in the frame and resumes dynamic rendering with the existing color and depth/stencil contents. The frame retains the staging allocation until its timeline value completes. The smoke application exercises this path by uploading and patching a raw BGRX standard texture while drawing a material with a game VTF.

The material descriptor layout maps vertex and pixel float register blocks to dynamic uniform buffers and reserves image and sampler pairs for the 16 Source sampler slots. Descriptors are reused within a frame when the uniform buffers and texture views and samplers match. Draws supply their own aligned offsets into persistently mapped uniform pages. A frame retains the referenced texture allocations. Uniform pages and descriptor pools are reused after the frame slot’s timeline wait. [Khronos dynamic-offset requirements](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBindDescriptorSets.html)

The material command reader validates bounded Source command streams before replay. It resolves calls and jumps and copies payloads for float registers, dynamic combo indices, and texture bindings. The smoke application builds its streams with the existing Source command builder and renders the vertex-color and unmodulated vertex formats with two cached Vulkan graphics pipelines.

The Vulkan material pass consumes a shadow snapshot, dynamic material state and mesh ranges. It resolves each shader stage by its Source shader name and static and dynamic combo indices, loads the precompiled variant once, then binds the pipeline, descriptors and mesh buffers. The smoke application supplies the same mesh draw callback through `IShaderDevice`.

Pass `--pipeline-cache /path/to/cache.vk` to persist driver pipeline data across launches. Load checks the vendor, device and driver cache UUID. Saving replaces the file atomically. [Khronos pipeline cache header](https://docs.vulkan.org/refpages/latest/refpages/source/VkPipelineCacheHeaderVersionOne.html) The device accepts precompiled SPIR-V and supports runtime compilation of Shader Model 6 HLSL through DXC. The current mode path supports one surface and a single sample per pixel.

Launching the game still requires `IShaderAPI` to connect the engine's material passes to the Vulkan pass, the launcher’s SDL window handoff, material render targets, and more Vulkan shader variants. The smoke application covers unskinned base-texture draws with optional vertex color, unbumped LDR lightmapping, and vertex lighting from an ambient cube.
