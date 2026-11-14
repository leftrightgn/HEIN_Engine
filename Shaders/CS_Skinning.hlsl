//--------------------------------------------------------------------------------------
// CS_Skinning.hlsl
// Single-pass GPU compute shader for skeletal vertex skinning
//--------------------------------------------------------------------------------------

struct BindPoseVertex
{
    float3 Pos;
    float3 Normal;
    float2 TexCoord;
    uint4  BoneIndices;
    float4 BoneWeights;
};

cbuffer cbSkinning : register(b0)
{
    uint   VertexCount;
    uint3  Padding;
    matrix BoneTransforms[256];
};

StructuredBuffer<BindPoseVertex> InputVertices  : register(t0);
RWByteAddressBuffer              OutputVertices : register(u0); // 32 bytes/vertex: Pos(12) + Normal(12) + TexCoord(8)

[numthreads(64, 1, 1)]
void main(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    uint idx = dispatchThreadID.x;
    if (idx >= VertexCount)
    {
        return;
    }

    BindPoseVertex v = InputVertices[idx];

    float totalWeight = v.BoneWeights.x + v.BoneWeights.y + v.BoneWeights.z + v.BoneWeights.w;
    float4 w = v.BoneWeights / max(totalWeight, 0.0001f);

    float4 inPos = float4(v.Pos, 1.0f);
    float3 skinnedPos =
        mul(inPos, BoneTransforms[v.BoneIndices.x]).xyz * w.x +
        mul(inPos, BoneTransforms[v.BoneIndices.y]).xyz * w.y +
        mul(inPos, BoneTransforms[v.BoneIndices.z]).xyz * w.z +
        mul(inPos, BoneTransforms[v.BoneIndices.w]).xyz * w.w;

    float3 blendedNormal =
        mul(v.Normal, (float3x3)BoneTransforms[v.BoneIndices.x]) * w.x +
        mul(v.Normal, (float3x3)BoneTransforms[v.BoneIndices.y]) * w.y +
        mul(v.Normal, (float3x3)BoneTransforms[v.BoneIndices.z]) * w.z +
        mul(v.Normal, (float3x3)BoneTransforms[v.BoneIndices.w]) * w.w;

    float normalLenSq = dot(blendedNormal, blendedNormal);
    float3 skinnedNormal = (normalLenSq > 1e-8f)
        ? (blendedNormal * rsqrt(normalLenSq))
        : float3(0.0f, 1.0f, 0.0f);

    uint byteOffset = idx * 32;
    OutputVertices.Store3(byteOffset + 0,  asuint(skinnedPos));
    OutputVertices.Store3(byteOffset + 12, asuint(skinnedNormal));
    OutputVertices.Store2(byteOffset + 24, asuint(v.TexCoord));
}
