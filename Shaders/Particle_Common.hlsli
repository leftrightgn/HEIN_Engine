//--------------------------------------------------------------------------------------
// Particle_Common.hlsli
// Shared structures and constant buffers for the Stateless GPU Particle System
//--------------------------------------------------------------------------------------

cbuffer cbParticleFrame : register(b0)
{
    matrix ViewProj;
    float3 CameraRight;
    float  CurrentTime;
    float3 CameraUp;
    float  TargetSlotIndex;
    float3 CameraForward;
    float  GravityAccel;
    float4 ShaderParams; // x = EmissiveIntensity, y = NoiseScale, z = ErosionStrength, w = StyleIndex (0=Eroded, 1=Streak, 2=Wisp, 3=Ring)
    float4 EmitterOrient;  // x = OrientationMode (0=BillboardCamera, 1=VelocityStretched, 2=WorldFlatXZ, 3=EmitterForwardPlane), y = ScaleInPortion, z = LockShapeRadius, w = FadeOutStart
    float3 PlaneRight;
    float  VortexStrength;
    float3 PlaneUp;
    float  UseMidColor;
    float4 MidColor;
    float4 StyleFlags;      // x = RandomInitialRotation, y = AlphaMode, z = ReverseWipe, w = AttachToActor
    float4 ImageFxParams0;  // x = RevealMode, y = RevealStart, z = RevealEnd, w = RevealSoftness
    float4 ImageFxParams1;  // x = StartAngle01, y = EndDissolveStrength, z = UVDistortStrength, w = Reserved
    float4 ImageUVParams;   // xy = UVScale, zw = UVScrollSpeed
    float4 ImageFlipParams; // x = FlipbookCols, y = FlipbookRows, z = FlipbookCycles, w = Reserved
    matrix AnchorWorld;     // World transform of the actor to which the particle is attached
    float4 WindForce;       // xyz = shared WindFieldSystem acceleration, w = slot wind influence
};
// 96-byte (6 x float4) GPU Particle Seed stored in StructuredBuffer<GPUParticleSeed> : register(t1)
struct GPUParticleSeed
{
    float3 SpawnPos;
    float  SpawnTime;

    float3 InitialVel;
    float  Lifetime;

    float4 StartColor;
    float4 EndColor;

    float  StartSize;
    float  EndSize;
    float  Drag;
    float  GravityScale;

    float  StretchFactor;
    float  RandomSeed;
    uint   SlotIndex;
    float  SpinSpeed;
};

struct VSOutput
{
    float4 Pos      : SV_POSITION;
    float4 Color    : COLOR0;
    float2 TexCoord : TEXCOORD0; // Quad local coordinates in [-1.0, 1.0]
    float2 Params   : TEXCOORD1; // x = normalized age [0.0..1.0], y = per-particle random seed [0.0..1.0]
};
