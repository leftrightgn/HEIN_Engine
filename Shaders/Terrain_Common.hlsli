
// Constant Buffers(Data sent form C++ to GPU every frame)

cbuffer MatrixBuffer : register(b0)
{
    matrix worldMatrix; // where is the terrain in the world
    matrix viewMatrix; // where is the camera looking
    matrix projectionMatrix; // camera field of view (fov) aspect ration
    matrix lightViewProj;
}

struct TerrainPointLightData
{
    float3 Position;
    float Range;
    float4 ColorAndIntensity;   // rgb = Color, a = Intensity
};

cbuffer lightBuffer : register(b1)
{
    float4 diffuseColor;   // the color of the sunlight (RGBA) 16bytes
    float3 lightDirection;  // the angle sun is shining for the (xyz) 12bytes
    float  hasTexture;      // flag if diffuse texture is bound 4 bytes
    
    
    float  textureTiling;  // 4bytes
    float  hasNormalMap;    // flag if normal map is bound 4bytes
    float hasAlphaMap;   // 4bytes
    float hasTexture2;   // 4bytes
    float fogStart;
    float fogEnd;
    float padding1;
    float padding2;
    float4 fogColor;
    float4 groundAmbient;
    float4 skyAmbient;

    int pointLightCount;
    float3 pointLightPad;
    TerrainPointLightData pointLights[8];

    // L1 Spherical Harmonics Indirect Irradiance (Red, Green, Blue)
    float4 SH_Ar;
    float4 SH_Ag;
    float4 SH_Ab;
    float4 indirectParams;
}

float3 EvaluateSH2Irradiance(float3 N)
{
    float4 normalSH = float4(N, 1.0f);
    float3 shLight;
    shLight.r = dot(SH_Ar, normalSH);
    shLight.g = dot(SH_Ag, normalSH);
    shLight.b = dot(SH_Ab, normalSH);
    return max(0.0f, shLight);
}

//  Struct (Data format for moving vertices through pipeline)
struct VertexInputType
{
    float4 position : POSITION;
    float2 tex      : TEXCOORD0;
    float3 normal   : NORMAL;
    float3 tangent  : TANGENT;
    float3 binormal : BINORMAL;
    float4 color    : COLOR;
   
};

struct PixelInputType
{
    float4 position  : SV_POSITION;
    float2 tex       : TEXCOORD0;
    float  viewZ     : TEXCOORD1;
    float3 normal    : NORMAL;
    float3 tangent   : TANGENT;
    float3 binormal  : BINORMAL;
    float4 color     : COLOR;
    float4 shadowPos : TEXCOORD2;
    float3 worldPos  : TEXCOORD3;
};