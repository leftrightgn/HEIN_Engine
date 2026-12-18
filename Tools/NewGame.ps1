[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Name,

    [string]$OutputDir = "",

    [ValidateSet("Submodule", "Link", "Copy")]
    [string]$EngineMode = "Submodule",

    [string]$EngineRepoUrl = "https://github.com/leftrightgn/HEIN_Engine.git",

    [string]$LocalEnginePath = "",

    [switch]$SkipGitInit,

    [switch]$SkipCopyPackages
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if ($Name -notmatch '^[A-Za-z_][A-Za-z0-9_]*$')
{
    throw "Project Name '$Name' must start with a letter or underscore and contain only ASCII letters, digits, or underscores."
}

if ([string]::IsNullOrWhiteSpace($LocalEnginePath))
{
    $LocalEnginePath = Split-Path -Parent $PSScriptRoot
}
$LocalEnginePath = [System.IO.Path]::GetFullPath($LocalEnginePath)

if (-not (Test-Path (Join-Path $LocalEnginePath "HEIN_Engine.vcxproj")))
{
    throw "Could not locate HEIN_Engine.vcxproj inside '$LocalEnginePath'."
}

if ([string]::IsNullOrWhiteSpace($OutputDir))
{
    $OutputDir = Join-Path (Get-Location).Path $Name
}
$OutputDir = [System.IO.Path]::GetFullPath($OutputDir)

function Get-RelativePathCompat
{
    param(
        [Parameter(Mandatory = $true)][string]$FromDir,
        [Parameter(Mandatory = $true)][string]$ToPath
    )
    $fromFull = [System.IO.Path]::GetFullPath($FromDir).TrimEnd('\') + '\'
    $toFull = [System.IO.Path]::GetFullPath($ToPath)
    $fromUri = New-Object System.Uri($fromFull)
    $toUri = New-Object System.Uri($toFull)
    $rel = [System.Uri]::UnescapeDataString($fromUri.MakeRelativeUri($toUri).ToString())
    return $rel.Replace('/', '\')
}

function Write-TextFileUtf8
{
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Content,
        [bool]$WithBom = $false
    )
    $parent = Split-Path -Parent $Path
    if ($parent -and -not (Test-Path $parent))
    {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    $encoding = New-Object System.Text.UTF8Encoding($WithBom)
    [System.IO.File]::WriteAllText($Path, $Content, $encoding)
}

Write-Host "[HEIN] Creating 4-project game workspace '$Name' at '$OutputDir' (EngineMode=$EngineMode)..."
if (-not (Test-Path $OutputDir))
{
    New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
}

# Wire up HEIN_Engine according to the chosen mode
$engineTargetDir = Join-Path $OutputDir "External\Engine"
if ($EngineMode -eq "Submodule")
{
    if (-not $SkipGitInit -and -not (Test-Path (Join-Path $OutputDir ".git")))
    {
        Push-Location $OutputDir
        try
        {
            git init | Out-Host
            if ($LASTEXITCODE -ne 0) { throw "git init failed." }
        }
        finally
        {
            Pop-Location
        }
    }

    if (-not (Test-Path (Join-Path $engineTargetDir "HEIN_Engine.vcxproj")))
    {
        Push-Location $OutputDir
        try
        {
            git submodule add $EngineRepoUrl "External/Engine" | Out-Host
            if ($LASTEXITCODE -ne 0)
            {
                throw "git submodule add failed for '$EngineRepoUrl'. If your local engine changes are not pushed yet, use -EngineMode Link or -EngineMode Copy."
            }
        }
        finally
        {
            Pop-Location
        }
    }
    $resolvedEngineDir = $engineTargetDir
}
elseif ($EngineMode -eq "Copy")
{
    if (-not (Test-Path $engineTargetDir))
    {
        New-Item -ItemType Directory -Path $engineTargetDir -Force | Out-Null
    }
    $excludeDirs = @(
        (Join-Path $LocalEnginePath ".git"),
        (Join-Path $LocalEnginePath ".vs"),
        (Join-Path $LocalEnginePath "x64"),
        (Join-Path $LocalEnginePath "Debug"),
        (Join-Path $LocalEnginePath "Release"),
        (Join-Path $LocalEnginePath "packages")
    )
    $robocopyArgs = @($LocalEnginePath, $engineTargetDir, "/E", "/NFL", "/NDL", "/NJH", "/NJS", "/NC", "/NS", "/XD") + $excludeDirs + @("/XF", "*.user", "*.suo")
    & robocopy @robocopyArgs | Out-Null
    if ($LASTEXITCODE -ge 8)
    {
        throw "robocopy failed with exit code $LASTEXITCODE."
    }
    $resolvedEngineDir = $engineTargetDir
}
else
{
    $resolvedEngineDir = $LocalEnginePath
}

$resolvedEngineVcxproj = Join-Path $resolvedEngineDir "HEIN_Engine.vcxproj"
$slnEnginePath = Get-RelativePathCompat -FromDir $OutputDir -ToPath $resolvedEngineVcxproj

$gameplayDir = Join-Path $OutputDir ($Name + "_Gameplay")
$gameDir = Join-Path $OutputDir $Name
$editorDir = Join-Path $OutputDir ($Name + "_Editor")

# Compute relative paths from a first-level project subfolder (e.g. <Name>\, <Name>_Gameplay\, <Name>_Editor\)
$projEngineVcxprojRel = Get-RelativePathCompat -FromDir $gameDir -ToPath $resolvedEngineVcxproj
$projEngineIncludeRel = (Get-RelativePathCompat -FromDir $gameDir -ToPath $resolvedEngineDir).TrimEnd('\')

# Locate existing local DirectXTK NuGet package folder to avoid redundant downloads when offline
$pkgSubpath = "directxtk_desktop_win10.2026.4.1.1"
$pkgTargetRel = "$pkgSubpath\build\native\directxtk_desktop_win10.targets"
$localPkgCandidateA = Join-Path $LocalEnginePath "packages\$pkgSubpath"
$localPkgCandidateB = Join-Path (Split-Path -Parent (Split-Path -Parent $LocalEnginePath)) "packages\$pkgSubpath"
$sourcePkgFolder = $null
if (Test-Path (Join-Path $localPkgCandidateA "build\native\directxtk_desktop_win10.targets"))
{
    $sourcePkgFolder = $localPkgCandidateA
}
elseif (Test-Path (Join-Path $localPkgCandidateB "build\native\directxtk_desktop_win10.targets"))
{
    $sourcePkgFolder = $localPkgCandidateB
}

$localPackagesRootRel = $null
if ($sourcePkgFolder)
{
    $sourcePackagesRoot = Split-Path -Parent $sourcePkgFolder
    if ($EngineMode -eq "Link")
    {
        $localPackagesRootRel = (Get-RelativePathCompat -FromDir $gameDir -ToPath $sourcePackagesRoot).TrimEnd('\') + '\'
    }
    elseif (-not $SkipCopyPackages)
    {
        $destPkgFolder = Join-Path $OutputDir "packages\$pkgSubpath"
        if (-not (Test-Path $destPkgFolder))
        {
            Write-Host "[HEIN] Copying cached DirectXTK NuGet package into '$OutputDir\packages'..."
            New-Item -ItemType Directory -Path $destPkgFolder -Force | Out-Null
            & robocopy $sourcePkgFolder $destPkgFolder /E /NFL /NDL /NJH /NJS /NC /NS | Out-Null
            if ($LASTEXITCODE -ge 8)
            {
                throw "Failed copying NuGet package cache (robocopy exit code $LASTEXITCODE)."
            }
        }
    }
}

$engineGuid = "{7B25AEB1-3C1E-45A1-910F-7E1184E03743}"
$gameGuid = ("{" + [guid]::NewGuid().ToString().ToUpperInvariant() + "}")
$gameplayGuid = ("{" + [guid]::NewGuid().ToString().ToUpperInvariant() + "}")
$editorGuid = ("{" + [guid]::NewGuid().ToString().ToUpperInvariant() + "}")
$solutionGuid = ("{" + [guid]::NewGuid().ToString().ToUpperInvariant() + "}")

# Helper snippet for resolving NuGet packages across standalone clones and linked local builds
$packagesPropertyBlock = @"
  <PropertyGroup Label="UserMacros">
    <HeinPackagesDir Condition="'`$(HeinPackagesDir)'=='' and Exists('`$(SolutionDir)packages\$pkgTargetRel')">`$(SolutionDir)packages\</HeinPackagesDir>
    <HeinPackagesDir Condition="'`$(HeinPackagesDir)'=='' and Exists('`$(MSBuildThisFileDirectory)..\packages\$pkgTargetRel')">`$(MSBuildThisFileDirectory)..\packages\</HeinPackagesDir>
"@
if ($localPackagesRootRel)
{
    $packagesPropertyBlock += "`r`n" + @"
    <HeinPackagesDir Condition="'`$(HeinPackagesDir)'=='' and Exists('`$(MSBuildThisFileDirectory)$localPackagesRootRel$pkgTargetRel')">`$(MSBuildThisFileDirectory)$localPackagesRootRel</HeinPackagesDir>
"@
}
$packagesPropertyBlock += "`r`n" + @"
    <HeinPackagesDir Condition="'`$(HeinPackagesDir)'==''">`$(SolutionDir)packages\</HeinPackagesDir>
  </PropertyGroup>
"@

# Create solution-root Directory.Build.props and .gitignore
$dirPropsTemplate = @'
<Project>
  <PropertyGroup>
    <HeinShaderOutputDir Condition="'$(SolutionDir)'=='' or '$(SolutionDir)'=='*Undefined*' or '$([System.IO.Path]::GetFullPath(`$(SolutionDir)`).TrimEnd(`\`))'=='$([System.IO.Path]::GetFullPath(`$(MSBuildThisFileDirectory)`).TrimEnd(`\`))'">$(MSBuildThisFileDirectory)__GAME_NAME__\Resources\Shaders\</HeinShaderOutputDir>
  </PropertyGroup>
</Project>
'@
$dirPropsContent = $dirPropsTemplate.Replace("__GAME_NAME__", $Name)
Write-TextFileUtf8 -Path (Join-Path $OutputDir "Directory.Build.props") -Content $dirPropsContent -WithBom $false

$gitignoreContent = @"
.vs/
x64/
Debug/
Release/
Shipping/
packages/
*.user
*.suo
*.log
imgui.ini
$Name/Resources/Shaders/*.cso
"@
Write-TextFileUtf8 -Path (Join-Path $OutputDir ".gitignore") -Content $gitignoreContent -WithBom $false

$packagesConfigContent = @"
<?xml version="1.0" encoding="utf-8"?>
<packages>
  <package id="directxtk_desktop_win10" version="2026.4.1.1" targetFramework="native" />
</packages>
"@

$manifestContent = @"
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0" xmlns:asmv3="urn:schemas-microsoft-com:asm.v3">
    <asmv3:application>
        <asmv3:windowsSettings>
            <activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>
        </asmv3:windowsSettings>
    </asmv3:application>
    <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
        <application>
            <supportedOS Id="{1f676c76-80e1-4239-95bb-83d0f6d0da78}"/>
            <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
        </application>
    </compatibility>
</assembly>
"@

$commonPchBody = @"
#pragma once

#ifndef HEIN_WITH_EDITOR
#define HEIN_WITH_EDITOR 1
#endif

#include <winsdkver.h>
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0603
#endif
#include <sdkddkver.h>

#define NOMINMAX
#define NOMCX
#define NOSERVICE
#define NOHELP
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <wrl/client.h>

#include <d3d11_1.h>
#include <dxgi1_6.h>

#include <DirectXMath.h>
#include <DirectXColors.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <exception>
#include <filesystem>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <tuple>

#ifdef _DEBUG
#include <dxgidebug.h>
#endif

// DirectXTK
#include "Keyboard.h"
#include "Mouse.h"
#include "SimpleMath.h"
#include "CommonStates.h"
#include "Effects.h"
#include "DDSTextureLoader.h"
#include "SpriteBatch.h"
#include "SpriteFont.h"
#include "Model.h"
#include "PrimitiveBatch.h"
#include "VertexTypes.h"
#include "DirectXHelpers.h"
#include "GeometricPrimitive.h"

// Engine DirectXTK Utilities
#include "DirectXTK_Utilities/DebugDraw.h"
#include "Common/StringUtils.h"

#pragma comment(lib, "d3dcompiler.lib")
"@

# Populate <Name>_Gameplay static library
Write-TextFileUtf8 -Path (Join-Path $gameplayDir "packages.config") -Content $packagesConfigContent -WithBom $false
Write-TextFileUtf8 -Path (Join-Path $gameplayDir "pch.h") -Content $commonPchBody -WithBom $false
Write-TextFileUtf8 -Path (Join-Path $gameplayDir "pch.cpp") -Content "#include `"pch.h`"`r`n" -WithBom $false

$gameRegistryH = @"
#pragma once

namespace HEIN
{
	// Registers all custom gameplay components and UI binding providers for $Name.
	void RegisterGameComponents();
}
"@
Write-TextFileUtf8 -Path (Join-Path $gameplayDir "GameRegistry.h") -Content $gameRegistryH -WithBom $false

$gameRegistryCpp = @"
#include "pch.h"
#include "GameRegistry.h"
#include "Factory/ComponentFactory.h"

namespace HEIN
{
	void RegisterGameComponents()
	{
		ComponentFactory::Initialize();
	}
}
"@
Write-TextFileUtf8 -Path (Join-Path $gameplayDir "GameRegistry.cpp") -Content $gameRegistryCpp -WithBom $false

$gameplayVcxproj = @"
<?xml version="1.0" encoding="utf-8"?>
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003" DefaultTargets="Build" ToolsVersion="14.0">
  <ItemGroup Label="ProjectConfigurations">
    <ProjectConfiguration Include="Debug|x64">
      <Configuration>Debug</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
    <ProjectConfiguration Include="Release|x64">
      <Configuration>Release</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
    <ProjectConfiguration Include="Shipping|x64">
      <Configuration>Shipping</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
  </ItemGroup>
  <PropertyGroup Label="Globals">
    <RootNamespace>${Name}_Gameplay</RootNamespace>
    <ProjectGuid>$gameplayGuid</ProjectGuid>
    <Keyword>Win32Proj</Keyword>
    <WindowsTargetPlatformVersion>10.0</WindowsTargetPlatformVersion>
    <SolutionDir Condition="'`$(SolutionDir)'==''">`$(MSBuildThisFileDirectory)..\</SolutionDir>
  </PropertyGroup>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.Default.props" />
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'" Label="Configuration">
    <ConfigurationType>StaticLibrary</ConfigurationType>
    <UseDebugLibraries>true</UseDebugLibraries>
    <PlatformToolset>v145</PlatformToolset>
    <PreferredToolArchitecture>x64</PreferredToolArchitecture>
    <CharacterSet>Unicode</CharacterSet>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'" Label="Configuration">
    <ConfigurationType>StaticLibrary</ConfigurationType>
    <UseDebugLibraries>false</UseDebugLibraries>
    <PlatformToolset>v145</PlatformToolset>
    <PreferredToolArchitecture>x64</PreferredToolArchitecture>
    <WholeProgramOptimization>true</WholeProgramOptimization>
    <CharacterSet>Unicode</CharacterSet>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Shipping|x64'" Label="Configuration">
    <ConfigurationType>StaticLibrary</ConfigurationType>
    <UseDebugLibraries>false</UseDebugLibraries>
    <PlatformToolset>v145</PlatformToolset>
    <PreferredToolArchitecture>x64</PreferredToolArchitecture>
    <WholeProgramOptimization>true</WholeProgramOptimization>
    <CharacterSet>Unicode</CharacterSet>
  </PropertyGroup>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.props" />
  <ImportGroup Label="ExtensionSettings" />
  <ImportGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'" Label="PropertySheets">
    <Import Project="`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props" Condition="exists('`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props')" Label="LocalAppDataPlatform" />
  </ImportGroup>
  <ImportGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'" Label="PropertySheets">
    <Import Project="`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props" Condition="exists('`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props')" Label="LocalAppDataPlatform" />
  </ImportGroup>
  <ImportGroup Condition="'`$(Configuration)|`$(Platform)'=='Shipping|x64'" Label="PropertySheets">
    <Import Project="`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props" Condition="exists('`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props')" Label="LocalAppDataPlatform" />
  </ImportGroup>
$packagesPropertyBlock
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">
    <IntDir>`$(Platform)\`$(Configuration)\`$(ProjectName)\</IntDir>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">
    <IntDir>`$(Platform)\`$(Configuration)\`$(ProjectName)\</IntDir>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Shipping|x64'">
    <LinkIncremental>false</LinkIncremental>
    <IntDir>`$(Platform)\`$(Configuration)\`$(ProjectName)\</IntDir>
  </PropertyGroup>
  <ItemDefinitionGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">
    <ClCompile>
      <AdditionalIncludeDirectories>`$(ProjectDir)$projEngineIncludeRel;`$(ProjectDir);%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
      <PrecompiledHeader>Use</PrecompiledHeader>
      <PrecompiledHeaderFile>pch.h</PrecompiledHeaderFile>
      <WarningLevel>Level4</WarningLevel>
      <DisableSpecificWarnings>4244;26819;26495;%(DisableSpecificWarnings)</DisableSpecificWarnings>
      <Optimization>Disabled</Optimization>
      <PreprocessorDefinitions>WIN32;_DEBUG;_WINDOWS;_LIB;%(PreprocessorDefinitions)</PreprocessorDefinitions>
      <FloatingPointModel>Fast</FloatingPointModel>
      <ConformanceMode>true</ConformanceMode>
      <AdditionalOptions>/Zc:__cplusplus /ZH:SHA_256 %(AdditionalOptions)</AdditionalOptions>
      <LanguageStandard>stdcpp20</LanguageStandard>
      <MultiProcessorCompilation>true</MultiProcessorCompilation>
    </ClCompile>
  </ItemDefinitionGroup>
  <ItemDefinitionGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">
    <ClCompile>
      <AdditionalIncludeDirectories>`$(ProjectDir)$projEngineIncludeRel;`$(ProjectDir);%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
      <PrecompiledHeader>Use</PrecompiledHeader>
      <PrecompiledHeaderFile>pch.h</PrecompiledHeaderFile>
      <WarningLevel>Level4</WarningLevel>
      <DisableSpecificWarnings>4244;26819;26495;%(DisableSpecificWarnings)</DisableSpecificWarnings>
      <Optimization>MaxSpeed</Optimization>
      <FunctionLevelLinking>true</FunctionLevelLinking>
      <IntrinsicFunctions>true</IntrinsicFunctions>
      <PreprocessorDefinitions>WIN32;NDEBUG;_WINDOWS;_LIB;%(PreprocessorDefinitions)</PreprocessorDefinitions>
      <FloatingPointModel>Fast</FloatingPointModel>
      <ConformanceMode>true</ConformanceMode>
      <AdditionalOptions>/Zc:__cplusplus /ZH:SHA_256 %(AdditionalOptions)</AdditionalOptions>
      <GuardEHContMetadata>true</GuardEHContMetadata>
      <LanguageStandard>stdcpp20</LanguageStandard>
      <MultiProcessorCompilation>true</MultiProcessorCompilation>
    </ClCompile>
  </ItemDefinitionGroup>
  <ItemDefinitionGroup Condition="'`$(Configuration)|`$(Platform)'=='Shipping|x64'">
    <ClCompile>
      <AdditionalIncludeDirectories>`$(ProjectDir)$projEngineIncludeRel;`$(ProjectDir);%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
      <PrecompiledHeader>Use</PrecompiledHeader>
      <PrecompiledHeaderFile>pch.h</PrecompiledHeaderFile>
      <WarningLevel>Level4</WarningLevel>
      <DisableSpecificWarnings>4244;26819;26495;%(DisableSpecificWarnings)</DisableSpecificWarnings>
      <Optimization>MaxSpeed</Optimization>
      <FunctionLevelLinking>true</FunctionLevelLinking>
      <IntrinsicFunctions>true</IntrinsicFunctions>
      <PreprocessorDefinitions>WIN32;NDEBUG;_WINDOWS;_LIB;%(PreprocessorDefinitions);HEIN_WITH_EDITOR=0</PreprocessorDefinitions>
      <FloatingPointModel>Fast</FloatingPointModel>
      <ConformanceMode>true</ConformanceMode>
      <AdditionalOptions>/Zc:__cplusplus /ZH:SHA_256 %(AdditionalOptions)</AdditionalOptions>
      <GuardEHContMetadata>true</GuardEHContMetadata>
      <LanguageStandard>stdcpp20</LanguageStandard>
      <MultiProcessorCompilation>true</MultiProcessorCompilation>
    </ClCompile>
  </ItemDefinitionGroup>
  <ItemGroup>
    <ClInclude Include="pch.h" />
    <ClInclude Include="GameRegistry.h" />
  </ItemGroup>
  <ItemGroup>
    <ClCompile Include="pch.cpp">
      <PrecompiledHeader Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">Create</PrecompiledHeader>
      <PrecompiledHeader Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">Create</PrecompiledHeader>
      <PrecompiledHeader Condition="'`$(Configuration)|`$(Platform)'=='Shipping|x64'">Create</PrecompiledHeader>
    </ClCompile>
    <ClCompile Include="GameRegistry.cpp" />
  </ItemGroup>
  <ItemGroup>
    <ProjectReference Include="$projEngineVcxprojRel">
      <Project>$engineGuid</Project>
    </ProjectReference>
  </ItemGroup>
  <ItemGroup>
    <None Include="packages.config" />
  </ItemGroup>
  <Target Name="EnsureNuGetPackageBuildImports" BeforeTargets="PrepareForBuild">
    <PropertyGroup>
      <ErrorText>This project references NuGet package(s) that are missing on this computer. Use NuGet Package Restore to download them. For more information, see http://go.microsoft.com/fwlink/?LinkID=322105. The missing file is {0}.</ErrorText>
    </PropertyGroup>
    <Error Condition="!Exists('`$(HeinPackagesDir)$pkgTargetRel')" Text="`$([System.String]::Format('`$(ErrorText)', '`$(HeinPackagesDir)$pkgTargetRel'))" />
  </Target>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.targets" />
  <ImportGroup Label="ExtensionTargets">
    <Import Project="`$(HeinPackagesDir)$pkgTargetRel" Condition="Exists('`$(HeinPackagesDir)$pkgTargetRel')" />
  </ImportGroup>
</Project>
"@
Write-TextFileUtf8 -Path (Join-Path $gameplayDir "${Name}_Gameplay.vcxproj") -Content $gameplayVcxproj -WithBom $true

$gameplayFilters = @"
<?xml version="1.0" encoding="utf-8"?>
<Project ToolsVersion="4.0" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup>
    <Filter Include="Source Files">
      <UniqueIdentifier>{4FC737F1-C7A5-4376-A066-2A32D752A2FF}</UniqueIdentifier>
      <Extensions>cpp;c;cc;cxx;def;odl;idl;hpj;bat;asm;asmx</Extensions>
    </Filter>
    <Filter Include="Header Files">
      <UniqueIdentifier>{93995380-89BD-4b04-88EB-625FBE52EBFB}</UniqueIdentifier>
      <Extensions>h;hh;hpp;hxx;hm;inl;inc;xsd</Extensions>
    </Filter>
  </ItemGroup>
  <ItemGroup>
    <ClInclude Include="pch.h">
      <Filter>Header Files</Filter>
    </ClInclude>
    <ClInclude Include="GameRegistry.h">
      <Filter>Header Files</Filter>
    </ClInclude>
  </ItemGroup>
  <ItemGroup>
    <ClCompile Include="pch.cpp">
      <Filter>Source Files</Filter>
    </ClCompile>
    <ClCompile Include="GameRegistry.cpp">
      <Filter>Source Files</Filter>
    </ClCompile>
  </ItemGroup>
</Project>
"@
Write-TextFileUtf8 -Path (Join-Path $gameplayDir "${Name}_Gameplay.vcxproj.filters") -Content $gameplayFilters -WithBom $true

# Populate <Name> Runtime Application
Write-TextFileUtf8 -Path (Join-Path $gameDir "packages.config") -Content $packagesConfigContent -WithBom $false
Write-TextFileUtf8 -Path (Join-Path $gameDir "pch.h") -Content $commonPchBody -WithBom $false
Write-TextFileUtf8 -Path (Join-Path $gameDir "pch.cpp") -Content "#include `"pch.h`"`r`n" -WithBom $false
Write-TextFileUtf8 -Path (Join-Path $gameDir "settings.manifest") -Content $manifestContent -WithBom $false

$gameMainCpp = @"
#include "pch.h"
#include "Framework/ApplicationHost.h"
#include "GameRegistry.h"

extern "C"
{
	__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001;
	__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ LPWSTR lpCmdLine, _In_ int nCmdShow)
{
	HEIN::ApplicationDesc desc;
	desc.windowTitle = L"$Name";
	desc.windowClassName = L"HEIN_${Name}_WindowClass";
	desc.resourceSubdir = L"$Name";
	desc.crashLogFileName = "crash_log.txt";
	desc.isEditorApplication = false;
	desc.onRegisterGameSystems = [](Game&)
	{
		HEIN::RegisterGameComponents();
	};
	return HEIN::RunApplication(hInstance, lpCmdLine, nCmdShow, desc);
}
"@
Write-TextFileUtf8 -Path (Join-Path $gameDir "Main.cpp") -Content $gameMainCpp -WithBom $false

$projectConfigJson = @"
{
    "ProjectName": "$Name",
    "StartupScene": "MainScene",
    "EditorStartupScene": "MainScene",
    "ScenesDirectory": "Resources/Data"
}
"@
Write-TextFileUtf8 -Path (Join-Path $gameDir "Resources\Data\ProjectConfig.json") -Content $projectConfigJson -WithBom $false

$sandboxScenePath = Join-Path $resolvedEngineDir "Sandbox\Resources\Data\MainScene.json"
if (-not (Test-Path $sandboxScenePath))
{
    $sandboxScenePath = Join-Path $LocalEnginePath "Sandbox\Resources\Data\MainScene.json"
}
if (Test-Path $sandboxScenePath)
{
    $mainSceneContent = [System.IO.File]::ReadAllText($sandboxScenePath)
}
else
{
    $mainSceneContent = @"
{
    "SceneSettings": {
        "SkyboxTexturePath": "Resources/Textures/default_skybox.dds",
        "EnableSkybox": true,
        "EnablePhysics": true,
        "EnablePostProcess": false,
        "ResetAudioOnEnter": true,
        "ResetMessengerOnEnter": true,
        "BgmFadeOutOnExit": 0.0,
        "ShowFPS": true,
        "LockCursorInPlay": false,
        "SkipShadowIfNoCaster": true,
        "ShadowMapWidth": 2048,
        "ShadowMapHeight": 2048,
        "ClearColor": [0.10, 0.12, 0.16, 1.0]
    },
    "Actors": []
}
"@
}
Write-TextFileUtf8 -Path (Join-Path $gameDir "Resources\Data\MainScene.json") -Content $mainSceneContent -WithBom $false
$sandboxTexturesDir = Join-Path $resolvedEngineDir "Sandbox\Resources\Textures"
if (-not (Test-Path $sandboxTexturesDir))
{
    $sandboxTexturesDir = Join-Path $LocalEnginePath "Sandbox\Resources\Textures"
}
if (Test-Path $sandboxTexturesDir)
{
    $destTexturesDir = Join-Path $gameDir "Resources\Textures"
    New-Item -ItemType Directory -Path $destTexturesDir -Force | Out-Null
    Copy-Item -Path (Join-Path $sandboxTexturesDir "*") -Destination $destTexturesDir -Recurse -Force
}
New-Item -ItemType Directory -Path (Join-Path $gameDir "Resources\Shaders") -Force | Out-Null

$gameVcxproj = @"
<?xml version="1.0" encoding="utf-8"?>
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003" DefaultTargets="Build" ToolsVersion="14.0">
  <ItemGroup Label="ProjectConfigurations">
    <ProjectConfiguration Include="Debug|x64">
      <Configuration>Debug</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
    <ProjectConfiguration Include="Release|x64">
      <Configuration>Release</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
    <ProjectConfiguration Include="Shipping|x64">
      <Configuration>Shipping</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
  </ItemGroup>
  <PropertyGroup Label="Globals">
    <RootNamespace>$Name</RootNamespace>
    <ProjectGuid>$gameGuid</ProjectGuid>
    <Keyword>Win32Proj</Keyword>
    <WindowsTargetPlatformVersion>10.0</WindowsTargetPlatformVersion>
    <SolutionDir Condition="'`$(SolutionDir)'==''">`$(MSBuildThisFileDirectory)..\</SolutionDir>
  </PropertyGroup>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.Default.props" />
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'" Label="Configuration">
    <ConfigurationType>Application</ConfigurationType>
    <UseDebugLibraries>true</UseDebugLibraries>
    <PlatformToolset>v145</PlatformToolset>
    <PreferredToolArchitecture>x64</PreferredToolArchitecture>
    <CharacterSet>Unicode</CharacterSet>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'" Label="Configuration">
    <ConfigurationType>Application</ConfigurationType>
    <UseDebugLibraries>false</UseDebugLibraries>
    <PlatformToolset>v145</PlatformToolset>
    <PreferredToolArchitecture>x64</PreferredToolArchitecture>
    <WholeProgramOptimization>true</WholeProgramOptimization>
    <CharacterSet>Unicode</CharacterSet>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Shipping|x64'" Label="Configuration">
    <ConfigurationType>Application</ConfigurationType>
    <UseDebugLibraries>false</UseDebugLibraries>
    <PlatformToolset>v145</PlatformToolset>
    <PreferredToolArchitecture>x64</PreferredToolArchitecture>
    <WholeProgramOptimization>true</WholeProgramOptimization>
    <CharacterSet>Unicode</CharacterSet>
  </PropertyGroup>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.props" />
  <ImportGroup Label="ExtensionSettings" />
  <ImportGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'" Label="PropertySheets">
    <Import Project="`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props" Condition="exists('`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props')" Label="LocalAppDataPlatform" />
  </ImportGroup>
  <ImportGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'" Label="PropertySheets">
    <Import Project="`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props" Condition="exists('`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props')" Label="LocalAppDataPlatform" />
  </ImportGroup>
  <ImportGroup Condition="'`$(Configuration)|`$(Platform)'=='Shipping|x64'" Label="PropertySheets">
    <Import Project="`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props" Condition="exists('`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props')" Label="LocalAppDataPlatform" />
  </ImportGroup>
$packagesPropertyBlock
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">
    <LinkIncremental>true</LinkIncremental>
    <IntDir>`$(Platform)\`$(Configuration)\`$(ProjectName)\</IntDir>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">
    <LinkIncremental>false</LinkIncremental>
    <IntDir>`$(Platform)\`$(Configuration)\`$(ProjectName)\</IntDir>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Shipping|x64'">
    <LinkIncremental>false</LinkIncremental>
    <IntDir>`$(Platform)\`$(Configuration)\`$(ProjectName)\</IntDir>
  </PropertyGroup>
  <ItemDefinitionGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">
    <ClCompile>
      <AdditionalIncludeDirectories>`$(ProjectDir)..\${Name}_Gameplay;`$(ProjectDir)$projEngineIncludeRel;`$(ProjectDir);%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
      <PrecompiledHeader>Use</PrecompiledHeader>
      <PrecompiledHeaderFile>pch.h</PrecompiledHeaderFile>
      <WarningLevel>Level4</WarningLevel>
      <DisableSpecificWarnings>4244;26819;26495;%(DisableSpecificWarnings)</DisableSpecificWarnings>
      <Optimization>Disabled</Optimization>
      <PreprocessorDefinitions>WIN32;_DEBUG;_WINDOWS;%(PreprocessorDefinitions)</PreprocessorDefinitions>
      <FloatingPointModel>Fast</FloatingPointModel>
      <ConformanceMode>true</ConformanceMode>
      <AdditionalOptions>/Zc:__cplusplus /ZH:SHA_256 %(AdditionalOptions)</AdditionalOptions>
      <LanguageStandard>stdcpp20</LanguageStandard>
      <MultiProcessorCompilation>true</MultiProcessorCompilation>
    </ClCompile>
    <Link>
      <SubSystem>Windows</SubSystem>
      <GenerateDebugInformation>true</GenerateDebugInformation>
      <AdditionalDependencies>d3d11.lib;dxgi.lib;dxguid.lib;uuid.lib;kernel32.lib;user32.lib;comdlg32.lib;advapi32.lib;shell32.lib;ole32.lib;oleaut32.lib;%(AdditionalDependencies)</AdditionalDependencies>
    </Link>
    <Manifest>
      <EnableDpiAwareness>PerMonitorHighDPIAware</EnableDpiAwareness>
    </Manifest>
  </ItemDefinitionGroup>
  <ItemDefinitionGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">
    <ClCompile>
      <AdditionalIncludeDirectories>`$(ProjectDir)..\${Name}_Gameplay;`$(ProjectDir)$projEngineIncludeRel;`$(ProjectDir);%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
      <PrecompiledHeader>Use</PrecompiledHeader>
      <PrecompiledHeaderFile>pch.h</PrecompiledHeaderFile>
      <WarningLevel>Level4</WarningLevel>
      <DisableSpecificWarnings>4244;26819;26495;%(DisableSpecificWarnings)</DisableSpecificWarnings>
      <Optimization>MaxSpeed</Optimization>
      <FunctionLevelLinking>true</FunctionLevelLinking>
      <IntrinsicFunctions>true</IntrinsicFunctions>
      <PreprocessorDefinitions>WIN32;NDEBUG;_WINDOWS;%(PreprocessorDefinitions)</PreprocessorDefinitions>
      <FloatingPointModel>Fast</FloatingPointModel>
      <ConformanceMode>true</ConformanceMode>
      <AdditionalOptions>/Zc:__cplusplus /ZH:SHA_256 %(AdditionalOptions)</AdditionalOptions>
      <GuardEHContMetadata>true</GuardEHContMetadata>
      <LanguageStandard>stdcpp20</LanguageStandard>
      <MultiProcessorCompilation>true</MultiProcessorCompilation>
    </ClCompile>
    <Link>
      <SubSystem>Windows</SubSystem>
      <GenerateDebugInformation>true</GenerateDebugInformation>
      <EnableCOMDATFolding>true</EnableCOMDATFolding>
      <OptimizeReferences>true</OptimizeReferences>
      <LinkTimeCodeGeneration>UseLinkTimeCodeGeneration</LinkTimeCodeGeneration>
      <AdditionalDependencies>d3d11.lib;dxgi.lib;dxguid.lib;uuid.lib;kernel32.lib;user32.lib;comdlg32.lib;advapi32.lib;shell32.lib;ole32.lib;oleaut32.lib;%(AdditionalDependencies)</AdditionalDependencies>
    </Link>
    <Manifest>
      <EnableDpiAwareness>PerMonitorHighDPIAware</EnableDpiAwareness>
    </Manifest>
  </ItemDefinitionGroup>
  <ItemDefinitionGroup Condition="'`$(Configuration)|`$(Platform)'=='Shipping|x64'">
    <ClCompile>
      <AdditionalIncludeDirectories>`$(ProjectDir)..\${Name}_Gameplay;`$(ProjectDir)$projEngineIncludeRel;`$(ProjectDir);%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
      <PrecompiledHeader>Use</PrecompiledHeader>
      <PrecompiledHeaderFile>pch.h</PrecompiledHeaderFile>
      <WarningLevel>Level4</WarningLevel>
      <DisableSpecificWarnings>4244;26819;26495;%(DisableSpecificWarnings)</DisableSpecificWarnings>
      <Optimization>MaxSpeed</Optimization>
      <FunctionLevelLinking>true</FunctionLevelLinking>
      <IntrinsicFunctions>true</IntrinsicFunctions>
      <PreprocessorDefinitions>WIN32;NDEBUG;_WINDOWS;%(PreprocessorDefinitions);HEIN_WITH_EDITOR=0</PreprocessorDefinitions>
      <FloatingPointModel>Fast</FloatingPointModel>
      <ConformanceMode>true</ConformanceMode>
      <AdditionalOptions>/Zc:__cplusplus /ZH:SHA_256 %(AdditionalOptions)</AdditionalOptions>
      <GuardEHContMetadata>true</GuardEHContMetadata>
      <LanguageStandard>stdcpp20</LanguageStandard>
      <MultiProcessorCompilation>true</MultiProcessorCompilation>
    </ClCompile>
    <Link>
      <SubSystem>Windows</SubSystem>
      <GenerateDebugInformation>true</GenerateDebugInformation>
      <EnableCOMDATFolding>true</EnableCOMDATFolding>
      <OptimizeReferences>true</OptimizeReferences>
      <LinkTimeCodeGeneration>UseLinkTimeCodeGeneration</LinkTimeCodeGeneration>
      <AdditionalDependencies>d3d11.lib;dxgi.lib;dxguid.lib;uuid.lib;kernel32.lib;user32.lib;comdlg32.lib;advapi32.lib;shell32.lib;ole32.lib;oleaut32.lib;%(AdditionalDependencies)</AdditionalDependencies>
    </Link>
    <Manifest>
      <EnableDpiAwareness>PerMonitorHighDPIAware</EnableDpiAwareness>
    </Manifest>
  </ItemDefinitionGroup>
  <ItemGroup>
    <ClInclude Include="pch.h" />
  </ItemGroup>
  <ItemGroup>
    <ClCompile Include="Main.cpp" />
    <ClCompile Include="pch.cpp">
      <PrecompiledHeader Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">Create</PrecompiledHeader>
      <PrecompiledHeader Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">Create</PrecompiledHeader>
      <PrecompiledHeader Condition="'`$(Configuration)|`$(Platform)'=='Shipping|x64'">Create</PrecompiledHeader>
    </ClCompile>
  </ItemGroup>
  <ItemGroup>
    <Manifest Include="settings.manifest" />
  </ItemGroup>
  <ItemGroup>
    <None Include="packages.config" />
  </ItemGroup>
  <ItemGroup>
    <ProjectReference Include="$projEngineVcxprojRel">
      <Project>$engineGuid</Project>
    </ProjectReference>
    <ProjectReference Include="..\${Name}_Gameplay\${Name}_Gameplay.vcxproj">
      <Project>$gameplayGuid</Project>
    </ProjectReference>
  </ItemGroup>
  <Target Name="EnsureNuGetPackageBuildImports" BeforeTargets="PrepareForBuild">
    <PropertyGroup>
      <ErrorText>This project references NuGet package(s) that are missing on this computer. Use NuGet Package Restore to download them. For more information, see http://go.microsoft.com/fwlink/?LinkID=322105. The missing file is {0}.</ErrorText>
    </PropertyGroup>
    <Error Condition="!Exists('`$(HeinPackagesDir)$pkgTargetRel')" Text="`$([System.String]::Format('`$(ErrorText)', '`$(HeinPackagesDir)$pkgTargetRel'))" />
  </Target>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.targets" />
  <ImportGroup Label="ExtensionTargets">
    <Import Project="`$(HeinPackagesDir)$pkgTargetRel" Condition="Exists('`$(HeinPackagesDir)$pkgTargetRel')" />
  </ImportGroup>
</Project>
"@
Write-TextFileUtf8 -Path (Join-Path $gameDir "$Name.vcxproj") -Content $gameVcxproj -WithBom $true

$gameFilters = @"
<?xml version="1.0" encoding="utf-8"?>
<Project ToolsVersion="4.0" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup>
    <Filter Include="Source Files">
      <UniqueIdentifier>{4FC737F1-C7A5-4376-A066-2A32D752A2FF}</UniqueIdentifier>
      <Extensions>cpp;c;cc;cxx;def;odl;idl;hpj;bat;asm;asmx</Extensions>
    </Filter>
    <Filter Include="Header Files">
      <UniqueIdentifier>{93995380-89BD-4b04-88EB-625FBE52EBFB}</UniqueIdentifier>
      <Extensions>h;hh;hpp;hxx;hm;inl;inc;xsd</Extensions>
    </Filter>
  </ItemGroup>
  <ItemGroup>
    <ClInclude Include="pch.h">
      <Filter>Header Files</Filter>
    </ClInclude>
  </ItemGroup>
  <ItemGroup>
    <ClCompile Include="Main.cpp">
      <Filter>Source Files</Filter>
    </ClCompile>
    <ClCompile Include="pch.cpp">
      <Filter>Source Files</Filter>
    </ClCompile>
  </ItemGroup>
  <ItemGroup>
    <Manifest Include="settings.manifest" />
  </ItemGroup>
</Project>
"@
Write-TextFileUtf8 -Path (Join-Path $gameDir "$Name.vcxproj.filters") -Content $gameFilters -WithBom $true

# Populate <Name>_Editor Application (Debug & Release only; excluded in Shipping)
Write-TextFileUtf8 -Path (Join-Path $editorDir "packages.config") -Content $packagesConfigContent -WithBom $false
Write-TextFileUtf8 -Path (Join-Path $editorDir "pch.h") -Content $commonPchBody -WithBom $false
Write-TextFileUtf8 -Path (Join-Path $editorDir "pch.cpp") -Content "#include `"pch.h`"`r`n" -WithBom $false

$editorMainCpp = @"
#include "pch.h"
#include "Framework/ApplicationHost.h"
#include "GameRegistry.h"

extern "C"
{
	__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001;
	__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ LPWSTR lpCmdLine, _In_ int nCmdShow)
{
	HEIN::ApplicationDesc desc;
	desc.windowTitle = L"$Name - HEIN Editor";
	desc.windowClassName = L"HEIN_${Name}_EditorWindowClass";
	desc.resourceSubdir = L"$Name";
	desc.crashLogFileName = "editor_crash_log.txt";
	desc.isEditorApplication = true;
	desc.startMaximized = true;
	desc.resizableWindow = true;
	desc.onRegisterGameSystems = [](Game&)
	{
		HEIN::RegisterGameComponents();
	};
	return HEIN::RunApplication(hInstance, lpCmdLine, nCmdShow, desc);
}
"@
Write-TextFileUtf8 -Path (Join-Path $editorDir "Main.cpp") -Content $editorMainCpp -WithBom $false

$editorVcxproj = @"
<?xml version="1.0" encoding="utf-8"?>
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003" DefaultTargets="Build" ToolsVersion="14.0">
  <ItemGroup Label="ProjectConfigurations">
    <ProjectConfiguration Include="Debug|x64">
      <Configuration>Debug</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
    <ProjectConfiguration Include="Release|x64">
      <Configuration>Release</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
  </ItemGroup>
  <PropertyGroup Label="Globals">
    <RootNamespace>${Name}_Editor</RootNamespace>
    <ProjectGuid>$editorGuid</ProjectGuid>
    <Keyword>Win32Proj</Keyword>
    <WindowsTargetPlatformVersion>10.0</WindowsTargetPlatformVersion>
    <SolutionDir Condition="'`$(SolutionDir)'==''">`$(MSBuildThisFileDirectory)..\</SolutionDir>
  </PropertyGroup>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.Default.props" />
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'" Label="Configuration">
    <ConfigurationType>Application</ConfigurationType>
    <UseDebugLibraries>true</UseDebugLibraries>
    <PlatformToolset>v145</PlatformToolset>
    <PreferredToolArchitecture>x64</PreferredToolArchitecture>
    <CharacterSet>Unicode</CharacterSet>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'" Label="Configuration">
    <ConfigurationType>Application</ConfigurationType>
    <UseDebugLibraries>false</UseDebugLibraries>
    <PlatformToolset>v145</PlatformToolset>
    <PreferredToolArchitecture>x64</PreferredToolArchitecture>
    <WholeProgramOptimization>true</WholeProgramOptimization>
    <CharacterSet>Unicode</CharacterSet>
  </PropertyGroup>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.props" />
  <ImportGroup Label="ExtensionSettings" />
  <ImportGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'" Label="PropertySheets">
    <Import Project="`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props" Condition="exists('`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props')" Label="LocalAppDataPlatform" />
  </ImportGroup>
  <ImportGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'" Label="PropertySheets">
    <Import Project="`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props" Condition="exists('`$(UserRootDir)\Microsoft.Cpp.`$(Platform).user.props')" Label="LocalAppDataPlatform" />
  </ImportGroup>
$packagesPropertyBlock
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">
    <LinkIncremental>true</LinkIncremental>
    <IntDir>`$(Platform)\`$(Configuration)\`$(ProjectName)\</IntDir>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">
    <LinkIncremental>false</LinkIncremental>
    <IntDir>`$(Platform)\`$(Configuration)\`$(ProjectName)\</IntDir>
  </PropertyGroup>
  <ItemDefinitionGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">
    <ClCompile>
      <AdditionalIncludeDirectories>`$(ProjectDir);`$(ProjectDir)..\${Name}_Gameplay;`$(ProjectDir)..\$Name;`$(ProjectDir)$projEngineIncludeRel;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
      <PrecompiledHeader>Use</PrecompiledHeader>
      <PrecompiledHeaderFile>pch.h</PrecompiledHeaderFile>
      <WarningLevel>Level4</WarningLevel>
      <DisableSpecificWarnings>4244;26819;26495;%(DisableSpecificWarnings)</DisableSpecificWarnings>
      <Optimization>Disabled</Optimization>
      <PreprocessorDefinitions>WIN32;_DEBUG;_WINDOWS;%(PreprocessorDefinitions)</PreprocessorDefinitions>
      <FloatingPointModel>Fast</FloatingPointModel>
      <ConformanceMode>true</ConformanceMode>
      <AdditionalOptions>/Zc:__cplusplus /ZH:SHA_256 %(AdditionalOptions)</AdditionalOptions>
      <LanguageStandard>stdcpp20</LanguageStandard>
      <MultiProcessorCompilation>true</MultiProcessorCompilation>
    </ClCompile>
    <Link>
      <SubSystem>Windows</SubSystem>
      <GenerateDebugInformation>true</GenerateDebugInformation>
      <AdditionalDependencies>d3d11.lib;dxgi.lib;dxguid.lib;uuid.lib;kernel32.lib;user32.lib;comdlg32.lib;advapi32.lib;shell32.lib;ole32.lib;oleaut32.lib;%(AdditionalDependencies)</AdditionalDependencies>
    </Link>
    <Manifest>
      <EnableDpiAwareness>PerMonitorHighDPIAware</EnableDpiAwareness>
    </Manifest>
  </ItemDefinitionGroup>
  <ItemDefinitionGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">
    <ClCompile>
      <AdditionalIncludeDirectories>`$(ProjectDir);`$(ProjectDir)..\${Name}_Gameplay;`$(ProjectDir)..\$Name;`$(ProjectDir)$projEngineIncludeRel;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
      <PrecompiledHeader>Use</PrecompiledHeader>
      <PrecompiledHeaderFile>pch.h</PrecompiledHeaderFile>
      <WarningLevel>Level4</WarningLevel>
      <DisableSpecificWarnings>4244;26819;26495;%(DisableSpecificWarnings)</DisableSpecificWarnings>
      <Optimization>MaxSpeed</Optimization>
      <FunctionLevelLinking>true</FunctionLevelLinking>
      <IntrinsicFunctions>true</IntrinsicFunctions>
      <PreprocessorDefinitions>WIN32;NDEBUG;_WINDOWS;%(PreprocessorDefinitions)</PreprocessorDefinitions>
      <FloatingPointModel>Fast</FloatingPointModel>
      <ConformanceMode>true</ConformanceMode>
      <AdditionalOptions>/Zc:__cplusplus /ZH:SHA_256 %(AdditionalOptions)</AdditionalOptions>
      <GuardEHContMetadata>true</GuardEHContMetadata>
      <LanguageStandard>stdcpp20</LanguageStandard>
      <MultiProcessorCompilation>true</MultiProcessorCompilation>
    </ClCompile>
    <Link>
      <SubSystem>Windows</SubSystem>
      <GenerateDebugInformation>true</GenerateDebugInformation>
      <EnableCOMDATFolding>true</EnableCOMDATFolding>
      <OptimizeReferences>true</OptimizeReferences>
      <LinkTimeCodeGeneration>UseLinkTimeCodeGeneration</LinkTimeCodeGeneration>
      <AdditionalDependencies>d3d11.lib;dxgi.lib;dxguid.lib;uuid.lib;kernel32.lib;user32.lib;comdlg32.lib;advapi32.lib;shell32.lib;ole32.lib;oleaut32.lib;%(AdditionalDependencies)</AdditionalDependencies>
    </Link>
    <Manifest>
      <EnableDpiAwareness>PerMonitorHighDPIAware</EnableDpiAwareness>
    </Manifest>
  </ItemDefinitionGroup>
  <ItemGroup>
    <ClInclude Include="pch.h" />
  </ItemGroup>
  <ItemGroup>
    <ClCompile Include="Main.cpp" />
    <ClCompile Include="pch.cpp">
      <PrecompiledHeader Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">Create</PrecompiledHeader>
      <PrecompiledHeader Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">Create</PrecompiledHeader>
    </ClCompile>
  </ItemGroup>
  <ItemGroup>
    <Manifest Include="..\$Name\settings.manifest" />
  </ItemGroup>
  <ItemGroup>
    <None Include="packages.config" />
  </ItemGroup>
  <ItemGroup>
    <ProjectReference Include="$projEngineVcxprojRel">
      <Project>$engineGuid</Project>
    </ProjectReference>
    <ProjectReference Include="..\${Name}_Gameplay\${Name}_Gameplay.vcxproj">
      <Project>$gameplayGuid</Project>
    </ProjectReference>
  </ItemGroup>
  <Target Name="EnsureNuGetPackageBuildImports" BeforeTargets="PrepareForBuild">
    <PropertyGroup>
      <ErrorText>This project references NuGet package(s) that are missing on this computer. Use NuGet Package Restore to download them. For more information, see http://go.microsoft.com/fwlink/?LinkID=322105. The missing file is {0}.</ErrorText>
    </PropertyGroup>
    <Error Condition="!Exists('`$(HeinPackagesDir)$pkgTargetRel')" Text="`$([System.String]::Format('`$(ErrorText)', '`$(HeinPackagesDir)$pkgTargetRel'))" />
  </Target>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.targets" />
  <ImportGroup Label="ExtensionTargets">
    <Import Project="`$(HeinPackagesDir)$pkgTargetRel" Condition="Exists('`$(HeinPackagesDir)$pkgTargetRel')" />
  </ImportGroup>
</Project>
"@
Write-TextFileUtf8 -Path (Join-Path $editorDir "${Name}_Editor.vcxproj") -Content $editorVcxproj -WithBom $true

$editorFilters = @"
<?xml version="1.0" encoding="utf-8"?>
<Project ToolsVersion="4.0" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup>
    <Filter Include="Source Files">
      <UniqueIdentifier>{4FC737F1-C7A5-4376-A066-2A32D752A2FF}</UniqueIdentifier>
      <Extensions>cpp;c;cc;cxx;def;odl;idl;hpj;bat;asm;asmx</Extensions>
    </Filter>
    <Filter Include="Header Files">
      <UniqueIdentifier>{93995380-89BD-4b04-88EB-625FBE52EBFB}</UniqueIdentifier>
      <Extensions>h;hh;hpp;hxx;hm;inl;inc;xsd</Extensions>
    </Filter>
  </ItemGroup>
  <ItemGroup>
    <ClInclude Include="pch.h">
      <Filter>Header Files</Filter>
    </ClInclude>
  </ItemGroup>
  <ItemGroup>
    <ClCompile Include="Main.cpp">
      <Filter>Source Files</Filter>
    </ClCompile>
    <ClCompile Include="pch.cpp">
      <Filter>Source Files</Filter>
    </ClCompile>
  </ItemGroup>
  <ItemGroup>
    <Manifest Include="..\$Name\settings.manifest" />
  </ItemGroup>
</Project>
"@
Write-TextFileUtf8 -Path (Join-Path $editorDir "${Name}_Editor.vcxproj.filters") -Content $editorFilters -WithBom $true

# Write 4-project Visual Studio Solution matching Dual's exact layout
$slnContent = @"

Microsoft Visual Studio Solution File, Format Version 12.00
# Visual Studio Version 18
VisualStudioVersion = 18.7.12002.237
MinimumVisualStudioVersion = 10.0.40219.1
Project("{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}") = "$Name", "$Name\$Name.vcxproj", "$gameGuid"
EndProject
Project("{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}") = "HEIN_Engine", "$slnEnginePath", "$engineGuid"
EndProject
Project("{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}") = "${Name}_Editor", "${Name}_Editor\${Name}_Editor.vcxproj", "$editorGuid"
EndProject
Project("{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}") = "${Name}_Gameplay", "${Name}_Gameplay\${Name}_Gameplay.vcxproj", "$gameplayGuid"
EndProject
Global
	GlobalSection(SolutionConfigurationPlatforms) = preSolution
		Debug|x64 = Debug|x64
		Release|x64 = Release|x64
		Shipping|x64 = Shipping|x64
	EndGlobalSection
	GlobalSection(ProjectConfigurationPlatforms) = postSolution
		$gameGuid.Debug|x64.ActiveCfg = Debug|x64
		$gameGuid.Debug|x64.Build.0 = Debug|x64
		$gameGuid.Release|x64.ActiveCfg = Release|x64
		$gameGuid.Release|x64.Build.0 = Release|x64
		$gameGuid.Shipping|x64.ActiveCfg = Shipping|x64
		$gameGuid.Shipping|x64.Build.0 = Shipping|x64
		$engineGuid.Debug|x64.ActiveCfg = Debug|x64
		$engineGuid.Debug|x64.Build.0 = Debug|x64
		$engineGuid.Release|x64.ActiveCfg = Release|x64
		$engineGuid.Release|x64.Build.0 = Release|x64
		$engineGuid.Shipping|x64.ActiveCfg = Shipping|x64
		$engineGuid.Shipping|x64.Build.0 = Shipping|x64
		$editorGuid.Debug|x64.ActiveCfg = Debug|x64
		$editorGuid.Debug|x64.Build.0 = Debug|x64
		$editorGuid.Release|x64.ActiveCfg = Release|x64
		$editorGuid.Release|x64.Build.0 = Release|x64
		$editorGuid.Shipping|x64.ActiveCfg = Release|x64
		$gameplayGuid.Debug|x64.ActiveCfg = Debug|x64
		$gameplayGuid.Debug|x64.Build.0 = Debug|x64
		$gameplayGuid.Release|x64.ActiveCfg = Release|x64
		$gameplayGuid.Release|x64.Build.0 = Release|x64
		$gameplayGuid.Shipping|x64.ActiveCfg = Shipping|x64
		$gameplayGuid.Shipping|x64.Build.0 = Shipping|x64
	EndGlobalSection
	GlobalSection(SolutionProperties) = preSolution
		HideSolutionNode = FALSE
	EndGlobalSection
	GlobalSection(ExtensibilityGlobals) = postSolution
		SolutionGuid = $solutionGuid
	EndGlobalSection
EndGlobal
"@
Write-TextFileUtf8 -Path (Join-Path $OutputDir "$Name.sln") -Content $slnContent -WithBom $true

Write-Host "[HEIN] Workspace ready: $OutputDir\$Name.sln"
if (-not (Test-Path (Join-Path $OutputDir "packages\$pkgTargetRel")) -and -not $localPackagesRootRel)
{
    Write-Warning "DirectXTK NuGet package was not found locally. Open $Name.sln in Visual Studio and run Restore NuGet Packages before building."
}
