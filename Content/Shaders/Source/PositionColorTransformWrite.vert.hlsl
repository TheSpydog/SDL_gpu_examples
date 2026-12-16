cbuffer UBO : register(b0, space1)
{
	float4x4 transform : packoffset(c0);
};

RWStructuredBuffer<uint> WriteBuffer : register(u0, space0);

struct Input
{
	float3 Position : TEXCOORD0;
	float4 Color : TEXCOORD1;
};

struct Output
{
	float4 Color : TEXCOORD0;
	float4 Position : SV_Position;
};

Output main(Input input)
{
	// Atomically increment the counter for this screen pixel
    InterlockedAdd(WriteBuffer[0], 1);

	Output output;
	output.Color = input.Color;
	output.Position = mul(transform, float4(input.Position, 1.0f));
	return output;
}
