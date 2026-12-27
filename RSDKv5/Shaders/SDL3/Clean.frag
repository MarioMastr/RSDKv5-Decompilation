// =======================
// VARIABLES
// =======================

cbuffer RSDKBuffer : register(b0, space3)
{
	float2 pixelSize;		// internal game resolution (usually 424x240 or smth)
	float2 textureSize;		// size of the internal framebuffer texture
	float2 viewSize;		// window viewport size

#if defined(RETRO_REV02)	// if RETRO_REV02 is defined it assumes the engine is plus/rev02 RSDKv5, else it assumes pre-plus/Rev01 RSDKv5
	float2 screenDim;		// screen dimming percent
#endif
};

Texture2D texDiffuse : register(t0, space2);    	// screen display texture
SamplerState sampDiffuse : register(s0, space2); 	// screen display sampler

// =======================
// STRUCTS
// =======================

struct PixelInput
{
    float4 color : COLOR0;
    float2 tex : TEXCOORD0;
};

// =======================
// ENTRY POINTS
// =======================

float4 main(PixelInput input) : SV_Target0
{
	// Adapted from https://github.com/rsn8887/Sharp-Bilinear-Shaders/releases, used in RetroArch 
	
    float2 texel = input.tex.xy * float4(textureSize, 1.0 / textureSize).xy;

    float2 texelFloored = floor(texel);
    float2 s            = frac(texel);
    float2 regionRange  = 0.5 - 0.5 / 2.0;

    float2 centerDist   = s - 0.5;
    float2 f            = (centerDist - clamp(centerDist, -regionRange, regionRange)) * 2.0 + 0.5;

    float2 modTexel = texelFloored + f;
	
    float4 outColor = texDiffuse.Sample(sampDiffuse, modTexel / textureSize.xy);
#if defined(RETRO_REV02) 
	outColor *= screenDim.x;
#endif
	return outColor;
}
