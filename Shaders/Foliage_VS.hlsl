//--------------------------------------------------------------------------------------
// Foliage_VS.hlsl
// Multi-Species Procedural Grass Blade Vertex Shader: Pre-Baked Voronoi Clump Map,
// Shared Engine Wind Vector Field, Persistent Bending Trail Clipmap, Arc-Preserving
// Cubic Bezier with Phase-Lagged Secondary Tip Curl, and Smooth Horizon Fade
//--------------------------------------------------------------------------------------

#include "Foliage_Common.hlsli"

StructuredBuffer<GrassBladeInstance> g_allBlades      : register(t0);
StructuredBuffer<uint>               g_visibleIndices : register(t1);
Texture2D                            g_windNoiseTex   : register(t2);
Texture2D                            g_windFieldTex   : register(t3);
Texture2D                            g_clumpMapTex    : register(t4);
Texture2D                            g_trailTex       : register(t5);
SamplerState                         g_samplerWrap      : register(s0);
SamplerState                         g_samplerClamp     : register(s1);
SamplerState                         g_samplerPointWrap : register(s2);

// Evaluates a Cubic Bezier curve at parameter t in [0, 1].
float3 EvaluateCubicBezier(float3 p0, float3 p1, float3 p2, float3 p3, float t)
{
    float u = 1.0f - t;
    float uu = u * u;
    float tt = t * t;
    return (uu * u) * p0 + (3.0f * uu * t) * p1 + (3.0f * u * tt) * p2 + (tt * t) * p3;
}

// Evaluates the normalized derivative (tangent) of a Cubic Bezier curve at parameter t.
float3 EvaluateCubicBezierTangent(float3 p0, float3 p1, float3 p2, float3 p3, float t)
{
    float u = 1.0f - t;
    float3 d = 3.0f * u * u * (p1 - p0)
             + 6.0f * u * t * (p2 - p1)
             + 3.0f * t * t * (p3 - p2);
    float lenSq = dot(d, d);
    return (lenSq > 1e-6f) ? (d * rsqrt(lenSq)) : float3(0.0f, 1.0f, 0.0f);
}

FoliagePixelInput main(GrassVertexInput input)
{
    FoliagePixelInput output;

    uint bladeIdx = g_visibleIndices[input.instanceId];
    GrassBladeInstance inst = g_allBlades[bladeIdx];

    float bladeYaw = UnpackBladeYaw(inst.packedTransform);
    float heightScale = UnpackBladeHeightScale(inst.packedTransform);
    float widthScale = UnpackBladeWidthScale(inst.packedTransform);
    float bladeLean = UnpackBladeLean(inst.packedTransform);
    float3 terrainNormal = UnpackTerrainNormal(inst.packedSurface);
    float bladeHash = UnpackBladeHash(inst.packedSurface);
    uint speciesId = UnpackBladeSpecies(inst.packedSurface);
    GrassSpeciesGPU sp = species[speciesId];

    float speciesHeightMul = max(sp.rootColorAndHeight.a, 0.05f);
    float speciesWidthMul = max(sp.midColorAndWidth.a, 0.05f);
    float speciesBendMul = max(sp.tipColorAndBend.a, 0.05f);

    float t = input.bladeCoord.y;    // 0.0 at root -> 1.0 at pointed tip
    float side = input.bladeCoord.x; // -1.0 left edge, 0.0 tip, +1.0 right edge
    float elapsedTime = cameraPosition.w;

    // ------------------------------------------------------------------
    // DISTANCE FADE, SMOOTH SINK-OUT THINNING & PIXEL-WIDTH FLOOR
    // Evaluated before texture fetches so far blades skip near-only work.
    // ------------------------------------------------------------------
    float camDist = length(inst.worldPos - cameraPosition.xyz);
    float maxDist = terrainOriginAndLod.w;
    float fadeStart = maxDist * 0.85f;
    float horizonFade = 1.0f - smoothstep(fadeStart, maxDist, camDist);

    float thinStart = distanceFadeParams.x;
    float minFarDensity = distanceFadeParams.y;
    float farThinT = saturate((camDist - thinStart) / max(1.0f, maxDist - thinStart));
    float farWidthMultiplier = lerp(1.0f, distanceFadeParams.z, farThinT);

    // Match GrassCull_CS keepProbability so blades approaching the culling cutoff shrink smoothly into the terrain instead of popping.
    float keepProbability = lerp(1.0f, minFarDensity, farThinT * farThinT);
    float thinHeightScale = 1.0f;
    if (camDist > thinStart)
    {
        float distFromCutoff = saturate((keepProbability - bladeHash) / 0.16f);
        thinHeightScale = distFromCutoff * distFromCutoff * (3.0f - 2.0f * distFromCutoff);
    }

    // Distance low-pass filter factor and true viewport-scaled minimum pixel-width floor prevent sub-pixel aliasing and 2x2 quad overshading.
    float farFilterStart = max(8.0f, clumpAndTipParams.y);
    float farNormalTarget = saturate(clumpAndTipParams.z);
    float minPixelWidth = max(0.0f, clumpAndTipParams.w);
    float farFilterEnd = max(farFilterStart + 10.0f, min(maxDist * 0.70f, farFilterStart * 4.0f));
    float farT = smoothstep(farFilterStart, farFilterEnd, camDist);

    float projScale = max(abs(projectionMatrix._22), 0.5f);
    float viewportHeight = max(trailAndViewportParams.x, 720.0f);
    float worldPerPixel = (2.0f * camDist) / (projScale * viewportHeight);
    float pixelWidthBlend = smoothstep(farFilterStart * 0.35f, farFilterStart, camDist);
    float maxCompensatedWidth = max(shapeParams.y * 12.0f, 0.85f);
    float minWorldWidth = min(worldPerPixel * minPixelWidth * pixelWidthBlend, maxCompensatedWidth);

    // ------------------------------------------------------------------
    // PRE-BAKED VORONOI CLUMP PARAMETER MAP (Single Point-Wrap Lookup)
    // Replaces per-vertex 9-cell Voronoi loops while preserving crisp tuft cohesion.
    // ------------------------------------------------------------------
    float clumpStrength = saturate(flags.w);
    float2 ownFacing2D = float2(cos(bladeYaw), sin(bladeYaw));
    float2 clumpDir = ownFacing2D;
    float clumpHeightBias = 1.0f;
    float clumpColorFactor = 0.5f;
    float2 clumpOutwardDir = ownFacing2D;

    [branch]
    if (farT < 0.99f && clumpStrength > 0.001f)
    {
        // Divide by 8.0 to match the 8x8 periodic Voronoi cells baked into g_clumpMapTex.
        float2 clumpUV = inst.worldPos.xz * (max(distanceFadeParams.w, 0.001f) * 0.125f);
        float4 clumpData = g_clumpMapTex.SampleLevel(g_samplerPointWrap, clumpUV, 0);

        float clumpAngle = clumpData.r * GRASS_TWO_PI;
        float outAngle = clumpData.a * GRASS_TWO_PI;
        float sc, cc, so, co;
        sincos(clumpAngle, sc, cc);
        sincos(outAngle, so, co);

        clumpDir = float2(cc, sc);
        clumpHeightBias = lerp(0.76f, 1.24f, clumpData.g);
        clumpColorFactor = clumpData.b;
        clumpOutwardDir = float2(co, so);
    }

    // Blend blade's individual facing with the clump facing and a slight outward fan from tuft center.
    float2 blendedFacing2D = normalize(
        lerp(ownFacing2D, normalize(clumpDir * 0.72f + clumpOutwardDir * 0.28f), clumpStrength * 0.65f * (1.0f - farT))
    );

    float bladeHeight = shapeParams.x * speciesHeightMul * heightScale * lerp(1.0f, clumpHeightBias, clumpStrength) * horizonFade * thinHeightScale;
    float bladeBaseWidth = max(shapeParams.y * speciesWidthMul * heightScale * widthScale * farWidthMultiplier, minWorldWidth);

    // ------------------------------------------------------------------
    // SHARED ENGINE WIND VECTOR FIELD (With Seamless Distant Horizon Fallback)
    // ------------------------------------------------------------------
    float windSpeed = windParams.x;
    float windStrength = windParams.y;
    float noiseScale = windParams.z;
    float gustStrength = windParams.w;
    float windTurbulence = trailAndViewportParams.w;

    float2 baseWindDir = windDirAndTerrain.xy;
    float windDirLen = length(baseWindDir);
    baseWindDir = (windDirLen > 0.0001f) ? (baseWindDir / windDirLen) : float2(1.0f, 0.0f);
    float2 windPerp = float2(-baseWindDir.y, baseWindDir.x);

    float2 windFieldVel = float2(0.0f, 0.0f);
    float gustPulse = 0.0f;
    float localTurb = windTurbulence;
    float sharedWindWeight = 0.0f;

    [branch]
    if (windFieldOriginAndSize.w > 0.5f && windFieldOriginAndSize.z > 1.0f)
    {
        float2 windRel = (inst.worldPos.xz - windFieldOriginAndSize.xy) / windFieldOriginAndSize.z;
        float2 windUV = windRel + 0.5f;
        float maxAxis = max(abs(windRel.x), abs(windRel.y));
        // Smoothly feather the shared 256m wind vector field into distant scrolling noise near its outer edge.
        sharedWindWeight = 1.0f - smoothstep(0.42f, 0.50f, maxAxis);
        if (sharedWindWeight > 0.001f)
        {
            float4 wf = g_windFieldTex.SampleLevel(g_samplerClamp, saturate(windUV), 0);
            windFieldVel = wf.xy;
            gustPulse = wf.z;
            localTurb = wf.w;
        }
    }

    // Evaluate analytic dual-octave fallback whenever outside or feathering out of the shared wind window.
    [branch]
    if (sharedWindWeight < 0.999f)
    {
        float2 macroUV = float2(
            dot(inst.worldPos.xz, baseWindDir) * (noiseScale * 0.85f) - elapsedTime * windSpeed * 0.12f,
            dot(inst.worldPos.xz, windPerp) * (noiseScale * 0.40f) - elapsedTime * windSpeed * 0.025f
        );
        float4 macroNoise = g_windNoiseTex.SampleLevel(g_samplerWrap, macroUV, 0);

        float4 detailNoise = float4(0.5f, 0.5f, 0.5f, 0.5f);
        [branch]
        if (farT < 0.95f)
        {
            float2 detailUV = inst.worldPos.xz * (noiseScale * 2.1f) - baseWindDir * (elapsedTime * windSpeed * 0.20f);
            detailNoise = g_windNoiseTex.SampleLevel(g_samplerWrap, detailUV, 0);
        }

        float macroWave = smoothstep(0.15f, 0.90f, macroNoise.r);
        float fallbackGust = saturate(macroWave * (0.55f + 0.45f * gustStrength) + detailNoise.g * 0.22f);

        float swirlAngle = (macroNoise.g * 2.0f - 1.0f) * 0.45f + (detailNoise.r * 2.0f - 1.0f) * 0.18f;
        float sinSwirl, cosSwirl;
        sincos(swirlAngle, sinSwirl, cosSwirl);
        float2 fallbackDir = float2(
            baseWindDir.x * cosSwirl - baseWindDir.y * sinSwirl,
            baseWindDir.x * sinSwirl + baseWindDir.y * cosSwirl
        );
        float2 fallbackVel = fallbackDir * (fallbackGust * windStrength);

        windFieldVel = lerp(fallbackVel, windFieldVel, sharedWindWeight);
        gustPulse = lerp(fallbackGust, gustPulse, sharedWindWeight);
        localTurb = lerp(windTurbulence * (0.4f + 0.6f * fallbackGust), localTurb, sharedWindWeight);
    }

    float windVelLen = length(windFieldVel);
    float2 activeWindDir = (windVelLen > 1e-4f) ? (windFieldVel / windVelLen) : baseWindDir;

    // Clump-coherent flutter blends shared tuft phase with slight per-blade micro variation (damped on distant hills).
    float coherentPhase = lerp(bladeHash, clumpColorFactor, clumpStrength * 0.65f) * GRASS_TWO_PI;
    float flutterPhase = elapsedTime * (windSpeed * 3.8f + 1.4f) + coherentPhase + dot(inst.worldPos.xz, float2(0.8f, 1.1f));
    float microFlutter = sin(flutterPhase) * (0.03f + 0.08f * gustPulse + 0.05f * localTurb) * max(windStrength, windVelLen) * (1.0f - farT);

    // ------------------------------------------------------------------
    // PERSISTENT WORLD-SPACE DEFORMATION TRAIL CLIPMAP (Single Sample)
    // Replaces the 16-actor vertex loop and leaves lingering footsteps/dodge wakes.
    // ------------------------------------------------------------------
    float2 trampleDir = float2(0.0f, 0.0f);
    float trampleBend = 0.0f;

    [branch]
    if (trailAndViewportParams.y > 0.5f && farT < 0.95f && trailOriginAndSize.z > 1.0f)
    {
        float2 trailRel = (inst.worldPos.xz - trailOriginAndSize.xy) / trailOriginAndSize.z;
        float maxTrailAxis = max(abs(trailRel.x), abs(trailRel.y));
        if (maxTrailAxis < 0.50f)
        {
            float2 trailUV = trailRel + 0.5f;
            float4 trailData = g_trailTex.SampleLevel(g_samplerClamp, trailUV, 0);
            float borderFade = 1.0f - smoothstep(0.42f, 0.50f, maxTrailAxis);
            float vertDiff = abs(inst.worldPos.y - trailData.w);
            float vertFade = 1.0f - smoothstep(trailOriginAndSize.w * 0.6f, trailOriginAndSize.w, vertDiff);
            float effectiveTrail = saturate(trailData.z) * borderFade * vertFade;
            if (effectiveTrail > 0.001f)
            {
                trampleDir = trailData.xy;
                trampleBend = effectiveTrail;
            }
        }
    }

    // ------------------------------------------------------------------
    // ARC-LENGTH-PRESERVING CUBIC BEZIER SPINE + PHASE-LAGGED TIP CURL
    // ------------------------------------------------------------------
    float restPitch = shapeParams.z * speciesBendMul * lerp(0.55f, 1.25f, bladeLean);
    float windBendAngle = (windVelLen * 0.58f + microFlutter) * speciesBendMul * lerp(0.75f, 1.20f, bladeLean);

    float2 bendVector = blendedFacing2D * restPitch + activeWindDir * windBendAngle;
    float maxPitchLimit = 1.22f;
    if (trampleBend > 0.001f)
    {
        float trampleLen = length(trampleDir);
        float2 trampleAxis = (trampleLen > 0.001f) ? (trampleDir / trampleLen) : activeWindDir;
        bendVector = lerp(bendVector, trampleAxis * 1.38f, saturate(trampleBend));
        maxPitchLimit = lerp(1.22f, 1.42f, saturate(trampleBend));
    }

    float totalBendAngle = min(length(bendVector), maxPitchLimit);
    float2 bendAxis2D = (totalBendAngle > 0.0001f) ? (bendVector / totalBendAngle) : blendedFacing2D;

    float3 upAxis = normalize(lerp(float3(0.0f, 1.0f, 0.0f), terrainNormal, 0.35f));
    float3 bendDir3D = normalize(float3(bendAxis2D.x, 0.0f, bendAxis2D.y) - upAxis * dot(float3(bendAxis2D.x, 0.0f, bendAxis2D.y), upAxis));

    // Preserve natural 360-degree volume by orienting blade width to its own randomized yaw/clump facing.
    float3 ownFacing3D = float3(blendedFacing2D.x, 0.0f, blendedFacing2D.y);
    float3 ownFacingProj = ownFacing3D - upAxis * dot(ownFacing3D, upAxis);
    float ownLen = length(ownFacingProj);
    ownFacing3D = (ownLen > 0.0001f) ? (ownFacingProj / ownLen) : bendDir3D;
    float3 orthoAxis = normalize(cross(upAxis, ownFacing3D));

    // Phase-lagged secondary harmonic curls upper control points p2/p3 independently of root sway.
    float secondaryCurlStrength = trailAndViewportParams.z;
    float tipLagOsc = sin(flutterPhase * 1.35f - 1.1f) * (0.10f + 0.18f * gustPulse + 0.12f * localTurb);
    float tipCurlExtra = (tipLagOsc + 0.22f * gustPulse) * secondaryCurlStrength * speciesBendMul * (1.0f - farT) * (1.0f - trampleBend * 0.7f);

    float bendCurve = saturate(shapeParams.w);
    float midAngle = totalBendAngle * lerp(0.24f, 0.52f, bendCurve);
    float upperAngle = min(maxPitchLimit + 0.15f, totalBendAngle * lerp(0.62f, 0.86f, bendCurve) + tipCurlExtra * 0.55f);
    float tipAngle = min(maxPitchLimit + 0.28f, totalBendAngle + tipCurlExtra);

    float3 p0 = inst.worldPos;
    float3 p1 = p0 + (upAxis * cos(midAngle * 0.45f) + bendDir3D * sin(midAngle * 0.45f)) * (bladeHeight * 0.35f);
    float3 p2 = p0 + (upAxis * cos(upperAngle) + bendDir3D * sin(upperAngle)) * (bladeHeight * 0.72f);
    float3 p3 = p0 + (upAxis * cos(tipAngle) + bendDir3D * sin(tipAngle)) * bladeHeight;

    float3 curvePos = EvaluateCubicBezier(p0, p1, p2, p3, t);
    float3 tangent = EvaluateCubicBezierTangent(p0, p1, p2, p3, t);

    // Per-species blade silhouette shaping:
    // Pampas reeds (species 1) stay slender with a wispy feathered plume; groundcover (species 3) is broad and leafy.
    float taperExp = (speciesId == 1u) ? 0.50f : ((speciesId == 3u) ? 0.85f : 0.65f);
    float taper = pow(saturate(1.0f - t * t), taperExp);
    if (speciesId == 1u)
    {
        float plume = sin(saturate((t - 0.50f) * 2.0f) * 3.14159f) * 0.45f;
        taper = saturate(taper + plume);
    }

    // Soften far taper on mid segments so distant blades avoid sub-pixel sliver collapse while tips stay pointed.
    float farTaper = lerp(taper, max(taper, 0.55f * (1.0f - t * 0.5f)), farT);
    float halfWidth = bladeBaseWidth * farTaper * 0.5f;

    // Gradually billboard distant blades toward camera-right so edge-on distant blades never collapse to 0 screen pixels.
    float3 toCamFromSpine = cameraPosition.xyz - curvePos;
    float3 spineViewDir = toCamFromSpine * rsqrt(max(dot(toCamFromSpine, toCamFromSpine), 1e-6f));
    float3 rawCamRight = cross(spineViewDir, upAxis);
    float rawCamRightLenSq = dot(rawCamRight, rawCamRight);
    float3 camRightAxis = (rawCamRightLenSq > 1e-6f) ? (rawCamRight * rsqrt(rawCamRightLenSq)) : orthoAxis;
    if (dot(camRightAxis, orthoAxis) < 0.0f)
    {
        camRightAxis = -camRightAxis;
    }
    float3 renderOrthoAxis = normalize(lerp(orthoAxis, camRightAxis, farT * 0.85f));
    float3 worldPos = curvePos + renderOrthoAxis * (side * halfWidth);

    // ------------------------------------------------------------------
    // ROUNDED CYLINDER NORMALS + TERRAIN NORMAL BLENDING
    // ------------------------------------------------------------------
    float3 faceNormal = normalize(cross(renderOrthoAxis, tangent));
    float3 viewDir = normalize(cameraPosition.xyz - worldPos);
    if (dot(faceNormal, viewDir) < 0.0f)
    {
        faceNormal = -faceNormal;
    }

    float curveAmount = lerp(0.55f, 0.05f, farT);
    float3 normalLeft = normalize(faceNormal - renderOrthoAxis * curveAmount);
    float3 normalRight = normalize(faceNormal + renderOrthoAxis * curveAmount);
    float blendFactor = saturate(side * 0.5f + 0.5f);
    float3 bladeNormal = normalize(lerp(normalLeft, normalRight, blendFactor));

    float baseTerrainNormalWeight = lightDirection.w * lerp(1.0f, 0.35f, t);
    float terrainNormalWeight = lerp(baseTerrainNormalWeight, max(baseTerrainNormalWeight, farNormalTarget), farT);
    float3 finalNormal = normalize(lerp(bladeNormal, terrainNormal, saturate(terrainNormalWeight)));

    // View-space grazing thickening prevents edge-on shimmering on near/mid blades.
    float viewDotNormal = abs(dot(viewDir, faceNormal));
    float thickenFactor = smoothstep(0.60f, 1.0f, 1.0f - viewDotNormal) * (1.0f - t * 0.85f) * (1.0f - farT * 0.5f);
    float3 camRight = normalize(cross(viewDir, tangent));
    worldPos += lerp(renderOrthoAxis, camRight, 0.55f) * side * (thickenFactor * fogParams.w * bladeBaseWidth * 0.30f);

    float4 viewPos = mul(float4(worldPos, 1.0f), viewMatrix);
    output.position = mul(viewPos, projectionMatrix);
    output.viewZ = abs(viewPos.z);
    output.normal = finalNormal;
    output.worldPos = worldPos;
    output.shadowPos = mul(float4(worldPos, 1.0f), lightViewProj);
    output.bladeFactors = float4(t, clumpColorFactor, bladeHash, gustPulse);
    output.tangent = tangent;
    output.speciesId = speciesId;

    return output;
}
