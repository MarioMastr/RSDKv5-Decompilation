const char backupHLSL[] =
R"(
cbuffer RSDKBuffer : register(b0, space3)
{
    float2 pixelSize;
    float2 textureSize;
    float2 viewSize;

#if defined(RETRO_REV02)
    float2 screenDim;
#endif
};

Texture2D texDiffuse : register(t0, space2);
SamplerState sampDiffuse : register(s0, space2);

struct VertexInput  
{
    float3 pos : TEXCOORD0;
    float4 color : TEXCOORD1;
    float2 tex : TEXCOORD2;
};

struct VertexOutput
{
    float4 color : COLOR0;
    float2 tex : TEXCOORD0;
    float4 pos : SV_Position;
};

struct PixelInput {
    float4 color : COLOR0;
    float2 tex : TEXCOORD0;
};

VertexOutput VSMain(VertexInput input)
{
    VertexOutput output;

    output.pos = float4(input.pos, 1.0);
    output.color = input.color;
    output.tex = input.tex;

    return output;
}

float4 PSMain(PixelInput input) : SV_Target0
{
#if defined(RETRO_REV02) 
        return texDiffuse.Sample(sampDiffuse, input.tex) * screenDim.x;
#else
        return texDiffuse.Sample(sampDiffuse, input.tex);
#endif
}
)";
