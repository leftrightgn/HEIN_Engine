#pragma once
#include "SimpleMath.h"


namespace HEIN
{
    // __declspec(align(16)) forces the CPU to align this data perfectly for the GPU
    __declspec(align(16)) struct CB_Matrices
    {
        DirectX::SimpleMath::Matrix WorldViewProj;
        DirectX::SimpleMath::Matrix World;
        DirectX::SimpleMath::Matrix LightViewProj; // Used to project vertices into the shadow map
    };

    // Dedicated 16 KB bone palette bound only when legacy vertex-shader skinning fallback runs.
    __declspec(align(16)) struct CB_BonePalette
    {
        DirectX::SimpleMath::Matrix BoneTransforms[256];
    };

    __declspec(align(16)) struct CB_StaticMatrices
    {
        DirectX::SimpleMath::Matrix WorldViewProj;
        DirectX::SimpleMath::Matrix World;
        DirectX::SimpleMath::Matrix LightViewProj; // Used to project vertices into the shadow map
    };

    struct PointLightData
    {
        DirectX::SimpleMath::Vector3 Position;
        float Range;
        DirectX::SimpleMath::Vector4 ColorAndIntensity; // rgb = Color, a = Intensity
    };

    __declspec(align(16)) struct CB_Lighting
    {
        // 16 bytes: Vector3 (12 bytes) + int (4 bytes)
        DirectX::SimpleMath::Vector3 LightPos;
        int LightType; // 0 = Directional, 1 = Point, 2 = Spot

        // 16 bytes: Vector3 (12 bytes) + float (4 bytes)
        DirectX::SimpleMath::Vector3 LightDir;
        float LightIntensity;

        // 16 bytes: Vector4 (16 bytes)
        DirectX::SimpleMath::Vector4 LightColor;

        // 16 bytes: float (4 bytes) x4
        float LightRange;
        float LightSpotAngle;
        float FogStart;
        float FogEnd;

        // 16 bytes: Vector4 (16 bytes)
        DirectX::SimpleMath::Vector4 FogColor;

        // 16 bytes: Vector3 (12 bytes) + float (4 bytes)
        DirectX::SimpleMath::Vector3 CameraPos;
        float FogPadding;

        // 16 bytes: Ghost Tint and Alpha Multiplier (r, g, b, alpha)
        DirectX::SimpleMath::Vector4 GhostColor;

        // 16 bytes: Ghost effect controls
        int IsGhost;
        float GhostRimPower;
        float GhostRimIntensity;
        float GhostTime;

        // 16 bytes: Hit flash tint (r, g, b, strength 0..1). strength = 0 means no flash.
        DirectX::SimpleMath::Vector4 HitFlashColor;

        // 16 bytes: Hemispheric Ground Ambient Color (r, g, b, 1.0)
        DirectX::SimpleMath::Vector4 GroundAmbientColor;

        // 16 bytes: Hemispheric Sky Ambient Color (r, g, b, 1.0)
        DirectX::SimpleMath::Vector4 SkyAmbientColor;

        // 16 bytes: Point light count (4 bytes) + padding (12 bytes)
        int PointLightCount;
        float PointLightPad[3];

        // 32 bytes x 8 = 256 bytes: Forward Point Light array
        PointLightData PointLights[8];

        // 48 bytes: L1 Spherical Harmonics Indirect Irradiance Probe (Red, Green, Blue)
        DirectX::SimpleMath::Vector4 SH_Ar;
        DirectX::SimpleMath::Vector4 SH_Ag;
        DirectX::SimpleMath::Vector4 SH_Ab;

        // 16 bytes: Indirect bounce controls (x = bounceIntensity, y = specularOcclusion, z = wrapDiffuse, w = pad)
        DirectX::SimpleMath::Vector4 IndirectParams;
    };
}