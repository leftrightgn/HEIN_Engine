//--------------------------------------------------------------------------------------
// Particle_VS.hlsl
// Universal Stateless GPU Particle Vertex Shader (StructuredBuffer + SV_VertexID)
// Evaluates closed-form drag + gravity kinematics and expands 3D-oriented /
// spinning quads entirely on the GPU with zero CPU loop.
//--------------------------------------------------------------------------------------
#include "Particle_Common.hlsli"

StructuredBuffer<GPUParticleSeed> ParticleBuffer : register(t1);

static const float2 kQuadCorners[6] =
{
    float2(-1.0f, -1.0f),
    float2(-1.0f,  1.0f),
    float2( 1.0f, -1.0f),
    float2( 1.0f, -1.0f),
    float2(-1.0f,  1.0f),
    float2( 1.0f,  1.0f)
};

VSOutput main(uint vertexID : SV_VertexID)
{
    VSOutput output = (VSOutput)0;

    uint particleIndex = vertexID / 6;
    uint cornerIndex   = vertexID % 6;

    GPUParticleSeed p = ParticleBuffer[particleIndex];

    float age = CurrentTime - p.SpawnTime;
    if (p.Lifetime <= 0.0001f || age < 0.0f || age >= p.Lifetime || p.SlotIndex != (uint)(TargetSlotIndex + 0.5f))
    {
        // Degenerate offscreen clip-space triangle for inactive, expired, or non-matching slot particles (0 raster cost)
        output.Pos = float4(0.0f, 0.0f, -2.0f, 1.0f);
        return output;
    }

    float normAge    = saturate(age / p.Lifetime);
    float orientMode = EmitterOrient.x;
    float scaleIn    = EmitterOrient.y;
    float fadeStart  = EmitterOrient.w;
    float3 spawnPos = p.SpawnPos;
    float3 initVel = p.InitialVel;

    if (StyleFlags.w > 0.5f)
    {
        spawnPos = mul(float4(spawnPos, 1.0f), AnchorWorld).xyz;
        initVel = mul(initVel, (float3x3)AnchorWorld);
    }

    // Closed-form analytic integration of exponential air drag + gravity + shared wind field:
    // dv/dt = -k * v + (g + windAccel)
    float k = max(p.Drag, 0.0f);
    float3 disp;
    float3 instVel;
    float3 gravityVec = float3(0.0f, -GravityAccel * p.GravityScale, 0.0f) + WindForce.xyz;

    if (k > 0.001f)
    {
        float expTerm = exp(-k * age);
        float integ   = (1.0f - expTerm) / k;
        disp    = initVel * integ + gravityVec * ((age - integ) / k);
        instVel = initVel * expTerm + gravityVec * integ;
    }
    else
    {
        disp    = initVel * age + 0.5f * gravityVec * (age * age);
        instVel = initVel + gravityVec * age;
    }

    if (abs(VortexStrength) > 0.0001f)
    {
        float3 vortexAxis = (orientMode > 2.5f && dot(PlaneRight, PlaneRight) > 0.0001f && dot(PlaneUp, PlaneUp) > 0.0001f)
                          ? normalize(cross(PlaneRight, PlaneUp))
                          : float3(0.0f, 1.0f, 0.0f);
        float angle = VortexStrength * age;
        float vs, vc;
        sincos(angle, vs, vc);
        disp    = disp * vc + cross(vortexAxis, disp) * vs + vortexAxis * dot(vortexAxis, disp) * (1.0f - vc);
        instVel = instVel * vc + cross(vortexAxis, instVel) * vs + vortexAxis * dot(vortexAxis, instVel) * (1.0f - vc);
    }

    float3 worldPos = spawnPos + disp;
    float radius = lerp(p.StartSize, p.EndSize, normAge);
    if (scaleIn > 0.001f && normAge < scaleIn)
    {
        radius *= smoothstep(0.0f, scaleIn, normAge);
    }

    float4 color;
    if (UseMidColor > 0.5f)
    {
        color = (normAge < 0.5f)
              ? lerp(p.StartColor, MidColor, normAge * 2.0f)
              : lerp(MidColor, p.EndColor, (normAge - 0.5f) * 2.0f);
    }
    else
    {
        color = lerp(p.StartColor, p.EndColor, normAge);
    }

    if (fadeStart > 0.001f && fadeStart < 0.999f)
    {
        float plateauAlpha = (UseMidColor > 0.5f)
                           ? lerp(p.StartColor.a, MidColor.a, saturate(normAge / fadeStart))
                           : p.StartColor.a;
        if (normAge >= fadeStart)
        {
            float tFade = saturate((normAge - fadeStart) / max(1.0f - fadeStart, 0.001f));
            float holdEndAlpha = (UseMidColor > 0.5f) ? MidColor.a : p.StartColor.a;
            color.a = lerp(holdEndAlpha, p.EndColor.a, smoothstep(0.0f, 1.0f, tFade));
        }
        else
        {
            color.a = plateauAlpha;
        }

        if (scaleIn > 0.001f && normAge < scaleIn)
        {
            color.a *= smoothstep(0.0f, scaleIn, normAge);
        }
    }

    float3 axisLat  = CameraRight * radius;
    float3 axisLong = CameraUp * radius;
    float speedSq   = dot(instVel, instVel);

    if (orientMode < 0.5f)
    {
        if (p.StretchFactor > 0.0001f && speedSq > 0.01f)
        {
            float speed = sqrt(speedSq);
            float3 velDir = instVel / speed;
            float3 side = cross(CameraForward, velDir);
            float sideLenSq = dot(side, side);
            side = (sideLenSq < 0.0001f) ? CameraRight : (side * rsqrt(sideLenSq));
            axisLong = velDir * (radius * (1.0f + p.StretchFactor * speed));
            axisLat  = side * radius;
        }
    }
    else if (orientMode < 1.5f)
    {
        if (speedSq > 0.0001f)
        {
            float speed = sqrt(speedSq);
            float3 velDir = instVel / speed;
            float3 side = cross(CameraForward, velDir);
            float sideLenSq = dot(side, side);
            side = (sideLenSq < 0.0001f) ? CameraRight : (side * rsqrt(sideLenSq));
            axisLong = velDir * (radius * max(1.0f, 1.0f + p.StretchFactor * speed));
            axisLat  = side * radius;
        }
    }
    else
    {
        float rightLenSq = dot(PlaneRight, PlaneRight);
        float upLenSq    = dot(PlaneUp, PlaneUp);
        float3 safeRight = (rightLenSq > 0.0001f) ? (PlaneRight * rsqrt(rightLenSq)) : CameraRight;
        float3 safeUp    = (upLenSq > 0.0001f)    ? (PlaneUp * rsqrt(upLenSq))       : CameraUp;
        axisLat  = safeRight * radius;
        axisLong = safeUp * radius;
    }
    float2 corner = kQuadCorners[cornerIndex];
    float rollAngle = p.SpinSpeed * age + (StyleFlags.x > 0.5f ? p.RandomSeed * 6.2831853f : 0.0f);
    float rs, rc;
    sincos(rollAngle, rs, rc);
    float2 rotCorner = float2(
        corner.x * rc - corner.y * rs,
        corner.x * rs + corner.y * rc
    );

    float3 cornerWorldPos = worldPos + axisLat * rotCorner.x + axisLong * rotCorner.y;

    output.Pos      = mul(float4(cornerWorldPos, 1.0f), ViewProj);
    output.Color    = color;
    output.TexCoord = corner;
    output.Params   = float2(normAge, p.RandomSeed);
    return output;
}
