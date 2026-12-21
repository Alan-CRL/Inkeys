// Zhaoxin probe shaders. Mirrors Draw3 composition-cache usage:
// Texture2DArray single-slice views, view-relative layer 0, point sampling,
// MRT output (Add: B8G8R8A8_UNORM, Retain: R16_FLOAT).
cbuffer Params : register(b0)
{
    float4 fillColor;
    float fillRetain;
    float3 padding;
};

Texture2DArray EarlierAdd : register(t0);
Texture2DArray EarlierRetain : register(t1);
Texture2DArray LaterAdd : register(t2);
Texture2DArray LaterRetain : register(t3);
SamplerState PointSampler : register(s0);

struct VSOut
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

struct OperatorOutput
{
    float4 add : SV_Target0;
    float4 retain : SV_Target1;
};

VSOut VSMain(uint id : SV_VertexID)
{
    // Full-screen triangle; scissor limits the written rectangle when needed.
    float2 uv = float2((id << 1) & 2, id & 2);
    VSOut output;
    output.uv = uv;
    output.position = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return output;
}

OperatorOutput PSFill(VSOut input)
{
    OperatorOutput output;
    output.add = fillColor;
    output.retain = fillRetain.xxxx;
    return output;
}

// Same formula as Draw3 composition type: Later(Earlier) = Al + Rl * Ae, Rl * Re.
OperatorOutput PSCompose(VSOut input)
{
    float3 location = float3(input.uv, 0);
    float4 earlierAdd = EarlierAdd.Sample(PointSampler, location);
    float earlierRetain = EarlierRetain.Sample(PointSampler, location).r;
    float4 laterAdd = LaterAdd.Sample(PointSampler, location);
    float laterRetain = LaterRetain.Sample(PointSampler, location).r;
    OperatorOutput output;
    output.add = laterAdd + laterRetain * earlierAdd;
    output.retain = (laterRetain * earlierRetain).xxxx;
    return output;
}

// Same as Draw3 type 15: sample layer 0 of a single-slice array view.
OperatorOutput PSCopy(VSOut input)
{
    float3 location = float3(input.uv, 0);
    OperatorOutput output;
    output.add = EarlierAdd.Sample(PointSampler, location);
    output.retain = EarlierRetain.Sample(PointSampler, location).rrrr;
    return output;
}
