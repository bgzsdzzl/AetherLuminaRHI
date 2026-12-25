// HLSL equivalent of triangle.vert/triangle.frag for the D3D12 backend.
struct VSInput
{
    float2 position : TEXCOORD0;
    float3 color    : TEXCOORD1;
};

struct PSInput
{
    float4 position : SV_POSITION;
    float3 color    : TEXCOORD0;
};

PSInput VSMain(VSInput input)
{
    PSInput output;
    output.position = float4(input.position, 0.0, 1.0);
    output.color = input.color;
    return output;
}

float4 PSMain(PSInput input) : SV_Target
{
    return float4(input.color, 1.0);
}
