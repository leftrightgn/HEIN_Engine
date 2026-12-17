#include "pch.h"
#include "UIComponent.h"
#include "Assets/AssetRegistry.h"
#include "Common/StringUtils.h"
#include "Components/HudVisibility.h"
#include "Components/SoundComponent.h"
#include "Components/StaticModelComponent.h"
#include "Components/TransformComponent.h"
#include "DebugingTools/EditorUtils.h"
#include "Effect/ReadData.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Framework/Game.h"
#include "Scene/SceneManager.h"
#include "Camera/CameraController.h"
#include "Mouse.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <d3dcompiler.h>
#include <filesystem>

#if HEIN_WITH_EDITOR
#include "DebugingTools/DebugUIManager.h"
#include "ImGui/imgui.h"
#include "ImGui/ImGuizmo.h"
#endif

namespace HEIN
{
	struct CB_UIGauge
	{
		DirectX::SimpleMath::Vector4 fillColor;
		DirectX::SimpleMath::Vector4 trailColor;
		DirectX::SimpleMath::Vector4 bgColor;
		DirectX::SimpleMath::Vector4 borderColor;
		float fillRatio;
		float trailRatio;
		float fillStart;
		float fillEnd;
		DirectX::SimpleMath::Vector2 barSizePixels;
		float fillRightToLeft;
		float hasFillTexture;
		float hasBgTexture;
		float clipTexture;
		float fillTexMatchesFrame;
		float useProceduralFrame;
		float bevelIntensity;
		float meniscusGlow;
		float padding0;
		float padding1;
	};

	static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_uiWhiteTex;
	static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_uiGlowBeamTex;
	static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_uiPlaceholderCrest;
	static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_uiPlaceholderDiamond;
	static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_uiPlaceholderRing;
	static Microsoft::WRL::ComPtr<ID3D11PixelShader> s_uiGaugePS;
	static Microsoft::WRL::ComPtr<ID3D11Buffer> s_uiGaugeCB;
	static Microsoft::WRL::ComPtr<ID3D11SamplerState> s_uiGaugeSampler;
	static ID3D11Device* s_uiSharedDevice = nullptr;
	static std::unordered_map<std::wstring, std::shared_ptr<DirectX::SpriteFont>> s_uiFontCache;
	static std::vector<std::wstring> s_uiDiscoveredFonts;
	static D3D11_VIEWPORT s_activeUIViewport = {};
	static bool s_uiCleanupRegistered = false;

	static DirectX::Keyboard::Keys MapSerializedImGuiKeyToDXKey(int key)
	{
		// Matches Dear ImGui NamedKey integer values so serialized SubmitKeys work in Shipping builds without ImGui.
		constexpr int kImGuiTab = 512;
		constexpr int kImGuiLeftArrow = 513;
		constexpr int kImGuiRightArrow = 514;
		constexpr int kImGuiUpArrow = 515;
		constexpr int kImGuiDownArrow = 516;
		constexpr int kImGuiPageUp = 517;
		constexpr int kImGuiPageDown = 518;
		constexpr int kImGuiHome = 519;
		constexpr int kImGuiEnd = 520;
		constexpr int kImGuiInsert = 521;
		constexpr int kImGuiDelete = 522;
		constexpr int kImGuiBackspace = 523;
		constexpr int kImGuiSpace = 524;
		constexpr int kImGuiEnter = 525;
		constexpr int kImGuiEscape = 526;
		constexpr int kImGuiDigit0 = 536;
		constexpr int kImGuiDigit9 = 545;
		constexpr int kImGuiKeyA = 546;
		constexpr int kImGuiKeyZ = 571;
		constexpr int kImGuiF1 = 572;
		constexpr int kImGuiF12 = 583;
		constexpr int kImGuiKeypadEnter = 627;

		if (key >= kImGuiDigit0 && key <= kImGuiDigit9)
		{
			return static_cast<DirectX::Keyboard::Keys>(static_cast<int>(DirectX::Keyboard::Keys::D0) + (key - kImGuiDigit0));
		}
		if (key >= kImGuiKeyA && key <= kImGuiKeyZ)
		{
			return static_cast<DirectX::Keyboard::Keys>(static_cast<int>(DirectX::Keyboard::Keys::A) + (key - kImGuiKeyA));
		}
		if (key >= kImGuiF1 && key <= kImGuiF12)
		{
			return static_cast<DirectX::Keyboard::Keys>(static_cast<int>(DirectX::Keyboard::Keys::F1) + (key - kImGuiF1));
		}
		switch (key)
		{
		case kImGuiTab: return DirectX::Keyboard::Keys::Tab;
		case kImGuiLeftArrow: return DirectX::Keyboard::Keys::Left;
		case kImGuiRightArrow: return DirectX::Keyboard::Keys::Right;
		case kImGuiUpArrow: return DirectX::Keyboard::Keys::Up;
		case kImGuiDownArrow: return DirectX::Keyboard::Keys::Down;
		case kImGuiPageUp: return DirectX::Keyboard::Keys::PageUp;
		case kImGuiPageDown: return DirectX::Keyboard::Keys::PageDown;
		case kImGuiHome: return DirectX::Keyboard::Keys::Home;
		case kImGuiEnd: return DirectX::Keyboard::Keys::End;
		case kImGuiInsert: return DirectX::Keyboard::Keys::Insert;
		case kImGuiDelete: return DirectX::Keyboard::Keys::Delete;
		case kImGuiBackspace: return DirectX::Keyboard::Keys::Back;
		case kImGuiSpace: return DirectX::Keyboard::Keys::Space;
		case kImGuiEnter:
		case kImGuiKeypadEnter: return DirectX::Keyboard::Keys::Enter;
		case kImGuiEscape: return DirectX::Keyboard::Keys::Escape;
		default: return DirectX::Keyboard::Keys::None;
		}
	}

	static void EnsureUICleanupRegistered()
	{
		if (!s_uiCleanupRegistered)
		{
			s_uiCleanupRegistered = true;
			Game::RegisterDeviceCleanupCallback([]()
			{
				UIComponent::ReleaseStaticGPUResources();
			});
		}
	}

	static float UIDistToSegment(float px, float py, float ax, float ay, float bx, float by)
	{
		const float vx = bx - ax;
		const float vy = by - ay;
		const float wx = px - ax;
		const float wy = py - ay;
		const float vv = vx * vx + vy * vy;
		const float t = (vv > 1e-5f) ? std::clamp((wx * vx + wy * vy) / vv, 0.0f, 1.0f) : 0.0f;
		const float dx = px - (ax + t * vx);
		const float dy = py - (ay + t * vy);
		return std::sqrt(dx * dx + dy * dy);
	}

	static ID3D11ShaderResourceView* GetOrCreateUIWhiteTex(ID3D11Device* device)
	{
		if (!device) return nullptr;
		EnsureUICleanupRegistered();
		if (s_uiSharedDevice != device)
		{
			UIComponent::ReleaseStaticGPUResources();
			s_uiSharedDevice = device;
		}
		if (s_uiWhiteTex) return s_uiWhiteTex.Get();

		const uint32_t pixel = 0xFFFFFFFFu;
		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width = 1;
		desc.Height = 1;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SUBRESOURCE_DATA initData = {};
		initData.pSysMem = &pixel;
		initData.SysMemPitch = sizeof(uint32_t);

		Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
		if (FAILED(device->CreateTexture2D(&desc, &initData, tex.GetAddressOf()))) return nullptr;
		if (FAILED(device->CreateShaderResourceView(tex.Get(), nullptr, s_uiWhiteTex.GetAddressOf()))) return nullptr;
		return s_uiWhiteTex.Get();
	}

	// Generates a soft horizontal radial glow beam texture used by ornamental hover buttons.
	static ID3D11ShaderResourceView* GetOrCreateUIGlowBeamTex(ID3D11Device* device)
	{
		if (!device) return nullptr;
		EnsureUICleanupRegistered();
		if (s_uiSharedDevice != device)
		{
			UIComponent::ReleaseStaticGPUResources();
			s_uiSharedDevice = device;
		}
		if (s_uiGlowBeamTex) return s_uiGlowBeamTex.Get();

		constexpr UINT texW = 512;
		constexpr UINT texH = 64;
		std::vector<uint32_t> pixels(texW * texH);
		for (UINT y = 0; y < texH; ++y)
		{
			const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(texH) * 2.0f - 1.0f;
			const float cosV = std::max(0.0f, std::cos(v * 1.57079632679f));
			const float vWeight = std::pow(cosV, 2.2f);
			for (UINT x = 0; x < texW; ++x)
			{
				const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(texW) * 2.0f - 1.0f;
				const float cosU = std::max(0.0f, std::cos(u * 1.57079632679f));
				const float uWeight = std::pow(cosU, 1.6f);
				const float alpha = std::clamp(uWeight * vWeight, 0.0f, 1.0f);
				const uint32_t aByte = static_cast<uint32_t>(alpha * 255.0f);
				pixels[y * texW + x] = (aByte << 24) | 0x00FFFFFFu;
			}
		}

		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width = texW;
		desc.Height = texH;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SUBRESOURCE_DATA initData = {};
		initData.pSysMem = pixels.data();
		initData.SysMemPitch = texW * sizeof(uint32_t);

		Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
		if (FAILED(device->CreateTexture2D(&desc, &initData, tex.GetAddressOf()))) return nullptr;
		if (FAILED(device->CreateShaderResourceView(tex.Get(), nullptr, s_uiGlowBeamTex.GetAddressOf()))) return nullptr;
		return s_uiGlowBeamTex.Get();
	}

	// Builds a crisp procedural icon texture when an IconSlot has no custom texture assigned yet.
	static ID3D11ShaderResourceView* GetOrCreateUIPlaceholderIcon(ID3D11Device* device, int style)
	{
		if (!device) return nullptr;
		EnsureUICleanupRegistered();

		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& slot =
			(style == 1) ? s_uiPlaceholderDiamond : ((style == 2) ? s_uiPlaceholderRing : s_uiPlaceholderCrest);
		if (slot) return slot.Get();

		constexpr int kSize = 64;
		std::vector<uint32_t> pixels(kSize * kSize, 0u);
		for (int py = 0; py < kSize; ++py)
		{
			for (int px = 0; px < kSize; ++px)
			{
				const float u = (static_cast<float>(px) + 0.5f) / static_cast<float>(kSize) * 2.0f - 1.0f;
				const float v = (static_cast<float>(py) + 0.5f) / static_cast<float>(kSize) * 2.0f - 1.0f;
				float alpha = 0.0f;

				if (style == 1)
				{
					const float manhattan = std::abs(u) + std::abs(v);
					if (manhattan < 0.72f && manhattan > 0.58f) alpha = 0.96f;
					if (manhattan < 0.34f) alpha = std::max(alpha, 0.90f);
				}
				else if (style == 2)
				{
					const float r = std::sqrt(u * u + v * v);
					if (std::abs(r - 0.68f) < 0.08f) alpha = 0.96f;
					if (r < 0.22f) alpha = std::max(alpha, 0.92f);
				}
				else
				{
					const float dNodeA = std::sqrt((u + 0.44f) * (u + 0.44f) + (v - 0.40f) * (v - 0.40f));
					const float dNodeB = std::sqrt((u - 0.44f) * (u - 0.44f) + (v + 0.40f) * (v + 0.40f));
					const float dBeam = UIDistToSegment(u, v, -0.34f, 0.30f, 0.32f, -0.28f);
					const float dHead1 = UIDistToSegment(u, v, 0.34f, -0.30f, 0.06f, -0.30f);
					const float dHead2 = UIDistToSegment(u, v, 0.34f, -0.30f, 0.34f, -0.02f);
					const float dRing = std::abs(std::sqrt(u * u + v * v) - 0.78f);

					if (dNodeA < 0.16f || (dNodeA < 0.24f && dNodeA > 0.18f)) alpha = std::max(alpha, 0.92f);
					if (dNodeB < 0.19f || (dNodeB < 0.27f && dNodeB > 0.21f)) alpha = std::max(alpha, 1.00f);
					if (dBeam < 0.055f || dHead1 < 0.052f || dHead2 < 0.052f) alpha = std::max(alpha, 1.00f);
					if (dRing < 0.035f) alpha = std::max(alpha, 0.55f);
					if (dBeam < 0.13f) alpha = std::max(alpha, 0.32f * (1.0f - dBeam / 0.13f));
				}

				const uint32_t aByte = static_cast<uint32_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
				pixels[py * kSize + px] = (aByte << 24) | 0x00FFFFFFu;
			}
		}

		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width = kSize;
		desc.Height = kSize;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SUBRESOURCE_DATA initData = {};
		initData.pSysMem = pixels.data();
		initData.SysMemPitch = kSize * sizeof(uint32_t);

		Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
		if (FAILED(device->CreateTexture2D(&desc, &initData, tex.GetAddressOf()))) return nullptr;
		if (FAILED(device->CreateShaderResourceView(tex.Get(), nullptr, slot.GetAddressOf()))) return nullptr;
		return slot.Get();
	}

	static nlohmann::json Vec2ToJson(const DirectX::SimpleMath::Vector2& v)
	{
		return nlohmann::json::array({ v.x, v.y });
	}

	static DirectX::SimpleMath::Vector2 JsonToVec2(const nlohmann::json& j, const DirectX::SimpleMath::Vector2& fallback)
	{
		if (j.is_array() && j.size() >= 2) return { j[0].get<float>(), j[1].get<float>() };
		return fallback;
	}

	static nlohmann::json Vec3ToJson(const DirectX::SimpleMath::Vector3& v)
	{
		return nlohmann::json::array({ v.x, v.y, v.z });
	}

	static DirectX::SimpleMath::Vector3 JsonToVec3(const nlohmann::json& j, const DirectX::SimpleMath::Vector3& fallback)
	{
		if (j.is_array() && j.size() >= 3) return { j[0].get<float>(), j[1].get<float>(), j[2].get<float>() };
		return fallback;
	}

	static nlohmann::json Vec4ToJson(const DirectX::SimpleMath::Vector4& v)
	{
		return nlohmann::json::array({ v.x, v.y, v.z, v.w });
	}

	static DirectX::SimpleMath::Vector4 JsonToVec4(const nlohmann::json& j, const DirectX::SimpleMath::Vector4& fallback)
	{
		if (j.is_array() && j.size() >= 4) return { j[0].get<float>(), j[1].get<float>(), j[2].get<float>(), j[3].get<float>() };
		return fallback;
	}

	static const char* WidgetTypeToName(UIWidgetType type)
	{
		switch (type)
		{
		case UIWidgetType::Button:   return "Button";
		case UIWidgetType::Image:    return "Image";
		case UIWidgetType::Text:     return "Text";
		case UIWidgetType::Gauge:    return "Gauge";
		case UIWidgetType::IconSlot: return "IconSlot";
		default:                     return "Image";
		}
	}

	static UIWidgetType NameToWidgetType(const std::string& name)
	{
		if (name == "Button") return UIWidgetType::Button;
		if (name == "Text") return UIWidgetType::Text;
		if (name == "Gauge") return UIWidgetType::Gauge;
		if (name == "IconSlot") return UIWidgetType::IconSlot;
		return UIWidgetType::Image;
	}

	// -------------------------------------------------------------------------
	// UIBindingRegistry
	// -------------------------------------------------------------------------
	std::unordered_map<std::string, UIBindingRegistry::RangeProvider>& UIBindingRegistry::GetRegistry()
	{
		static std::unordered_map<std::string, RangeProvider> s_registry;
		return s_registry;
	}

	std::unordered_map<std::string, UIBindingRegistry::SlotProvider>& UIBindingRegistry::GetSlotRegistry()
	{
		static std::unordered_map<std::string, SlotProvider> s_slotRegistry;
		return s_slotRegistry;
	}

	void UIBindingRegistry::RegisterRangeProvider(const std::string& key, RangeProvider provider)
	{
		if (key.empty() || !provider) return;
		GetRegistry()[key] = std::move(provider);
	}

	bool UIBindingRegistry::QueryRange(const std::string& key, Actor* owner, float& outCurrent, float& outMax)
	{
		if (key.empty() || !owner) return false;
		auto& reg = GetRegistry();
		auto it = reg.find(key);
		if (it != reg.end() && it->second)
		{
			return it->second(owner, outCurrent, outMax);
		}
		return false;
	}

	std::vector<std::string> UIBindingRegistry::GetRegisteredKeys()
	{
		std::vector<std::string> keys;
		const auto& reg = GetRegistry();
		keys.reserve(reg.size());
		for (const auto& pair : reg)
		{
			keys.push_back(pair.first);
		}
		std::sort(keys.begin(), keys.end());
		return keys;
	}

	void UIBindingRegistry::RegisterSlotProvider(const std::string& key, SlotProvider provider)
	{
		if (key.empty() || !provider) return;
		GetSlotRegistry()[key] = std::move(provider);
	}

	bool UIBindingRegistry::QuerySlot(const std::string& key, Actor* owner, const std::string& arg, UISlotBindingState& outState)
	{
		if (key.empty() || !owner) return false;
		auto& reg = GetSlotRegistry();
		auto it = reg.find(key);
		if (it != reg.end() && it->second)
		{
			return it->second(owner, arg, outState);
		}
		return false;
	}

	std::vector<std::string> UIBindingRegistry::GetRegisteredSlotKeys()
	{
		std::vector<std::string> keys;
		const auto& reg = GetSlotRegistry();
		keys.reserve(reg.size());
		for (const auto& pair : reg)
		{
			keys.push_back(pair.first);
		}
		std::sort(keys.begin(), keys.end());
		return keys;
	}

	void UIBindingRegistry::ClearAll()
	{
		GetRegistry().clear();
		GetSlotRegistry().clear();
	}

	static void GetUITextureDimensions(ID3D11ShaderResourceView* srv, UINT& outWidth, UINT& outHeight)
	{
		outWidth = 0;
		outHeight = 0;
		if (!srv) return;
		Microsoft::WRL::ComPtr<ID3D11Resource> res;
		srv->GetResource(res.GetAddressOf());
		if (!res) return;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> tex2D;
		if (SUCCEEDED(res.As(&tex2D)) && tex2D)
		{
			D3D11_TEXTURE2D_DESC desc;
			tex2D->GetDesc(&desc);
			outWidth = desc.Width;
			outHeight = desc.Height;
		}
	}

	static bool EnsureUIGaugeShader(ID3D11Device* device)
	{
		if (!device) return false;
		EnsureUICleanupRegistered();
		if (s_uiSharedDevice != device)
		{
			UIComponent::ReleaseStaticGPUResources();
			s_uiSharedDevice = device;
		}
		if (!s_uiGaugePS)
		{
			std::vector<uint8_t> psData;
			bool loadedCso = false;
			try
			{
				psData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"GaugeUI_PS.cso").c_str());
				loadedCso = !psData.empty();
			}
			catch (...)
			{
				loadedCso = false;
			}
			if (loadedCso)
			{
				device->CreatePixelShader(psData.data(), psData.size(), nullptr, s_uiGaugePS.ReleaseAndGetAddressOf());
			}
			else
			{
				Microsoft::WRL::ComPtr<ID3DBlob> psBlob;
				Microsoft::WRL::ComPtr<ID3DBlob> errBlob;
				HRESULT hr = D3DCompileFromFile(L"../External/Engine/Shaders/GaugeUI_PS.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, psBlob.GetAddressOf(), errBlob.GetAddressOf());
				if (FAILED(hr))
				{
					hr = D3DCompileFromFile(L"External/Engine/Shaders/GaugeUI_PS.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, psBlob.GetAddressOf(), errBlob.GetAddressOf());
				}
				if (SUCCEEDED(hr) && psBlob)
				{
					device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, s_uiGaugePS.ReleaseAndGetAddressOf());
				}
			}
		}
		if (!s_uiGaugeCB)
		{
			D3D11_BUFFER_DESC cbDesc = {};
			cbDesc.Usage = D3D11_USAGE_DYNAMIC;
			cbDesc.ByteWidth = sizeof(CB_UIGauge);
			cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			device->CreateBuffer(&cbDesc, nullptr, s_uiGaugeCB.ReleaseAndGetAddressOf());
		}
		if (!s_uiGaugeSampler)
		{
			D3D11_SAMPLER_DESC sampDesc = {};
			sampDesc.Filter = D3D11_FILTER_ANISOTROPIC;
			sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
			sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
			sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sampDesc.MaxAnisotropy = 16;
			sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
			sampDesc.MinLOD = 0.0f;
			sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
			device->CreateSamplerState(&sampDesc, s_uiGaugeSampler.ReleaseAndGetAddressOf());
		}
		return (s_uiGaugePS != nullptr && s_uiGaugeCB != nullptr && s_uiGaugeSampler != nullptr);
	}

	// -------------------------------------------------------------------------
	// UIComponent Static Engine UI Services
	// -------------------------------------------------------------------------
	void UIComponent::ReleaseStaticGPUResources()
	{
		s_uiWhiteTex.Reset();
		s_uiGlowBeamTex.Reset();
		s_uiPlaceholderCrest.Reset();
		s_uiPlaceholderDiamond.Reset();
		s_uiPlaceholderRing.Reset();
		s_uiGaugePS.Reset();
		s_uiGaugeCB.Reset();
		s_uiGaugeSampler.Reset();
		s_uiFontCache.clear();
		s_uiSharedDevice = nullptr;
	}

	void UIComponent::SetActiveUIViewport(const D3D11_VIEWPORT& vp)
	{
		s_activeUIViewport = vp;
	}

	D3D11_VIEWPORT UIComponent::GetActiveUIViewport()
	{
		return s_activeUIViewport;
	}

	bool UIComponent::DoesFontExist(const std::wstring& path)
	{
		return EditorUtils::DoesFontFileExistOnDisk(path);
	}

	void UIComponent::RefreshDiscoveredFonts()
	{
		s_uiDiscoveredFonts.clear();
		for (auto it = s_uiFontCache.begin(); it != s_uiFontCache.end();)
		{
			if (!DoesFontExist(it->first)) it = s_uiFontCache.erase(it);
			else ++it;
		}
		if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
		{
			for (const AssetMetadata* meta : registry->GetAssetsByType(AssetType::Font))
			{
				if (!meta) continue;
				const std::wstring relPath = StringUtils::ToWString(meta->virtualPath);
				if (std::find(s_uiDiscoveredFonts.begin(), s_uiDiscoveredFonts.end(), relPath) == s_uiDiscoveredFonts.end())
				{
					s_uiDiscoveredFonts.push_back(relPath);
				}
			}
			return;
		}
		const std::string fallbackDir = AssetRegistry::ResolvePath("Resources/Font");
		std::error_code ec;
		if (std::filesystem::exists(fallbackDir, ec) && std::filesystem::is_directory(fallbackDir, ec))
		{
			for (const auto& entry : std::filesystem::directory_iterator(fallbackDir, ec))
			{
				if (entry.is_regular_file(ec) && entry.path().extension() == ".spritefont")
				{
					const std::wstring relPath = L"Resources/Font/" + entry.path().filename().wstring();
					if (std::find(s_uiDiscoveredFonts.begin(), s_uiDiscoveredFonts.end(), relPath) == s_uiDiscoveredFonts.end())
					{
						s_uiDiscoveredFonts.push_back(relPath);
					}
				}
			}
		}
	}

	std::vector<std::wstring> UIComponent::GetDiscoveredFontPaths()
	{
		RefreshDiscoveredFonts();
		return s_uiDiscoveredFonts;
	}

	void UIComponent::RegisterDiscoveredFont(const std::wstring& path)
	{
		if (path.empty() || !DoesFontExist(path)) return;
		if (std::find(s_uiDiscoveredFonts.begin(), s_uiDiscoveredFonts.end(), path) == s_uiDiscoveredFonts.end())
		{
			s_uiDiscoveredFonts.push_back(path);
		}
	}

	std::shared_ptr<DirectX::SpriteFont> UIComponent::GetOrCreateFont(ID3D11Device* device, const std::wstring& path)
	{
		if (!device || path.empty()) return nullptr;
		EnsureUICleanupRegistered();
		if (s_uiSharedDevice != device)
		{
			ReleaseStaticGPUResources();
			s_uiSharedDevice = device;
		}
		if (!DoesFontExist(path))
		{
			s_uiFontCache.erase(path);
			return nullptr;
		}
		auto it = s_uiFontCache.find(path);
		if (it != s_uiFontCache.end() && it->second) return it->second;

		const std::filesystem::path p(path);
		const std::wstring filename = p.filename().wstring();
		const std::vector<std::wstring> candidates = {
			AssetRegistry::ResolvePathW(path),
			AssetRegistry::ResolvePathW(L"Resources/Font/" + filename),
			path
		};
		for (const auto& candidate : candidates)
		{
			try
			{
				if (std::filesystem::exists(candidate) && std::filesystem::is_regular_file(candidate))
				{
					auto font = std::make_shared<DirectX::SpriteFont>(device, candidate.c_str());
					if (font)
					{
						font->SetDefaultCharacter(L'?');
						s_uiFontCache[path] = font;
						RegisterDiscoveredFont(path);
						return font;
					}
				}
			}
			catch (...)
			{
			}
		}
		return nullptr;
	}

	Actor* UIComponent::FindActorByActionId(
		ActorManager& actorManager,
		const std::string& actionId,
		const std::wstring& legacyFallbackName)
	{
		if (!actionId.empty())
		{
			for (const auto& pair : actorManager.GetAllActors())
			{
				Actor* actor = pair.second.get();
				if (!actor) continue;
				if (const auto* ui = actor->GetComponent<UIComponent>())
				{
					if (ui->HasActionId(actionId))
					{
						return actor;
					}
				}
			}
		}
		if (!legacyFallbackName.empty())
		{
			return actorManager.GetActorByName(legacyFallbackName);
		}
		return nullptr;
	}

	// -------------------------------------------------------------------------
	// UIComponent
	// -------------------------------------------------------------------------
	UIComponent::UIComponent(Actor* owner)
		: IComponent(owner)
	{
	}

	void UIComponent::Start()
	{
		RefreshDiscoveredFonts();
	}

	ID3D11ShaderResourceView* UIComponent::ResolveTextureSRV(ID3D11Device* device, const std::string& path)
	{
		if (!device || path.empty()) return nullptr;
		if (m_cachedDevice != device)
		{
			m_cachedDevice = device;
			m_textureCache.clear();
		}
		auto it = m_textureCache.find(path);
		if (it != m_textureCache.end())
		{
			return it->second.Get();
		}
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
		TryLoadCachedTextureFile(device, StringUtils::ToWString(path), srv.GetAddressOf());
		ID3D11ShaderResourceView* raw = srv.Get();
		m_textureCache[path] = std::move(srv);
		return raw;
	}

	void UIComponent::DrawBorderRect(
		DirectX::SpriteBatch* spriteBatch,
		ID3D11ShaderResourceView* whiteTex,
		const RECT& rect,
		LONG thickness,
		const DirectX::SimpleMath::Vector4& color
	) const
	{
		if (!spriteBatch || !whiteTex || thickness <= 0) return;
		RECT topB = { rect.left, rect.top, rect.right, rect.top + thickness };
		RECT botB = { rect.left, rect.bottom - thickness, rect.right, rect.bottom };
		RECT leftB = { rect.left, rect.top, rect.left + thickness, rect.bottom };
		RECT rightB = { rect.right - thickness, rect.top, rect.right, rect.bottom };
		spriteBatch->Draw(whiteTex, topB, nullptr, color);
		spriteBatch->Draw(whiteTex, botB, nullptr, color);
		spriteBatch->Draw(whiteTex, leftB, nullptr, color);
		spriteBatch->Draw(whiteTex, rightB, nullptr, color);
	}

	bool UIComponent::ComputeElementScreenRect(
		const UIElement& elem,
		const GameContext& gameContext,
		const D3D11_VIEWPORT& vp,
		float& outX,
		float& outY,
		float& outW,
		float& outH
	) const
	{
		const float scaleX = vp.Width / kRefWidth;
		const float scaleY = vp.Height / kRefHeight;
		outW = elem.layout.size.x * scaleX;
		outH = elem.layout.size.y * scaleY;

		if (!elem.layout.worldToScreen)
		{
			outX = vp.TopLeftX + elem.layout.position.x * scaleX;
			outY = vp.TopLeftY + elem.layout.position.y * scaleY;
			return true;
		}

		// Project owner world position + offset into 2D viewport coordinates for floating world-space bars or labels.
		if (!m_owner || !gameContext.mainCamera) return false;
		const auto* trans = m_owner->GetComponent<TransformComponent>();
		if (!trans) return false;

		const DirectX::SimpleMath::Vector3 worldPos = trans->GetPosition() + elem.layout.worldOffset;
		const DirectX::SimpleMath::Matrix view = gameContext.mainCamera->GetView();
		const float aspect = (vp.Height > 0.0f) ? (vp.Width / vp.Height) : (kRefWidth / kRefHeight);
		float fov = gameContext.mainCamera->GetFov();
		if (fov <= 0.0f) fov = DirectX::XM_PIDIV4;
		const DirectX::SimpleMath::Matrix proj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(fov, aspect, 0.1f, 5000.0f);
		const DirectX::XMVECTOR projected = DirectX::XMVector3Project(
			DirectX::XMLoadFloat3(&worldPos),
			vp.TopLeftX,
			vp.TopLeftY,
			vp.Width,
			vp.Height,
			0.0f,
			1.0f,
			proj,
			view,
			DirectX::XMMatrixIdentity()
		);
		DirectX::SimpleMath::Vector3 screenPt;
		DirectX::XMStoreFloat3(&screenPt, projected);
		if (screenPt.z < 0.0f || screenPt.z > 1.0f) return false;

		outX = screenPt.x - outW * 0.5f + elem.layout.position.x * scaleX;
		outY = screenPt.y - outH * 0.5f + elem.layout.position.y * scaleY;
		return true;
	}

	void UIComponent::Update(float deltaTime)
	{
		const float safeDt = std::clamp(deltaTime, 0.0f, 0.05f);
		m_pulseTime += safeDt;
		if (!m_isVisible)
		{
			for (UIElement& elem : m_elements)
			{
				if (auto* btn = std::get_if<UIButtonData>(&elem.data))
				{
					btn->isHovered = false;
					btn->isPressed = false;
					btn->isClicked = false;
					btn->wasMouseDown = false;
					btn->hoverProgress = 0.0f;
				}
			}
			return;
		}

		// Compute cursor position in 1280x720 virtual reference space once for all interactive Button widgets.
		const bool allowButtonInput = m_wasRenderedLastFrame;
		bool isUICapturingMouse = false;
#if HEIN_WITH_EDITOR
		isUICapturingMouse = ImGui::GetIO().WantCaptureMouse || ImGuizmo::IsOver() || ImGuizmo::IsUsing();
#endif
		float mouseX = -9999.0f;
		float mouseY = -9999.0f;
		bool hasValidMousePos = false;
#if HEIN_WITH_EDITOR
		if (ImGui::IsMousePosValid(&ImGui::GetIO().MousePos))
		{
			mouseX = ImGui::GetIO().MousePos.x;
			mouseY = ImGui::GetIO().MousePos.y;
			hasValidMousePos = true;
		}
		else
#endif
		{
			HWND hwnd = GetActiveWindow();
			if (!hwnd) hwnd = GetForegroundWindow();
			POINT pt;
			if (hwnd && GetCursorPos(&pt) && ScreenToClient(hwnd, &pt))
			{
				mouseX = static_cast<float>(pt.x);
				mouseY = static_cast<float>(pt.y);
				hasValidMousePos = true;
			}
		}

		DirectX::Mouse::State ms = {};
		try
		{
			ms = DirectX::Mouse::Get().GetState();
			if (!hasValidMousePos)
			{
				mouseX = static_cast<float>(ms.x);
				mouseY = static_cast<float>(ms.y);
			}
		}
		catch (...)
		{
		}

		const float vpX = (m_lastScaleX > 0.0001f) ? m_lastVpX : s_activeUIViewport.TopLeftX;
		const float vpY = (m_lastScaleY > 0.0001f) ? m_lastVpY : s_activeUIViewport.TopLeftY;
#if HEIN_WITH_EDITOR
		float scaleX = (m_lastScaleX > 0.0001f) ? m_lastScaleX : (s_activeUIViewport.Width > 0.0f ? s_activeUIViewport.Width / kRefWidth : (ImGui::GetIO().DisplaySize.x > 0.0f ? ImGui::GetIO().DisplaySize.x / kRefWidth : 1.0f));
		float scaleY = (m_lastScaleY > 0.0001f) ? m_lastScaleY : (s_activeUIViewport.Height > 0.0f ? s_activeUIViewport.Height / kRefHeight : (ImGui::GetIO().DisplaySize.y > 0.0f ? ImGui::GetIO().DisplaySize.y / kRefHeight : 1.0f));
#else
		float scaleX = (m_lastScaleX > 0.0001f) ? m_lastScaleX : (s_activeUIViewport.Width > 0.0f ? s_activeUIViewport.Width / kRefWidth : 1.0f);
		float scaleY = (m_lastScaleY > 0.0001f) ? m_lastScaleY : (s_activeUIViewport.Height > 0.0f ? s_activeUIViewport.Height / kRefHeight : 1.0f);
#endif
		if (scaleX <= 0.0001f) scaleX = 1.0f;
		if (scaleY <= 0.0001f) scaleY = 1.0f;

		const float mouseRefX = (mouseX - vpX) / scaleX;
		const float mouseRefY = (mouseY - vpY) / scaleY;
		const bool mouseDown = ms.leftButton ||
			((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0)
#if HEIN_WITH_EDITOR
			|| ImGui::IsMouseDown(ImGuiMouseButton_Left)
#endif
			;

		for (UIElement& elem : m_elements)
		{
			if (!elem.layout.visible)
			{
				if (auto* btn = std::get_if<UIButtonData>(&elem.data))
				{
					btn->isHovered = false;
					btn->isPressed = false;
					btn->isClicked = false;
					btn->wasMouseDown = false;
					btn->hoverProgress = 0.0f;
				}
				continue;
			}

			if (elem.type == UIWidgetType::Gauge)
			{
				auto* gauge = std::get_if<UIGaugeData>(&elem.data);
				if (!gauge) continue;

				// Auto-pull bound metric (e.g., "Health", "Stamina", "Mana") without any engine-to-gameplay dependency.
				if (!gauge->bindingKey.empty() && m_owner != nullptr)
				{
					float pulledCur = gauge->currentValue;
					float pulledMax = gauge->maxValue;
					if (UIBindingRegistry::QueryRange(gauge->bindingKey, m_owner, pulledCur, pulledMax))
					{
						gauge->maxValue = std::max(0.0001f, pulledMax);
						gauge->currentValue = std::clamp(pulledCur, 0.0f, gauge->maxValue);
					}
				}

				if (!gauge->trailInitialized)
				{
					gauge->prevValue = gauge->currentValue;
					gauge->displayValue = gauge->currentValue;
					gauge->lagValue = gauge->currentValue;
					gauge->trailInitialized = true;
				}
				else
				{
					if (gauge->currentValue < gauge->prevValue - 0.01f)
					{
						const float delta = gauge->prevValue - gauge->currentValue;
						if (gauge->lagValue <= gauge->prevValue + 0.01f)
						{
							gauge->lagTimer = gauge->lagDelay;
						}
						gauge->damageAccumulator += delta;
						gauge->damageDisplayTimer = gauge->damageDisplayDuration;
					}
					if (gauge->currentValue > gauge->lagValue)
					{
						gauge->lagValue = gauge->currentValue;
					}
					gauge->prevValue = gauge->currentValue;
				}

				const float alpha = 1.0f - std::exp(-std::max(1.0f, gauge->smoothSpeed) * safeDt);
				gauge->displayValue += (gauge->currentValue - gauge->displayValue) * alpha;
				if (gauge->lagValue < gauge->displayValue)
				{
					gauge->lagValue = gauge->displayValue;
				}
				else if (gauge->lagTimer > 0.0f)
				{
					gauge->lagTimer = std::max(0.0f, gauge->lagTimer - safeDt);
				}
				else
				{
					const float lagAlpha = 1.0f - std::exp(-std::max(1.0f, gauge->lagSpeed) * safeDt);
					const float minLinearDrain = gauge->maxValue * 0.15f * safeDt;
					const float step = std::max((gauge->lagValue - gauge->displayValue) * lagAlpha, minLinearDrain);
					gauge->lagValue = std::max(gauge->displayValue, gauge->lagValue - step);
				}

				if (gauge->damageDisplayTimer > 0.0f)
				{
					gauge->damageDisplayTimer = std::max(0.0f, gauge->damageDisplayTimer - safeDt);
					if (gauge->damageDisplayTimer <= 0.0f)
					{
						gauge->damageAccumulator = 0.0f;
					}
				}
			}
			else if (elem.type == UIWidgetType::IconSlot)
			{
				auto* icon = std::get_if<UIIconData>(&elem.data);
				if (!icon) continue;

				// Auto-pull bound gameplay action/ability slot state without coupling HEIN_Engine to gameplay headers.
				if (!icon->bindingKey.empty() && m_owner != nullptr)
				{
					UISlotBindingState pulled;
					if (UIBindingRegistry::QuerySlot(icon->bindingKey, m_owner, icon->bindingArg, pulled))
					{
						icon->hasBoundEntry = pulled.hasEntry;
						icon->runtimeIconTexPath = pulled.iconTexPath;
						icon->runtimeKeyHint = pulled.keyHint;
						icon->statusLabel = pulled.statusLabel;
						icon->cooldownRemaining = std::max(0.0f, pulled.cooldownRemaining);
						icon->cooldownMax = std::max(0.05f, pulled.cooldownMax);
						icon->progressBarRatio = std::clamp(pulled.progressBarRatio, 0.0f, 1.0f);
						icon->isReady = pulled.isReady;
						icon->isActive = pulled.isActive;
						icon->isAlerting = pulled.isAlerting;
						icon->isDanger = pulled.isDanger;
						icon->hasRuntimeAccent = pulled.overrideAccentColor;
						icon->runtimeAccentColor = pulled.accentColor;
					}
					else
					{
						icon->hasBoundEntry = false;
						icon->runtimeIconTexPath.clear();
						icon->runtimeKeyHint.clear();
						icon->hasRuntimeAccent = false;
					}
				}
			}
			else if (elem.type == UIWidgetType::Button)
			{
				auto* btn = std::get_if<UIButtonData>(&elem.data);
				if (!btn) continue;

				// Reset click edge every frame so clicks never stick across frames.
				btn->isClicked = false;
				if (!allowButtonInput)
				{
					btn->isHovered = false;
					btn->isPressed = false;
					btn->wasMouseDown = false;
					btn->hoverProgress = 0.0f;
					continue;
				}

				// Optional keyboard submit shortcuts configured per button; evaluated via DirectX::Keyboard in all builds.
				GameContext* ownerCtx = m_owner ? m_owner->GetGameContext() : nullptr;
				for (int key : btn->submitKeys)
				{
					const DirectX::Keyboard::Keys dxKey = MapSerializedImGuiKeyToDXKey(key);
					if (dxKey != DirectX::Keyboard::Keys::None && ownerCtx)
					{
						if (ownerCtx->keyboardTracker.IsKeyPressed(dxKey))
						{
							btn->isClicked = true;
							break;
						}
					}
#if HEIN_WITH_EDITOR
					else if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(key), false))
					{
						btn->isClicked = true;
						break;
					}
#endif
				}
				const bool wasHovered = btn->isHovered;
				if (isUICapturingMouse)
				{
					btn->wasMouseDown = false;
					btn->isHovered = false;
					btn->isPressed = false;
				}
				else
				{
					const bool inside = (!elem.layout.worldToScreen) &&
						mouseRefX >= elem.layout.position.x &&
						mouseRefX <= elem.layout.position.x + elem.layout.size.x &&
						mouseRefY >= elem.layout.position.y &&
						mouseRefY <= elem.layout.position.y + elem.layout.size.y;

					btn->isHovered = inside;
					btn->isPressed = inside && mouseDown;
					if (inside && !mouseDown && btn->wasMouseDown)
					{
						btn->isClicked = true;
					}
#if HEIN_WITH_EDITOR
					if (inside && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
					{
						btn->isClicked = true;
					}
#endif
					btn->wasMouseDown = mouseDown;
				}

				// Dispatch rising-edge hover and click sound cues via the owning Actor's SoundComponent.
				if (m_owner != nullptr)
				{
					if (auto* sound = m_owner->GetComponent<SoundComponent>())
					{
						if (btn->isClicked && !btn->clickSoundCue.empty())
						{
							sound->PlayCueOrFallbackPath(btn->clickSoundCue, AudioBus::UISFX, 1.0f);
						}
						else if (btn->isHovered && !wasHovered && !btn->hoverSoundCue.empty())
						{
							sound->PlayCueOrFallbackPath(btn->hoverSoundCue, AudioBus::UISFX, 1.0f);
						}
					}
				}

				// Execute built-in engine button actions automatically in Play Mode when configured on the widget.
				if (btn->isClicked && btn->actionType != UIButtonActionType::None)
				{
					if (GameContext* ctx = GetGameContext())
					{
						if (!ctx->isEditorMode)
						{
							if (btn->actionType == UIButtonActionType::LoadScene)
							{
								if (ctx->sceneManager && !btn->actionTarget.empty())
								{
									ctx->sceneManager->LoadScene(btn->actionTarget);
								}
							}
							else if (btn->actionType == UIButtonActionType::ReloadScene)
							{
								if (ctx->sceneManager)
								{
									const std::string curScene = ctx->sceneManager->GetCurrentSceneName();
									if (!curScene.empty())
									{
										ctx->sceneManager->LoadScene(curScene);
									}
								}
							}
							else if (btn->actionType == UIButtonActionType::QuitGame)
							{
								if (ctx->isEditorApplication)
								{
									ctx->requestStopPlay = true;
								}
								else
								{
									PostQuitMessage(0);
								}
							}
						}
					}
				}

				const float targetProgress = (btn->isHovered || btn->isPressed) ? 1.0f : 0.0f;
				btn->hoverProgress += (targetProgress - btn->hoverProgress) * std::min(1.0f, 12.0f * safeDt);
			}
		}
	}

	void UIComponent::Draw2D(GameContext& gameContext)
	{
		if (!m_isVisible || !gameContext.showUI || gameContext.isSceneViewPass)
		{
			m_wasRenderedLastFrame = false;
			return;
		}
		const bool isEditingThis =
#if HEIN_WITH_EDITOR
			(gameContext.isEditorMode && g_ActiveGizmoTarget == this);
#else
			false;
#endif
		if (!isEditingThis && !ShouldRenderActorHUD(m_owner, m_hudVisibilityMode, gameContext))
		{
			m_wasRenderedLastFrame = false;
			return;
		}

		// Optional proximity range activation (e.g., boss / enemy HUD bars shown only within activation radius).
		if (m_useRangeActivation && !gameContext.isEditorMode && m_owner != nullptr)
		{
			Actor* viewerActor = nullptr;
			if (gameContext.actorManager)
			{
				const ActorID targetID = (m_rangeTargetActorID != INVALID_ACTOR_ID)
					? static_cast<ActorID>(m_rangeTargetActorID)
					: static_cast<ActorID>(gameContext.activeViewerActorID);
				if (targetID != INVALID_ACTOR_ID)
				{
					viewerActor = gameContext.actorManager->GetActor(targetID);
				}
			}
			DirectX::SimpleMath::Vector3 viewerPos = DirectX::SimpleMath::Vector3::Zero;
			bool hasViewerPos = false;
			if (viewerActor)
			{
				if (auto* vt = viewerActor->GetComponent<TransformComponent>())
				{
					viewerPos = vt->GetWorldMatrix().Translation();
					hasViewerPos = true;
				}
			}
			else if (gameContext.mainCamera)
			{
				viewerPos = gameContext.mainCamera->GetPosition();
				hasViewerPos = true;
			}
			if (hasViewerPos)
			{
				Actor* targetActor = m_owner;
				if (m_owner->GetParentID() != INVALID_ACTOR_ID && gameContext.actorManager)
				{
					if (Actor* parent = gameContext.actorManager->GetActor(m_owner->GetParentID()))
					{
						targetActor = parent;
					}
				}
				if (auto* tt = targetActor->GetComponent<TransformComponent>())
				{
					const float dist = DirectX::SimpleMath::Vector3::Distance(viewerPos, tt->GetWorldMatrix().Translation());
					if (m_isInRange)
					{
						if (dist > m_deactivationRange) m_isInRange = false;
					}
					else
					{
						if (dist < m_activationRange) m_isInRange = true;
					}
				}
			}
			else
			{
				m_isInRange = false;
			}
			if (!m_isInRange)
			{
				m_wasRenderedLastFrame = false;
				return;
			}
		}

		m_wasRenderedLastFrame = true;

		ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		DirectX::SpriteBatch* spriteBatch = gameContext.spriteBatch;
		if (!device || !context || !spriteBatch) return;

		ID3D11ShaderResourceView* whiteTex = GetOrCreateUIWhiteTex(device);
		if (!whiteTex) return;

		D3D11_VIEWPORT vp = {};
		if (gameContext.gameViewport.Width > 0.0f && gameContext.gameViewport.Height > 0.0f)
		{
			vp = gameContext.gameViewport;
		}
		else
		{
			UINT numVp = 1;
			context->RSGetViewports(&numVp, &vp);
			if (vp.Width <= 0.0f || vp.Height <= 0.0f)
			{
				vp = gameContext.deviceResources.GetScreenViewport();
			}
		}
		const float scaleX = vp.Width / kRefWidth;
		const float scaleY = vp.Height / kRefHeight;
		const float minScale = std::min(scaleX, scaleY);
		m_lastScaleX = scaleX;
		m_lastScaleY = scaleY;
		m_lastVpX = vp.TopLeftX;
		m_lastVpY = vp.TopLeftY;
		s_activeUIViewport = vp;

		// Draw elements in ascending zOrder without mutating the authored vector order.
		std::vector<size_t> order(m_elements.size());
		for (size_t i = 0; i < order.size(); ++i) order[i] = i;
		std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b)
		{
			return m_elements[a].layout.zOrder < m_elements[b].layout.zOrder;
		});

		context->OMSetDepthStencilState(gameContext.commonStates.DepthNone(), 0);
		spriteBatch->Begin(DirectX::SpriteSortMode_Deferred, gameContext.commonStates.NonPremultiplied());

		for (size_t idx : order)
		{
			const UIElement& elem = m_elements[idx];
			if (!elem.layout.visible) continue;
			if (!isEditingThis && !ShouldRenderActorHUD(m_owner, elem.layout.visibilityMode, gameContext)) continue;

			float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
			if (!ComputeElementScreenRect(elem, gameContext, vp, x, y, w, h)) continue;

			const RECT fullRect = {
				static_cast<LONG>(std::floor(x + 0.5f)),
				static_cast<LONG>(std::floor(y + 0.5f)),
				static_cast<LONG>(std::floor(x + w + 0.5f)),
				static_cast<LONG>(std::floor(y + h + 0.5f))
			};

			std::shared_ptr<DirectX::SpriteFont> font;
			if (!elem.layout.fontPath.empty())
			{
				font = GetOrCreateFont(device, StringUtils::ToWString(elem.layout.fontPath));
			}

			if (elem.type == UIWidgetType::Image)
			{
				const auto* img = std::get_if<UIImageData>(&elem.data);
				if (!img) continue;
				ID3D11ShaderResourceView* srv = ResolveTextureSRV(device, img->texturePath);
				if (srv || img->texturePath.empty())
				{
					spriteBatch->Draw(srv ? srv : whiteTex, fullRect, nullptr, img->tint);
				}
				if (img->borderThickness > 0.0f)
				{
					DrawBorderRect(spriteBatch, whiteTex, fullRect, std::max<LONG>(1, static_cast<LONG>(img->borderThickness * minScale)), img->borderColor);
				}
			}
			else if (elem.type == UIWidgetType::Text)
			{
				const auto* txt = std::get_if<UITextData>(&elem.data);
				if (!txt || !font || txt->text.empty()) continue;
				const std::wstring wText = StringUtils::ToWString(txt->text);
				const float fScale = std::max(0.05f, txt->fontScale * minScale);
				DirectX::SimpleMath::Vector2 drawPos(
					x + txt->textOffset.x * scaleX,
					y + txt->textOffset.y * scaleY
				);
				if (txt->centered)
				{
					const DirectX::SimpleMath::Vector2 measured = font->MeasureString(wText.c_str());
					drawPos.x = x + (w - measured.x * fScale) * 0.5f + txt->textOffset.x * scaleX;
					drawPos.y = y + (h - measured.y * fScale) * 0.5f + txt->textOffset.y * scaleY;
				}
				drawPos.x = std::floor(drawPos.x + 0.5f);
				drawPos.y = std::floor(drawPos.y + 0.5f);
				if (txt->drawShadow)
				{
					const float shadowOff = std::max(1.0f, std::floor(1.5f * minScale + 0.5f));
					font->DrawString(spriteBatch, wText.c_str(), DirectX::SimpleMath::Vector2(drawPos.x + shadowOff, drawPos.y + shadowOff), txt->shadowColor, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
				}
				font->DrawString(spriteBatch, wText.c_str(), drawPos, txt->color, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
			}
			else if (elem.type == UIWidgetType::Button)
			{
				const auto* btn = std::get_if<UIButtonData>(&elem.data);
				if (!btn) continue;
				const std::string& texPath = btn->isPressed && !btn->pressedTexPath.empty()
					? btn->pressedTexPath
					: (btn->isHovered && !btn->hoverTexPath.empty() ? btn->hoverTexPath : btn->normalTexPath);
				ID3D11ShaderResourceView* srv = ResolveTextureSRV(device, texPath);
				if (srv)
				{
					spriteBatch->Draw(srv, fullRect, nullptr, btn->tintColor);
				}
				else if (btn->drawBackgroundBox)
				{
					const DirectX::SimpleMath::Vector4 bg = btn->isPressed
						? btn->pressedBgColor
						: (btn->isHovered ? btn->hoverBgColor : btn->normalBgColor);
					spriteBatch->Draw(whiteTex, fullRect, nullptr, bg);
					if (btn->borderThickness > 0.0f)
					{
						DrawBorderRect(spriteBatch, whiteTex, fullRect, std::max<LONG>(1, static_cast<LONG>(btn->borderThickness * minScale)), btn->borderColor);
					}
				}

				const float hoverPulse = 0.88f + 0.12f * std::sin(m_pulseTime * 3.5f);

				// Optional horizontal radial glow beam behind hovered ornamental buttons.
				if (btn->useOrnamentalGlow && btn->hoverProgress > 0.001f)
				{
					if (ID3D11ShaderResourceView* flareTex = GetOrCreateUIGlowBeamTex(device))
					{
						const float beamW = w * btn->beamWidthScale;
						const float beamH = h * btn->beamHeightScale;
						const float beamX = x + (w - beamW) * 0.5f;
						const float beamY = y + (h - beamH) * 0.5f;
						const RECT flareRect = {
							static_cast<LONG>(std::floor(beamX + 0.5f)),
							static_cast<LONG>(std::floor(beamY + 0.5f)),
							static_cast<LONG>(std::floor(beamX + beamW + 0.5f)),
							static_cast<LONG>(std::floor(beamY + beamH + 0.5f))
						};
						float beamPulse = hoverPulse * (btn->isPressed ? 1.35f : 1.0f);
						DirectX::SimpleMath::Vector4 flareColor = btn->glowColor;
						flareColor.w *= std::clamp(btn->hoverProgress * beamPulse, 0.0f, 1.0f);
						spriteBatch->Draw(flareTex, flareRect, nullptr, flareColor);
					}
				}

				if (font && !btn->text.empty())
				{
					const std::wstring wText = StringUtils::ToWString(btn->text);
					const float fScale = std::max(0.05f, btn->fontScale * minScale);
					const DirectX::SimpleMath::Vector2 measured = font->MeasureString(wText.c_str());
					const DirectX::SimpleMath::Vector2 textSize(measured.x * fScale, measured.y * fScale);
					DirectX::SimpleMath::Vector2 tPos(
						std::floor(x + (w - textSize.x) * 0.5f + btn->textOffset.x * scaleX + 0.5f),
						std::floor(y + (h - textSize.y) * 0.5f + btn->textOffset.y * scaleY + 0.5f)
					);
					const DirectX::SimpleMath::Vector4 txtCol = btn->useOrnamentalGlow
						? DirectX::SimpleMath::Vector4::Lerp(btn->normalTextColor, btn->hoverTextColor, btn->hoverProgress)
						: (btn->isHovered ? btn->hoverTextColor : btn->normalTextColor);

					const float shadowOff = std::max(1.0f, std::floor(1.5f * minScale + 0.5f));
					const DirectX::SimpleMath::Vector4 shadowCol(0.0f, 0.0f, 0.0f, txtCol.w * 0.85f);
					font->DrawString(spriteBatch, wText.c_str(), DirectX::SimpleMath::Vector2(tPos.x + shadowOff, tPos.y + shadowOff), shadowCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);

					if (btn->useOrnamentalGlow && btn->hoverProgress > 0.05f)
					{
						DirectX::SimpleMath::Vector4 glowPass = btn->glowColor;
						glowPass.w *= (0.28f * btn->hoverProgress * hoverPulse);
						const float bloomSpread = std::max(1.0f, std::floor(1.0f * minScale + 0.5f));
						font->DrawString(spriteBatch, wText.c_str(), DirectX::SimpleMath::Vector2(tPos.x - bloomSpread, tPos.y), glowPass, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
						font->DrawString(spriteBatch, wText.c_str(), DirectX::SimpleMath::Vector2(tPos.x + bloomSpread, tPos.y), glowPass, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
						font->DrawString(spriteBatch, wText.c_str(), DirectX::SimpleMath::Vector2(tPos.x, tPos.y - bloomSpread), glowPass, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
						font->DrawString(spriteBatch, wText.c_str(), DirectX::SimpleMath::Vector2(tPos.x, tPos.y + bloomSpread), glowPass, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);

						if (btn->drawDiamonds)
						{
							DirectX::SimpleMath::Vector4 diamondCol = btn->hoverTextColor;
							diamondCol.w *= (btn->hoverProgress * hoverPulse);
							const float markerOffset = std::floor(24.0f * minScale + 0.5f);
							const float diamondSide = std::max(4.0f, std::floor(7.0f * fScale + 0.5f));
							const DirectX::SimpleMath::Vector2 dScale(diamondSide, diamondSide);
							const DirectX::SimpleMath::Vector2 dOrigin(0.5f, 0.5f);
							const DirectX::SimpleMath::Vector2 leftPos(tPos.x - markerOffset, tPos.y + textSize.y * 0.5f);
							const DirectX::SimpleMath::Vector2 rightPos(tPos.x + textSize.x + markerOffset, tPos.y + textSize.y * 0.5f);

							DirectX::SimpleMath::Vector4 dGlow = btn->glowColor;
							dGlow.w *= (0.35f * btn->hoverProgress * hoverPulse);
							const DirectX::SimpleMath::Vector2 dGlowScale(diamondSide * 1.5f, diamondSide * 1.5f);
							spriteBatch->Draw(whiteTex, leftPos, nullptr, dGlow, 0.785398f, dOrigin, dGlowScale);
							spriteBatch->Draw(whiteTex, rightPos, nullptr, dGlow, 0.785398f, dOrigin, dGlowScale);
							spriteBatch->Draw(whiteTex, leftPos, nullptr, diamondCol, 0.785398f, dOrigin, dScale);
							spriteBatch->Draw(whiteTex, rightPos, nullptr, diamondCol, 0.785398f, dOrigin, dScale);
						}
					}

					font->DrawString(spriteBatch, wText.c_str(), tPos, txtCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
				}
			}
			else if (elem.type == UIWidgetType::Gauge)
			{
				const auto* gauge = std::get_if<UIGaugeData>(&elem.data);
				if (!gauge) continue;
				const float safeMax = std::max(0.0001f, gauge->maxValue);
				const float fillRatio = std::clamp(gauge->displayValue / safeMax, 0.0f, 1.0f);
				const float lagRatio = std::clamp(gauge->lagValue / safeMax, fillRatio, 1.0f);
				const DirectX::SimpleMath::Vector4 activeFillColor = (fillRatio < gauge->lowThreshold) ? gauge->lowColor : gauge->fillColor;
				float startRatio = std::clamp(gauge->fillStartPoint, 0.0f, 1.0f);
				float endRatio = std::clamp(gauge->fillEndPoint, 0.0f, 1.0f);
				if (endRatio < startRatio) std::swap(startRatio, endRatio);

				ID3D11ShaderResourceView* bgSRV = ResolveTextureSRV(device, gauge->bgTexPath);
				ID3D11ShaderResourceView* fillSRV = ResolveTextureSRV(device, gauge->fillTexPath);
				ID3D11ShaderResourceView* frameSRV = ResolveTextureSRV(device, gauge->frameTexPath);

				bool renderedWithShader = false;
				if (gauge->useBevelShader && EnsureUIGaugeShader(device))
				{
					// Flush the deferred batch so the custom bevel/meniscus pixel shader draws in proper Z-order.
					spriteBatch->End();

					D3D11_MAPPED_SUBRESOURCE mapped = {};
					if (SUCCEEDED(context->Map(s_uiGaugeCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
					{
						auto* cb = static_cast<CB_UIGauge*>(mapped.pData);
						cb->fillColor = activeFillColor;
						cb->trailColor = gauge->lagColor;
						cb->bgColor = gauge->backgroundColor;
						cb->borderColor = gauge->borderColor;
						cb->fillRatio = fillRatio;
						cb->trailRatio = gauge->showDamageTrail ? lagRatio : fillRatio;
						cb->fillStart = startRatio;
						cb->fillEnd = endRatio;
						cb->barSizePixels = { w, h };
						cb->fillRightToLeft = gauge->fillRightToLeft ? 1.0f : 0.0f;
						cb->hasFillTexture = fillSRV ? 1.0f : 0.0f;
						cb->hasBgTexture = bgSRV ? 1.0f : 0.0f;
						cb->clipTexture = gauge->clipTexture ? 1.0f : 0.0f;
						cb->fillTexMatchesFrame = gauge->fillTexMatchesFrame ? 1.0f : 0.0f;
						cb->useProceduralFrame = (gauge->useProceduralFrame && !frameSRV) ? 1.0f : 0.0f;
						cb->bevelIntensity = gauge->bevelIntensity;
						cb->meniscusGlow = gauge->meniscusGlow;
						cb->padding0 = 0.0f;
						cb->padding1 = 0.0f;
						context->Unmap(s_uiGaugeCB.Get(), 0);
					}

					ID3D11ShaderResourceView* bgBind = bgSRV ? bgSRV : whiteTex;
					ID3D11ShaderResourceView* fillBind = fillSRV ? fillSRV : whiteTex;
					spriteBatch->Begin(
						DirectX::SpriteSortMode_Immediate,
						gameContext.commonStates.NonPremultiplied(),
						s_uiGaugeSampler.Get(),
						gameContext.commonStates.DepthNone(),
						nullptr,
						[&]()
						{
							context->PSSetShader(s_uiGaugePS.Get(), nullptr, 0);
							context->PSSetConstantBuffers(0, 1, s_uiGaugeCB.GetAddressOf());
							context->PSSetShaderResources(1, 1, &bgBind);
						}
					);
					spriteBatch->Draw(fillBind, fullRect, nullptr, DirectX::Colors::White);
					spriteBatch->End();

					ID3D11ShaderResourceView* nullSrv = nullptr;
					context->PSSetShaderResources(1, 1, &nullSrv);
					renderedWithShader = true;

					// Resume standard deferred SpriteBatch for frame overlay, labels, and remaining widgets.
					spriteBatch->Begin(DirectX::SpriteSortMode_Deferred, gameContext.commonStates.NonPremultiplied());
				}

				if (!renderedWithShader)
				{
					spriteBatch->Draw(bgSRV ? bgSRV : whiteTex, fullRect, nullptr, gauge->backgroundColor);

					const float startX = x + w * startRatio;
					const float endX = x + w * endRatio;
					const float activeW = std::max(0.0f, endX - startX);

					if (gauge->showDamageTrail && lagRatio > fillRatio)
					{
						const float lagW = activeW * lagRatio;
						RECT lagRect = {
							static_cast<LONG>(gauge->fillRightToLeft ? (endX - lagW) : startX),
							fullRect.top,
							static_cast<LONG>(gauge->fillRightToLeft ? endX : (startX + lagW)),
							fullRect.bottom
						};
						spriteBatch->Draw(whiteTex, lagRect, nullptr, gauge->lagColor);
					}

					const float fillW = activeW * fillRatio;
					if (fillW > 0.0f)
					{
						RECT fillRect = {
							static_cast<LONG>(gauge->fillRightToLeft ? (endX - fillW) : startX),
							fullRect.top,
							static_cast<LONG>(gauge->fillRightToLeft ? endX : (startX + fillW)),
							fullRect.bottom
						};
						if (gauge->clipTexture && fillSRV)
						{
							UINT texW = 0, texH = 0;
							GetUITextureDimensions(fillSRV, texW, texH);
							if (texW > 0 && texH > 0)
							{
								const float texStartX = gauge->fillTexMatchesFrame ? (static_cast<float>(texW) * startRatio) : 0.0f;
								const float texEndX = gauge->fillTexMatchesFrame ? (static_cast<float>(texW) * endRatio) : static_cast<float>(texW);
								const float texFillW = std::max(0.0f, texEndX - texStartX) * fillRatio;
								RECT srcRect = {
									static_cast<LONG>(gauge->fillRightToLeft ? (texEndX - texFillW) : texStartX),
									0,
									static_cast<LONG>(gauge->fillRightToLeft ? texEndX : (texStartX + texFillW)),
									static_cast<LONG>(texH)
								};
								spriteBatch->Draw(fillSRV, fillRect, &srcRect, activeFillColor);
							}
							else
							{
								spriteBatch->Draw(fillSRV, fillRect, nullptr, activeFillColor);
							}
						}
						else
						{
							spriteBatch->Draw(fillSRV ? fillSRV : whiteTex, fillRect, nullptr, activeFillColor);
						}
					}

					if (!frameSRV && gauge->borderThickness > 0.0f && gauge->borderColor.w > 0.001f)
					{
						DrawBorderRect(spriteBatch, whiteTex, fullRect, std::max<LONG>(1, static_cast<LONG>(gauge->borderThickness * minScale)), gauge->borderColor);
					}
				}

				if (frameSRV)
				{
					spriteBatch->Draw(frameSRV, fullRect, nullptr, gauge->borderColor);
				}

				if (font)
				{
					const float fScale = std::max(0.05f, gauge->fontScale * minScale * 0.75f);
					const DirectX::SimpleMath::Vector4 shadowCol(0.0f, 0.0f, 0.0f, 0.85f);

					if (gauge->showLabel && !elem.layout.id.empty())
					{
						const std::wstring wName = StringUtils::ToWString(elem.layout.id);
						const DirectX::SimpleMath::Vector2 lPos(
							x + (4.0f + gauge->textOffset.x) * scaleX,
							y + (h * 0.5f) - (10.0f * fScale) + gauge->textOffset.y * scaleY
						);
						font->DrawString(spriteBatch, wName.c_str(), DirectX::SimpleMath::Vector2(lPos.x + 1.5f, lPos.y + 1.5f), shadowCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
						font->DrawString(spriteBatch, wName.c_str(), lPos, gauge->labelColor, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
					}

					if (gauge->showNumericLabel)
					{
						wchar_t buf[64] = L"";
						swprintf_s(buf, L"%.0f/%.0f", std::round(gauge->currentValue), std::round(gauge->maxValue));
						const DirectX::SimpleMath::Vector2 m = font->MeasureString(buf);
						const DirectX::SimpleMath::Vector2 vPos(
							x + w - m.x * fScale - 4.0f * scaleX + gauge->textOffset.x * scaleX,
							y + (h * 0.5f) - (10.0f * fScale) + gauge->textOffset.y * scaleY
						);
						font->DrawString(spriteBatch, buf, DirectX::SimpleMath::Vector2(vPos.x + 1.5f, vPos.y + 1.5f), shadowCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
						font->DrawString(spriteBatch, buf, vPos, gauge->labelColor, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
					}

					if (gauge->showDamageNumbers && gauge->damageDisplayTimer > 0.0f && gauge->damageAccumulator >= 1.0f)
					{
						const float dmgAlpha = std::clamp(gauge->damageDisplayTimer / 0.35f, 0.0f, 1.0f);
						wchar_t dmgBuf[32] = L"";
						swprintf_s(dmgBuf, L"%.0f", gauge->damageAccumulator);
						const float dmgScale = fScale * 0.9f;
						const DirectX::SimpleMath::Vector2 dm = font->MeasureString(dmgBuf);
						const DirectX::SimpleMath::Vector2 dmgPos(
							x + w - dm.x * dmgScale - 4.0f * scaleX,
							y - (20.0f * scaleY)
						);
						const DirectX::SimpleMath::Vector4 dmgCol(0.96f, 0.92f, 0.80f, dmgAlpha);
						const DirectX::SimpleMath::Vector4 dmgShadow(0.0f, 0.0f, 0.0f, 0.85f * dmgAlpha);
						font->DrawString(spriteBatch, dmgBuf, DirectX::SimpleMath::Vector2(dmgPos.x + 1.5f, dmgPos.y + 1.5f), dmgShadow, 0.0f, DirectX::SimpleMath::Vector2::Zero, dmgScale);
						font->DrawString(spriteBatch, dmgBuf, dmgPos, dmgCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, dmgScale);
					}
				}
			}
			else if (elem.type == UIWidgetType::IconSlot)
			{
				const auto* icon = std::get_if<UIIconData>(&elem.data);
				if (!icon) continue;
				if (icon->hideWhenEmpty && !icon->hasBoundEntry && !gameContext.isEditorMode) continue;

				const std::string& effectiveIconPath = !icon->runtimeIconTexPath.empty() ? icon->runtimeIconTexPath : icon->iconTexPath;
				ID3D11ShaderResourceView* iconSRV = ResolveTextureSRV(device, effectiveIconPath);
				if (!iconSRV)
				{
					iconSRV = GetOrCreateUIPlaceholderIcon(device, icon->placeholderStyle);
				}

				const bool onCooldown = (!icon->isActive && icon->cooldownRemaining > 0.01f);
				const float pulse = 0.5f + 0.5f * std::sin(m_pulseTime * 10.0f);
				const float fastFlash = 0.5f + 0.5f * std::sin(m_pulseTime * 22.0f);

				DirectX::SimpleMath::Vector4 bgCol = icon->bgColor;
				DirectX::SimpleMath::Vector4 borderCol = icon->hasRuntimeAccent ? icon->runtimeAccentColor : icon->borderColor;
				DirectX::SimpleMath::Vector4 iconTint = icon->hasRuntimeAccent ? icon->runtimeAccentColor : icon->iconTint;

				if (icon->isDanger)
				{
					bgCol = { 0.24f, 0.04f, 0.05f, 0.92f };
					borderCol = { icon->dangerColor.x, icon->dangerColor.y + 0.22f * fastFlash, icon->dangerColor.z, 1.0f };
					iconTint = { 1.0f, 0.30f, 0.28f, 1.0f };
				}
				else if (icon->isActive)
				{
					bgCol = { 0.04f, 0.18f, 0.24f, 0.92f };
					borderCol = icon->alertColor;
					iconTint = icon->alertColor;
				}
				else if (icon->isReady && icon->isAlerting)
				{
					bgCol = { 0.06f, 0.16f + 0.08f * pulse, 0.22f + 0.10f * pulse, 0.95f };
					borderCol = { 0.25f + 0.75f * pulse, 0.95f, 0.95f - 0.25f * pulse, 1.0f };
					iconTint = { 0.45f + 0.55f * pulse, 1.0f, 1.0f, 1.0f };
				}
				else if (!icon->isReady || onCooldown)
				{
					borderCol = { 0.32f, 0.38f, 0.44f, 0.72f };
					iconTint = { 0.40f, 0.50f, 0.56f, 0.52f };
				}

				const float expand = (icon->isReady && icon->isAlerting) ? (3.0f * pulse * minScale) : 0.0f;
				const RECT cardRect = {
					static_cast<LONG>(x - expand),
					static_cast<LONG>(y - expand),
					static_cast<LONG>(x + w + expand),
					static_cast<LONG>(y + h + expand)
				};
				const float pad = 6.0f * minScale;
				const RECT iconRect = {
					static_cast<LONG>(cardRect.left + pad),
					static_cast<LONG>(cardRect.top + pad),
					static_cast<LONG>(cardRect.right - pad),
					static_cast<LONG>(cardRect.bottom - pad)
				};

				spriteBatch->Draw(whiteTex, cardRect, nullptr, bgCol);
				if (iconSRV)
				{
					spriteBatch->Draw(iconSRV, iconRect, nullptr, iconTint);
				}

				if (onCooldown)
				{
					const float cdRatio = std::clamp(icon->cooldownRemaining / std::max(0.05f, icon->cooldownMax), 0.0f, 1.0f);
					const LONG wipeH = static_cast<LONG>((cardRect.bottom - cardRect.top) * cdRatio);
					RECT wipeRect = { cardRect.left, cardRect.bottom - wipeH, cardRect.right, cardRect.bottom };
					spriteBatch->Draw(whiteTex, wipeRect, nullptr, DirectX::SimpleMath::Vector4(0.02f, 0.03f, 0.05f, 0.68f));
				}

				if (icon->progressBarRatio > 0.001f)
				{
					const LONG barW = static_cast<LONG>((cardRect.right - cardRect.left) * std::clamp(icon->progressBarRatio, 0.0f, 1.0f));
					const LONG barH = std::max<LONG>(3, static_cast<LONG>(5.0f * scaleY));
					RECT barRect = { cardRect.left, cardRect.bottom - barH, cardRect.left + barW, cardRect.bottom };
					spriteBatch->Draw(whiteTex, barRect, nullptr, borderCol);
				}

				DrawBorderRect(spriteBatch, whiteTex, cardRect, std::max<LONG>(1, static_cast<LONG>(icon->borderThickness * minScale)), borderCol);

				if (font)
				{
					const float baseScale = minScale * icon->fontScale;
					const DirectX::SimpleMath::Vector4 shadowCol(0.0f, 0.0f, 0.0f, 0.92f);

					const std::string& effectiveKeyHint = !icon->keyHint.empty() ? icon->keyHint : icon->runtimeKeyHint;
					if (!effectiveKeyHint.empty())
					{
						const std::wstring wHint = StringUtils::ToWString(effectiveKeyHint);
						const float hintScale = baseScale * 0.32f;
						const DirectX::SimpleMath::Vector2 hPos(x + 5.0f * scaleX, y + 3.0f * scaleY);
						font->DrawString(spriteBatch, wHint.c_str(), DirectX::SimpleMath::Vector2(hPos.x + 1.0f, hPos.y + 1.0f), shadowCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, hintScale);
						font->DrawString(spriteBatch, wHint.c_str(), hPos, borderCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, hintScale);
					}

					if (onCooldown)
					{
						wchar_t cdBuf[32] = L"";
						swprintf_s(cdBuf, L"%.1f", icon->cooldownRemaining);
						const float cdScale = baseScale * 0.42f;
						const DirectX::SimpleMath::Vector2 m = font->MeasureString(cdBuf);
						const DirectX::SimpleMath::Vector2 cdPos(x + (w - m.x * cdScale) * 0.5f, y + (h - m.y * cdScale) * 0.5f);
						font->DrawString(spriteBatch, cdBuf, DirectX::SimpleMath::Vector2(cdPos.x + 1.0f, cdPos.y + 1.0f), shadowCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, cdScale);
						font->DrawString(spriteBatch, cdBuf, cdPos, DirectX::SimpleMath::Vector4(0.95f, 0.95f, 0.98f, 0.98f), 0.0f, DirectX::SimpleMath::Vector2::Zero, cdScale);
					}
					else if (!icon->statusLabel.empty())
					{
						const std::wstring wTag = StringUtils::ToWString(icon->statusLabel);
						const float tagScale = baseScale * 0.26f;
						const DirectX::SimpleMath::Vector2 m = font->MeasureString(wTag.c_str());
						const DirectX::SimpleMath::Vector2 tPos(x + (w - m.x * tagScale) * 0.5f, y + h + 3.0f * scaleY);
						font->DrawString(spriteBatch, wTag.c_str(), DirectX::SimpleMath::Vector2(tPos.x + 1.0f, tPos.y + 1.0f), shadowCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, tagScale);
						font->DrawString(spriteBatch, wTag.c_str(), tPos, borderCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, tagScale);
					}
				}
			}
		}

		spriteBatch->End();
		context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
	}

	bool UIComponent::HitTest2D(float refX, float refY)
	{
		if (!m_isVisible) return false;
		// Test in reverse order so top-most widgets capture editor clicks first.
		for (int i = static_cast<int>(m_elements.size()) - 1; i >= 0; --i)
		{
			const UIElement& elem = m_elements[i];
			if (!elem.layout.visible || elem.layout.worldToScreen) continue;
			const auto& p = elem.layout.position;
			const auto& s = elem.layout.size;
			if (refX >= p.x && refX <= p.x + s.x && refY >= p.y && refY <= p.y + s.y)
			{
				m_selectedElementIndex = i;
				return true;
			}
		}
		return false;
	}

#if HEIN_WITH_EDITOR
	void UIComponent::DrawGizmo(
		const DirectX::SimpleMath::Matrix& /*view*/,
		const DirectX::SimpleMath::Matrix& /*proj*/,
		int operation,
		int mode
	)
	{
		if (m_elements.empty()) return;
		if (m_selectedElementIndex < 0 || m_selectedElementIndex >= static_cast<int>(m_elements.size()))
		{
			m_selectedElementIndex = 0;
		}
		UIElement& elem = m_elements[m_selectedElementIndex];
		if (elem.layout.worldToScreen) return;

		ImGuizmo::SetOrthographic(true);
		float vpX = 0.0f, vpY = 0.0f, displayW = kRefWidth, displayH = kRefHeight;
		DebugUIManager::GetActiveViewportRect(vpX, vpY, displayW, displayH);

		const float scaleX = displayW / kRefWidth;
		const float scaleY = displayH / kRefHeight;

		ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
		ImGuizmo::SetRect(vpX, vpY, displayW, displayH);
		ImGuizmo::SetGizmoSizeClipSpace(0.12f);

		DirectX::SimpleMath::Matrix orthoView = DirectX::SimpleMath::Matrix::Identity;
		DirectX::SimpleMath::Matrix orthoProj = DirectX::SimpleMath::Matrix::CreateOrthographicOffCenter(
			vpX, vpX + displayW, vpY + displayH, vpY, -1000.0f, 1000.0f
		);

		const float screenPosX = vpX + elem.layout.position.x * scaleX;
		const float screenPosY = vpY + elem.layout.position.y * scaleY;
		const float screenSizeX = elem.layout.size.x * scaleX;
		const float screenSizeY = elem.layout.size.y * scaleY;

		DirectX::SimpleMath::Vector3 centerPos(screenPosX + screenSizeX * 0.5f, screenPosY + screenSizeY * 0.5f, 0.0f);
		DirectX::SimpleMath::Vector3 scale(screenSizeX, screenSizeY, 1.0f);
		DirectX::SimpleMath::Matrix worldMat =
			DirectX::SimpleMath::Matrix::CreateScale(scale) *
			DirectX::SimpleMath::Matrix::CreateTranslation(centerPos);

		ImGuizmo::Manipulate(
			reinterpret_cast<float*>(&orthoView.m[0][0]),
			reinterpret_cast<float*>(&orthoProj.m[0][0]),
			static_cast<ImGuizmo::OPERATION>(operation),
			static_cast<ImGuizmo::MODE>(mode),
			reinterpret_cast<float*>(&worldMat.m[0][0])
		);

		if (ImGuizmo::IsUsing())
		{
			DirectX::SimpleMath::Vector3 newScale, newPos;
			DirectX::SimpleMath::Quaternion newRot;
			if (worldMat.Decompose(newScale, newRot, newPos))
			{
				const float newSizeX = std::max(10.0f, std::abs(newScale.x));
				const float newSizeY = std::max(10.0f, std::abs(newScale.y));
				elem.layout.size.x = newSizeX / scaleX;
				elem.layout.size.y = newSizeY / scaleY;
				elem.layout.position.x = ((newPos.x - vpX) - newSizeX * 0.5f) / scaleX;
				elem.layout.position.y = ((newPos.y - vpY) - newSizeY * 0.5f) / scaleY;
			}
		}

		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRect(
			ImVec2(screenPosX, screenPosY),
			ImVec2(screenPosX + screenSizeX, screenPosY + screenSizeY),
			IM_COL32(0, 240, 255, 255),
			0.0f,
			0,
			2.0f
		);
		std::string badge = std::string(WidgetTypeToName(elem.type)) + ": " + elem.layout.id;
		drawList->AddText(ImVec2(screenPosX, screenPosY - 18.0f), IM_COL32(0, 240, 255, 255), badge.c_str());
	}
#else
	void UIComponent::DrawGizmo(
		const DirectX::SimpleMath::Matrix& /*view*/,
		const DirectX::SimpleMath::Matrix& /*proj*/,
		int /*operation*/,
		int /*mode*/
	)
	{
	}
#endif

	UIElement& UIComponent::AddButton(
		const std::string& id,
		const DirectX::SimpleMath::Vector2& pos,
		const DirectX::SimpleMath::Vector2& size,
		const std::string& label
	)
	{
		UIElement elem;
		elem.type = UIWidgetType::Button;
		elem.layout.id = id;
		elem.layout.position = pos;
		elem.layout.size = size;
		UIButtonData btn;
		btn.text = label;
		elem.data = btn;
		m_elements.push_back(std::move(elem));
		return m_elements.back();
	}

	UIElement& UIComponent::AddImage(
		const std::string& id,
		const DirectX::SimpleMath::Vector2& pos,
		const DirectX::SimpleMath::Vector2& size,
		const std::string& texPath
	)
	{
		UIElement elem;
		elem.type = UIWidgetType::Image;
		elem.layout.id = id;
		elem.layout.position = pos;
		elem.layout.size = size;
		UIImageData img;
		img.texturePath = texPath;
		elem.data = img;
		m_elements.push_back(std::move(elem));
		return m_elements.back();
	}

	UIElement& UIComponent::AddText(
		const std::string& id,
		const DirectX::SimpleMath::Vector2& pos,
		const std::string& text,
		float fontScale
	)
	{
		UIElement elem;
		elem.type = UIWidgetType::Text;
		elem.layout.id = id;
		elem.layout.position = pos;
		elem.layout.size = { 240.0f, 36.0f };
		UITextData txt;
		txt.text = text;
		txt.fontScale = fontScale;
		elem.data = txt;
		m_elements.push_back(std::move(elem));
		return m_elements.back();
	}

	UIElement& UIComponent::AddGauge(
		const std::string& id,
		const DirectX::SimpleMath::Vector2& pos,
		const DirectX::SimpleMath::Vector2& size,
		const std::string& bindingKey,
		const DirectX::SimpleMath::Vector4& fillColor
	)
	{
		UIElement elem;
		elem.type = UIWidgetType::Gauge;
		elem.layout.id = id;
		elem.layout.position = pos;
		elem.layout.size = size;
		UIGaugeData gauge;
		gauge.bindingKey = bindingKey;
		gauge.fillColor = fillColor;
		elem.data = gauge;
		m_elements.push_back(std::move(elem));
		return m_elements.back();
	}

	UIElement& UIComponent::AddIconSlot(
		const std::string& id,
		const DirectX::SimpleMath::Vector2& pos,
		const DirectX::SimpleMath::Vector2& size,
		const std::string& keyHint,
		const std::string& iconTexPath,
		const std::string& bindingKey,
		const std::string& bindingArg
	)
	{
		UIElement elem;
		elem.type = UIWidgetType::IconSlot;
		elem.layout.id = id;
		elem.layout.position = pos;
		elem.layout.size = size;
		UIIconData icon;
		icon.keyHint = keyHint;
		icon.iconTexPath = iconTexPath;
		icon.bindingKey = bindingKey;
		icon.bindingArg = bindingArg;
		elem.data = icon;
		m_elements.push_back(std::move(elem));
		return m_elements.back();
	}

	UIElement* UIComponent::FindElement(const std::string& id)
	{
		for (UIElement& elem : m_elements)
		{
			if (elem.layout.id == id) return &elem;
		}
		return nullptr;
	}

	const UIElement* UIComponent::FindElement(const std::string& id) const
	{
		for (const UIElement& elem : m_elements)
		{
			if (elem.layout.id == id) return &elem;
		}
		return nullptr;
	}

	bool UIComponent::RemoveElement(const std::string& id)
	{
		for (size_t i = 0; i < m_elements.size(); ++i)
		{
			if (m_elements[i].layout.id == id)
			{
				m_elements.erase(m_elements.begin() + static_cast<ptrdiff_t>(i));
				if (m_selectedElementIndex >= static_cast<int>(m_elements.size()))
				{
					m_selectedElementIndex = static_cast<int>(m_elements.size()) - 1;
				}
				return true;
			}
		}
		return false;
	}

	bool UIComponent::SetElementVisible(const std::string& id, bool visible)
	{
		if (UIElement* elem = FindElement(id))
		{
			elem->layout.visible = visible;
			return true;
		}
		return false;
	}

	bool UIComponent::SetText(const std::string& id, const std::string& text)
	{
		UIElement* elem = FindElement(id);
		if (!elem) return false;
		if (auto* txt = std::get_if<UITextData>(&elem->data))
		{
			txt->text = text;
			return true;
		}
		if (auto* btn = std::get_if<UIButtonData>(&elem->data))
		{
			btn->text = text;
			return true;
		}
		return false;
	}

	bool UIComponent::SetGaugeValue(const std::string& id, float current, float max)
	{
		UIElement* elem = FindElement(id);
		if (!elem) return false;
		if (auto* gauge = std::get_if<UIGaugeData>(&elem->data))
		{
			const float prevVal = gauge->currentValue;
			gauge->maxValue = std::max(0.0001f, max);
			gauge->currentValue = std::clamp(current, 0.0f, gauge->maxValue);
			if (gauge->currentValue < prevVal - 0.01f)
			{
				gauge->lagTimer = gauge->lagDelay;
			}
			return true;
		}
		return false;
	}

	bool UIComponent::SetGaugeBinding(const std::string& id, const std::string& bindingKey)
	{
		UIElement* elem = FindElement(id);
		if (!elem) return false;
		if (auto* gauge = std::get_if<UIGaugeData>(&elem->data))
		{
			gauge->bindingKey = bindingKey;
			return true;
		}
		return false;
	}

	bool UIComponent::SetIconBinding(const std::string& id, const std::string& bindingKey, const std::string& bindingArg)
	{
		UIElement* elem = FindElement(id);
		if (!elem) return false;
		if (auto* icon = std::get_if<UIIconData>(&elem->data))
		{
			icon->bindingKey = bindingKey;
			icon->bindingArg = bindingArg;
			return true;
		}
		return false;
	}

	bool UIComponent::SetIconTexturePath(const std::string& id, const std::string& texPath)
	{
		UIElement* elem = FindElement(id);
		if (!elem) return false;
		if (auto* icon = std::get_if<UIIconData>(&elem->data))
		{
			icon->iconTexPath = texPath;
			return true;
		}
		return false;
	}

	bool UIComponent::SetIconState(
		const std::string& id,
		bool isReady,
		bool isActive,
		bool isAlerting,
		bool isDanger,
		float cooldownRemaining,
		float cooldownMax,
		float progressBarRatio,
		const std::string& statusLabel
	)
	{
		UIElement* elem = FindElement(id);
		if (!elem) return false;
		if (auto* icon = std::get_if<UIIconData>(&elem->data))
		{
			icon->isReady = isReady;
			icon->isActive = isActive;
			icon->isAlerting = isAlerting;
			icon->isDanger = isDanger;
			icon->cooldownRemaining = std::max(0.0f, cooldownRemaining);
			icon->cooldownMax = std::max(0.05f, cooldownMax);
			icon->progressBarRatio = std::clamp(progressBarRatio, 0.0f, 1.0f);
			icon->statusLabel = statusLabel;
			return true;
		}
		return false;
	}

	bool UIComponent::IsButtonClicked(const std::string& id)
	{
		UIElement* elem = FindElement(id);
		if (!elem) return false;
		if (auto* btn = std::get_if<UIButtonData>(&elem->data))
		{
			if (btn->isClicked)
			{
				btn->isClicked = false;
				return true;
			}
		}
		return false;
	}

	bool UIComponent::IsActionClicked(const std::string& actionId)
	{
		if (actionId.empty()) return false;
		for (UIElement& elem : m_elements)
		{
			if (elem.layout.actionId != actionId && elem.layout.id != actionId) continue;
			if (auto* btn = std::get_if<UIButtonData>(&elem.data))
			{
				if (btn->isClicked)
				{
					btn->isClicked = false;
					return true;
				}
			}
		}
		return false;
	}

	bool UIComponent::IsAnyButtonClicked()
	{
		for (UIElement& elem : m_elements)
		{
			if (auto* btn = std::get_if<UIButtonData>(&elem.data))
			{
				if (btn->isClicked)
				{
					btn->isClicked = false;
					return true;
				}
			}
		}
		return false;
	}

	bool UIComponent::HasButtonWidget() const
	{
		for (const UIElement& elem : m_elements)
		{
			if (elem.type == UIWidgetType::Button) return true;
		}
		return false;
	}

	bool UIComponent::HasActionId(const std::string& actionId) const
	{
		if (actionId.empty()) return false;
		for (const UIElement& elem : m_elements)
		{
			if (elem.layout.actionId == actionId) return true;
		}
		return false;
	}

	DirectX::SimpleMath::Vector2 UIComponent::GetPrimaryPosition() const
	{
		if (!m_elements.empty()) return m_elements.front().layout.position;
		return DirectX::SimpleMath::Vector2::Zero;
	}

	nlohmann::json UIComponent::Serialize()
	{
		nlohmann::json data = IComponent::Serialize();
		data["Visible"] = m_isVisible;
		data["HudVisibilityMode"] = static_cast<int>(m_hudVisibilityMode);
		if (m_useRangeActivation)
		{
			data["UseRangeActivation"] = m_useRangeActivation;
			data["RangeTargetActorID"] = m_rangeTargetActorID;
			data["ActivationRange"] = m_activationRange;
			data["DeactivationRange"] = m_deactivationRange;
		}

		nlohmann::json arr = nlohmann::json::array();
		for (const UIElement& elem : m_elements)
		{
			nlohmann::json item;
			item["Type"] = WidgetTypeToName(elem.type);
			item["Id"] = elem.layout.id;
			if (!elem.layout.actionId.empty()) item["ActionId"] = elem.layout.actionId;
			item["Position"] = Vec2ToJson(elem.layout.position);
			item["Size"] = Vec2ToJson(elem.layout.size);
			item["WorldToScreen"] = elem.layout.worldToScreen;
			item["WorldOffset"] = Vec3ToJson(elem.layout.worldOffset);
			item["ZOrder"] = elem.layout.zOrder;
			item["Visible"] = elem.layout.visible;
			item["VisibilityMode"] = static_cast<int>(elem.layout.visibilityMode);
			item["FontPath"] = elem.layout.fontPath;

			if (const auto* btn = std::get_if<UIButtonData>(&elem.data))
			{
				item["Text"] = btn->text;
				item["FontScale"] = btn->fontScale;
				item["TextOffset"] = Vec2ToJson(btn->textOffset);
				item["BorderThickness"] = btn->borderThickness;
				item["DrawBackgroundBox"] = btn->drawBackgroundBox;
				item["UseOrnamentalGlow"] = btn->useOrnamentalGlow;
				item["DrawDiamonds"] = btn->drawDiamonds;
				item["BeamWidthScale"] = btn->beamWidthScale;
				item["BeamHeightScale"] = btn->beamHeightScale;
				item["NormalTexPath"] = btn->normalTexPath;
				item["HoverTexPath"] = btn->hoverTexPath;
				item["PressedTexPath"] = btn->pressedTexPath;
				item["TintColor"] = Vec4ToJson(btn->tintColor);
				item["NormalBgColor"] = Vec4ToJson(btn->normalBgColor);
				item["HoverBgColor"] = Vec4ToJson(btn->hoverBgColor);
				item["PressedBgColor"] = Vec4ToJson(btn->pressedBgColor);
				item["BorderColor"] = Vec4ToJson(btn->borderColor);
				item["NormalTextColor"] = Vec4ToJson(btn->normalTextColor);
				item["HoverTextColor"] = Vec4ToJson(btn->hoverTextColor);
				item["GlowColor"] = Vec4ToJson(btn->glowColor);
				item["HoverSoundCue"] = btn->hoverSoundCue;
				item["ClickSoundCue"] = btn->clickSoundCue;
				if (btn->actionType != UIButtonActionType::None)
				{
					const char* actionName = "None";
					if (btn->actionType == UIButtonActionType::LoadScene) actionName = "LoadScene";
					else if (btn->actionType == UIButtonActionType::ReloadScene) actionName = "ReloadScene";
					else if (btn->actionType == UIButtonActionType::QuitGame) actionName = "QuitGame";
					item["ActionType"] = actionName;
				}
				if (!btn->actionTarget.empty())
				{
					item["ActionTarget"] = btn->actionTarget;
				}
				if (!btn->submitKeys.empty()) item["SubmitKeys"] = btn->submitKeys;
			}
			else if (const auto* img = std::get_if<UIImageData>(&elem.data))
			{
				item["TexturePath"] = img->texturePath;
				item["Tint"] = Vec4ToJson(img->tint);
				item["BorderThickness"] = img->borderThickness;
				item["BorderColor"] = Vec4ToJson(img->borderColor);
			}
			else if (const auto* txt = std::get_if<UITextData>(&elem.data))
			{
				item["Text"] = txt->text;
				item["FontScale"] = txt->fontScale;
				item["TextOffset"] = Vec2ToJson(txt->textOffset);
				item["Color"] = Vec4ToJson(txt->color);
				item["ShadowColor"] = Vec4ToJson(txt->shadowColor);
				item["DrawShadow"] = txt->drawShadow;
				item["Centered"] = txt->centered;
			}
			else if (const auto* gauge = std::get_if<UIGaugeData>(&elem.data))
			{
				item["BindingKey"] = gauge->bindingKey;
				item["CurrentValue"] = gauge->currentValue;
				item["MaxValue"] = gauge->maxValue;
				item["SmoothSpeed"] = gauge->smoothSpeed;
				item["LagDelay"] = gauge->lagDelay;
				item["LagSpeed"] = gauge->lagSpeed;
				item["BorderThickness"] = gauge->borderThickness;
				item["FillRightToLeft"] = gauge->fillRightToLeft;
				item["FillStartPoint"] = gauge->fillStartPoint;
				item["FillEndPoint"] = gauge->fillEndPoint;
				item["ClipTexture"] = gauge->clipTexture;
				item["FillTexMatchesFrame"] = gauge->fillTexMatchesFrame;
				item["UseBevelShader"] = gauge->useBevelShader;
				item["ShowDamageTrail"] = gauge->showDamageTrail;
				item["UseProceduralFrame"] = gauge->useProceduralFrame;
				item["BevelIntensity"] = gauge->bevelIntensity;
				item["MeniscusGlow"] = gauge->meniscusGlow;
				item["LowThreshold"] = gauge->lowThreshold;
				item["LowColor"] = Vec4ToJson(gauge->lowColor);
				item["BackgroundColor"] = Vec4ToJson(gauge->backgroundColor);
				item["FillColor"] = Vec4ToJson(gauge->fillColor);
				item["LagColor"] = Vec4ToJson(gauge->lagColor);
				item["BorderColor"] = Vec4ToJson(gauge->borderColor);
				item["BgTexPath"] = gauge->bgTexPath;
				item["FrameTexPath"] = gauge->frameTexPath;
				item["FillTexPath"] = gauge->fillTexPath;
				item["ShowLabel"] = gauge->showLabel;
				item["ShowNumericLabel"] = gauge->showNumericLabel;
				item["ShowDamageNumbers"] = gauge->showDamageNumbers;
				item["DamageDisplayDuration"] = gauge->damageDisplayDuration;
				item["FontScale"] = gauge->fontScale;
				item["TextOffset"] = Vec2ToJson(gauge->textOffset);
				item["LabelColor"] = Vec4ToJson(gauge->labelColor);
			}
			else if (const auto* icon = std::get_if<UIIconData>(&elem.data))
			{
				item["BindingKey"] = icon->bindingKey;
				item["BindingArg"] = icon->bindingArg;
				item["HideWhenEmpty"] = icon->hideWhenEmpty;
				item["IconTexPath"] = icon->iconTexPath;
				item["PlaceholderStyle"] = icon->placeholderStyle;
				item["KeyHint"] = icon->keyHint;
				item["FontScale"] = icon->fontScale;
				item["BorderThickness"] = icon->borderThickness;
				item["BgColor"] = Vec4ToJson(icon->bgColor);
				item["BorderColor"] = Vec4ToJson(icon->borderColor);
				item["IconTint"] = Vec4ToJson(icon->iconTint);
				item["AlertColor"] = Vec4ToJson(icon->alertColor);
				item["DangerColor"] = Vec4ToJson(icon->dangerColor);
			}
			arr.push_back(std::move(item));
		}
		data["Elements"] = std::move(arr);
		return data;
	}

	void UIComponent::Deserialize(const nlohmann::json& data)
	{
		IComponent::Deserialize(data);
		if (data.contains("Visible")) m_isVisible = data["Visible"];
		if (data.contains("IsVisible")) m_isVisible = data["IsVisible"];
		if (data.contains("HudVisibilityMode")) m_hudVisibilityMode = static_cast<HudVisibilityMode>(data["HudVisibilityMode"].get<int>());
		else if (data.contains("VisibilityMode")) m_hudVisibilityMode = static_cast<HudVisibilityMode>(data["VisibilityMode"].get<int>());
		if (data.contains("UseRangeActivation")) m_useRangeActivation = data["UseRangeActivation"];
		if (data.contains("RangeTargetActorID")) m_rangeTargetActorID = data["RangeTargetActorID"];
		if (data.contains("ActivationRange")) m_activationRange = data["ActivationRange"];
		if (data.contains("DeactivationRange")) m_deactivationRange = data["DeactivationRange"];

		// Backwards-compatible auto-migration from retired GaugeComponent ("Bars" array) into native Gauge elements.
		if (!data.contains("Elements") && data.contains("Bars") && data["Bars"].is_array())
		{
			const bool worldSpace = (data.value("AnchorMode", 0) == 1);
			const float anchorX = data.value("ScreenPosX", 50.0f);
			const float anchorY = data.value("ScreenPosY", 600.0f);
			const DirectX::SimpleMath::Vector3 worldOff(
				data.value("WorldOffsetX", 0.0f),
				data.value("WorldOffsetY", 2.5f),
				data.value("WorldOffsetZ", 0.0f)
			);
			for (const auto& b : data["Bars"])
			{
				const std::string id = b.value("Name", std::string("Gauge"));
				UIElement elem;
				elem.type = UIWidgetType::Gauge;
				elem.layout.id = id;
				elem.layout.worldToScreen = worldSpace;
				elem.layout.worldOffset = worldOff;
				elem.layout.position = worldSpace
					? DirectX::SimpleMath::Vector2(b.value("OffsetX", 0.0f), b.value("OffsetY", 0.0f))
					: DirectX::SimpleMath::Vector2(anchorX + b.value("OffsetX", 0.0f), anchorY + b.value("OffsetY", 0.0f));
				elem.layout.size = { b.value("SizeX", 200.0f), b.value("SizeY", 20.0f) };
				elem.layout.visible = true;
				elem.layout.visibilityMode = m_hudVisibilityMode;
				elem.layout.fontPath = b.value("SpriteFontPath", std::string(""));

				UIGaugeData g;
				const bool autoBind = b.value("AutoBind", true);
				const int legacyType = b.value("GaugeType", 0);
				if (autoBind)
				{
					const std::string customKey = b.value("CustomSyncKey", std::string(""));
					if (!customKey.empty()) g.bindingKey = customKey;
					else if (legacyType == 0) g.bindingKey = "Health";
					else if (legacyType == 1) g.bindingKey = "Stamina";
					else if (legacyType == 2) g.bindingKey = "Dodge";
					else if (legacyType == 3) g.bindingKey = "Block";
					else if (legacyType == 5) g.bindingKey = "Mana";
				}
				g.currentValue = b.value("CurrentValue", 100.0f);
				g.maxValue = b.value("MaxValue", 100.0f);
				g.displayValue = g.currentValue;
				g.lagValue = g.currentValue;
				g.fillRightToLeft = b.value("FillRightToLeft", false);
				g.fillStartPoint = b.value("FillStartPoint", 0.0f);
				g.fillEndPoint = b.value("FillEndPoint", 1.0f);
				g.clipTexture = b.value("ClipTexture", true);
				g.fillTexMatchesFrame = b.value("FillTexMatchesFrame", true);
				g.useBevelShader = b.value("UseEldenRingShader", true);
				g.showDamageTrail = b.value("ShowDamageTrail", true);
				g.useProceduralFrame = b.value("UseProceduralFrame", true);
				g.bevelIntensity = b.value("BevelIntensity", 0.85f);
				g.meniscusGlow = b.value("MeniscusGlow", 0.65f);
				g.lagDelay = b.value("TrailHoldDelay", 0.45f);
				g.lagSpeed = b.value("TrailDrainSpeed", 4.0f);
				g.lowThreshold = b.value("LowThreshold", 0.25f);
				g.lowColor = { b.value("LowColorR", 0.9f), b.value("LowColorG", 0.1f), b.value("LowColorB", 0.1f), b.value("LowColorA", 1.0f) };
				g.backgroundColor = { b.value("BgColorR", 0.10f), b.value("BgColorG", 0.09f), b.value("BgColorB", 0.09f), b.value("BgColorA", 0.85f) };
				g.fillColor = { b.value("FillColorR", 0.72f), b.value("FillColorG", 0.14f), b.value("FillColorB", 0.14f), b.value("FillColorA", 1.0f) };
				g.lagColor = { b.value("TrailColorR", 0.95f), b.value("TrailColorG", 0.76f), b.value("TrailColorB", 0.26f), b.value("TrailColorA", 0.95f) };
				g.borderColor = { b.value("BorderColorR", 0.76f), b.value("BorderColorG", 0.64f), b.value("BorderColorB", 0.38f), b.value("BorderColorA", 1.0f) };
				g.bgTexPath = b.value("BackgroundTexPath", std::string(""));
				g.fillTexPath = b.value("FillTexPath", std::string(""));
				g.frameTexPath = b.value("BorderTexPath", std::string(""));
				g.showLabel = b.value("ShowLabel", false);
				g.showNumericLabel = b.value("ShowValue", false);
				g.showDamageNumbers = b.value("ShowDamageNumbers", false);
				g.damageDisplayDuration = b.value("DamageDisplayDuration", 1.8f);
				g.fontScale = b.value("FontSize", 0.80f);
				g.textOffset = { b.value("TextOffsetX", 0.0f), b.value("TextOffsetY", 0.0f) };
				g.labelColor = { b.value("LabelColorR", 0.92f), b.value("LabelColorG", 0.88f), b.value("LabelColorB", 0.78f), b.value("LabelColorA", 1.0f) };
				elem.data = g;
				m_elements.push_back(std::move(elem));
			}
			return;
		}

		// Backwards-compatible auto-migration from retired ActionSlotHUDComponent ("Slots" array) into native IconSlots.
		if (!data.contains("Elements") && data.contains("Slots") && data["Slots"].is_array())
		{
			const std::string fontPath = data.value("SpriteFontPath", std::string("Resources/Font/Cinzel-Bold.spritefont"));
			const float borderThick = data.value("BorderThickness", 2.0f);
			const float fontScale = data.value("FontScale", 1.0f);
			const DirectX::SimpleMath::Vector4 bgCol = data.contains("BgColor") ? JsonToVec4(data["BgColor"], DirectX::SimpleMath::Vector4(0.05f, 0.05f, 0.07f, 0.88f)) : DirectX::SimpleMath::Vector4(0.05f, 0.05f, 0.07f, 0.88f);
			const DirectX::SimpleMath::Vector4 borderCol = data.contains("BorderColor") ? JsonToVec4(data["BorderColor"], DirectX::SimpleMath::Vector4(0.42f, 0.36f, 0.24f, 0.82f)) : DirectX::SimpleMath::Vector4(0.42f, 0.36f, 0.24f, 0.82f);
			const DirectX::SimpleMath::Vector4 hiCol = data.contains("HighlightColor") ? JsonToVec4(data["HighlightColor"], DirectX::SimpleMath::Vector4(0.84f, 0.69f, 0.34f, 0.96f)) : DirectX::SimpleMath::Vector4(0.84f, 0.69f, 0.34f, 0.96f);

			for (const auto& s : data["Slots"])
			{
				const std::string id = s.value("Id", std::string("ActionSlot"));
				if (FindElement(id) != nullptr) continue;

				UIElement elem;
				elem.type = UIWidgetType::IconSlot;
				elem.layout.id = id;
				elem.layout.position = { s.value("PosX", 132.0f), s.value("PosY", 588.0f) };
				elem.layout.size = { s.value("Width", 64.0f), s.value("Height", 68.0f) };
				elem.layout.visible = s.value("Visible", true);
				elem.layout.visibilityMode = m_hudVisibilityMode;
				elem.layout.fontPath = fontPath;

				UIIconData icon;
				const std::string chKey = s.value("ChannelKey", std::string("Spells"));
				const bool showFixed = s.value("ShowFixedIndex", false);
				const int fixedIdx = s.value("FixedIndex", 0);
				icon.bindingKey = showFixed ? "Loadout.Index" : "Loadout.Active";
				icon.bindingArg = showFixed ? (chKey + ":" + std::to_string(fixedIdx)) : chKey;
				icon.hideWhenEmpty = s.value("HideWhenEmpty", false);
				icon.keyHint = s.value("KeyHint", std::string(""));
				icon.placeholderStyle = 1;
				icon.fontScale = fontScale;
				icon.borderThickness = borderThick;
				icon.bgColor = bgCol;
				icon.borderColor = borderCol;
				icon.iconTint = hiCol;
				icon.alertColor = hiCol;
				elem.data = icon;
				m_elements.push_back(std::move(elem));
			}
			return;
		}

		// Backwards-compatible auto-migration from retired UIButtonComponent into a single native widget element.
		if (!data.contains("Elements") && (data.contains("ElementType") || data.contains("PosX") || data.contains("PosY")))
		{
			const int legacyType = data.value("ElementType", 0);
			UIElement elem;
			elem.layout.position = { data.value("PosX", 100.0f), data.value("PosY", 100.0f) };
			elem.layout.size = { data.value("SizeX", 200.0f), data.value("SizeY", 50.0f) };
			elem.layout.visible = true;
			elem.layout.visibilityMode = m_hudVisibilityMode;
			elem.layout.fontPath = data.value("SpriteFontPath", std::string("Resources/Font/Cinzel-Bold.spritefont"));
			if (data.contains("ActionId") && data["ActionId"].is_string())
			{
				elem.layout.actionId = data["ActionId"].get<std::string>();
			}
			elem.layout.id = !elem.layout.actionId.empty() ? elem.layout.actionId : (legacyType == 1 ? "Image" : (legacyType == 2 ? "Text" : "Button"));

			if (legacyType == 1)
			{
				elem.type = UIWidgetType::Image;
				UIImageData img;
				img.texturePath = data.value("NormalTex", std::string(""));
				img.tint = { data.value("TintR", 1.0f), data.value("TintG", 1.0f), data.value("TintB", 1.0f), data.value("TintA", 1.0f) };
				elem.data = img;
			}
			else if (legacyType == 2)
			{
				elem.type = UIWidgetType::Text;
				UITextData txt;
				txt.text = data.value("Text", std::string(""));
				txt.fontScale = data.value("FontSize", 1.0f);
				txt.textOffset = { data.value("TextOffsetX", 0.0f), data.value("TextOffsetY", 0.0f) };
				txt.color = { data.value("TextColorR", 1.0f), data.value("TextColorG", 1.0f), data.value("TextColorB", 1.0f), data.value("TextColorA", 1.0f) };
				txt.shadowColor = { 0.0f, 0.0f, 0.0f, txt.color.w * 0.85f };
				txt.drawShadow = true;
				txt.centered = false;
				elem.data = txt;
			}
			else
			{
				elem.type = UIWidgetType::Button;
				UIButtonData btn;
				btn.text = data.value("Text", std::string(""));
				btn.fontScale = data.value("FontSize", 1.0f);
				btn.textOffset = { data.value("TextOffsetX", 0.0f), data.value("TextOffsetY", 0.0f) };
				btn.drawBackgroundBox = data.value("DrawFallbackBox", false);
				btn.useOrnamentalGlow = data.value("UseEldenStyle", true);
				btn.drawDiamonds = data.value("DrawDiamonds", true);
				btn.beamWidthScale = data.value("BeamWidthScale", 1.35f);
				btn.beamHeightScale = data.value("BeamHeightScale", 1.40f);
				btn.normalTexPath = data.value("NormalTex", std::string(""));
				btn.hoverTexPath = data.value("HoverTex", std::string(""));
				btn.pressedTexPath = data.value("PressedTex", std::string(""));
				btn.tintColor = { data.value("TintR", 1.0f), data.value("TintG", 1.0f), data.value("TintB", 1.0f), data.value("TintA", 1.0f) };
				btn.normalTextColor = { data.value("NormalTextColorR", 0.72f), data.value("NormalTextColorG", 0.68f), data.value("NormalTextColorB", 0.60f), data.value("NormalTextColorA", 0.90f) };
				btn.hoverTextColor = { data.value("HoverTextColorR", 1.0f), data.value("HoverTextColorG", 0.96f), data.value("HoverTextColorB", 0.82f), data.value("HoverTextColorA", 1.0f) };
				btn.glowColor = { data.value("GlowColorR", 1.0f), data.value("GlowColorG", 0.82f), data.value("GlowColorB", 0.35f), data.value("GlowColorA", 0.70f) };
				btn.hoverSoundCue = data.value("HoverSoundCue", std::string("UI_Hover"));
				btn.clickSoundCue = data.value("ClickSoundCue", std::string("UI_Click"));
				if (data.contains("SubmitKeys") && data["SubmitKeys"].is_array())
				{
					for (const auto& k : data["SubmitKeys"])
					{
						if (k.is_number_integer()) btn.submitKeys.push_back(k.get<int>());
					}
				}
				elem.data = btn;
			}
			m_elements.push_back(std::move(elem));
			return;
		}

		m_elements.clear();
		if (!data.contains("Elements") || !data["Elements"].is_array()) return;

		for (const auto& item : data["Elements"])
		{
			UIElement elem;
			elem.type = item.contains("Type") && item["Type"].is_string()
				? NameToWidgetType(item["Type"].get<std::string>())
				: UIWidgetType::Image;
			if (item.contains("Id") && item["Id"].is_string()) elem.layout.id = item["Id"].get<std::string>();
			if (item.contains("ActionId") && item["ActionId"].is_string()) elem.layout.actionId = item["ActionId"].get<std::string>();
			if (item.contains("Position")) elem.layout.position = JsonToVec2(item["Position"], elem.layout.position);
			if (item.contains("Size")) elem.layout.size = JsonToVec2(item["Size"], elem.layout.size);
			if (item.contains("WorldToScreen")) elem.layout.worldToScreen = item["WorldToScreen"];
			if (item.contains("WorldOffset")) elem.layout.worldOffset = JsonToVec3(item["WorldOffset"], elem.layout.worldOffset);
			if (item.contains("ZOrder")) elem.layout.zOrder = item["ZOrder"];
			if (item.contains("Visible")) elem.layout.visible = item["Visible"];
			if (item.contains("VisibilityMode")) elem.layout.visibilityMode = static_cast<HudVisibilityMode>(item["VisibilityMode"].get<int>());
			if (item.contains("FontPath") && item["FontPath"].is_string()) elem.layout.fontPath = item["FontPath"].get<std::string>();

			if (elem.type == UIWidgetType::Button)
			{
				UIButtonData btn;
				if (item.contains("Text")) btn.text = item["Text"];
				if (item.contains("FontScale")) btn.fontScale = item["FontScale"];
				if (item.contains("TextOffset")) btn.textOffset = JsonToVec2(item["TextOffset"], btn.textOffset);
				if (item.contains("BorderThickness")) btn.borderThickness = item["BorderThickness"];
				if (item.contains("DrawBackgroundBox")) btn.drawBackgroundBox = item["DrawBackgroundBox"];
				if (item.contains("UseOrnamentalGlow")) btn.useOrnamentalGlow = item["UseOrnamentalGlow"];
				else if (item.contains("UseEldenStyle")) btn.useOrnamentalGlow = item["UseEldenStyle"];
				if (item.contains("DrawDiamonds")) btn.drawDiamonds = item["DrawDiamonds"];
				if (item.contains("BeamWidthScale")) btn.beamWidthScale = item["BeamWidthScale"];
				if (item.contains("BeamHeightScale")) btn.beamHeightScale = item["BeamHeightScale"];
				if (item.contains("NormalTexPath")) btn.normalTexPath = item["NormalTexPath"];
				if (item.contains("HoverTexPath")) btn.hoverTexPath = item["HoverTexPath"];
				if (item.contains("PressedTexPath")) btn.pressedTexPath = item["PressedTexPath"];
				if (item.contains("TintColor")) btn.tintColor = JsonToVec4(item["TintColor"], btn.tintColor);
				if (item.contains("NormalBgColor")) btn.normalBgColor = JsonToVec4(item["NormalBgColor"], btn.normalBgColor);
				if (item.contains("HoverBgColor")) btn.hoverBgColor = JsonToVec4(item["HoverBgColor"], btn.hoverBgColor);
				if (item.contains("PressedBgColor")) btn.pressedBgColor = JsonToVec4(item["PressedBgColor"], btn.pressedBgColor);
				if (item.contains("BorderColor")) btn.borderColor = JsonToVec4(item["BorderColor"], btn.borderColor);
				if (item.contains("NormalTextColor")) btn.normalTextColor = JsonToVec4(item["NormalTextColor"], btn.normalTextColor);
				if (item.contains("HoverTextColor")) btn.hoverTextColor = JsonToVec4(item["HoverTextColor"], btn.hoverTextColor);
				if (item.contains("GlowColor")) btn.glowColor = JsonToVec4(item["GlowColor"], btn.glowColor);
				if (item.contains("HoverSoundCue")) btn.hoverSoundCue = item["HoverSoundCue"];
				if (item.contains("ClickSoundCue")) btn.clickSoundCue = item["ClickSoundCue"];
				if (item.contains("ActionType"))
				{
					if (item["ActionType"].is_string())
					{
						const std::string act = item["ActionType"].get<std::string>();
						if (act == "LoadScene") btn.actionType = UIButtonActionType::LoadScene;
						else if (act == "ReloadScene") btn.actionType = UIButtonActionType::ReloadScene;
						else if (act == "QuitGame") btn.actionType = UIButtonActionType::QuitGame;
						else btn.actionType = UIButtonActionType::None;
					}
					else if (item["ActionType"].is_number_integer())
					{
						btn.actionType = static_cast<UIButtonActionType>(item["ActionType"].get<int>());
					}
				}
				if (item.contains("ActionTarget") && item["ActionTarget"].is_string())
				{
					btn.actionTarget = item["ActionTarget"].get<std::string>();
				}
				if (item.contains("SubmitKeys") && item["SubmitKeys"].is_array())
				{
					for (const auto& k : item["SubmitKeys"])
					{
						if (k.is_number_integer()) btn.submitKeys.push_back(k.get<int>());
					}
				}
				elem.data = btn;
			}
			else if (elem.type == UIWidgetType::Image)
			{
				UIImageData img;
				if (item.contains("TexturePath")) img.texturePath = item["TexturePath"];
				if (item.contains("Tint")) img.tint = JsonToVec4(item["Tint"], img.tint);
				if (item.contains("BorderThickness")) img.borderThickness = item["BorderThickness"];
				if (item.contains("BorderColor")) img.borderColor = JsonToVec4(item["BorderColor"], img.borderColor);
				elem.data = img;
			}
			else if (elem.type == UIWidgetType::Text)
			{
				UITextData txt;
				if (item.contains("Text")) txt.text = item["Text"];
				if (item.contains("FontScale")) txt.fontScale = item["FontScale"];
				if (item.contains("TextOffset")) txt.textOffset = JsonToVec2(item["TextOffset"], txt.textOffset);
				if (item.contains("Color")) txt.color = JsonToVec4(item["Color"], txt.color);
				if (item.contains("ShadowColor")) txt.shadowColor = JsonToVec4(item["ShadowColor"], txt.shadowColor);
				if (item.contains("DrawShadow")) txt.drawShadow = item["DrawShadow"];
				if (item.contains("Centered")) txt.centered = item["Centered"];
				elem.data = txt;
			}
			else if (elem.type == UIWidgetType::Gauge)
			{
				UIGaugeData gauge;
				if (item.contains("BindingKey")) gauge.bindingKey = item["BindingKey"];
				if (item.contains("CurrentValue")) gauge.currentValue = item["CurrentValue"];
				if (item.contains("MaxValue")) gauge.maxValue = item["MaxValue"];
				gauge.displayValue = gauge.currentValue;
				gauge.lagValue = gauge.currentValue;
				if (item.contains("SmoothSpeed")) gauge.smoothSpeed = item["SmoothSpeed"];
				if (item.contains("LagDelay")) gauge.lagDelay = item["LagDelay"];
				if (item.contains("LagSpeed")) gauge.lagSpeed = item["LagSpeed"];
				if (item.contains("BorderThickness")) gauge.borderThickness = item["BorderThickness"];
				if (item.contains("FillRightToLeft")) gauge.fillRightToLeft = item["FillRightToLeft"];
				if (item.contains("FillStartPoint")) gauge.fillStartPoint = item["FillStartPoint"];
				if (item.contains("FillEndPoint")) gauge.fillEndPoint = item["FillEndPoint"];
				if (item.contains("ClipTexture")) gauge.clipTexture = item["ClipTexture"];
				if (item.contains("FillTexMatchesFrame")) gauge.fillTexMatchesFrame = item["FillTexMatchesFrame"];
				if (item.contains("UseBevelShader")) gauge.useBevelShader = item["UseBevelShader"];
				else if (item.contains("UseEldenRingShader")) gauge.useBevelShader = item["UseEldenRingShader"];
				if (item.contains("ShowDamageTrail")) gauge.showDamageTrail = item["ShowDamageTrail"];
				if (item.contains("UseProceduralFrame")) gauge.useProceduralFrame = item["UseProceduralFrame"];
				if (item.contains("BevelIntensity")) gauge.bevelIntensity = item["BevelIntensity"];
				if (item.contains("MeniscusGlow")) gauge.meniscusGlow = item["MeniscusGlow"];
				if (item.contains("LowThreshold")) gauge.lowThreshold = item["LowThreshold"];
				if (item.contains("LowColor")) gauge.lowColor = JsonToVec4(item["LowColor"], gauge.lowColor);
				if (item.contains("BackgroundColor")) gauge.backgroundColor = JsonToVec4(item["BackgroundColor"], gauge.backgroundColor);
				if (item.contains("FillColor")) gauge.fillColor = JsonToVec4(item["FillColor"], gauge.fillColor);
				if (item.contains("LagColor")) gauge.lagColor = JsonToVec4(item["LagColor"], gauge.lagColor);
				if (item.contains("BorderColor")) gauge.borderColor = JsonToVec4(item["BorderColor"], gauge.borderColor);
				if (item.contains("BgTexPath")) gauge.bgTexPath = item["BgTexPath"];
				if (item.contains("FrameTexPath")) gauge.frameTexPath = item["FrameTexPath"];
				if (item.contains("FillTexPath")) gauge.fillTexPath = item["FillTexPath"];
				if (item.contains("ShowLabel")) gauge.showLabel = item["ShowLabel"];
				if (item.contains("ShowNumericLabel")) gauge.showNumericLabel = item["ShowNumericLabel"];
				if (item.contains("ShowDamageNumbers")) gauge.showDamageNumbers = item["ShowDamageNumbers"];
				if (item.contains("DamageDisplayDuration")) gauge.damageDisplayDuration = item["DamageDisplayDuration"];
				if (item.contains("FontScale")) gauge.fontScale = item["FontScale"];
				if (item.contains("TextOffset")) gauge.textOffset = JsonToVec2(item["TextOffset"], gauge.textOffset);
				if (item.contains("LabelColor")) gauge.labelColor = JsonToVec4(item["LabelColor"], gauge.labelColor);
				elem.data = gauge;
			}
			else if (elem.type == UIWidgetType::IconSlot)
			{
				UIIconData icon;
				if (item.contains("BindingKey") && item["BindingKey"].is_string()) icon.bindingKey = item["BindingKey"];
				if (item.contains("BindingArg") && item["BindingArg"].is_string()) icon.bindingArg = item["BindingArg"];
				if (item.contains("HideWhenEmpty") && item["HideWhenEmpty"].is_boolean()) icon.hideWhenEmpty = item["HideWhenEmpty"];
				if (item.contains("IconTexPath")) icon.iconTexPath = item["IconTexPath"];
				if (item.contains("PlaceholderStyle")) icon.placeholderStyle = item["PlaceholderStyle"];
				if (item.contains("KeyHint")) icon.keyHint = item["KeyHint"];
				if (item.contains("FontScale")) icon.fontScale = item["FontScale"];
				if (item.contains("BorderThickness")) icon.borderThickness = item["BorderThickness"];
				if (item.contains("BgColor")) icon.bgColor = JsonToVec4(item["BgColor"], icon.bgColor);
				if (item.contains("BorderColor")) icon.borderColor = JsonToVec4(item["BorderColor"], icon.borderColor);
				if (item.contains("IconTint")) icon.iconTint = JsonToVec4(item["IconTint"], icon.iconTint);
				if (item.contains("AlertColor")) icon.alertColor = JsonToVec4(item["AlertColor"], icon.alertColor);
				if (item.contains("DangerColor")) icon.dangerColor = JsonToVec4(item["DangerColor"], icon.dangerColor);
				elem.data = icon;
			}
			m_elements.push_back(std::move(elem));
		}
	}

#if HEIN_WITH_EDITOR
	void UIComponent::OnInspectorGUI(GameContext& /*gameContext*/)
	{
		const bool isGizmoActive = (g_ActiveGizmoTarget == this);
		if (ImGui::RadioButton("Edit UI Canvas with Gizmo", isGizmoActive))
		{
			g_ActiveGizmoTarget = this;
		}
		if (!ImGui::CollapsingHeader("UIComponent (Unified Canvas)", ImGuiTreeNodeFlags_DefaultOpen)) return;

		ImGui::Checkbox("Canvas Visible", &m_isVisible);
		int visMode = static_cast<int>(m_hudVisibilityMode);
		const char* visLabels[] = { "Always", "Active Viewer Only" };
		if (ImGui::Combo("HUD Scope", &visMode, visLabels, 2))
		{
			m_hudVisibilityMode = static_cast<HudVisibilityMode>(visMode);
		}
		ImGui::Checkbox("Proximity Range Activation", &m_useRangeActivation);
		if (m_useRangeActivation)
		{
			ImGui::DragFloat("Activation Range", &m_activationRange, 1.0f, 1.0f, 1000.0f);
			ImGui::DragFloat("Deactivation Range", &m_deactivationRange, 1.0f, m_activationRange, 1200.0f);
		}

		// One-click widget creation buttons (Unity Canvas style).
		ImGui::Separator();
		ImGui::TextDisabled("Add Widget:");
		if (ImGui::SmallButton("+ Gauge"))
		{
			AddGauge("Gauge_" + std::to_string(m_elements.size()), { 60.0f, 60.0f }, { 240.0f, 24.0f }, "Health");
			m_selectedElementIndex = static_cast<int>(m_elements.size()) - 1;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("+ IconSlot"))
		{
			AddIconSlot("Icon_" + std::to_string(m_elements.size()), { 218.0f, 548.0f }, { 68.0f, 68.0f }, "Q");
			m_selectedElementIndex = static_cast<int>(m_elements.size()) - 1;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("+ Button"))
		{
			AddButton("Button_" + std::to_string(m_elements.size()), { 120.0f, 120.0f }, { 200.0f, 48.0f }, "Button");
			m_selectedElementIndex = static_cast<int>(m_elements.size()) - 1;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("+ Image"))
		{
			AddImage("Image_" + std::to_string(m_elements.size()), { 120.0f, 180.0f }, { 128.0f, 128.0f });
			m_selectedElementIndex = static_cast<int>(m_elements.size()) - 1;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("+ Text"))
		{
			AddText("Text_" + std::to_string(m_elements.size()), { 120.0f, 220.0f }, "Label");
			m_selectedElementIndex = static_cast<int>(m_elements.size()) - 1;
		}

		ImGui::Separator();
		int deleteIdx = -1;
		for (int i = 0; i < static_cast<int>(m_elements.size()); ++i)
		{
			UIElement& elem = m_elements[i];
			ImGui::PushID(i);

			const bool isSelected = (m_selectedElementIndex == i);
			std::string header = "[" + std::string(WidgetTypeToName(elem.type)) + "] " + elem.layout.id;
			if (ImGui::Selectable(header.c_str(), isSelected))
			{
				m_selectedElementIndex = i;
			}

			if (m_selectedElementIndex == i)
			{
				ImGui::Indent(10.0f);
				char idBuf[128] = {};
				std::snprintf(idBuf, sizeof(idBuf), "%s", elem.layout.id.c_str());
				if (ImGui::InputText("ID", idBuf, sizeof(idBuf))) elem.layout.id = idBuf;

				char actionBuf[128] = {};
				std::snprintf(actionBuf, sizeof(actionBuf), "%s", elem.layout.actionId.c_str());
				if (ImGui::InputText("Action / Role ID", actionBuf, sizeof(actionBuf))) elem.layout.actionId = actionBuf;

				ImGui::Checkbox("Visible", &elem.layout.visible);
				ImGui::SameLine();
				ImGui::Checkbox("World Space", &elem.layout.worldToScreen);
				ImGui::DragFloat2("Position (1280x720)", &elem.layout.position.x, 1.0f);
				ImGui::DragFloat2("Size", &elem.layout.size.x, 1.0f, 4.0f, 4000.0f);
				if (elem.layout.worldToScreen)
				{
					ImGui::DragFloat3("World Offset", &elem.layout.worldOffset.x, 0.25f);
				}
				ImGui::DragInt("Z-Order", &elem.layout.zOrder, 1, -100, 100);

				const auto discoveredFonts = GetDiscoveredFontPaths();
				if (!discoveredFonts.empty() && ImGui::BeginCombo("Font", elem.layout.fontPath.empty() ? "(None)" : elem.layout.fontPath.c_str()))
				{
					for (const std::wstring& wFont : discoveredFonts)
					{
						const std::string fontStr = StringUtils::ToString(wFont);
						if (ImGui::Selectable(fontStr.c_str(), elem.layout.fontPath == fontStr))
						{
							elem.layout.fontPath = fontStr;
						}
					}
					ImGui::EndCombo();
				}

				if (auto* gauge = std::get_if<UIGaugeData>(&elem.data))
				{
					char keyBuf[64] = {};
					std::snprintf(keyBuf, sizeof(keyBuf), "%s", gauge->bindingKey.c_str());
					if (ImGui::InputText("Binding Key", keyBuf, sizeof(keyBuf))) gauge->bindingKey = keyBuf;
					const auto keys = UIBindingRegistry::GetRegisteredKeys();
					if (!keys.empty() && ImGui::BeginCombo("Quick Bind", gauge->bindingKey.empty() ? "(Manual)" : gauge->bindingKey.c_str()))
					{
						if (ImGui::Selectable("(Manual)", gauge->bindingKey.empty())) gauge->bindingKey.clear();
						for (const std::string& k : keys)
						{
							if (ImGui::Selectable(k.c_str(), gauge->bindingKey == k)) gauge->bindingKey = k;
						}
						ImGui::EndCombo();
					}
					ImGui::DragFloat("Current", &gauge->currentValue, 1.0f, 0.0f, gauge->maxValue);
					ImGui::DragFloat("Max", &gauge->maxValue, 1.0f, 1.0f, 100000.0f);
					ImGui::Checkbox("Bevel / Meniscus Shader", &gauge->useBevelShader);
					ImGui::SameLine();
					ImGui::Checkbox("Damage Trail", &gauge->showDamageTrail);
					if (gauge->useBevelShader)
					{
						ImGui::Checkbox("Procedural Frame", &gauge->useProceduralFrame);
						ImGui::DragFloat("Bevel Intensity", &gauge->bevelIntensity, 0.02f, 0.0f, 3.0f);
						ImGui::DragFloat("Meniscus Glow", &gauge->meniscusGlow, 0.02f, 0.0f, 3.0f);
					}
					ImGui::Checkbox("Fill Right-to-Left", &gauge->fillRightToLeft);
					ImGui::SliderFloat("Fill Start", &gauge->fillStartPoint, 0.0f, 1.0f);
					ImGui::SliderFloat("Fill End", &gauge->fillEndPoint, 0.0f, 1.0f);
					ImGui::SliderFloat("Low Warning Threshold", &gauge->lowThreshold, 0.0f, 1.0f);
					ImGui::ColorEdit4("Fill Color", &gauge->fillColor.x);
					ImGui::ColorEdit4("Low Color", &gauge->lowColor.x);
					ImGui::ColorEdit4("Trail Color", &gauge->lagColor.x);
					ImGui::ColorEdit4("Bg Color", &gauge->backgroundColor.x);
					ImGui::ColorEdit4("Border Color", &gauge->borderColor.x);
					ImGui::Checkbox("Show Label", &gauge->showLabel);
					ImGui::SameLine();
					ImGui::Checkbox("Show Value", &gauge->showNumericLabel);
					ImGui::SameLine();
					ImGui::Checkbox("Damage Numbers", &gauge->showDamageNumbers);
					if (gauge->showLabel || gauge->showNumericLabel || gauge->showDamageNumbers)
					{
						ImGui::DragFloat("Font Scale", &gauge->fontScale, 0.02f, 0.1f, 3.0f);
						ImGui::DragFloat2("Text Offset", &gauge->textOffset.x, 1.0f);
						ImGui::ColorEdit4("Label Color", &gauge->labelColor.x);
					}
				}
				else if (auto* icon = std::get_if<UIIconData>(&elem.data))
				{
					char bindKeyBuf[64] = {};
					std::snprintf(bindKeyBuf, sizeof(bindKeyBuf), "%s", icon->bindingKey.c_str());
					if (ImGui::InputText("Slot Binding Key", bindKeyBuf, sizeof(bindKeyBuf))) icon->bindingKey = bindKeyBuf;
					const auto slotKeys = UIBindingRegistry::GetRegisteredSlotKeys();
					if (!slotKeys.empty() && ImGui::BeginCombo("Quick Slot Bind", icon->bindingKey.empty() ? "(Manual)" : icon->bindingKey.c_str()))
					{
						if (ImGui::Selectable("(Manual)", icon->bindingKey.empty())) icon->bindingKey.clear();
						for (const std::string& k : slotKeys)
						{
							if (ImGui::Selectable(k.c_str(), icon->bindingKey == k)) icon->bindingKey = k;
						}
						ImGui::EndCombo();
					}
					char argBuf[64] = {};
					std::snprintf(argBuf, sizeof(argBuf), "%s", icon->bindingArg.c_str());
					if (ImGui::InputText("Binding Arg (Channel / Index)", argBuf, sizeof(argBuf))) icon->bindingArg = argBuf;
					ImGui::Checkbox("Hide When Empty", &icon->hideWhenEmpty);

					char keyBuf[32] = {};
					std::snprintf(keyBuf, sizeof(keyBuf), "%s", icon->keyHint.c_str());
					if (ImGui::InputText("Key Hint Override", keyBuf, sizeof(keyBuf))) icon->keyHint = keyBuf;

					char texBuf[260] = {};
					std::snprintf(texBuf, sizeof(texBuf), "%s", icon->iconTexPath.c_str());
					if (ImGui::InputText("Icon Texture Path", texBuf, sizeof(texBuf)))
					{
						icon->iconTexPath = texBuf;
						m_textureCache.erase(icon->iconTexPath);
					}
					const char* styles[] = { "Tether Crest", "Diamond", "Ring" };
					ImGui::Combo("Placeholder Style", &icon->placeholderStyle, styles, 3);
					ImGui::ColorEdit4("Border Color", &icon->borderColor.x);
					ImGui::ColorEdit4("Icon Tint", &icon->iconTint.x);
					ImGui::TextDisabled("Leave Icon Texture Path empty to render the built-in placeholder icon.");
				}
				else if (auto* btn = std::get_if<UIButtonData>(&elem.data))
				{
					char txtBuf[128] = {};
					std::snprintf(txtBuf, sizeof(txtBuf), "%s", btn->text.c_str());
					if (ImGui::InputText("Label", txtBuf, sizeof(txtBuf))) btn->text = txtBuf;
					ImGui::DragFloat("Font Scale", &btn->fontScale, 0.02f, 0.1f, 3.0f);
					ImGui::DragFloat2("Text Offset", &btn->textOffset.x, 1.0f);
					ImGui::Checkbox("Draw Background Box", &btn->drawBackgroundBox);
					ImGui::Checkbox("Ornamental Hover Glow", &btn->useOrnamentalGlow);
					if (btn->useOrnamentalGlow)
					{
						ImGui::Checkbox("Flanking Diamonds", &btn->drawDiamonds);
						ImGui::DragFloat("Beam Width Scale", &btn->beamWidthScale, 0.05f, 0.5f, 4.0f);
						ImGui::DragFloat("Beam Height Scale", &btn->beamHeightScale, 0.05f, 0.5f, 4.0f);
						ImGui::ColorEdit4("Glow Color", &btn->glowColor.x);
					}
					if (btn->drawBackgroundBox)
					{
						ImGui::ColorEdit4("Bg Color", &btn->normalBgColor.x);
						ImGui::ColorEdit4("Hover Bg", &btn->hoverBgColor.x);
						ImGui::ColorEdit4("Pressed Bg", &btn->pressedBgColor.x);
						ImGui::ColorEdit4("Border Color", &btn->borderColor.x);
					}
					ImGui::ColorEdit4("Normal Text Color", &btn->normalTextColor.x);
					ImGui::ColorEdit4("Hover Text Color", &btn->hoverTextColor.x);

					int actionIdx = static_cast<int>(btn->actionType);
					const char* actionLabels[] = { "None (Handled by Component)", "LoadScene", "ReloadScene", "QuitGame" };
					if (ImGui::Combo("OnClick Action", &actionIdx, actionLabels, 4))
					{
						btn->actionType = static_cast<UIButtonActionType>(actionIdx);
					}
					if (btn->actionType == UIButtonActionType::LoadScene)
					{
						char targetBuf[128] = {};
						std::snprintf(targetBuf, sizeof(targetBuf), "%s", btn->actionTarget.c_str());
						if (ImGui::InputText("Target Scene", targetBuf, sizeof(targetBuf)))
						{
							btn->actionTarget = targetBuf;
						}
					}

					ImGui::TextDisabled("Keyboard Shortcuts:");
					for (size_t kIdx = 0; kIdx < btn->submitKeys.size(); )
					{
						ImGui::PushID(static_cast<int>(kIdx));
						ImGui::BulletText("%s", ImGui::GetKeyName(static_cast<ImGuiKey>(btn->submitKeys[kIdx])));
						ImGui::SameLine();
						const bool removed = ImGui::SmallButton("Remove");
						ImGui::PopID();
						if (removed)
						{
							btn->submitKeys.erase(btn->submitKeys.begin() + static_cast<ptrdiff_t>(kIdx));
							continue;
						}
						++kIdx;
					}
					if (!btn->isCapturingSubmitKey)
					{
						if (ImGui::SmallButton("Add Shortcut Key")) btn->isCapturingSubmitKey = true;
					}
					else
					{
						ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Press any keyboard key...");
						ImGui::SameLine();
						if (ImGui::SmallButton("Cancel##SubmitKey"))
						{
							btn->isCapturingSubmitKey = false;
						}
						else
						{
							for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_GamepadStart; ++key)
							{
								if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(key), false))
								{
									if (std::find(btn->submitKeys.begin(), btn->submitKeys.end(), key) == btn->submitKeys.end())
									{
										btn->submitKeys.push_back(key);
									}
									btn->isCapturingSubmitKey = false;
									break;
								}
							}
						}
					}
				}
				else if (auto* img = std::get_if<UIImageData>(&elem.data))
				{
					char texBuf[260] = {};
					std::snprintf(texBuf, sizeof(texBuf), "%s", img->texturePath.c_str());
					if (ImGui::InputText("Texture Path", texBuf, sizeof(texBuf)))
					{
						img->texturePath = texBuf;
						m_textureCache.erase(img->texturePath);
					}
					ImGui::ColorEdit4("Tint", &img->tint.x);
				}
				else if (auto* txt = std::get_if<UITextData>(&elem.data))
				{
					char txtBuf[256] = {};
					std::snprintf(txtBuf, sizeof(txtBuf), "%s", txt->text.c_str());
					if (ImGui::InputText("Text", txtBuf, sizeof(txtBuf))) txt->text = txtBuf;
					ImGui::DragFloat("Font Scale", &txt->fontScale, 0.02f, 0.1f, 4.0f);
					ImGui::DragFloat2("Text Offset", &txt->textOffset.x, 1.0f);
					ImGui::ColorEdit4("Color", &txt->color.x);
					ImGui::Checkbox("Centered", &txt->centered);
				}

				if (ImGui::SmallButton("Delete Widget"))
				{
					deleteIdx = i;
				}
				ImGui::Unindent(10.0f);
			}
			ImGui::PopID();
		}

		if (deleteIdx >= 0 && deleteIdx < static_cast<int>(m_elements.size()))
		{
			m_elements.erase(m_elements.begin() + deleteIdx);
			if (m_selectedElementIndex >= static_cast<int>(m_elements.size()))
			{
				m_selectedElementIndex = static_cast<int>(m_elements.size()) - 1;
			}
		}
	}
#else
	void UIComponent::OnInspectorGUI(GameContext& /*gameContext*/)
	{
	}
#endif
}
