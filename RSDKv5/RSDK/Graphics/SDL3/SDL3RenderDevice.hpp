struct ShaderEntry : public ShaderEntryBase {
    SDL_GPUGraphicsPipeline *shaderPipeline;
};

class RenderDevice : public RenderDeviceBase
{
public:
    struct WindowInfo {
        union {
            struct {
                uint32 _pad;    // displayID
                uint32 _format;
                int32 width;
                int32 height;
                float _density;
                float refresh_rate;
            };
            SDL_DisplayMode internal;
        } * displays;
        SDL_Rect viewport;
    };
    static WindowInfo displayInfo;

    static bool Init();
    static void CopyFrameBuffer();
    static void FlipScreen();
    static void Release(bool32 isRefresh);

    static void RefreshWindow();
    static void GetWindowSize(int32 *width, int32 *height);

    static void SetupImageTexture(int32 width, int32 height, uint8 *imagePixels);
    static void SetupVideoTexture_YUV420(int32 width, int32 height, uint8 *yPlane, uint8 *uPlane, uint8 *vPlane, int32 strideY, int32 strideU,
                                         int32 strideV);
    static void SetupVideoTexture_YUV422(int32 width, int32 height, uint8 *yPlane, uint8 *uPlane, uint8 *vPlane, int32 strideY, int32 strideU,
                                         int32 strideV);
    static void SetupVideoTexture_YUV444(int32 width, int32 height, uint8 *yPlane, uint8 *uPlane, uint8 *vPlane, int32 strideY, int32 strideU,
                                         int32 strideV);

    static bool ProcessEvents();

    static void InitFPSCap();
    static bool CheckFPSCap();
    static void UpdateFPSCap();

    static bool InitShaders();
    static void LoadShader(const char *fileName, bool32 linear);

    static inline void ShowCursor(bool32 shown) { if (shown )SDL_ShowCursor(); else SDL_HideCursor(); }
    static inline bool GetCursorPos(Vector2 *pos)
    {
        float x, y;
        SDL_GetMouseState(&x, &y);
        pos->x = x;
        pos->y = y;
        return true;
    };

    static inline void SetWindowTitle() { SDL_SetWindowTitle(window, gameVerInfo.gameTitle); };

    static SDL_Window *window;
    static SDL_GPUDevice *device;

    static SDL_GPUTexture *screenTexture[SCREEN_COUNT];
    static SDL_GPUTexture *imageTexture;

    static SDL_GPUTransferBuffer *screenTransfer[SCREEN_COUNT];
    static SDL_GPUTransferBuffer *imageTransfer;

    static SDL_GPUShader *vertexShader;
    static SDL_GPUBuffer *vertexBufferGPU;

    static SDL_GPUSampler *samplerNearest;
    static SDL_GPUSampler *samplerLinear;

private:
    static bool SetupRendering();
    static void InitVertexBuffer();
    static bool InitGraphicsAPI();

    static void GetDisplays();

    static void ProcessEvent(SDL_Event event);

    static bool LoadBackupShader();
    static void ReleaseShaderPipelines();
    static void StageImage();

    static SDL_GPUViewport GetLetterboxViewport(uint32 width, uint32 height);
    static void UpdateMouseViewport(const SDL_GPUViewport &viewport, uint32 width, uint32 height);

    static uint32 displayModeIndex;
    static int32 displayModeCount;

    static unsigned long long targetFreq;
    static unsigned long long curTicks;
    static unsigned long long prevTicks;

    static RenderVertex vertexBuffer[!RETRO_REV02 ? 24 : 60];

    static bool32 screenDirty[SCREEN_COUNT];
    static bool32 imageDirty;
    static uint32 imageBuffer[RETRO_VIDEO_TEXTURE_W * RETRO_VIDEO_TEXTURE_H];

    static SDL_GPUTextureFormat textureFormat;

    static uint8 lastTextureFormat;
};
