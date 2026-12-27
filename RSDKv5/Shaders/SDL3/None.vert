// =======================
// STRUCTS
// =======================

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

// =======================
// ENTRY POINTS
// =======================

VertexOutput main(VertexInput input)
{
    VertexOutput output;

    output.pos = float4(input.pos, 1.0);
    output.color = input.color;
    output.tex = input.tex;

    return output;
}