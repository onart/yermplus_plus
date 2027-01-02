#include "yr_gputest.h"

// 블록 등록 표. 블록을 더하면 생성 함수를 선언하고 여기에 한 줄 적습니다(sources.cmake 에 파일도).
// 대기 꼴 시험 앱(yerm_gputest_wait_<b>, YR_WAIT_LOOP — spec-49 EL4)은 루프가 다른 앱이라 대기 블록만 둡니다(src/CMakeLists.txt 가 파일을 고름).
namespace yr {
#if defined(YR_WAIT_LOOP)
    GpuTestBlock* createWaitLoopBlock();

    const GpuTest::Entry GpuTest::blocks[] = {
        { "waitloop", "spec-49 EL4 wait loop (wait-mode app only): after the capture the harness lets go of its hold; sleep 2 s with no periodic work or hold, then a wake from another thread (web: timer) - stray ticks <= 2, reason WAKE, latency <= 50 ms, idleTime >= 1.8 s, FrameStats.idleTime > 0, process CPU time logged; 100 ms periodic Updatee x10 - reason TIMER, wall lateness <= 50 ms; real OS key input 300 ms later (windows PostMessage, android Instrumentation, web dispatchEvent, linux skipped) - reason INPUT, latency <= 50 ms; injectInput -> next tick ENGINE, injectClipboard + requestClipboardText -> callback within 2 ticks; FrameHold 500 ms -> >= 10 ticks, all HOLD; --frames 1", createWaitLoopBlock },
        { nullptr, nullptr, nullptr },
    };
#else
    GpuTestBlock* createPatternBlock();
    GpuTestBlock* createShadowBlock();
    GpuTestBlock* createSpriteBlock();
    GpuTestBlock* createShape2DBlock();
    GpuTestBlock* createPolyline2DBlock();
    GpuTestBlock* createSpriteAnimBlock();
    GpuTestBlock* createNineSliceBlock();
    GpuTestBlock* createCamera2DBlock();
    GpuTestBlock* createTileMapBlock();
    GpuTestBlock* createTileAssetBlock();
    GpuTestBlock* createGradient2DBlock();
    GpuTestBlock* createScissor2DBlock();
    GpuTestBlock* createMask2DBlock();
    GpuTestBlock* createPma2DBlock();
#if defined(YR_LIGHT2D)
    GpuTestBlock* createHlLitBlock();
    GpuTestBlock* createHlShadowBlock();
    GpuTestBlock* createHlBudgetBlock();
    GpuTestBlock* createHlPerfBlock();
#endif
    GpuTestBlock* createOs2dPerfBlock();
    GpuTestBlock* createGlyphBlock();
    GpuTestBlock* createKtx2Block();
    GpuTestBlock* createStageBlock();
    GpuTestBlock* createStage2DBlock();
#if defined(YR_PHYSICS2D)
    GpuTestBlock* createPhysics2DBlock();
    GpuTestBlock* createPhysics2DReplayBlock();
#endif
#if defined(YR_PHYSICS3D)
    GpuTestBlock* createPhysics3DBlock();
    GpuTestBlock* createPhysics3DReplayBlock();
#endif
#if defined(YR_LIGHT2D)
    GpuTestBlock* createStage2DFxBlock();
#endif
#if defined(YR_EFFECT)
    GpuTestBlock* createEffect2DBlock();
    GpuTestBlock* createEffectPerfBlock();
    GpuTestBlock* createEffectBeamBlock();
    GpuTestBlock* createEffectScrollBlock();
    GpuTestBlock* createEffectStripBlock();
    GpuTestBlock* createEffectSubBlock();
    GpuTestBlock* createDeviceEffectBlock();
#endif
#if defined(YR_HAIR)
    GpuTestBlock* createHairFormBlock();
#endif
    GpuTestBlock* createScriptBlock();
    GpuTestBlock* createFontRealBlock();
    GpuTestBlock* createFontPerfBlock();
    GpuTestBlock* createSubpassBlock();
    GpuTestBlock* createGBufferBlock();
    GpuTestBlock* createGBufferTonemappedBlock();
    GpuTestBlock* createLightingBlock();
    GpuTestBlock* createLightingTonemappedBlock();
    GpuTestBlock* createDeferredBlock();
    GpuTestBlock* createDeferredTonemappedBlock();
    GpuTestBlock* createDeferredPerfBlock();
    GpuTestBlock* createUiBlock();
    GpuTestBlock* createUiPerfBlock();
    GpuTestBlock* createUiRadiusBlock();
    GpuTestBlock* createUiPmaBlock();
    GpuTestBlock* createUiWindowBlock();
    GpuTestBlock* createDebugParamBlock();
    GpuTestBlock* createInputGenBlock();
    GpuTestBlock* createTextAreaBlock();
    GpuTestBlock* createTextAreaInputBlock();
    GpuTestBlock* createInputReplayBlock();
#if defined(YR_LIGHT3D_ADVANCED)
    GpuTestBlock* createLitResetBlock();
#endif
    GpuTestBlock* createGpuProfileBlock();
    GpuTestBlock* createViewRayBlock();
    GpuTestBlock* createProxyBoxBlock();
    GpuTestBlock* createRayQueryBlock();
#if defined(YR_LIGHT3D_ADVANCED)
    GpuTestBlock* createRtShadowBlock();
    GpuTestBlock* createRtMaskBlock();
    GpuTestBlock* createRtMaskPathBlock();
    GpuTestBlock* createRtMaskGiBlock();
    GpuTestBlock* createRtMaskPerfBlock();
#endif
    GpuTestBlock* createStorageArrayBlock();
    GpuTestBlock* createSetDisturbBlock();
    GpuTestBlock* createSafeAreaBlock();
#if defined(YR_AUDIO)
    GpuTestBlock* createPcmStreamBlock();
#endif
#if defined(YR_GLTF_IMPORT)
    GpuTestBlock* createGltfImportBlock();
    GpuTestBlock* createMeshGltfBlock();
    GpuTestBlock* createAnimModelBlock();
#endif
    GpuTestBlock* createStorageCopyBlock();
    GpuTestBlock* createSeedFillBlock();
    GpuTestBlock* createSeedFillPerfBlock();
    GpuTestBlock* createLineFillBlock();
    GpuTestBlock* createLineFillPerfBlock();
    GpuTestBlock* createLineWarpBlock();
    GpuTestBlock* createLineAffineBlock();
    GpuTestBlock* createDrawIndirectBlock();
    GpuTestBlock* createDispatchIndirectBlock();
    GpuTestBlock* createSkinBlock();
    GpuTestBlock* createIndirectCullBlock();
    GpuTestBlock* createTextureTableBlock();
    GpuTestBlock* createTableSetBlock();
    GpuTestBlock* createIndirectPerfBlock();
    GpuTestBlock* createIntFormatBlock();
    GpuTestBlock* createLimitsBlock();
#if defined(YR_LIGHT3D_ADVANCED)
    GpuTestBlock* createTemporalBlock();
    GpuTestBlock* createTaaBlock();
#endif
    GpuTestBlock* createDepthPyramidBlock();
    GpuTestBlock* createTextureTargetBlock();
    GpuTestBlock* createMipGenBlock();
    GpuTestBlock* createTexUpdateBlock();
    GpuTestBlock* createStencilReadBlock();
    GpuTestBlock* createReadbackOrderBlock();
    GpuTestBlock* createGpuCaptureBlock();
    GpuTestBlock* createGpuCaptureDataBlock();
    GpuTestBlock* createGpuCaptureDrawsBlock();
    GpuTestBlock* createDeviceLostBlock();
    GpuTestBlock* createDeviceRecreateBlock();
    GpuTestBlock* createDeviceReviveBlock();
    GpuTestBlock* createDeviceSceneBlock();
    GpuTestBlock* createBackgroundBlock();
#if defined(YR_LIGHT3D_ADVANCED)
    GpuTestBlock* createSsaoBlock();
    GpuTestBlock* createSsaoLitBlock();
    GpuTestBlock* createSsrBlock();
    GpuTestBlock* createSsrLitBlock();
    GpuTestBlock* createContactShadowBlock();
    GpuTestBlock* createContactLitBlock();
    GpuTestBlock* createMotionVecBlock();
    GpuTestBlock* createReprojectBlock();
    GpuTestBlock* createScreenMsaaBlock();
    GpuTestBlock* createScreenPerfBlock();
#endif
    GpuTestBlock* createChainMsaaBlock();
    GpuTestBlock* createFrameStatsBlock();
    GpuTestBlock* createStorageBlock();
    GpuTestBlock* createMeshBlock();
    GpuTestBlock* createMeshFlatBlock();
    GpuTestBlock* createMeshExpandBlock();
    GpuTestBlock* createDataMeshBlock();
    GpuTestBlock* createRenderPlanBlock();
    GpuTestBlock* createMsaaBlock();
    GpuTestBlock* createMsaaPerfBlock();
    GpuTestBlock* createMsaaResolveBlock();
#if defined(YR_LIGHT3D_ADVANCED)
    GpuTestBlock* createProbeSynthBlock();
    GpuTestBlock* createProbeGIBlock();
    GpuTestBlock* createProbeConvBlock();
    GpuTestBlock* createProbePerfBlock();
#endif

    const GpuTest::Entry GpuTest::blocks[] = {
        { "pattern", "position-dependent color + sloped depth (D24S8), self-checks partial-rect readbacks", createPatternBlock },
        { "shadow",  "S4c/S4d shadow scene (CSM + spot + tilted panel), self-checks against the CPU reference", createShadowBlock },
        { "sprite",  "H5 2D sprites (solid/blended, rotation, pivot, flip, layers, item transform), checks against the CPU reference", createSpriteBlock },
        { "shape2d", "OS1a 2D SDF shapes (round rect/circle/capsule/ellipse, fill/stroke/AA, mixed kinds, sprite interleave, ShapeRenderer component), checks against the CPU reference", createShape2DBlock },
        { "polyline2d", "OS1b 2D polylines (miter/round/bevel joins, butt/round/square caps, closed, translucent joins drawn once, local/pixel width) and polygon fill (CPU triangulation, AA fringe), components, checks against the CPU reference", createPolyline2DBlock },
        { "spriteanim", "OS1c sprite sheet + cut animation assets from a pack (SPRITE_SHEET/SPRITE_ANIM JSON), SpriteAnimRenderer: cut origin, flip by rect, cut advance with folded loops, tags, pingpong sheet switch, once, component; checks query state and every pixel", createSpriteAnimBlock },
        { "nineslice", "OS1d 9-slice from sheet sprite slice margins (NineSlice/NineSliceBatch/NineSliceRenderer): 1:1, stretch, rotate + non-uniform scale, shrink below margins, flip mirrors margins, two in one batch, component; checks every pixel", createNineSliceBlock },
        { "camera2d", "OS1e 2D camera rig (CameraRig2D) drives View2D: follow with dead zone, half-life smoothing, zoom to 2, world bounds clamp, seeded trauma shake with rotation, pixel snap, Manager component; checks every pixel per frame against the rig state", createCamera2DBlock },
        { "tilemap", "OS2a tile map (TileSet/TileLayer/TileMap/TileMapRenderer): two layers over chunks (partial edge chunks), all eight flips, empty cells, layer priority, animated tiles, setTile re-uploads only dirty chunks (frame 3), Manager component; checks every pixel", createTileMapBlock },
        { "tileasset", "OS2b tile map assets from a pack (TILE_SET/TILE_MAP JSON, base64 cells) through the asset manager, TileMapRenderer::setMap: two tile sets on one texture, auto columns, animation/collision tables, layer names/priority, empty layer; checks every pixel", createTileAssetBlock },
        { "gradient2d", "OS3a gradient fill variants of the shape materials (ShapeMaterial/PolygonMaterial/PolylineMaterial::setGradient): linear pad with three stops, radial ellipse reflect with untouched stroke, angular with a hard stop and a transparent stop, polyline linear repeat, gradient set before create then turned off; checks every pixel against Gradient2D::colorAt", createGradient2DBlock },
        { "scissor2d", "OS3b per-item scissor rectangles (RenderItem2DBase::setScissorRect, TileMapRenderer::setScissorRect): screen-fixed rectangles under a moving camera, off-screen clipping, zero-area and non-overlapping items skipped (View2D::scissorCulledCount); checks every pixel", createScissor2DBlock },
        { "mask2d", "OS3c alpha mask variants of all 2D built-in materials (setMask on sprite, 9-slice, tile map, SDF shape, SDF shape with gradient, polygon, polyline, glyph): red/alpha channel, invert, mask set before create then cleared, outside the mask rectangle; checks every pixel", createMask2DBlock },
        { "pma2d", "E43 SpriteMode::PMA (premultiplied textures) on sprite, 9-slice and tile map, with and without a mask: left half straight alpha + BLENDED vs right half premultiplied + PMA, plus additive texels vs CPU", createPma2DBlock },
#if defined(YR_LIGHT2D)
        { "hl_lit", "HLa 2D height lighting without shadows: LIT variants of sprite (tilted normal map plain/rotated/flipped, height map with derived normals), 9-slice, tile map (flips rotate the normal atlas), SDF shape, polygon, polyline write a G-buffer with a 12.5% height margin; Lighting2D shades directional, point and spot lights with Lambert, GGX and ambient; checks every pixel against a CPU reference with the same quantization", createHlLitBlock },
        { "hl_shadow", "HLb height-field shadow reference (Lighting2D Shadow2DMode::REFERENCE: Vogel disk samples marched through the G-buffer heights): pillars, wall, slope and an off-screen pillar in the margin under point, spot and directional lights with source sizes; checks every 4th pixel against the same CPU reference and logs the R16F simulation of the main path (polar cumulative minimum, rotated sweep) in fp32 and fp16", createHlShadowBlock },
        { "hl_budget", "HLe shadow atlas budget allocation (detail::ShadowAtlas2D::allocate): twelve point lights under HORIZON with a budget that drops some lights (frame 1) and one that only lowers the common scale (frame 2); checks shadowScale and shadowDroppedCount against allocate on the same inputs and the frame 2 image against the CPU main path with the same allocation", createHlBudgetBlock },
        { "hlperf", "HLg 2D height-lighting shadow measurement (no pass criterion): ground, 200 pillars and 40 walls under a directional light plus 1/16/256 point and spot lights; phases over time for HORIZON compute, HORIZON fragment and REFERENCE (1/16 only, 1 sample) with per-node GPU ms (gbuffer2d, light2d.shadow, light2d.seed, light2d.step, light2d) and allocation scales", createHlPerfBlock },
#endif
        { "os2dperf", "OS1f 2D builtin measurement (no pass criterion): SDF mixed/sorted/split, polylines mixed joins vs miter, polygons, sprites, sprite anim group, nine-slice; phases over time with GPU scopes per phase, CPU upload/record times (YR_OS2DPERF_SCALE)", createOs2dPerfBlock },
        { "glyph",   "H5 glyph runs (bitmap snap, rotated, fallback pages, SDF scaled up/down) from hand-made fonts, checks against the CPU reference", createGlyphBlock },
        { "fontreal", "H6 real font from YR_GPUTEST_FONT (raw) + YR_GPUTEST_FONT_CMP: small Hangul sharpness, compression quality (measurement, skipped without the font)", createFontRealBlock },
        { "ktx2",    "K5 KTX2 textures (UASTC, ETC1S, raw, sRGB, 2D array, cube; mips) loaded by the asset manager, checks against the CPU transcode", createKtx2Block },
        { "fontperf", "H6 10k glyphs: layout, GlyphRun update and draw timings (YR_GPUTEST_FONT or a built-in font)", createFontPerfBlock },
        { "subpass", "S7a render pass chain (HDR -> tone map via input attachment) vs the same work as two plain passes, self-checks both halves equal", createSubpassBlock },
        { "gbuffer", "S7b lit G-buffer kind (HDR) into 4 attachments + depth, checks every attachment against the CPU reference", createGBufferBlock },
        { "gbuffer_tm", "S7b lit G-buffer kind (TONEMAPPED: emissive in attachment 3, accumulation untouched), same checks", createGBufferTonemappedBlock },
        { "lighting", "S7c deferred (G-buffer -> DeferredLighting with depth input, HDR) vs forward on the same scene, halves within G-buffer quantization (YR_LIGHT_CLUSTERS=1: forward+)", createLightingBlock },
        { "lighting_tm", "S7c deferred vs forward, TONEMAPPED (lighting pass tone maps into an sRGB accumulation)", createLightingTonemappedBlock },
        { "deferred", "S7d built-in deferred chain (gbufferChainOptions: G-buffer -> lighting -> forward-only + transparent -> tone map subpass, HDR) vs forward + ToneMapper", createDeferredBlock },
        { "deferred_tm", "S7d built-in deferred chain, TONEMAPPED (3 subpasses, result in attachment 0) vs forward", createDeferredTonemappedBlock },
        { "deferredperf", "S7e frame times: forward / forward+ / deferred chain / deferred + clusters x light count x HDR/TONEMAPPED (measurement; --frames 1000, YR_CHAIN_UNMERGED=1 for Vulkan unmerged)", createDeferredPerfBlock },
        { "ui", "P3 UI root -> draw list -> UI renderer: 9-slice, clip (axis-aligned and rotated), rotation, scale, opacity, bitmap/SDF glyphs, checks hand-placed pixels (640x360; YR_UI_NOBATCH=1: one draw per item, same image)", createUiBlock },
        { "uiradius", "E28 UI radius/border-width/border-color: uniform and per-corner radii, pill, proportional shrink, translucent, rotated, clipped, scaled, thick and fractional borders, gauge fill and thumb radii (E29), checks every pixel against supersampled CPU coverage (640x360)", createUiRadiusBlock },
        { "uipma", "E43 UI premultiplied images (<atlas pma=\"true\">, Quad::pma): left half straight vs right half premultiplied (opacity, tint, rotated clip), additive texels vs CPU, run split, atlas pma parsing", createUiPmaBlock },
        { "uiwindow", "spec-63 DW in-app UI windows: scroll bar (thumb drag, track press, over a slider, in padding, none when it fits or scrollbar=false, color/width, rotated 180) and drag-pointer=touch, min/max sizes, floating windows (title bar drag, raise on press, clamped to the parent; resize, collapse, close, state) with fake pointers, checks hand-placed pixels (640x360)", createUiWindowBlock },
        { "debugparam", "spec-11 M3 Debug Parameter table -> DebugParamView UI tree -> UI renderer: tree order, fake pointer edits applied through the request queue, code requests followed by the UI, drop/order rebuild only the changed group, checks hand-placed pixels (640x360)", createDebugParamBlock },
        { "inputgen", "spec-42 IG-0 synthetic input through the real pollEvents -> ui::Input -> TextField with real input blocked: click focus, text, composition and commit, backspace, Ctrl+V answered by injected clipboard, blur commits composition and cancels the window one (CPU self check, clear only)", createInputGenBlock },
        { "inputreplay", "spec-42 IG-1 record input through the real pollEvents (inputgen script into a first UI, dt 16 ms), save/load the recording, replay it on the timeline into a second UI built from the same document: field text, focus and window composition match the recorded frame every frame, clipboard answer comes from the recording (CPU self check, clear only)", createInputReplayBlock },
        { "textarea", "spec-48 ME3 multi-line editor ui::TextArea with Noto Sans Mono + Noto Sans KR fallback (bitmap 16): editing self checks (typing groups, undo/redo, indent keys, word moves, line duplicate/delete, copy/cut text, paste, undo limit) and the drawing: selection, ink per cell, wide glyph centered in two cells, padding clip on both scroll sides, scrollbar thumbs, caret, composition underline (640x360)", createTextAreaBlock },
        { "textareainput", "spec-48 ME3 synthetic input (IG) through the real pollEvents -> ui::Input -> TextArea with real input blocked: click caret, typing and Enter, composition and commit, Ctrl+Z, double click word, shift click, drag select, Ctrl+V answered by injected clipboard (CRLF), Tab, blur (CPU self check)", createTextAreaInputBlock },
#if defined(YR_LIGHT3D_ADVANCED)
        { "litreset", "spec-27 LL LitPipeline::reset: rebuild with other forms (shadow / extra kind / screen space / tonemapped) reuses the registered pass kinds (no growth), a material made before reset is re-created and drawn (self check, 640x360)", createLitResetBlock },
#endif
        { "gpuprofile", "spec-29 GT GPU profile: named subpass chain + pass with nested scopes, profiling on until results arrive (late read); vulkan lines >= 0 and node sum <= frame interval, other backends NOT_IMPLEMENTED (self check)", createGpuProfileBlock },
        { "uiperf", "P3 UI with 1k/10k elements: measure+arrange, draw list build, draw calls, GPU record time (measurement; YR_UIPERF_COUNT=1000|10000, YR_UI_NOBATCH=1)", createUiPerfBlock },
        { "viewray", "RT1 view_ray.glsl: pixel/depth -> world -> depth on this backend's offscreen convention (raster half) and on 4 conventions x 4 rotations (sweep half), plus prevViewProj with camera moves and cutHistory", createViewRayBlock },
        { "proxybox", "RT1 PROCEDURAL_AABB proxy box with conservative depth vs raster box (mutual occlusion, CPU ray-traced reference), NONE not drawn, scene instance storage buffer contents (frames > 6)", createProxyBoxBlock },
        { "rayquery", "RT2 acceleration structures (3 mesh position layouts, moving instance, BLAS swap) + ray query shadow vs a CPU ray tracer (Vulkan/D3D12; other backends check the UNSUPPORTED path)", createRayQueryBlock },
#if defined(YR_LIGHT3D_ADVANCED)
        { "rtshadow", "RT2 lit directional shadow: shadow map (left) vs ray query via SceneAccelBuilder (right), HDR forward, moving box (Vulkan/D3D12; other backends check the UNSUPPORTED path)", createRtShadowBlock },
        { "rtmask", "RTD-a ray shadow mask: reference (shadow map, or ray query inline with YR_RTMASK_REF=inline) | RAY_MASK (FULL/HALF/QUARTER by frame, capture 6,7,8,9,10), HDR forward (Vulkan/D3D12; other backends check the UNSUPPORTED path)", createRtMaskBlock },
        { "rtmaskpath", "RTD-b ray shadow mask on three paths: forward | forward+ | split deferred (41 lights, second mask layer; capture 6,7,8,9), HDR (Vulkan/D3D12; other backends check the UNSUPPORTED path)", createRtMaskPathBlock },
        { "rtmaskgi", "RTD-b ray shadow mask + probe GI (RAY_MASK + PROBES) and probe hit point/spot shadows (localShadow on/off, wall leak, probe mask vs mask; capture 10,20,30,40,50) (Vulkan/D3D12; other backends check the UNSUPPORTED path)", createRtMaskGiBlock },
        { "rtmaskperf", "RTD-c direct shadow cost: ms/frame, rays/frame (mask ray counter) and memory for lights 1/8/32 x YR_RTMASKPERF_MODE=map|inline|mask (full/half/quarter), mask culling checks (rays 0); capture after the frame the log names (Release, --size 1920x1080)", createRtMaskPerfBlock },
#endif
        { "storagearray", "G10a storage texture 2D array (image2DArray) + per-mip binding (storageTextureMips) + same-texture mip chain (2x2 max), sampled whole by the capture pass; refusal paths (cube storage, mip out of range, array/non-array mismatch); size 448x256 (STORAGE_TEXTURE backends; GLES/WebGL check the UNSUPPORTED path)", createStorageArrayBlock },
        { "setdisturb", "Vulkan descriptor-set disturbance: layout A (set 0 storage) -> layout B (set 0 empty, set 1) -> A again, in a compute node and a draw pass; three bands red/green/blue + counts Vulkan validation errors (must be 0; STORAGE_BUFFER backends)", createSetDisturbBlock },
        { "safearea", "SA Window::getSafeArea self-check every frame: PC/web equal the whole window (0, 0, getSize), android inside the window and not empty (values logged); clear color only", createSafeAreaBlock },
#if defined(YR_AUDIO)
        { "pcmstream", "E2 Audio::openPcmStream/PcmStream self-check on the real audio device: bad args, non-blocking fill to ring size, blocking writes track real time, pause/resume, flush, open-write-release on a worker thread, release while playing (440Hz tone); clear color only, skipped AUDIO without a device", createPcmStreamBlock },
#endif
#if defined(YR_GLTF_IMPORT)
        { "gltfimport", "spec-54 GL2 GltfImporter self-check: runtime-baked bytes of mesh_sample equal the yr_gltf tool output (built-in lit and pack lit_quantized), textures made with the tool sizes and LitMaterials, bad input (truncated, unknown extensionsRequired, missing external buffer) fails, missing/broken PNG and WebP become warnings with empty textures, cancel and pumped completion; clear color only", createGltfImportBlock },
        { "animmodel", "spec-58 AN5 runtime glTF animation end to end: CesiumMan and Fox .glb imported with GltfImporter (clip counts and names, findClip, spawnAnimated puts an Animator3D on the root), spawned four times and bound with bindSpawned; the left half is compute skinned (Skinning), the right half vertex skinned (skinned LitMaterial copies) shifted by exactly half the screen, both driven at a fixed 1/30 s; Fox crossfades Walk to Run at frame 20 over 0.5 s; the halves must match (lit, shadow map); YR_ANIM_RT=1 draws CesiumMan with RAY_QUERY shadows on a back wall and checks the shadow rows follow the posed model (deforming BLAS refit); size 640x360", createAnimModelBlock },
#endif
        { "storagecopy", "G10b storage texture copy/readback per (layer, mip) and 3D z slice (TransferPass::copy layer/mip, createCopyTarget mip): 2D array 3 layers x 4 mips, sub-rectangle, TEXTURE target, 3D 16^3 x 2 mips; direct readback paths and refusals; capture 3 (STORAGE_TEXTURE backends; GLES/WebGL check the UNSUPPORTED path)", createStorageCopyBlock },
        { "seedfill", "spec-47 SI scattered seed fill on the GPU (SeedFill TOPK_JFA; YR_SEEDFILL=gather NEIGHBOR_GATHER, gauss/fl/pullpush NORMALIZED_CONV kernels) against the CPU reference: 13 cases (densities, layouts, k, mask buffer, few/no seeds, JFA pass orders); seeds bit-exact, finite, convex hull, default value; error vs reference logged; capture 3 (COMPUTE backends; GLES/WebGL check the refusal)", createSeedFillBlock },
        { "seedfillperf", "spec-47 SI measurement (no pass criterion, Release + YERM_GPU_PROFILE=ON): 27 scenes (side 512/1024/2048 x density 0.1/5/50% x uniform/cluster/lines) x 5 GPU methods (topk, gather, gauss, fl, pullpush) x 2 value fields (noise, smooth); GPU ms median of 10 (node seedfill), CPU reference ms median of 3, error vs reference and vs the smooth field, gradient/Laplacian, 1-NN boundary continuity; tab rows [seedfillperf] A/M (YR_SEEDFILLPERF_DUMP=<dir> writes channel-0 planes; --frames 5000)", createSeedFillPerfBlock },
        { "linefill", "SI-H2 harmonic line fill on the GPU (LineFill: Shortley-Weller edge cuts, rediscretized multigrid V-cycles) against the CPU reference lineFillReference: 10 cases (circles/stroke scene 128^2 and 251x163, 16-cycle convergence, linear hexagon, 1 channel with junk unused values, 2x2/5x3 levels, no lines/lines outside = default, PREVIOUS start with moved lines); finite, maximum principle, default bit-exact, unused channels 0, max error vs reference under per-case limits; capture 4 (COMPUTE backends; GLES/WebGL check the refusal)", createLineFillBlock },
        { "linefillperf", "SI-H3 measurement (no pass criterion, Release + YERM_GPU_PROFILE=ON): 1024^2 scenes circles/face (keyframe tween)/strip (thin pocket) with lines moving every frame x start COARSE cycles 0/1/2/4/8 and PREVIOUS cycles 0/1/2/4; GPU ms median of 15 (node linefill), error vs a 40-cycle GPU solve; tab rows [linefillperf] M (--frames 5000)", createLineFillPerfBlock },
        { "linewarp", "SI-H4 warp-blend two source textures through a line-fill field (LineWarpBlend: field vec4 uvA/uvB in source pixel units, bilinear, mix t) against a CPU bilinear blend of the read-back field: 5 cases (affine border, keyframe tween border+circle at t 0.5, RGBA8_SRGB output at t 0.25, odd size RGBA16_FLOAT at t 1, mirrored B = folds); max channel error under 2.5/255 (sRGB 4/255 in linear), fold counts (lineWarpCountFolds) none for affine and B-only for mirror; capture 4 (COMPUTE backends; GLES/WebGL check the refusal)", createLineWarpBlock },
        { "lineaffine", "SI morph requirement [2] affine degenerate test: B = shear T of A (512^2 grid rectangle -> parallelogram), seeds with exact (uvA, uvB = T uvA) for LineFill (closed corner line, cycles 3 and 16) and SeedFill (inner 1 px ring; topk, gather, gauss, fl, pullpush) at t 0.25/0.5; logs (a) |uvB - T uvA|, (b) grid bend |uvA - exact|, folds, (c) hull, (d) leak outside without a mask, ghosting in cells/markers; checks finite, (a) max < 0.01 px and (c) 0 (all but cycles 3), (b) max < 0.05 px for cycles 16; capture 3 (COMPUTE backends; GLES/WebGL check the refusal)", createLineAffineBlock },
        { "drawindirect", "IBa indirect draw from CPU-written args equals the direct draw byte for byte (left half direct, right half indirect): null mesh, indexed mesh with firstIndex/vertexOffset, instance mesh, dynamic updatable args slot; refusals (non-indirect buffer, stride smaller than the struct) draw nothing; size 640x360 (STORAGE_BUFFER backends; GLES/WebGL check the UNSUPPORTED path)", createDrawIndirectBlock },
        { "dispatchindirect", "IBa GPU-written indirect args across nodes: compute node writes dispatch and draw args, next compute node dispatchIndirect marks a 64x64 grid, capture pass shows the grid and drawIndirect bars; exact expected image; size 640x360 (STORAGE_BUFFER backends; GLES/WebGL check the UNSUPPORTED path)", createDispatchIndirectBlock },
        { "skin", "AN4 compute skinning (Skinning) of a hand-made 18-vertex strip with 3 joints (clamped joint index, unnormalized and zero weights) into a gpuWritable mesh: output words dumped to the top row via meshStorage match a CPU skin (floats within 1e-5, uv/tangent w/indices bit-exact) and the output drawn as a vertex/index buffer matches a CPU coverage; palette changes every frame; refusals (gpuWritable + updatable UNSUPPORTED, meshStorage of a plain mesh INVALID_ARGUMENT); size 640x360 (COMPUTE backends; GLES/WebGL check the refusal); YR_SKIN_RT=1 draws it with ray queries after a BLAS refit; YR_SKIN_LIT=1 (AN4d, all backends) draws the source mesh through a skinned LitMaterial copy (lit_skin.vert, R32_FLOAT joint texture) against the same CPU coverage", createSkinBlock },
        { "indirectcull", "IBb compute culling into indirect args (clear, memoryBarrier, atomicAdd compaction), drawIndirectCount (stride 16) and multi drawIndirect with zeroed unused slots (stride 32), per-instance record index attribute picked by firstInstance reads an object storage buffer; exact expected image; size 640x360; YR_INDIRECT_FALLBACK=1 must match (STORAGE_BUFFER + INDIRECT_FIRST_INSTANCE backends)", createIndirectCullBlock },
        { "texturetable", "IBc texture table of 8 slots read by index (nonuniformEXT) from a draw (instance attribute, RenderPass::bindTable) and a compute fetch (ComputePass::bindTable) into a storage buffer strip; frame 2 replace/remove/add (removed slot not reused yet, empty slot reads the default black); exact expected image at frames 1 and 3; size 640x360 (TEXTURE_TABLE backends, others check UNSUPPORTED)", createTextureTableBlock },
        { "tableset", "IBd set variant vs table variant: the same 8-texture grid drawn by a texture table (left, one draw; set path where TEXTURE_TABLE is off) and by one material set per draw (right); exact expected image on every backend; table backends also check rejections (slotCount 0, over the limit, array/3D/cube/integer add, ignored replace/remove, full table), others check UNSUPPORTED/NOT_IMPLEMENTED and that a table shader does not load; size 640x360", createTableSetBlock },
        { "indirectperf", "IBe measurement (no pass/fail): 1k/10k/100k objects drawn one draw each vs one multi drawIndirect (CPU args) vs compute culling + drawIndirectCount, instanced draw with and without the record attribute, 10k draws switching a material set each vs one texture-table draw; CPU record time and GPU scope per phase (--frames 521)", createIndirectPerfBlock },
        { "intformat", "G10c integer formats R32_UINT/R32_SINT/RG32_UINT/RGBA32_UINT: integer clears and shader writes to color targets, texelFetch of uploaded integer textures (utexture2D/itexture2D), integer storage images (write-only and r32ui read_write), copy/readback with values past 2^24; refusals (integer blend, filtering default sampler, sample type mismatch, chain, MSAA); capture 3", createIntFormatBlock },
        { "limits", "spec-19 device limits (Graphics::limits): prints every field, checks spec minimums and that each limit is the refusal edge (uniform/storage binding and total, texture 2D/3D/layers, target width, TLAS instances, sample masks)", createLimitsBlock },
#if defined(YR_LIGHT3D_ADVANCED)
        { "temporal", "RT4a temporal base: depth prepass surface + motion kind (octahedral normal/roughness/metallic, motion in physical pixels) against CPU motion of a moving ortho camera and a moving/rotating DYNAMIC quad (prevModel), zero motion with jitter on a still scene and jitter visible at edges, TemporalHistory valid sequence; capture 9, size >= 256x144", createTemporalBlock },
        { "taa", "RT4b TAA: depth prepass motion + HDR opaque -> TemporalAA -> ToneMapper (NONE): first/cut/invalidate frames equal current, still scene equal current, integer-pixel pan equal current off the box sweep, jittered still edges near CPU coverage, sharpen against CPU, MSAA combination rejections; capture 40, size 256x144", createTaaBlock },
#endif
        { "depthpyramid", "RT4c depth pyramid (Hi-Z): depth-only pass 100x60 -> DepthPyramid (MIPS on STORAGE_TEXTURE backends, ATLAS on GLES/WebGL) -> capture through depth_pyramid.glsl; every level texel equals the CPU farthest-depth pyramid (odd axes take 3 texels), levelRect/levelCount, release and rebuild; size 256x144", createDepthPyramidBlock },
#if defined(YR_LIGHT3D_ADVANCED)
        { "ssao", "RT4d-a SSAO (AmbientOcclusion): depth/normal/motion prepass of a floor, wall and two boxes (perspective, still) -> GTAO half res -> depth-weighted blur -> temporal history -> depth-aware upsample R8; output against the CPU pipeline from read-back depth/normal at frames 1 (no history), 5 (accumulated), 6 (cutHistory), 7, open floor ~1 and wall corner darker, historyUsed sequence, release and rebuild; size 256x144, frames 1,5,6,7", createSsaoBlock },
        { "ssaolit", "RT4d-b SSAO readers: forward Lit AO variant (LitScreenSpace::AMBIENT_OCCLUSION) and deferred ScreenSpaceComposite, picked by YR_SSAOLIT=forward|deferred|forward_probe|deferred_probe; on and off drawn in the same frame, on = off - (1 - occlusion) x hemisphere x base (direct light not multiplied) or on = occlusion x off for probes, occlusion darkens; size 256x144, capture 8", createSsaoLitBlock },
        { "ssr", "RT4e-a SSR (ScreenSpaceReflection): depth/surface/motion prepass of a floor (smooth x<0, roughness 0.35 x>=0), wall and two boxes (perspective, still) -> DepthPyramid NEAREST -> Hi-Z trace half res -> temporal history -> roughness blur and depth-aware upsample; history is a pixel-id pattern so rgb/a names the hit pixel, checked against CPU ray casting (smooth floor within 2.5 px, rough floor a ~0.5 within 4.5 px, rough box exactly 0), frames 1 and 8 equal, historyUsed, release and rebuild; size 256x144, frames 1,8", createSsrBlock },
        { "ssrlit", "RT4e-b SSR readers: forward Lit SSR variant (LitScreenSpace::REFLECTION, with AMBIENT_OCCLUSION for _ao) and deferred ScreenSpaceComposite SSR variant, picked by YR_SSRLIT=forward|deferred|forward_probe|deferred_probe|forward_ao|deferred_ao; on and off drawn in the same frame (history = off), on = off - [(1 - occlusion) x hemisphere x base] + F x (reflection + (1 - a) x hemisphere(r) x [occlusion]) per pixel from read-back surface/reflection/occlusion, probes check full hits only; size 256x144, capture 8", createSsrLitBlock },
        { "contactshadow", "RT4f contact shadows (ContactShadow): depth/normal prepass of a floor, wall and two boxes with five lights (directional BY_TYPE, point ON, directional OFF, point BY_TYPE, spot ON -> channels 0, 1, -, -, 2), mask channels checked against a CPU walk of the same steps (0.5 % per channel), channel 3 and the far plane exactly 1, rejection of CONTACT_SHADOW with RAY_QUERY/RAY_MASK, release and rebuild; size 256x144, frames 2", createContactShadowBlock },
        { "contactlit", "RT4f contact shadow readers: forward Lit contact variants (LitScreenSpace::CONTACT_SHADOW, with AMBIENT_OCCLUSION / REFLECTION) and the deferred split lighting contact variant, picked by YR_CONTACTLIT=forward|deferred|forward_probe|forward_ao|deferred_ao|forward_ao_ssr; zero ambient so on = mask x off per pixel (probes: unmasked equal, masked not brighter); size 256x144, capture 8", createContactLitBlock },
        { "motionvec", "RT4g-a motion vectors: depth/normal/motion prepass of a floor, wall (STATIC) and a floating box (DYNAMIC, oblique-axis rotation + move) under a moving, yawing perspective camera; frames 1-7 (first, camera+box, box only, jitter on, camera only, cutHistory, still + jitter) read back and every clean pixel checked against a CPU reprojection (previous camera/3x4 previous model, jitter removed); size 256x144, frames 2,7", createMotionVecBlock },
        { "reproject", "RT4g-a temporal reprojection and resize: depth/surface/motion prepass of the ssr scene under a translating perspective camera feeding AmbientOcclusion, ScreenSpaceReflection (Hi-Z NEAREST, pixel-number history) and TemporalAA; frames 1-8 with a resize 256x144 -> 192x108 at frame 7; AO checked every frame against a CPU chain whose temporal stage reprojects with the read-back motion, SSR hits checked against the CPU reflection projected with the previous camera (frames 6, 8), historyUsed of all three false at frames 1 and 7; size 256x144, frames 6,8", createReprojectBlock },
        { "screenmsaa", "RT4g-a screen-space nodes on MSAA inputs (spec-09c Q13): two views of the ssr scene with one directional light - a 4-sample depth/surface/motion prepass (color and depth resolve SAMPLE_ZERO, a depth-only shareFrom pass resolving FARTHEST for the Hi-Z source) and a 1-sample prepass, each feeding DepthPyramid, ScreenSpaceReflection, AmbientOcclusion and ContactShadow; frame 4 results compared on inner pixels (AO, SSR hit position/confidence, contact mask); skipped without DEPTH_RESOLVE_MODES/COLOR_RESOLVE_SAMPLE_ZERO; size 256x144, frames 5", createScreenMsaaBlock },
        { "screenperf", "RT4g-b measurement (no pass criteria): GPU time per node (spec-29 GT names ao.*, ssr.*, hiz*, contact_shadow; prepass, main, taa named here) and memorySize for 9 cumulative configs (base, +Hi-Z, +SSAO 4/8 steps, +SSR 32/64, +contact 16/32, +TAA) at 1280x720 and 1920x1080 inside the block, 120 frames each (20 warm), averaged from per-frame last values; frames 2160", createScreenPerfBlock },
#endif
        { "storage", "ST3 app write folders and Settings on this platform (spec-55): ready at start, three folders in the platform place (android files/cache, web /yr_data /yr_cache, win YR_STORAGE_ROOT or gputest_storage next to the exe), probe write/read/remove, second launch sees the first launch's values incl. the engine-end autosave (web: logged only); image not checked", createStorageBlock },
        { "framestats", "frame stats (Context::frameStats): screen node on the main window, 1.5 s vsync on then 1.5 s vsync off; values non-zero, frame + wait = 1/fps, wait measured with vsync on, vsync off faster or less wait (run with --show; capture not checked)", createFrameStatsBlock },
        { "mesh", "K6c glTF sample baked twice (float / quantized Lit descriptors) -> ModelAsset + MeshAsset + AssetLoader<LitMaterial>, Lit TONEMAPPED: orientation, uv, culling, double-sided, parent TRS probes per half, quantized vs float pixel diff, load times", createMeshBlock },
        { "mesh_flat", "J3 mesh scene placed from a stage file (RenderItem model, form FLAT: inner Transform chain + one item per part); image must equal mesh", createMeshFlatBlock },
        { "mesh_expand", "J3 mesh scene placed from a stage file (form EXPAND: model nodes become stage nodes); image must equal mesh", createMeshExpandBlock },
#if defined(YR_GLTF_IMPORT)
        { "mesh_gltf", "GL3 the same glTF sample imported at runtime (GltfImporter: built-in lit / pack lit_quantized, PNG + mip generation) and placed with GltfImportResult::spawn (StageSceneContext::spawnModel); same probes as mesh, image close to mesh (textures are not the tool UASTC)", createMeshGltfBlock },
#endif
        { "datamesh", "K6d data-driven pipeline: Lit emulated by a descriptor (AssetLoader<DataPipeline> + AssetLoader<DataMaterial>) vs builtin Lit, pixel diff 0, mismatched descriptors rejected with reasons, new kind, converter build times", createDataMeshBlock },
        { "renderplan", "spec-70 RP1 render plan (.yrplan): a screen built from a plan gives the same captured commands as one wired in code, parse/build refusals with reasons, named pass kinds, unmatched-pass warnings, window resizing (self check)", createRenderPlanBlock },
        { "msaa", "G9a MSAA: YR_MSAA_SAMPLES (default 4) pass with in-pass MSAA depth + resolve vs standard sample positions, 1-sample reference, alpha to coverage, support queries and failure paths (YR_MSAA_SCREEN=1: screen pass too)", createMsaaBlock },
        { "msaaresolve", "G9b MSAA resolve: depth NEAREST/SAMPLE_ZERO/FARTHEST vs CPU, color SAMPLE_ZERO, depth prepass -> main pass via shareFrom + LOAD (MSAA and 1-sample) vs one-pass reference, failure paths (YR_MSAA_SAMPLES, default 4)", createMsaaResolveBlock },
        { "chainmsaa", "G9c chain MSAA: a 4-sample chain (HDR triangle subpass -> per-sample ToneMapper subpass reading the input per sample, resolved at the chain end) compared with a shader-resolve reference (4-sample pass of pre-tonemapped colors, average resolve) within 1/255, per-sample edge values present, rejections (plain input shader in a multisampled chain, multisample shader in a 1-sample chain, SAMPLE_ZERO result, keepSamples, depth result); CHAIN_MULTISAMPLE false -> 4-sample chain refused (notImplemented/skipped); YR_CHAIN_UNMERGED=1 for the unmerged Vulkan path; size 256x144, frames 2", createChainMsaaBlock },
        { "msaaperf", "G9a MSAA frame time and target memory per sample count 1/2/4/8 (measurement; --frames 200, YR_MSAAPERF_TRIS, YR_VK_NO_LAZY=1)", createMsaaPerfBlock },
        { "stage", "J2 stage file (built-in parts, yr:plane/yr:box shapes, material assets from an embedded pack) vs the same scene placed by code, forward Lit TONEMAPPED, halves byte-identical", createStageBlock },
        { "stage2d", "J2D-2 2D stage file (every 1st-stage 2D built-in part, .yrmat2d material assets, Camera2D from an embedded pack) vs the same scene placed by code, halves byte-identical", createStage2DBlock },
#if defined(YR_LIGHT2D)
        { "stage2dfx", "J2D-4 2D stage passes and effects (LIT .yrmat2d light textures, Light2D x3, Lighting2D HORIZON, scissor, Mask2D on sprite/shape/text/tile map) vs the same scene placed by code, halves byte-identical", createStage2DFxBlock },
#endif
#if defined(YR_PHYSICS2D)
        { "physics2d", "PH2 2D physics debug draw (shapes, contact points) after 150 steps: stage file of RigidBody2D + the five colliders vs the same scene built with the Box2D API directly, halves byte-identical", createPhysics2DBlock },
        { "physics2dreplay", "PH5 platformer sample (samples/platformer) driven by its demo input script through real pollEvents and recorded, then replayed into a fresh game with the recorded dt: pose hash equal every frame (CPU check)", createPhysics2DReplayBlock },
#endif
#if defined(YR_PHYSICS3D)
        { "physics3d", "PJ2 3D physics debug draw (DebugDraw3D: faces, bounds, contact manifolds) after 150 steps: stage file of RigidBody3D + the five colliders + a compound body vs the same scene built with the Jolt API directly, halves byte-identical", createPhysics3DBlock },
        { "physics3dreplay", "PJ5 3D room sample (samples/room3d) driven by its demo input script through real pollEvents and recorded, then replayed into a fresh game with the recorded dt: pose hash equal every frame (CPU check)", createPhysics3DReplayBlock },
#endif
#if defined(YR_EFFECT)
        { "effect2d", "FX1b 2D effect drawing (EffectBatch2D/EffectMaterial2D): additive amounts 0/0.2/0.6/1 in one blend state, premultiplied texture, sheet cuts (clamped, flipped), velocity stretch, birth and back-to-front order, LOCAL emitter pose with a pivot; checks every pixel (YR_EFFECT2D_SHOW=flame draws the flame sample)", createEffect2DBlock },
        { "effectperf", "FX1e effect CPU cost (no pass criterion): 1k/10k/50k live particles with turnover, light and heavy module lists, then ribbons, lightning and sub emitter tails (FX2e); player update, batch build + mesh update, record", createEffectPerfBlock },
        { "effectbeam", "FX2c beams and lightning (EffectStripDraw2D::beam), 640x360: straight beams to end/rotated end/target, scrolling pattern against a CPU model, jitter bounds, same seed and age gives the same shape, width jitter, rejects", createEffectBeamBlock },
        { "effectscroll", "FX2b scrolling patterns under a mask (EffectScroll2D), 640x360: one/two patterns, speed, gradient, flipped and rotated cuts, sizes, strips after the tail died and around bends against a CPU model; distortion bound; with dissolve", createEffectScrollBlock },
        { "effectstrip", "FX2a 2D effect strips (EffectStripBatch2D), 640x360: every pixel of straight, curved and blade strips painted once, uv across a widening segment, tiles that stay when the tail dies, trail heads, sharp turns, dissolve", createEffectStripBlock },
        { "effectsub", "FX2d sub emitters drawn (EffectSubEmitter), 640x360: one ribbon tail per parent particle, joined to a live parent and let go on death, children at the place of death", createEffectSubBlock },
        { "deviceeffect", "device recreate (spec-62, debug builds): 2D effects and afterimages (built-in noise for dissolve and flow, sheets and flipbook motion from assets, stage part Effect2D) draw the same image after the loss without help from the app", createDeviceEffectBlock },
#endif
#if defined(YR_HAIR)
        { "hairform", "H7 hair forms (HairForm): strands and clumps mixed in one batch and pass = each alone (plain, toon, shell outline), clumps-only point buffer, switching the form while running, the size where clump grain stops, behind + front = both (YR_HAIRFORM_DRAWSIM=1 simulates by drawing)", createHairFormBlock },
#endif
        { "script", "spec-37 JIe baked script part Turn (tests/gpu/scripts, unit gputest) turns a box of stages/script.yrstage a fixed number of updates, forward Lit TONEMAPPED", createScriptBlock },
#if defined(YR_LIGHT3D_ADVANCED)
        { "probesynth", "RT3a probe GI base with synthetic values; gfx part: 3D texture trilinear vs CPU, RG16F, cube, compute-written storage 3D, one set with 2D/3D/cube texture variables + two samplers, failure paths", createProbeSynthBlock },
        { "probegi", "RT3b surface probe GI with the HW ray query tracer: floor under a lit ceiling with a shadowing blocker and uniform sky vs a CPU hemisphere integral, geometry pool bytes vs the meshes (copyMesh), focus request paths", createProbeGIBlock },
        { "probeconv", "RT3d probe GI convergence: tile-1 reference vs default knobs, volume priority split, camera pan reprojection, light-on frames with/without focus request, clipmap invalidation dump, EXTERNAL tracer (judged at the end, --frames 1752)", createProbeConvBlock },
        { "probeperf", "RT3d probe GI measurement: ms/frame, rays/frame, memory for read-only / surface / default / custom knobs (YR_PROBEPERF_SCATTER=N boxes, YR_PROBEPERF_KNOBS=tile=8,rays=32,..., --frames 300)", createProbePerfBlock },
#endif
        { "texturetarget", "GB1 texture targets (spec-38): passes drawing into one (layer, mip) of renderTarget textures - color cube 32x32 with 2 mips (12 passes), 2D array 16x16x4 with a CLEAR-then-LOAD half pass, depth cube D32 16x16 (6 depth-only passes) - sampled back by cube direction / array layer / lod; every texel exact (depth within 1/255), refusals (renderTarget+storage, 3D, plain depth texture, non-renderTarget texture, layer/mip range, format, copySource, 4 samples, chain: TEXTURE_TARGET; mip size: TARGET_SIZE); size 256x64", createTextureTargetBlock },
        { "mipgen", "GB2 mip generation (spec-38): generateMips at upload (2D RGBA8 32x32, odd 13x7, sRGB 2D array 16x16x2, cube 16x16) and TransferPass::generateMips after drawing mip 0 of a renderTarget 2D array (whole, then layer 1 only - GLES/WebGL regenerate every layer) shown 1:1 per mip; power-of-two sizes vs a CPU 2x2 box chain (sRGB averaged in linear) within 3/255 (sRGB 5/255), odd sizes within the 4x4 neighbourhood range of the previous mip, refusals (3D, integer, depth, compressed: MIP_GENERATION) and supportsFormat(GENERATE_MIPS) agreeing with creation; size 256x64", createMipGenBlock },
        { "texupdate", "GB3 partial texture update (spec-38): Texture::updateRegion on updatable textures - 2D RGBA8 from zero (rectangles, rowBytes stride, right edge, mip 1), 2D array layer, cube face, 3D z slice per mip, BGRA8, BC4 (R8 if not sampled) block rectangles and a partial edge block; per frame: whole-texture stream, update between nodes (a node before sees old, the recording node sees new), renderTarget drawn then partly overwritten, generateMips texture refilled by TransferPass::generateMips; exact vs a CPU model (gm mips 1/255), refusals return false and change nothing, depth + updatable is DEPTH_TEXTURE; size 256x64", createTexUpdateBlock },
        { "stencilread", "GB4 stencil read (spec-38): the stencil plane of D24S8 depth targets read by shaders after the pass (utexture2D / utexture2DArray, texelFetch .r) - own pass 64x32 (stencilSampledAfter, store DISCARD; clear, REPLACE, PLUS1_CLAMP) by RenderPass::stencilTarget(), 2D array 16x16x3 and cube 16x16 (faces as 6 layers) texture targets by Texture::stencil(); every texel exact, accessors, refusals (D32 texture/pass, no renderTarget: INVALID_ARGUMENT; 4 samples, chain: STENCIL_SAMPLING; unflagged texture target: TEXTURE_TARGET; unflagged shareFrom: SHARED_TARGET); GLES/WebGL2 only check the refusal and report skipped; size 256x64", createStencilReadBlock },
        { "gpucapture", "spec-65 FC1 frame capture: captureFrame (serial, then parallel twice), begin/end and captureGraph write JSON whose nodes, commands, names and resources match the calls; refusals (busy, not open); device loss drops the capture (debug builds with the simulation); backends without hooks NOT_IMPLEMENTED (FC3)", createGpuCaptureBlock },
        { "gpucapturedata", "spec-65 FC2 captured contents: bytes of pass targets (color, depth, texture target layer/mip, 4-sample result, chain), bound uniform slots, picked texture/mesh/storage buffer, indirect arguments, captureResource per format and shape, node filter, size limit and attach match known answers; what cannot be read says why; backends without hooks NOT_IMPLEMENTED (FC3)", createGpuCaptureDataBlock },
        { "gpucapturedraws", "spec-65 FC4c draw limit of a capture: overlapping bands drawn by draw, drawIndirect and drawIndirectCount stop after drawCount + frame x drawStep in the named nodes only, serial or parallel, and in chain subpasses; refused draws are not counted and later captures are not limited; image is all five bands", createGpuCaptureDrawsBlock },
        { "readbackorder", "readback order: a parallel compute node stamps the frame number into a storage buffer, the serial capture pass reads it back inside its record callback (Graphics::readback) - every read must hold that frame's stamp (every frame the node runs, at least 2); parallel recording with YR_GFX_RECORD_THREADS (Vulkan/D3D12), others run serially; GLES/WebGL2 check the UNSUPPORTED path", createReadbackOrderBlock },
        { "devicelost", "device loss (spec-62, debug builds): after a simulated loss the engine notifies DeviceListener in priority order, ends the pending readback with DEVICE_LOST and reclaims the device; after the restore new handles draw, stale pipelines and sets are skipped with one log line each, and the screen is ready again", createDeviceLostBlock },
        { "devicerecreate", "device recreate (spec-62, debug builds): DeviceLostPolicy::RECREATE rebuilds the device in the same tick, AssetManager RELOAD refills the texture asset behind the same handle before the app is notified, and the redrawn image matches the one from before the loss; three quick losses in a row stop the recreation", createDeviceRecreateBlock },
        { "devicerevive", "device recreate (spec-62, debug builds): render passes, a pass chain, compute pipelines, GPU-written buffers and textures, copy targets, a stencil view, a texture table and acceleration structures come back in place; the app only refills a storage buffer and a mesh. GPU-written contents restart from zero or the clear color", createDeviceReviveBlock },
        { "devicescene", "device recreate (spec-62, debug builds): 3D built-ins start over by themselves - stage shapes, temporal histories (AO, TAA), probe GI with the geometry pool, compute skinning (also when its source mesh is refilled late) and line fill; the lit image settles back to the one before the loss", createDeviceSceneBlock },
        { "background", "android: textures, targets and readbacks made while the app is in the background work, and the screen comes back (needs scripts/gputest_background.sh to press HOME and start the app again)", createBackgroundBlock },
        { nullptr, nullptr, nullptr },
    };
#endif
}
