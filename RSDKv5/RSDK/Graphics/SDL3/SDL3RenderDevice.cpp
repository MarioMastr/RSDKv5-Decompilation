
#include "BackupShaders.hpp"

SDL_Window *RenderDevice::window     = nullptr;
SDL_GPUTexture *RenderDevice::screenTexture[SCREEN_COUNT];

SDL_GPUTexture *RenderDevice::imageTexture = nullptr;

SDL_GPUDevice *RenderDevice::device = nullptr;
SDL_GPUTextureFormat RenderDevice::textureFormat = SDL_GPU_TEXTUREFORMAT_INVALID;

SDL_GPUSampler *RenderDevice::samplerNearest = nullptr;
SDL_GPUSampler *RenderDevice::samplerLinear = nullptr;

SDL_GPUShader *RenderDevice::vertexShader = nullptr;
SDL_GPUBuffer *RenderDevice::vertexBufferGPU = nullptr;

SDL_GPUTransferBuffer *RenderDevice::screenTransfer[SCREEN_COUNT];
SDL_GPUTransferBuffer *RenderDevice::imageTransfer = nullptr;

bool32 RenderDevice::screenDirty[SCREEN_COUNT] = { false };
bool32 RenderDevice::imageDirty = false;
uint32 RenderDevice::imageBuffer[RETRO_VIDEO_TEXTURE_W * RETRO_VIDEO_TEXTURE_H] = { 0 };

uint32 RenderDevice::displayModeIndex = 0;
int32 RenderDevice::displayModeCount  = 0;

unsigned long long RenderDevice::targetFreq = 0;
unsigned long long RenderDevice::curTicks   = 0;
unsigned long long RenderDevice::prevTicks  = 0;

RenderVertex RenderDevice::vertexBuffer[!RETRO_REV02 ? 24 : 60];

uint8 RenderDevice::lastTextureFormat = -1;

#define NORMALIZE(val, minVal, maxVal) ((float)(val) - (float)(minVal)) / ((float)(maxVal) - (float)(minVal))

void RenderDevice::ReleaseShaderPipelines()
{
    for (int32 i = 0; i < shaderCount; ++i) {
        if (shaderList[i].shaderPipeline) {
            SDL_ReleaseGPUGraphicsPipeline(device, shaderList[i].shaderPipeline);
            shaderList[i].shaderPipeline = nullptr;
        }
    }
    shaderCount = 0;
}

bool RenderDevice::Init()
{
    const char *gameTitle = gameVerInfo.gameTitle;

    SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS);

    uint8 flags = 0;

#if RETRO_PLATFORM == RETRO_ANDROID
    videoSettings.windowed = false;
    SDL_DisplayMode dm;
    SDL_GetDesktopDisplayMode(0, &dm);
    float hdp = 0, vdp = 0;

    bool landscape = dm.h < dm.w;
    int32 h        = landscape ? dm.w : dm.h;
    int32 w        = landscape ? dm.h : dm.w;

    videoSettings.windowWidth = ((float)SCREEN_YSIZE * h / w);

#elif RETRO_PLATFORM == RETRO_SWITCH
    videoSettings.windowed     = false;
    videoSettings.windowWidth  = 1920;
    videoSettings.windowHeight = 1080;
    flags |= SDL_WINDOW_FULLSCREEN;
#endif

    window = SDL_CreateWindow(gameTitle, videoSettings.windowWidth, videoSettings.windowHeight, SDL_WINDOW_HIGH_PIXEL_DENSITY | flags);

    if (!window) {
        PrintLog(PRINT_NORMAL, "ERROR: failed to create window!");
        return false;
    }

    if (!videoSettings.windowed) {
        SDL_RestoreWindow(window);
        SDL_SetWindowFullscreen(window, true);
        SDL_HideCursor();
    }

    if (!videoSettings.bordered) {
        SDL_RestoreWindow(window);
        SDL_SetWindowBordered(window, false);
    }

    PrintLog(PRINT_NORMAL, "w: %d h: %d windowed: %d", videoSettings.windowWidth, videoSettings.windowHeight, videoSettings.windowed);

    if (!SetupRendering() || !AudioDevice::Init())
        return false;

    InitInputDevices();
    return true;
}

void RenderDevice::CopyFrameBuffer()
{
    int32 pitch = (int32)textureSize.x;
    bool32 supports565 = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_B5G6R5_UNORM, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER);

    for (int32 s = 0; s < videoSettings.screenCount; ++s) {
        uint16 *frameBuffer = screens[s].frameBuffer;
        if (supports565) {
            uint16 *pixels = (uint16 *)SDL_MapGPUTransferBuffer(device, screenTransfer[s], true);
            if (!pixels)
                continue;

            for (int32 y = 0; y < SCREEN_YSIZE; ++y) {
                memcpy(pixels, frameBuffer, screens[s].size.x * sizeof(uint16));
                frameBuffer += screens[s].pitch;
                pixels += pitch;
            }
        }
        else {
            uint32 *pixels = (uint32 *)SDL_MapGPUTransferBuffer(device, screenTransfer[s], true);
            if (!pixels)
                continue;

            for (int32 y = 0; y < SCREEN_YSIZE; ++y) {
                for (int32 x = 0; x < screens[s].size.x; ++x) {
                    uint32 c = frameBuffer[x];
                    uint32 r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;

                    pixels[x] = 0xFF000000 | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
                }
                frameBuffer += screens[s].pitch;
                pixels += pitch;
            }
        }

        screenDirty[s] = true;
        SDL_UnmapGPUTransferBuffer(device, screenTransfer[s]);
    }
}

SDL_GPUViewport RenderDevice::GetLetterboxViewport(uint32 width, uint32 height)
{
    SDL_GPUViewport viewport {
        .x         = 0.0f,
        .y         = 0.0f,
        .w         = (float)width,
        .h         = (float)height,
        .min_depth = 0.0f,
        .max_depth = 1.0f,
    };

    float gameAspect   = pixelSize.x / pixelSize.y;
    float windowAspect = viewport.w / viewport.h;

    if (windowAspect > gameAspect + 0.1f)
        viewport.w = SDL_roundf(viewport.h * gameAspect); // window is too wide, bars on the left & right
    else if (windowAspect < gameAspect - 0.1f)
        viewport.h = SDL_roundf(viewport.w / gameAspect); // window is too tall, bars on the top & bottom

    // center it, staying on whole pixels
    viewport.x = SDL_floorf((width - viewport.w) * 0.5f);
    viewport.y = SDL_floorf((height - viewport.h) * 0.5f);

    return viewport;
}

void RenderDevice::UpdateMouseViewport(const SDL_GPUViewport &viewport, uint32 width, uint32 height)
{
    int32 windowW = 0, windowH = 0;
    if (!SDL_GetWindowSize(window, &windowW, &windowH) || windowW <= 0 || windowH <= 0)
        return;

    float scaleX = (float)windowW / width;
    float scaleY = (float)windowH / height;

    videoSettings.viewportX = viewport.x * scaleX;
    videoSettings.viewportY = viewport.y * scaleY;
    videoSettings.viewportW = 1.0f / (viewport.w * scaleX);
    videoSettings.viewportH = 1.0f / (viewport.h * scaleY);
}

void RenderDevice::StageImage()
{
    void *mapped = SDL_MapGPUTransferBuffer(device, imageTransfer, true);
    if (!mapped) {
        PrintLog(PRINT_NORMAL, "ERROR: failed to map image transfer buffer: %s", SDL_GetError());
        return;
    }

    memcpy(mapped, imageBuffer, sizeof(imageBuffer));
    SDL_UnmapGPUTransferBuffer(device, imageTransfer);

    imageDirty = true;
}

void RenderDevice::FlipScreen()
{
    if (windowRefreshDelay > 0) {
        windowRefreshDelay--;
        if (!windowRefreshDelay)
            UpdateGameWindow();
        return;
    }

    float dimAmount = videoSettings.dimMax * videoSettings.dimPercent;

    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(cmd);

    auto UploadTexture = [copyPass](SDL_GPUTransferBuffer *src, SDL_GPUTexture *dst, Uint32 pitch, Uint32 w, Uint32 h) {
        SDL_GPUTextureTransferInfo source = {};
        source.transfer_buffer = src;
        source.pixels_per_row  = pitch; // in pixels, not bytes
        source.rows_per_layer  = h;

        SDL_GPUTextureRegion region = {};
        region.texture = dst;
        region.w       = w;
        region.h       = h;
        region.d       = 1; // 0 would copy nothing

        SDL_UploadToGPUTexture(copyPass, &source, &region, true);
    };

    for (int32 s = 0; s < SCREEN_COUNT; ++s) {
        if (screenDirty[s]) {
            UploadTexture(screenTransfer[s], screenTexture[s], textureSize.x, screens[s].size.x, SCREEN_YSIZE);
            screenDirty[s] = false;
        }
    }

    if (imageDirty) {
        UploadTexture(imageTransfer, imageTexture, RETRO_VIDEO_TEXTURE_W, RETRO_VIDEO_TEXTURE_W, RETRO_VIDEO_TEXTURE_H);
        imageDirty = false;
    }

    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUTexture *swap = nullptr;
    Uint32 swapW = 0, swapH = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &swap, &swapW, &swapH) || !swap) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return;
    }

    SDL_GPUColorTargetInfo colorTargetInfo {
        .texture = swap,
        .clear_color = { 0.0f, 0.0f, 0.0f, 1.0f },
        .load_op = SDL_GPU_LOADOP_CLEAR,
        .store_op = SDL_GPU_STOREOP_STORE
    };

    SDL_GPURenderPass *renderPass = SDL_BeginGPURenderPass(cmd, &colorTargetInfo, 1, NULL);

    SDL_GPUViewport viewport = GetLetterboxViewport(swapW, swapH);
    SDL_SetGPUViewport(renderPass, &viewport);
    UpdateMouseViewport(viewport, swapW, swapH);

    SDL_GPUBufferBinding binding { .buffer = vertexBufferGPU, .offset = 0 }; // your SDL_GPUBuffer
    SDL_BindGPUVertexBuffers(renderPass, 0, &binding, 1);

    int32 shaderID = videoSettings.shaderID;
    if (shaderID < 0 || shaderID >= shaderCount || !shaderList[shaderID].shaderPipeline)
        shaderID = 0;


    if (videoSettings.shaderSupport) {
        struct ShaderConstants {
            float2 pixelSize;
            float2 textureSize;
            float2 viewSize;
#if RETRO_REV02
            float2 screenDim;
#endif
        } uniforms = {
            pixelSize,
            textureSize,
            { viewport.w, viewport.h },
#if RETRO_REV02
            dimAmount
#endif
        };

        SDL_PushGPUFragmentUniformData(cmd, 0, &uniforms, sizeof(uniforms));
        SDL_BindGPUGraphicsPipeline(renderPass, shaderList[shaderID].shaderPipeline);
    }

    int32 startVert = 0;
    SDL_GPUTextureSamplerBinding samplerBinding {
        .sampler = shaderList[shaderID].linear ? samplerLinear : samplerNearest
    };
    switch (videoSettings.screenCount) {
        default:
        case 0:
#if RETRO_REV02
            startVert = 54;
#else
            startVert = 18;
#endif
            samplerBinding.texture = imageTexture;
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);
            break;

        case 1:
            samplerBinding.texture = screenTexture[0];
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);
            break;

        case 2:
#if RETRO_REV02
            startVert = startVertex_2P[0];
#else
            startVert = 6;
#endif
            samplerBinding.texture = screenTexture[0];
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);

#if RETRO_REV02
            startVert = startVertex_2P[1];
#else
            startVert = 12;
#endif
            samplerBinding.texture = screenTexture[1];
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);
            break;

#if RETRO_REV02
        case 3:
            startVert = startVertex_3P[0];
            samplerBinding.texture = screenTexture[0];
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);

            startVert = startVertex_3P[1];
            samplerBinding.texture = screenTexture[1];
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);

            startVert = startVertex_3P[2];
            samplerBinding.texture = screenTexture[2];
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);
            break;

        case 4:
            startVert = 30;
            samplerBinding.texture = screenTexture[0];
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);

            startVert = 36;
            samplerBinding.texture = screenTexture[1];
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);

            startVert = 42;
            samplerBinding.texture = screenTexture[2];
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);

            startVert = 48;
            samplerBinding.texture = screenTexture[3];
            SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, 6, 1, startVert, 0);
            break;
#endif
    }

    SDL_EndGPURenderPass(renderPass);
    SDL_SubmitGPUCommandBuffer(cmd);
}

void RenderDevice::Release(bool32 isRefresh)
{
    for (int32 s = 0; s < SCREEN_COUNT; ++s) {
        if (screenTexture[s])
            SDL_ReleaseGPUTexture(device, screenTexture[s]);
        screenTexture[s] = NULL;

        if (screenTransfer[s])
            SDL_ReleaseGPUTransferBuffer(device, screenTransfer[s]);
        screenTransfer[s] = NULL;
    }

    if (imageTexture)
        SDL_ReleaseGPUTexture(device, imageTexture);
    imageTexture = NULL;

    if (imageTransfer)
        SDL_ReleaseGPUTransferBuffer(device, imageTransfer);
    imageTransfer = NULL;

    if (samplerNearest)
        SDL_ReleaseGPUSampler(device, samplerNearest);
    samplerNearest = NULL;

    if (samplerLinear)
        SDL_ReleaseGPUSampler(device, samplerLinear);
    samplerLinear = NULL;

    if (!isRefresh) {
        if (displayInfo.displays)
            free(displayInfo.displays);
        displayInfo.displays = NULL;
    }

    if (!isRefresh && vertexBufferGPU) {
        SDL_ReleaseGPUBuffer(device, vertexBufferGPU);
        vertexBufferGPU = nullptr;
    }

    if (!isRefresh && device) {
        SDL_WaitForGPUIdle(device);

        ReleaseShaderPipelines();
        SDL_ReleaseWindowFromGPUDevice(device, window);
        SDL_DestroyGPUDevice(device);
        device = nullptr;
    }

    if (!isRefresh && window)
        SDL_DestroyWindow(window);

    if (!isRefresh)
        SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS);

    if (!isRefresh) {
        if (scanlines)
            free(scanlines);
        scanlines = NULL;
    }
}

void RenderDevice::RefreshWindow()
{
    videoSettings.windowState = WINDOWSTATE_UNINITIALIZED;

    Release(true);

    SDL_HideWindow(window);

    if (videoSettings.windowed && videoSettings.bordered)
        SDL_SetWindowBordered(window, true);
    else
        SDL_SetWindowBordered(window, false);

    GetDisplays();

    SDL_Rect winRect;
    winRect.x = SDL_WINDOWPOS_CENTERED;
    winRect.y = SDL_WINDOWPOS_CENTERED;
    if (videoSettings.windowed || !videoSettings.exclusiveFS) {
        SDL_DisplayID currentWindowDisplay = SDL_GetDisplayForWindow(window);
        const SDL_DisplayMode *displayMode = SDL_GetCurrentDisplayMode(currentWindowDisplay);

        if (videoSettings.windowed) {
            if (videoSettings.windowWidth >= displayMode->w || videoSettings.windowHeight >= displayMode->h) {
                videoSettings.windowWidth  = (displayMode->h / 480 * videoSettings.pixWidth);
                videoSettings.windowHeight = displayMode->h / 480 * videoSettings.pixHeight;
            }

            winRect.w = videoSettings.windowWidth;
            winRect.h = videoSettings.windowHeight;
            SDL_SetWindowFullscreen(window, false);
            SDL_HideCursor();
        }
        else {
            winRect.w = displayMode->w;
            winRect.h = displayMode->h;
            SDL_SetWindowFullscreen(window, true);
            SDL_ShowCursor();
        }

        SDL_SetWindowSize(window, winRect.w, winRect.h);
        SDL_SetWindowPosition(window, winRect.x, winRect.y);
    }
    else {
        SDL_SetWindowFullscreen(window, true);
    }

    SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, videoSettings.vsync ? SDL_GPU_PRESENTMODE_VSYNC : (SDL_WindowSupportsGPUPresentMode(device, window, SDL_GPU_PRESENTMODE_MAILBOX) ? SDL_GPU_PRESENTMODE_MAILBOX : SDL_GPU_PRESENTMODE_IMMEDIATE));
    SDL_ShowWindow(window);

    if (!InitGraphicsAPI() || !InitShaders())
        return;

    videoSettings.windowState = WINDOWSTATE_ACTIVE;
}

void RenderDevice::InitFPSCap()
{
    targetFreq = SDL_GetPerformanceFrequency() / videoSettings.refreshRate;
    curTicks   = 0;
    prevTicks  = 0;
}
bool RenderDevice::CheckFPSCap()
{
    curTicks = SDL_GetPerformanceCounter();
    if (curTicks >= prevTicks + targetFreq)
        return true;

    return false;
}
void RenderDevice::UpdateFPSCap() { prevTicks = curTicks; }

void RenderDevice::InitVertexBuffer()
{
    RenderVertex vertBuffer[sizeof(rsdkVertexBuffer) / sizeof(RenderVertex)];
    memcpy(vertBuffer, rsdkVertexBuffer, sizeof(rsdkVertexBuffer));

    // ignore the last 6 verts, they're scaled to the 1024x512 textures already!
    int32 vertCount = (RETRO_REV02 ? 60 : 24) - 6;
    for (int32 v = 0; v < vertCount; ++v) {
        RenderVertex *vertex = &vertBuffer[v];

        if (vertex->tex.x)
            vertex->tex.x = screens[0].size.x * (1.0 / textureSize.x);

        if (vertex->tex.y)
            vertex->tex.y = screens[0].size.y * (1.0 / textureSize.y);
    }

    // The buffer the GPU draws from. Its size never changes, so it's only created once
    if (!vertexBufferGPU) {
        SDL_GPUBufferCreateInfo bufferInfo {
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX,
            .size  = sizeof(vertBuffer),
        };
        vertexBufferGPU = SDL_CreateGPUBuffer(device, &bufferInfo);
        if (!vertexBufferGPU)
            return;
    }

    // Temporary CPU-visible buffer used to get the vertices onto the GPU
    SDL_GPUTransferBufferCreateInfo transferInfo {
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
        .size  = sizeof(vertBuffer),
    };
    SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(device, &transferInfo);
    if (!transfer)
        return;

    void *mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
    SDL_GPUCommandBuffer *cmd = mapped ? SDL_AcquireGPUCommandBuffer(device) : nullptr;
    if (mapped) {
        memcpy(mapped, vertBuffer, sizeof(vertBuffer));
        SDL_UnmapGPUTransferBuffer(device, transfer);
    }
    if (!cmd) {
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return;
    }

    SDL_GPUTransferBufferLocation source { .transfer_buffer = transfer, .offset = 0 };
    SDL_GPUBufferRegion dest { .buffer = vertexBufferGPU, .offset = 0, .size = sizeof(vertBuffer) };

    SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(cmd);
    SDL_UploadToGPUBuffer(copyPass, &source, &dest, true);
    SDL_EndGPUCopyPass(copyPass);
    SDL_SubmitGPUCommandBuffer(cmd);

    SDL_ReleaseGPUTransferBuffer(device, transfer);
}

bool RenderDevice::InitGraphicsAPI()
{
    viewSize.x = 0;
    viewSize.y = 0;

    if (videoSettings.windowed || !videoSettings.exclusiveFS) {
        if (videoSettings.windowed) {
            viewSize.x = videoSettings.windowWidth;
            viewSize.y = videoSettings.windowHeight;
        }
        else {
            viewSize.x = displayWidth[displayModeIndex];
            viewSize.y = displayHeight[displayModeIndex];
        }
    }
    else {
        int32 bufferWidth  = videoSettings.fsWidth;
        int32 bufferHeight = videoSettings.fsHeight;
        if (videoSettings.fsWidth <= 0 || videoSettings.fsHeight <= 0) {
            bufferWidth  = displayWidth[displayModeIndex];
            bufferHeight = displayHeight[displayModeIndex];
        }

        viewSize.x = bufferWidth;
        viewSize.y = bufferHeight;
    }

    SDL_SetWindowSize(window, viewSize.x, viewSize.y);
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);

    int32 maxPixHeight = 0;
#if !RETRO_USE_ORIGINAL_CODE
    int32 screenWidth = 0;
#endif
    for (int32 s = 0; s < SCREEN_COUNT; ++s) {
        if (videoSettings.pixHeight > maxPixHeight)
            maxPixHeight = videoSettings.pixHeight;

        screens[s].size.y = videoSettings.pixHeight;

        float viewAspect = viewSize.x / viewSize.y;
#if !RETRO_USE_ORIGINAL_CODE
        screenWidth = (int32)((viewAspect * videoSettings.pixHeight) + 3) & 0xFFFFFFFC;
#else
        int32 screenWidth = (int32)((viewAspect * videoSettings.pixHeight) + 3) & 0xFFFFFFFC;
#endif
        if (screenWidth < videoSettings.pixWidth)
            screenWidth = videoSettings.pixWidth;

#if !RETRO_USE_ORIGINAL_CODE
        if (customSettings.maxPixWidth && screenWidth > customSettings.maxPixWidth)
            screenWidth = customSettings.maxPixWidth;
#else
        if (screenWidth > DEFAULT_PIXWIDTH)
            screenWidth = DEFAULT_PIXWIDTH;
#endif

        memset(&screens[s].frameBuffer, 0, sizeof(screens[s].frameBuffer));
        SetScreenSize(s, screenWidth, screens[s].size.y);
    }

    pixelSize.x = screens[0].size.x;
    pixelSize.y = screens[0].size.y;

#if !RETRO_USE_ORIGINAL_CODE
    if (screenWidth <= 512 && maxPixHeight <= 256) {
#else
    if (maxPixHeight <= 256) {
#endif
        textureSize.x = 512.0;
        textureSize.y = 256.0;
    }
    else {
        textureSize.x = 1024.0;
        textureSize.y = 512.0;
    }

    bool32 supports565 = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_B5G6R5_UNORM, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    SDL_GPUTextureCreateInfo textureInfo {
        .type                 = SDL_GPU_TEXTURETYPE_2D,
        .format               = supports565 ? SDL_GPU_TEXTUREFORMAT_B5G6R5_UNORM : SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM,
        .usage                = SDL_GPU_TEXTUREUSAGE_SAMPLER,
        .width                = static_cast<Uint32>(textureSize.x),
        .height               = static_cast<Uint32>(textureSize.y),
        .layer_count_or_depth = 1,
        .num_levels           = 1,
        .sample_count         = SDL_GPU_SAMPLECOUNT_1
    };
    for (int32 s = 0; s < SCREEN_COUNT; ++s) {
        screenTexture[s] = SDL_CreateGPUTexture(device, &textureInfo);
        if (!screenTexture[s]) {
            PrintLog(PRINT_NORMAL, "ERROR: failed to create screen buffer!\nerror msg: %s", SDL_GetError());
            return 0;
        }
    }

    textureInfo.format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    textureInfo.width  = RETRO_VIDEO_TEXTURE_W;
    textureInfo.height = RETRO_VIDEO_TEXTURE_H;

    imageTexture = SDL_CreateGPUTexture(device, &textureInfo);
    if (!imageTexture) {
        PrintLog(PRINT_NORMAL, "ERROR: failed to create image texture!\nerror msg: %s", SDL_GetError());
        return 0;
    }

    SDL_GPUSamplerCreateInfo samplerInfo {
        .address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
        .address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
        .address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
    };

    samplerInfo.min_filter = SDL_GPU_FILTER_NEAREST;
    samplerInfo.mag_filter = SDL_GPU_FILTER_NEAREST;
    samplerNearest = SDL_CreateGPUSampler(device, &samplerInfo);

    samplerInfo.min_filter = SDL_GPU_FILTER_LINEAR;
    samplerInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
    samplerLinear = SDL_CreateGPUSampler(device, &samplerInfo);

    if (!samplerNearest || !samplerLinear) {
        PrintLog(PRINT_NORMAL, "ERROR: failed to create samplers!\nerror msg: %s", SDL_GetError());
        return 0;
    }

    SDL_GPUTransferBufferCreateInfo transferInfo = {
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
    };

    transferInfo.size = (Uint32)(textureSize.x * textureSize.y * (supports565 ? sizeof(uint16) : sizeof(uint32)));
    for (int32 s = 0; s < SCREEN_COUNT; ++s) {
        screenTransfer[s] = SDL_CreateGPUTransferBuffer(device, &transferInfo);
        if (!screenTransfer[s]) {
            PrintLog(PRINT_NORMAL, "ERROR: failed to create screen transfer buffer!\nerror msg: %s", SDL_GetError());
            return 0;
        }
    }

    transferInfo.size = sizeof(imageBuffer);
    imageTransfer = SDL_CreateGPUTransferBuffer(device, &transferInfo);
    if (!imageTransfer) {
        PrintLog(PRINT_NORMAL, "ERROR: failed to create image transfer buffer!\nerror msg: %s", SDL_GetError());
        return 0;
    }

    lastShaderID = -1;
    InitVertexBuffer();
    engine.inFocus          = 1;
    videoSettings.viewportX = 0;
    videoSettings.viewportY = 0;
    videoSettings.viewportW = 1.0 / viewSize.x;
    videoSettings.viewportH = 1.0 / viewSize.y;

    StageImage();
    for (int32 s = 0; s < SCREEN_COUNT; ++s)
        screenDirty[s] = false;

    return true;
}

void RenderDevice::LoadShader(const char *fileName, bool32 linear)
{
    char fullFilePath[0x100];
    FileInfo info;
    SDL_GPUShader *fragmentShader = nullptr;

    if (!vertexShader)
        return;

    if (!device || shaderCount == SHADER_COUNT)
        return;

    for (int32 i = 0; i < shaderCount; ++i) {
        if (strcmp(shaderList[i].name, fileName) == 0)
            return;
    }

    sprintf_s(fullFilePath, sizeof(fullFilePath), "Data/Shaders/SDL3/%s.frag", fileName);
    InitFileInfo(&info);
    if (LoadFile(&info, fullFilePath, FMODE_RB)) {
        char *fileData = NULL;
        AllocateStorage((void **)&fileData, info.fileSize + 1, DATASET_TMP, false);
        ReadBytes(&info, fileData, info.fileSize);
        fileData[info.fileSize] = 0;
        CloseFile(&info);

#if RETRO_REV02
        SDL_ShaderCross_HLSL_Define hlslDefines[2];
        SDL_zero(hlslDefines);
        hlslDefines[0].name = const_cast<char *>("RETRO_REV02");
        hlslDefines[0].value = NULL;
#endif

        SDL_ShaderCross_HLSL_Info hlslInfo {
            .source = fileData,
            .entrypoint = "main",
#if RETRO_REV02
            .defines = hlslDefines,
#endif
            .shader_stage = SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT,
        };

        size_t spirvSize = 0;
        void *bytecode = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlslInfo, &spirvSize);
        if (!bytecode) {
            PrintLog(PRINT_NORMAL, "[SDL3] Failed to compile shader %s: %s", fileName, SDL_GetError());
            return;
        }

        SDL_ShaderCross_SPIRV_Info spirvInfo {
            .bytecode = static_cast<const uint8 *>(bytecode),
            .bytecode_size = spirvSize,
            .entrypoint = "main",
            .shader_stage = SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT,
        };

        SDL_ShaderCross_GraphicsShaderMetadata *metadata = SDL_ShaderCross_ReflectGraphicsSPIRV(spirvInfo.bytecode, spirvInfo.bytecode_size, 0);

        if (metadata) {
            fragmentShader = SDL_ShaderCross_CompileGraphicsShaderFromSPIRV(device, &spirvInfo, &metadata->resource_info, 0);
            SDL_free(metadata);
        }
        SDL_free(bytecode);

        if (!fragmentShader) {
            PrintLog(PRINT_NORMAL, "[SDL3] Failed to create shader %s: %s", fileName, SDL_GetError());
            return;
        }
    }
    else {
        SDL_GPUShaderFormat shaderFormat;
        const char *folder;

        SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
        if (formats & SDL_GPU_SHADERFORMAT_SPIRV)
            shaderFormat = SDL_GPU_SHADERFORMAT_SPIRV;
        else if (formats & SDL_GPU_SHADERFORMAT_DXIL)
            shaderFormat = SDL_GPU_SHADERFORMAT_DXIL;
        else if (formats & SDL_GPU_SHADERFORMAT_MSL)
            shaderFormat = SDL_GPU_SHADERFORMAT_MSL;
        else
            shaderFormat = SDL_GPU_SHADERFORMAT_INVALID;

        if (shaderFormat == SDL_GPU_SHADERFORMAT_SPIRV)
            folder = "SPIRV";
        else if (shaderFormat == SDL_GPU_SHADERFORMAT_DXIL)
            folder = "DXIL";
        else if (shaderFormat == SDL_GPU_SHADERFORMAT_MSL)
            folder = "MSL";
        else {
            PrintLog(PRINT_NORMAL, "[SDL3] No supported shader format found for %s", fileName);
            return;
        }

        sprintf_s(fullFilePath, sizeof(fullFilePath), "Data/Shaders/CSO-SDL3/%s/%s.frag", folder, fileName);
        InitFileInfo(&info);
        if (LoadFile(&info, fullFilePath, FMODE_RB)) {
            uint8 *fileData = NULL;
            AllocateStorage((void **)&fileData, info.fileSize + 1, DATASET_TMP, false);
            ReadBytes(&info, fileData, info.fileSize);
            fileData[info.fileSize] = 0;
            CloseFile(&info);

            SDL_GPUShaderCreateInfo shaderInfo {
                .code_size = static_cast<size_t>(info.fileSize),
                .code = fileData,
                .entrypoint = (shaderFormat == SDL_GPU_SHADERFORMAT_MSL) ? "main0" : "main",
                .format = shaderFormat,
                .stage = SDL_GPU_SHADERSTAGE_FRAGMENT,
                .num_samplers = 1,
                .num_storage_textures = 0,
                .num_storage_buffers = 0,
                .num_uniform_buffers = 1,
            };
            fragmentShader = SDL_CreateGPUShader(device, &shaderInfo);

            if (!fragmentShader) {
                PrintLog(PRINT_NORMAL, "[SDL3] Failed to create shader %s: %s", fileName, SDL_GetError());
                return;
            }
        }
        else {
            PrintLog(PRINT_NORMAL, "[SDL3] Failed to load shader %s", fileName);
            return;
        }
    }

    ShaderEntry *shader = &shaderList[shaderCount++];
    sprintf_s(shader->name, sizeof(shader->name), "%s", fileName);
    shader->linear = linear;

    SDL_GPUVertexBufferDescription vertexBufferDesc {
        .slot = 0,
        .pitch = sizeof(RenderVertex),
        .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
    };

    SDL_GPUVertexAttribute vertexAttributes[] = {
        { .location = 0, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, .offset = offsetof(RenderVertex, pos) },
        { .location = 1, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, .offset = offsetof(RenderVertex, color) },
        { .location = 2, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, .offset = offsetof(RenderVertex, tex) },
    };

    SDL_GPUColorTargetDescription colorTarget {
        .format = textureFormat,
    };

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo {
        .vertex_shader = vertexShader,
        .fragment_shader = fragmentShader,
        .vertex_input_state = {
            .vertex_buffer_descriptions = &vertexBufferDesc,
            .num_vertex_buffers = 1,
            .vertex_attributes = vertexAttributes,
            .num_vertex_attributes = SDL_arraysize(vertexAttributes),
        },
        .primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
        .rasterizer_state = {
            .fill_mode = SDL_GPU_FILLMODE_FILL,
            .cull_mode = SDL_GPU_CULLMODE_NONE,
        },
        .target_info = {
            .color_target_descriptions = &colorTarget,
            .num_color_targets = 1,
        },
    };
    shader->shaderPipeline = SDL_CreateGPUGraphicsPipeline(device, &pipelineInfo);
    SDL_ReleaseGPUShader(device, fragmentShader);
    if (!shader->shaderPipeline) {
        shaderCount--;
        PrintLog(PRINT_NORMAL, "[SDL3] Failed to create graphics pipeline for %s: %s", fileName, SDL_GetError());
        return;
    }
}

bool RenderDevice::LoadBackupShader()
{
    // vertex
    SDL_ShaderCross_HLSL_Info hlslInfo {
        .source = backupHLSL,
        .entrypoint = "VSMain",
        .shader_stage = SDL_SHADERCROSS_SHADERSTAGE_VERTEX,
    };

    size_t spirvSize = 0;
    void *bytecode = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlslInfo, &spirvSize);
    if (!bytecode) {
        PrintLog(PRINT_NORMAL, "[SDL3] Failed to compile backup vertex shader: %s", SDL_GetError());
        return false;
    }

    SDL_ShaderCross_SPIRV_Info spirvInfo {
        .bytecode = static_cast<const uint8 *>(bytecode),
        .bytecode_size = spirvSize,
        .entrypoint = "VSMain",
        .shader_stage = SDL_SHADERCROSS_SHADERSTAGE_VERTEX,
    };

    SDL_ShaderCross_GraphicsShaderMetadata *metadata = SDL_ShaderCross_ReflectGraphicsSPIRV(spirvInfo.bytecode, spirvInfo.bytecode_size, 0);

    if (metadata) {
        vertexShader = SDL_ShaderCross_CompileGraphicsShaderFromSPIRV(device, &spirvInfo, &metadata->resource_info, 0);
        SDL_free(metadata);
    }
    SDL_free(bytecode);

    if (!vertexShader) {
        PrintLog(PRINT_NORMAL, "[SDL3] Failed to create backup vertex shader: %s", SDL_GetError());
        return false;
    }

    // fragment
    SDL_GPUShader *fragmentShader = nullptr;

#if RETRO_REV02
    SDL_ShaderCross_HLSL_Define hlslDefines[2];
    SDL_zero(hlslDefines);
    hlslDefines[0].name = const_cast<char *>("RETRO_REV02");
    hlslDefines[0].value = NULL;
    hlslInfo.defines = hlslDefines;
#endif

    hlslInfo.entrypoint = "PSMain";
    hlslInfo.shader_stage = SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT;

    bytecode = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlslInfo, &spirvSize);
    if (!bytecode) {
        PrintLog(PRINT_NORMAL, "[SDL3] Failed to compile backup fragment shader: %s", SDL_GetError());
        return false;
    }

    spirvInfo = {
        .bytecode = static_cast<const uint8 *>(bytecode),
        .bytecode_size = spirvSize,
        .entrypoint = "PSMain",
        .shader_stage = SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT,
    };

    metadata = SDL_ShaderCross_ReflectGraphicsSPIRV(spirvInfo.bytecode, spirvInfo.bytecode_size, 0);

    if (metadata) {
        fragmentShader = SDL_ShaderCross_CompileGraphicsShaderFromSPIRV(device, &spirvInfo, &metadata->resource_info, 0);
        SDL_free(metadata);
    }
    SDL_free(bytecode);

    if (!fragmentShader) {
        PrintLog(PRINT_NORMAL, "[SDL3] Failed to create backup fragment shader: %s", SDL_GetError());
        return false;
    }

    // pipeline
    ShaderEntry *shader = &shaderList[0];
    sprintf_s(shader->name, sizeof(shader->name), "%s", "BACKUP");

    SDL_GPUVertexBufferDescription vertexBufferDesc {
        .slot = 0,
        .pitch = sizeof(RenderVertex),
        .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
    };

    SDL_GPUVertexAttribute vertexAttributes[] = {
        { .location = 0, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, .offset = offsetof(RenderVertex, pos) },
        { .location = 1, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, .offset = offsetof(RenderVertex, color) },
        { .location = 2, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, .offset = offsetof(RenderVertex, tex) },
    };

    SDL_GPUColorTargetDescription colorTarget {
        .format = textureFormat,
    };

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo {
        .vertex_shader = vertexShader,
        .fragment_shader = fragmentShader,
        .vertex_input_state = {
            .vertex_buffer_descriptions = &vertexBufferDesc,
            .num_vertex_buffers = 1,
            .vertex_attributes = vertexAttributes,
            .num_vertex_attributes = SDL_arraysize(vertexAttributes),
        },
        .primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
        .rasterizer_state = {
            .fill_mode = SDL_GPU_FILLMODE_FILL,
            .cull_mode = SDL_GPU_CULLMODE_NONE,
        },
        .target_info = {
            .color_target_descriptions = &colorTarget,
            .num_color_targets = 1,
        },
    };
    shader->shaderPipeline = SDL_CreateGPUGraphicsPipeline(device, &pipelineInfo);
    SDL_ReleaseGPUShader(device, fragmentShader);
    if (!shader->shaderPipeline) {
        PrintLog(PRINT_NORMAL, "[SDL3] Failed to create backup graphics pipeline: %s", SDL_GetError());
        return false;
    }

    shader->linear = videoSettings.windowed ? false : shader->linear;
    return true;
}

bool RenderDevice::InitShaders()
{
    FileInfo info;
    InitFileInfo(&info);
    if (LoadFile(&info, "Data/Shaders/SDL3/None.vert", FMODE_RB)) {
        char *fileData = NULL;
        AllocateStorage((void **)&fileData, info.fileSize + 1, DATASET_TMP, false);
        ReadBytes(&info, fileData, info.fileSize);
        fileData[info.fileSize] = 0;
        CloseFile(&info);

        SDL_ShaderCross_HLSL_Info hlslInfo {
            .source = fileData,
            .entrypoint = "main",
            .shader_stage = SDL_SHADERCROSS_SHADERSTAGE_VERTEX,
        };

        size_t spirvSize = 0;
        void *bytecode = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlslInfo, &spirvSize);
        if (!bytecode) {
            PrintLog(PRINT_NORMAL, "[SDL3] Failed to compile vertex shader %s", SDL_GetError());
        }
        else {
            SDL_ShaderCross_SPIRV_Info spirvInfo {
                .bytecode = static_cast<const uint8 *>(bytecode),
                .bytecode_size = spirvSize,
                .entrypoint = "main",
                .shader_stage = SDL_SHADERCROSS_SHADERSTAGE_VERTEX,
            };

            SDL_ShaderCross_GraphicsShaderMetadata *metadata = SDL_ShaderCross_ReflectGraphicsSPIRV(spirvInfo.bytecode, spirvInfo.bytecode_size, 0);

            if (metadata) {
                vertexShader = SDL_ShaderCross_CompileGraphicsShaderFromSPIRV(device, &spirvInfo, &metadata->resource_info, 0);
                SDL_free(metadata);
            }
            SDL_free(bytecode);

            if (!vertexShader) {
                PrintLog(PRINT_NORMAL, "[SDL3] Failed to create vertex shader: %s", SDL_GetError());
            }
        }
    }
    else {
        PrintLog(PRINT_NORMAL, "[SDL3] Failed to load vertex shader: %s", SDL_GetError());
    }

    if (shaderCount)
        ReleaseShaderPipelines();

    videoSettings.shaderSupport = true;
    int32 maxShaders = 0;
#if RETRO_USE_MOD_LOADER
    shaderCount = 0;
#endif

    LoadShader("None", false);
    LoadShader("Clean", true);
    LoadShader("CRT-Yeetron", true);
    LoadShader("CRT-Yee64", true);

#if RETRO_USE_MOD_LOADER
    // a place for mods to load custom shaders
    RunModCallbacks(MODCB_ONSHADERLOAD, NULL);
    userShaderCount = shaderCount;
#endif

    LoadShader("YUV-420", true);
    LoadShader("YUV-422", true);
    LoadShader("YUV-444", true);
    LoadShader("RGB-Image", true);
    maxShaders = shaderCount;
    
    if (!maxShaders) {
        PrintLog(PRINT_NORMAL, "[SDL3] No shaders loaded correctly, attempting backup");
        maxShaders                  = 1;
        shaderCount                 = 1;
        videoSettings.shaderSupport = false;
        if (!LoadBackupShader()) {
            PrintLog(PRINT_NORMAL, "[SDL3] Failed to load backup shaders!");
            return false;
        }
    }

    videoSettings.shaderID = videoSettings.shaderID >= maxShaders ? 0 : videoSettings.shaderID;

    SDL_ReleaseGPUShader(device, vertexShader);
    vertexShader = nullptr;

    return true;
}

bool RenderDevice::SetupRendering()
{
    device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL, false, nullptr);
    if (!device || !SDL_ClaimWindowForGPUDevice(device, window)) {
        PrintLog(PRINT_NORMAL, "ERROR: failed to create gpu device!");
        return false;
    }

    SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, videoSettings.vsync ? SDL_GPU_PRESENTMODE_VSYNC : (SDL_WindowSupportsGPUPresentMode(device, window, SDL_GPU_PRESENTMODE_MAILBOX) ? SDL_GPU_PRESENTMODE_MAILBOX : SDL_GPU_PRESENTMODE_IMMEDIATE));

    textureFormat = SDL_GetGPUSwapchainTextureFormat(device, window);

    GetDisplays();

    if (!InitGraphicsAPI() || !InitShaders())
        return false;

    int32 size = videoSettings.pixWidth >= SCREEN_YSIZE ? videoSettings.pixWidth : SCREEN_YSIZE;
    scanlines  = (ScanlineInfo *)malloc(size * sizeof(ScanlineInfo));
    memset(scanlines, 0, size * sizeof(ScanlineInfo));

    videoSettings.windowState = WINDOWSTATE_ACTIVE;
    videoSettings.dimMax      = 1.0;
    videoSettings.dimPercent  = 1.0;

    return true;
}

void RenderDevice::GetDisplays()
{
    SDL_DisplayID currentWindowDisplay = SDL_GetDisplayForWindow(window);

    int32 dispCount;
    SDL_GetDisplays(&dispCount);

    const SDL_DisplayMode *currentDisplay = SDL_GetCurrentDisplayMode(currentWindowDisplay);

    displayModeIndex = 0;
    for (int32 a = 0; a < dispCount; ++a) {
        const SDL_DisplayMode *displayMode = SDL_GetCurrentDisplayMode(currentWindowDisplay);

        displayWidth[a]  = displayMode->w;
        displayHeight[a] = displayMode->h;

        if (memcmp(&currentDisplay, &displayMode, sizeof(SDL_DisplayMode*)) == 0) {
            displayModeIndex = a;
        }
    }

    SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(currentWindowDisplay, &displayCount);
    if (displayInfo.displays)
        free(displayInfo.displays);

    displayInfo.displays          = (decltype(displayInfo.displays))malloc(sizeof(SDL_DisplayMode) * displayCount);
    int32 newDisplayCount         = 0;
    bool32 foundFullScreenDisplay = false;

    for (int32 d = displayCount - 1; d >= 0; --d) {
        // SDL_GetDisplayMode(currentWindowDisplay, d, &displayInfo.displays[newDisplayCount].internal);
        displayInfo.displays[newDisplayCount].internal = *modes[d];

        float refreshRate = displayInfo.displays[newDisplayCount].refresh_rate;
        if (refreshRate >= 59 && (refreshRate <= 60 || refreshRate >= 120) && displayInfo.displays[newDisplayCount].height >= (SCREEN_YSIZE * 2)) {
            if (newDisplayCount != 0 && refreshRate == 60 && displayInfo.displays[newDisplayCount - 1].refresh_rate == 59) {
                memcpy(&displayInfo.displays[newDisplayCount - 1], &displayInfo.displays[newDisplayCount], sizeof(displayInfo.displays[0]));
                --newDisplayCount;
            }

            if (videoSettings.fsWidth == displayInfo.displays[newDisplayCount].width
                && videoSettings.fsHeight == displayInfo.displays[newDisplayCount].height)
                foundFullScreenDisplay = true;

            ++newDisplayCount;
        }
    }

    displayCount = newDisplayCount;
    if (!foundFullScreenDisplay) {
        videoSettings.fsWidth     = 0;
        videoSettings.fsHeight    = 0;
        videoSettings.refreshRate = 60; // 0;
    }
}

void RenderDevice::GetWindowSize(int32 *width, int32 *height)
{
    if (!videoSettings.windowed) {
        SDL_GetWindowSizeInPixels(window, width, height);
    }
    else {
        SDL_DisplayID currentWindowDisplay = SDL_GetDisplayForWindow(window);

        const SDL_DisplayMode *display = SDL_GetCurrentDisplayMode(currentWindowDisplay);

        if (width)
            *width = display->w;

        if (height)
            *height = display->h;
    }
}

void RenderDevice::ProcessEvent(SDL_Event event)
{
    switch (event.type) {
        case SDL_EVENT_WINDOW_MAXIMIZED: {
            SDL_RestoreWindow(window);
            SDL_SetWindowFullscreen(window, true);
            SDL_HideCursor();
            videoSettings.windowed = false;
            break;
        }

        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: isRunning = false; break;

        case SDL_EVENT_WINDOW_FOCUS_GAINED:
#if RETRO_REV02
            SKU::userCore->focusState = 0;
#endif
            break;

        case SDL_EVENT_WINDOW_FOCUS_LOST:
#if RETRO_REV02
            SKU::userCore->focusState = 1;
#endif
            break;
        default: break;

        case SDL_EVENT_GAMEPAD_ADDED: {
            SDL_Gamepad *game_controller = SDL_OpenGamepad(event.cdevice.which);

            if (game_controller != NULL) {
                uint32 id;
                char idBuffer[0x20];
                sprintf_s(idBuffer, sizeof(idBuffer), "SDLDevice%d", SDL_GetJoystickID(SDL_GetGamepadJoystick(game_controller)));
                GenerateHashCRC(&id, idBuffer);

                if (SKU::InitSDL3InputDevice(id, game_controller) == NULL)
                    SDL_CloseGamepad(game_controller);
            }

            break;
        }

        case SDL_EVENT_GAMEPAD_REMOVED: {
            uint32 id;
            char idBuffer[0x20];
            sprintf_s(idBuffer, sizeof(idBuffer), "SDLDevice%d", event.cdevice.which);
            GenerateHashCRC(&id, idBuffer);

            RemoveInputDevice(InputDeviceFromID(id));
            break;
        }

        case SDL_EVENT_WILL_ENTER_FOREGROUND:
#if RETRO_REV02
            SKU::userCore->focusState = 0;
#endif
            break;

        case SDL_EVENT_WILL_ENTER_BACKGROUND:
#if RETRO_REV02
            SKU::userCore->focusState = 1;
#endif
            break;

        case SDL_EVENT_TERMINATING: isRunning = false; break;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            switch (event.button.button) {
                case SDL_BUTTON_LEFT: touchInfo.down[0] = true; touchInfo.count = 1;
#if !RETRO_REV02
                    RSDK::SKU::buttonDownCount++;
#endif
                    break;

                case SDL_BUTTON_RIGHT:
#if !RETRO_REV02 && RETRO_INPUTDEVICE_KEYBOARD
                    RSDK::SKU::specialKeyStates[3] = true;
                    RSDK::SKU::buttonDownCount++;
#endif
                    break;
            }
            break;

        case SDL_EVENT_MOUSE_BUTTON_UP:
            switch (event.button.button) {
                case SDL_BUTTON_LEFT: touchInfo.down[0] = false; touchInfo.count = 0;
#if !RETRO_REV02
                    RSDK::SKU::buttonDownCount--;
#endif
                    break;

                case SDL_BUTTON_RIGHT:
#if !RETRO_REV02 && RETRO_INPUTDEVICE_KEYBOARD
                    RSDK::SKU::specialKeyStates[3] = false;
                    RSDK::SKU::buttonDownCount--;
#endif
                    break;
            }
            break;

        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_UP: {
            int32 count;
            SDL_Finger **fingers = SDL_GetTouchFingers(event.tfinger.touchID, &count);
            touchInfo.count = 0;
            for (int32 i = 0; i < count; i++) {
                SDL_Finger *finger = fingers[i];
                if (finger) {
                    touchInfo.down[touchInfo.count] = true;
                    touchInfo.x[touchInfo.count]    = finger->x;
                    touchInfo.y[touchInfo.count]    = finger->y;
                    touchInfo.count++;
                }
            }
            break;
        }

        case SDL_EVENT_KEY_DOWN:
#if !RETRO_REV02
            ++RSDK::SKU::buttonDownCount;
#endif
            switch (event.key.scancode) {
                case SDL_SCANCODE_RETURN:
                    if (event.key.mod & SDL_KMOD_LALT) {
                        videoSettings.windowed ^= 1;
                        UpdateGameWindow();
                        changedVideoSettings = false;
                        break;
                    }

#if !RETRO_REV02 && RETRO_INPUTDEVICE_KEYBOARD
                    RSDK::SKU::specialKeyStates[1] = true;
#endif
                    // [fallthrough]

                default:
#if RETRO_INPUTDEVICE_KEYBOARD
                    SKU::UpdateKeyState(event.key.scancode);
#endif
                    break;

                case SDL_SCANCODE_ESCAPE:
                    if (engine.devMenu) {
#if RETRO_REV0U
                        if (sceneInfo.state == ENGINESTATE_DEVMENU || RSDK::Legacy::gameMode == RSDK::Legacy::ENGINE_DEVMENU)
#else
                        if (sceneInfo.state == ENGINESTATE_DEVMENU)
#endif
                            CloseDevMenu();
                        else
                            OpenDevMenu();
                    }
                    else {
#if RETRO_INPUTDEVICE_KEYBOARD
                        SKU::UpdateKeyState(event.key.scancode);
#endif
                    }

#if !RETRO_REV02 && RETRO_INPUTDEVICE_KEYBOARD
                    RSDK::SKU::specialKeyStates[0] = true;
#endif
                    break;

#if !RETRO_USE_ORIGINAL_CODE
                case SDL_SCANCODE_F1:
                    if (engine.devMenu) {
                        sceneInfo.listPos--;
                        while (sceneInfo.listPos < sceneInfo.listCategory[sceneInfo.activeCategory].sceneOffsetStart
                            || sceneInfo.listPos > sceneInfo.listCategory[sceneInfo.activeCategory].sceneOffsetEnd
                            || !sceneInfo.listCategory[sceneInfo.activeCategory].sceneCount) {
                            sceneInfo.activeCategory--;
                            if (sceneInfo.activeCategory >= sceneInfo.categoryCount) {
                                sceneInfo.activeCategory = sceneInfo.categoryCount - 1;
                            }
                            sceneInfo.listPos = sceneInfo.listCategory[sceneInfo.activeCategory].sceneOffsetEnd - 1;
                        }

#if RETRO_REV0U
                        switch (engine.version) {
                            default: break;
                            case 5: LoadScene(); break;
                            case 4:
                            case 3: RSDK::Legacy::stageMode = RSDK::Legacy::STAGEMODE_LOAD; break;
                        }
#else
                        LoadScene();
#endif
                    }
                    break;

                case SDL_SCANCODE_F2:
                    if (engine.devMenu) {
                        sceneInfo.listPos++;
                        while (sceneInfo.listPos < sceneInfo.listCategory[sceneInfo.activeCategory].sceneOffsetStart
                            || sceneInfo.listPos > sceneInfo.listCategory[sceneInfo.activeCategory].sceneOffsetEnd
                            || !sceneInfo.listCategory[sceneInfo.activeCategory].sceneCount) {
                            sceneInfo.activeCategory++;
                            if (sceneInfo.activeCategory >= sceneInfo.categoryCount) {
                                sceneInfo.activeCategory = 0;
                            }
                            sceneInfo.listPos = sceneInfo.listCategory[sceneInfo.activeCategory].sceneOffsetStart;
                        }

#if RETRO_REV0U
                        switch (engine.version) {
                            default: break;
                            case 5: LoadScene(); break;
                            case 4:
                            case 3: RSDK::Legacy::stageMode = RSDK::Legacy::STAGEMODE_LOAD; break;
                        }
#else
                        LoadScene();
#endif
                    }
                    break;
#endif

                case SDL_SCANCODE_F3:
                    if (userShaderCount)
                        videoSettings.shaderID = (videoSettings.shaderID + 1) % userShaderCount;
                    break;

#if !RETRO_USE_ORIGINAL_CODE
                case SDL_SCANCODE_F4:
                    if (engine.devMenu)
                        engine.showEntityInfo ^= 1;
                    break;

                case SDL_SCANCODE_F5:
                    if (engine.devMenu) {
                        // Quick-Reload
#if RETRO_USE_MOD_LOADER
                        if (event.key.mod & SDL_KMOD_LCTRL)
                            RefreshModFolders();
#endif

#if RETRO_REV0U
                        switch (engine.version) {
                            default: break;
                            case 5: LoadScene(); break;
                            case 4:
                            case 3: RSDK::Legacy::stageMode = RSDK::Legacy::STAGEMODE_LOAD; break;
                        }
#else
                        LoadScene();
#endif
                    }
                    break;

                case SDL_SCANCODE_F6:
                    if (engine.devMenu && videoSettings.screenCount > 1)
                        videoSettings.screenCount--;
                    break;

                case SDL_SCANCODE_F7:
                    if (engine.devMenu && videoSettings.screenCount < SCREEN_COUNT)
                        videoSettings.screenCount++;
                    break;

                case SDL_SCANCODE_F8:
                    if (engine.devMenu)
                        engine.showUpdateRanges ^= 1;
                    break;

                case SDL_SCANCODE_F9:
                    if (engine.devMenu)
                        showHitboxes ^= 1;
                    break;

                case SDL_SCANCODE_F10:
                    if (engine.devMenu)
                        engine.showPaletteOverlay ^= 1;
                    break;
#endif
                case SDL_SCANCODE_BACKSPACE:
                    if (engine.devMenu)
                        engine.gameSpeed = engine.fastForwardSpeed;
                    break;

                case SDL_SCANCODE_F11:
                case SDL_SCANCODE_INSERT:
                    if (engine.devMenu)
                        engine.frameStep = true;
                    break;

                case SDL_SCANCODE_F12:
                case SDL_SCANCODE_PAUSE:
                    if (engine.devMenu) {
#if RETRO_REV0U
                        switch (engine.version) {
                            default: break;
                            case 5:
                                if (sceneInfo.state != ENGINESTATE_NONE)
                                    sceneInfo.state ^= ENGINESTATE_STEPOVER;
                                break;
                            case 4:
                            case 3:
                                if (RSDK::Legacy::stageMode != ENGINESTATE_NONE)
                                    RSDK::Legacy::stageMode ^= RSDK::Legacy::STAGEMODE_STEPOVER;
                                break;
                        }
#else
                        if (sceneInfo.state != ENGINESTATE_NONE)
                            sceneInfo.state ^= ENGINESTATE_STEPOVER;
#endif
                    }
                    break;
            }
            break;

        case SDL_EVENT_KEY_UP:
#if !RETRO_REV02
            --RSDK::SKU::buttonDownCount;
#endif
            switch (event.key.scancode) {
                default:
#if RETRO_INPUTDEVICE_KEYBOARD
                    SKU::ClearKeyState(event.key.scancode);
#endif
                    break;

#if !RETRO_REV02 && RETRO_INPUTDEVICE_KEYBOARD
                case SDL_SCANCODE_ESCAPE:
                    RSDK::SKU::specialKeyStates[0] = false;
                    SKU::ClearKeyState(event.key.scancode);
                    break;

                case SDL_SCANCODE_RETURN:
                    RSDK::SKU::specialKeyStates[1] = false;
                    SKU::ClearKeyState(event.key.scancode);
                    break;
#endif
                case SDL_SCANCODE_BACKSPACE: engine.gameSpeed = 1; break;
            }
            break;

        case SDL_EVENT_QUIT: isRunning = false; break;
    }
}

bool RenderDevice::ProcessEvents()
{
    SDL_Event sdlEvent;

    while (SDL_PollEvent(&sdlEvent)) {
        ProcessEvent(sdlEvent);

        if (!isRunning)
            return false;
    }

    return isRunning;
}

void RenderDevice::SetupImageTexture(int32 width, int32 height, uint8 *imagePixels)
{
    if (lastTextureFormat != SHADER_RGB_IMAGE)
        lastTextureFormat = SHADER_RGB_IMAGE;

    uint32 *pixels = imageBuffer;

    int32 pitch           = RETRO_VIDEO_TEXTURE_W - width;
    uint32 *imagePixels32 = (uint32 *)imagePixels;
    for (int32 y = 0; y < height; ++y) {
        for (int32 x = 0; x < width; ++x) {
            *pixels++ = *imagePixels32++;
        }

        pixels += pitch;
    }

    StageImage();
}
void RenderDevice::SetupVideoTexture_YUV420(int32 width, int32 height, uint8 *yPlane, uint8 *uPlane, uint8 *vPlane, int32 strideY, int32 strideU,
                                            int32 strideV)
{
    if (lastTextureFormat != SHADER_YUV_420)
        lastTextureFormat = SHADER_YUV_420;

    uint32 *pixels = imageBuffer;

    uint32 *preY = pixels;
    int32 pitch = RETRO_VIDEO_TEXTURE_W - width;
    if (videoSettings.shaderSupport) {
        for (int32 y = 0; y < height; ++y) {
            for (int32 x = 0; x < width; ++x) {
                *pixels++ = (yPlane[x] << 16) | 0xFF000000;
            }

            pixels += pitch;
            yPlane += strideY;
        }

        pixels = preY;
        pitch  = RETRO_VIDEO_TEXTURE_W - (width >> 1);
        for (int32 y = 0; y < (height >> 1); ++y) {
            for (int32 x = 0; x < (width >> 1); ++x) {
                *pixels++ |= (vPlane[x] << 0) | (uPlane[x] << 8) | 0xFF000000;
            }

            pixels += pitch;
            uPlane += strideU;
            vPlane += strideV;
        }
    }
    else {
        // No shader support means no YUV support! at least use the brightness to show it in grayscale!
        for (int32 y = 0; y < height; ++y) {
            for (int32 x = 0; x < width; ++x) {
                int32 brightness = yPlane[x];
                *pixels++        = (brightness << 0) | (brightness << 8) | (brightness << 16) | 0xFF000000;
            }

            pixels += pitch;
            yPlane += strideY;
        }
    }

    StageImage();
}
void RenderDevice::SetupVideoTexture_YUV422(int32 width, int32 height, uint8 *yPlane, uint8 *uPlane, uint8 *vPlane, int32 strideY, int32 strideU,
                                            int32 strideV)
{
    if (lastTextureFormat != SHADER_YUV_422)
        lastTextureFormat = SHADER_YUV_422;

    uint32 *pixels = imageBuffer;

    uint32 *preY = pixels;
    int32 pitch = RETRO_VIDEO_TEXTURE_W - width;
    if (videoSettings.shaderSupport) {
        for (int32 y = 0; y < height; ++y) {
            for (int32 x = 0; x < width; ++x) {
                *pixels++ = (yPlane[x] << 16) | 0xFF000000;
            }

            pixels += pitch;
            yPlane += strideY;
        }

        pixels = preY;
        pitch  = RETRO_VIDEO_TEXTURE_W - (width >> 1);
        for (int32 y = 0; y < height; ++y) {
            for (int32 x = 0; x < (width >> 1); ++x) {
                *pixels++ |= (vPlane[x] << 0) | (uPlane[x] << 8) | 0xFF000000;
            }

            pixels += pitch;
            uPlane += strideU;
            vPlane += strideV;
        }
    }
    else {
        // No shader support means no YUV support! at least use the brightness to show it in grayscale!
        for (int32 y = 0; y < height; ++y) {
            for (int32 x = 0; x < width; ++x) {
                int32 brightness = yPlane[x];
                *pixels++        = (brightness << 0) | (brightness << 8) | (brightness << 16) | 0xFF000000;
            }

            pixels += pitch;
            yPlane += strideY;
        }
    }

    StageImage();
}
void RenderDevice::SetupVideoTexture_YUV444(int32 width, int32 height, uint8 *yPlane, uint8 *uPlane, uint8 *vPlane, int32 strideY, int32 strideU,
                                            int32 strideV)
{
    if (lastTextureFormat != SHADER_YUV_444)
        lastTextureFormat = SHADER_YUV_444;

    uint32 *pixels = imageBuffer;

    uint32 *preY = pixels;
    int32 pitch = RETRO_VIDEO_TEXTURE_W - width;
    if (videoSettings.shaderSupport) {
        for (int32 y = 0; y < height; ++y) {
            for (int32 x = 0; x < width; ++x) {
                *pixels++ = (yPlane[x] << 16) | 0xFF000000;
            }

            pixels += pitch;
            yPlane += strideY;
        }

        pixels = preY;
        pitch  = RETRO_VIDEO_TEXTURE_W - (width >> 1);
        for (int32 y = 0; y < (height); ++y) {
            for (int32 x = 0; x < (width); ++x) {
                *pixels++ |= (vPlane[x] << 0) | (uPlane[x] << 8) | 0xFF000000;
            }

            pixels += pitch;
            uPlane += strideU;
            vPlane += strideV;
        }
    }
    else {
        // No shader support means no YUV support! at least use the brightness to show it in grayscale!
        for (int32 y = 0; y < height; ++y) {
            for (int32 x = 0; x < width; ++x) {
                int32 brightness = yPlane[x];
                *pixels++        = (brightness << 0) | (brightness << 8) | (brightness << 16) | 0xFF000000;
            }

            pixels += pitch;
            yPlane += strideY;
        }
    }

    StageImage();
}
