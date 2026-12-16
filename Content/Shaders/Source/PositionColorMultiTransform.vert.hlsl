cbuffer UBO : register(b0, space1)
{
	float4x4 ViewProjection : packoffset(c0);
};

struct Input
{
	float3 Position : TEXCOORD0;
	float4 Color : TEXCOORD1;
	uint ID : TEXCOORD2;
};

struct Output
{
	float4 Color : TEXCOORD0;
	float4 Position : SV_Position;
};

StructuredBuffer<float4x4> TransformBuffer : register(t0, space0);

Output main(Input input)
{
	float4x4 mvp = mul(ViewProjection, TransformBuffer[input.ID]);
	Output output;
	output.Color = input.Color;
	output.Position = mul(mvp, float4(input.Position, 1.0f));
	return output;
}
