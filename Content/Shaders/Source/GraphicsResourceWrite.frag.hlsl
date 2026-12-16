RWTexture2D<float4> WriteTexture : register(u0, space2);
RWStructuredBuffer<uint> OverdrawBuffer : register(u1, space2);

[earlydepthstencil]
float4 main(float4 inColor : TEXCOORD0, float4 fragCoord : SV_Position) : SV_Target0
{
    uint width, height;
    WriteTexture.GetDimensions(width, height);

    // Atomically increment the counter for this screen pixel
    uint flatcoord = fragCoord.x + (fragCoord.y * width);
    InterlockedAdd(OverdrawBuffer[flatcoord], 1);

    WriteTexture[int2(fragCoord.xy)] = inColor.gbra;
	return inColor;
}
