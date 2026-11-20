#include "pch.h"
#include "Components/QuickSlotHUDComponent.h"
#include "Common/StringUtils.h"
#include "Components/HudVisibility.h"
#include "Components/StaticModelComponent.h"
#include "Components/UIButtonComponent.h"
#include "DebugingTools/DebugUIManager.h"
#include "DebugingTools/EditorUtils.h"
#include "Entities/Actor.h"
#include "Framework/Game.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#include "ImGui/ImGuizmo.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <wrl/client.h>

namespace HEIN
{
	static std::unordered_map<std::string, QuickSlotHUDComponent::SlotProviderFn>& GetSlotProviderRegistry()
{
	static std::unordered_map<std::string, QuickSlotHUDComponent::SlotProviderFn> s_registry;
	return s_registry;
}

static float DistToSegment(float px, float py, float ax, float ay, float bx, float by)
{
	const float abx = bx - ax;
	const float aby = by - ay;
	const float apx = px - ax;
	const float apy = py - ay;
	const float lenSq = abx * abx + aby * aby;
	const float t = (lenSq > 1e-6f) ? std::clamp((apx * abx + apy * aby) / lenSq, 0.0f, 1.0f) : 0.0f;
	const float dx = px - (ax + abx * t);
	const float dy = py - (ay + aby * t);
	return std::sqrt(dx * dx + dy * dy);
}

static float DistToHexBorder(float px, float py, float cx, float cy, float r)
{
	const float qx = std::abs(px - cx);
	const float qy = std::abs(py - cy);
	const float apothem = r * 0.8660254f;
	const float d = std::max(qx, qx * 0.5f + qy * 0.8660254f) - apothem;
	return std::abs(d);
}

static void AccumulateGlow(float& intensity, float dist, float coreWidth, float haloWidth, float strength)
{
	if (dist < coreWidth)
	{
		intensity = std::max(intensity, strength);
	}
	else if (dist < coreWidth + haloWidth)
	{
		const float k = 1.0f - (dist - coreWidth) / haloWidth;
		intensity = std::max(intensity, strength * k * k);
	}
}

static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> CreateSolidWhiteSRV(ID3D11Device* device)
{
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
	if (!device) return srv;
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
	D3D11_SUBRESOURCE_DATA initData = { &pixel, sizeof(uint32_t), 0 };
	Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
	if (SUCCEEDED(device->CreateTexture2D(&desc, &initData, &tex)))
	{
		device->CreateShaderResourceView(tex.Get(), nullptr, &srv);
	}
	return srv;
}

static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> CreateProceduralCrestSRV(ID3D11Device* device, const std::string& style)
{
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
	if (!device) return srv;
	constexpr int kSize = 128;
	std::vector<uint32_t> pixels(static_cast<size_t>(kSize * kSize), 0);

	for (int y = 0; y < kSize; ++y)
	{
		const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kSize);
		for (int x = 0; x < kSize; ++x)
		{
			const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kSize);
			const float dx = u - 0.5f;
			const float dy = v - 0.5f;
			const float rad = std::sqrt(dx * dx + dy * dy);

			float baseAlpha = std::clamp(1.0f - (rad / 0.48f), 0.0f, 1.0f);
			float medallion = 0.0f;
			if (rad < 0.46f)
			{
				medallion = 0.14f + 0.14f * baseAlpha;
			}
			AccumulateGlow(medallion, std::abs(rad - 0.43f), 0.008f, 0.018f, 0.55f);
			AccumulateGlow(medallion, std::abs(rad - 0.37f), 0.004f, 0.012f, 0.30f);

			float sigil = 0.0f;
			if (style == "Fan")
			{
				AccumulateGlow(sigil, std::hypot(u - 0.25f, v - 0.68f), 0.032f, 0.045f, 0.95f);
				const float angles[3] = { -0.82f, -0.45f, -0.08f };
				for (float ang : angles)
				{
					const float tx = 0.25f + std::cos(ang) * 0.52f;
					const float ty = 0.68f + std::sin(ang) * 0.52f;
					AccumulateGlow(sigil, DistToSegment(u, v, 0.25f, 0.68f, tx, ty), 0.012f, 0.028f, 0.92f);
					AccumulateGlow(sigil, std::hypot(u - tx, v - ty), 0.020f, 0.030f, 1.0f);
				}
			}
			else if (style == "Barrier")
			{
				AccumulateGlow(sigil, DistToHexBorder(u, v, 0.50f, 0.50f, 0.14f), 0.009f, 0.020f, 0.95f);
				const float hexDist = 0.242f;
				for (int k = 0; k < 6; ++k)
				{
					const float a = static_cast<float>(k) * 1.04719755f;
					AccumulateGlow(sigil, DistToHexBorder(u, v, 0.50f + std::cos(a) * hexDist, 0.50f + std::sin(a) * hexDist, 0.12f), 0.007f, 0.016f, 0.72f);
				}
				AccumulateGlow(sigil, std::abs(rad - 0.36f), 0.008f, 0.022f, 0.85f);
			}
			else if (style == "Fireball")
			{
				const float orbD = std::hypot(u - 0.48f, v - 0.52f);
				AccumulateGlow(sigil, orbD, 0.13f, 0.09f, 1.0f);
				AccumulateGlow(sigil, std::abs(orbD - 0.24f), 0.012f, 0.025f, 0.85f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.48f, 0.34f, 0.22f, 0.18f), 0.016f, 0.032f, 0.90f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.60f, 0.44f, 0.78f, 0.26f), 0.014f, 0.028f, 0.85f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.36f, 0.56f, 0.18f, 0.40f), 0.014f, 0.028f, 0.85f);
			}
			else if (style == "Meteor")
			{
				AccumulateGlow(sigil, DistToSegment(u, v, 0.78f, 0.20f, 0.34f, 0.64f), 0.026f, 0.055f, 0.95f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.82f, 0.32f, 0.42f, 0.70f), 0.010f, 0.028f, 0.75f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.66f, 0.16f, 0.28f, 0.56f), 0.010f, 0.028f, 0.75f);
				AccumulateGlow(sigil, std::hypot(u - 0.33f, v - 0.66f), 0.068f, 0.060f, 1.0f);
				AccumulateGlow(sigil, std::abs(std::hypot((u - 0.33f) * 0.75f, (v - 0.72f) * 1.6f) - 0.18f), 0.008f, 0.020f, 0.70f);
			}
			else if (style == "Flask")
			{
				AccumulateGlow(sigil, std::abs(u - 0.50f) < 0.07f ? std::abs(v - 0.24f) : 1.0f, 0.020f, 0.024f, 0.88f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.43f, 0.24f, 0.43f, 0.36f), 0.012f, 0.020f, 0.90f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.57f, 0.24f, 0.57f, 0.36f), 0.012f, 0.020f, 0.90f);
				const float bulbD = std::hypot(u - 0.50f, v - 0.58f);
				AccumulateGlow(sigil, std::abs(bulbD - 0.20f), 0.014f, 0.024f, 0.96f);
				if (bulbD < 0.18f && v > 0.54f) sigil = std::max(sigil, 0.72f);
			}
			else if (style == "Sword")
			{
				AccumulateGlow(sigil, DistToSegment(u, v, 0.24f, 0.76f, 0.76f, 0.22f), 0.018f, 0.028f, 0.96f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.28f, 0.54f, 0.46f, 0.72f), 0.014f, 0.024f, 0.92f);
				AccumulateGlow(sigil, std::hypot(u - 0.23f, v - 0.77f), 0.026f, 0.026f, 0.90f);
			}
			else if (style == "Shield")
			{
				AccumulateGlow(sigil, DistToSegment(u, v, 0.30f, 0.26f, 0.70f, 0.26f), 0.013f, 0.024f, 0.94f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.30f, 0.26f, 0.33f, 0.54f), 0.013f, 0.024f, 0.94f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.70f, 0.26f, 0.67f, 0.54f), 0.013f, 0.024f, 0.94f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.33f, 0.54f, 0.50f, 0.76f), 0.013f, 0.024f, 0.94f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.67f, 0.54f, 0.50f, 0.76f), 0.013f, 0.024f, 0.94f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.50f, 0.32f, 0.50f, 0.68f), 0.008f, 0.018f, 0.68f);
			}
			else if (style == "Bolt")
			{
				AccumulateGlow(sigil, DistToSegment(u, v, 0.24f, 0.76f, 0.76f, 0.24f), 0.016f, 0.036f, 0.96f);
				AccumulateGlow(sigil, std::abs(u - 0.68f) + std::abs(v - 0.32f), 0.06f, 0.045f, 0.85f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.56f, 0.24f, 0.80f, 0.24f), 0.006f, 0.016f, 0.75f);
				AccumulateGlow(sigil, DistToSegment(u, v, 0.68f, 0.12f, 0.68f, 0.36f), 0.006f, 0.016f, 0.75f);
			}
			else
			{
				const float diamondDist = std::abs(std::abs(dx) + std::abs(dy) - 0.24f);
				AccumulateGlow(sigil, diamondDist, 0.011f, 0.024f, 0.92f);
				AccumulateGlow(sigil, rad, 0.05f, 0.05f, 0.75f);
			}

			const float finalVal = std::clamp(medallion * 0.45f + sigil, 0.0f, 1.0f);
			const float finalAlpha = (rad > 0.48f) ? 0.0f : std::clamp(0.45f * (1.0f - rad / 0.48f) + sigil * 0.95f, 0.0f, 1.0f);
			const uint8_t c = static_cast<uint8_t>(std::round(finalVal * 255.0f));
			const uint8_t a = static_cast<uint8_t>(std::round(finalAlpha * 255.0f));
			pixels[static_cast<size_t>(y * kSize + x)] =
				(static_cast<uint32_t>(a) << 24) |
				(static_cast<uint32_t>(c) << 16) |
				(static_cast<uint32_t>(c) << 8) |
				static_cast<uint32_t>(c);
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
	D3D11_SUBRESOURCE_DATA initData = { pixels.data(), static_cast<UINT>(kSize * sizeof(uint32_t)), 0 };
	Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
	if (SUCCEEDED(device->CreateTexture2D(&desc, &initData, &tex)))
	{
		device->CreateShaderResourceView(tex.Get(), nullptr, &srv);
	}
	return srv;
}

	struct QuickSlotHUDComponent::QuickSlotResources
	{
		std::unique_ptr<DirectX::SpriteBatch> spriteBatch;
		std::shared_ptr<DirectX::SpriteFont> font;
		std::wstring loadedFontPath;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> whiteTex;
		std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> crestTextures;
		std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> customTextures;
		ID3D11Device* cachedDevice = nullptr;

		void Reset()
		{
			spriteBatch.reset();
			font.reset();
			loadedFontPath.clear();
			whiteTex.Reset();
			crestTextures.clear();
			customTextures.clear();
			cachedDevice = nullptr;
		}

		ID3D11ShaderResourceView* GetOrLoadTexture(const std::wstring& path)
		{
			if (!cachedDevice || path.empty()) return nullptr;
			auto it = customTextures.find(path);
			if (it != customTextures.end())
			{
				return it->second.Get();
			}
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
			TryLoadCachedTextureFile(cachedDevice, path, srv.ReleaseAndGetAddressOf());
			customTextures[path] = srv;
			return srv.Get();
		}
	};

	void QuickSlotHUDComponent::RegisterSlotProvider(const std::string& groupKey, SlotProviderFn provider)
	{
		if (groupKey.empty()) return;
		GetSlotProviderRegistry()[groupKey] = std::move(provider);
	}

	void QuickSlotHUDComponent::UnregisterSlotProvider(const std::string& groupKey)
	{
		GetSlotProviderRegistry().erase(groupKey);
	}

	bool QuickSlotHUDComponent::HasSlotProvider(const std::string& groupKey)
	{
		return GetSlotProviderRegistry().find(groupKey) != GetSlotProviderRegistry().end();
	}

	QuickSlotHUDComponent* QuickSlotHUDComponent::EnsureGroupBar(Actor* actor, const std::string& groupKey)
	{
		if (!actor) return nullptr;
		const auto existing = actor->GetComponents<QuickSlotHUDComponent>();
		for (auto* bar : existing)
		{
			if (bar && bar->GetSlotGroupKey() == groupKey)
			{
				return bar;
			}
		}
		auto* bar = actor->AddComponent<QuickSlotHUDComponent>();
		if (bar)
		{
			bar->SetSlotGroupKey(groupKey);
			bar->SetUseExternalProvider(true);
		}
		return bar;
	}

	QuickSlotHUDComponent::QuickSlotHUDComponent(Actor* owner)
		: IComponent(owner)
	{
	}

	bool QuickSlotHUDComponent::ResolveLiveSyncState(QuickSlotSyncState& outState) const
	{
		if (m_useExternalProvider && m_owner != nullptr && !m_slotGroupKey.empty())
		{
			const auto& reg = GetSlotProviderRegistry();
			auto it = reg.find(m_slotGroupKey);
			if (it != reg.end() && it->second && it->second(m_owner, m_slotGroupKey, outState))
			{
				return !outState.slots.empty();
			}
		}

		if (!m_authoredSlots.empty())
		{
			outState.slots = m_authoredSlots;
			outState.activeIndex = std::clamp(m_activeIndex, 0, static_cast<int>(m_authoredSlots.size()) - 1);
			outState.alertFlashTimer = 0.0f;
			return true;
		}
		return false;
	}

	size_t QuickSlotHUDComponent::GetEffectiveSlotCount() const
	{
		QuickSlotSyncState state;
		if (ResolveLiveSyncState(state))
		{
			return state.slots.size();
		}
		return 3u;
	}

	void QuickSlotHUDComponent::ComputeSlotRefPos(size_t index, float& outX, float& outY) const
	{
		const float step = m_slotSize + m_slotGap;
		switch (m_layout)
		{
		case QuickSlotLayout::Vertical:
			outX = m_position.x;
			outY = m_position.y + static_cast<float>(index) * step;
			break;
		case QuickSlotLayout::Grid:
		{
			const int cols = std::max(1, m_gridColumns);
			const size_t col = index % static_cast<size_t>(cols);
			const size_t row = index / static_cast<size_t>(cols);
			outX = m_position.x + static_cast<float>(col) * step;
			outY = m_position.y + static_cast<float>(row) * step;
			break;
		}
		case QuickSlotLayout::Cross:
		{
			// Diamond / D-pad cross inside [m_position, m_position + 3*step]: Top, Right, Bottom, Left
			if (index == 0)      { outX = m_position.x + step; outY = m_position.y; }
			else if (index == 1) { outX = m_position.x + step * 2.0f; outY = m_position.y + step; }
			else if (index == 2) { outX = m_position.x + step; outY = m_position.y + step * 2.0f; }
			else if (index == 3) { outX = m_position.x; outY = m_position.y + step; }
			else
			{
				outX = m_position.x + static_cast<float>(index - 1) * step;
				outY = m_position.y + step;
			}
			break;
		}
		case QuickSlotLayout::Horizontal:
		default:
			outX = m_position.x + static_cast<float>(index) * step;
			outY = m_position.y;
			break;
		}
	}

	void QuickSlotHUDComponent::ComputeGroupRefRect(size_t slotCount, float& outX, float& outY, float& outW, float& outH) const
	{
		const size_t count = std::max<size_t>(1, slotCount);
		outX = m_position.x;
		outY = m_position.y;
		float maxX = m_position.x + m_slotSize;
		float maxY = m_position.y + m_slotSize;
		for (size_t i = 0; i < count; ++i)
		{
			float sx = 0.0f;
			float sy = 0.0f;
			ComputeSlotRefPos(i, sx, sy);
			maxX = std::max(maxX, sx + m_slotSize);
			maxY = std::max(maxY, sy + m_slotSize);
		}
		outW = std::max(m_slotSize, maxX - outX);
		outH = std::max(m_slotSize, maxY - outY);
	}

	void QuickSlotHUDComponent::EnsureResources(GameContext& gameContext)
	{
		ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		if (!device || !context) return;

		if (!m_resources)
		{
			m_resources = std::make_shared<QuickSlotResources>();
			std::weak_ptr<QuickSlotResources> weakRes = m_resources;
			Game::RegisterDeviceCleanupCallback([weakRes]()
			{
				if (auto res = weakRes.lock())
				{
					res->Reset();
				}
			});
		}

		if (m_resources->cachedDevice != device)
		{
			m_resources->Reset();
			m_resources->cachedDevice = device;
			m_resources->spriteBatch = std::make_unique<DirectX::SpriteBatch>(context);
			m_resources->whiteTex = CreateSolidWhiteSRV(device);
			for (const char* styleName : { "Generic", "Bolt", "Fan", "Barrier", "Fireball", "Meteor", "Flask", "Sword", "Shield" })
			{
				m_resources->crestTextures[styleName] = CreateProceduralCrestSRV(device, styleName);
			}
		}

		if (m_resources->loadedFontPath != m_spriteFontPath)
		{
			m_resources->font.reset();
			m_resources->loadedFontPath = m_spriteFontPath;
			const std::wstring targetFont = m_spriteFontPath.empty() ? L"Resources/Font/Cinzel-Bold.spritefont" : m_spriteFontPath;
			m_resources->font = UIButtonComponent::GetOrCreateFont(device, targetFont);
		}
	}

	void QuickSlotHUDComponent::Start()
	{
	}

	void QuickSlotHUDComponent::Update(float deltaTime)
	{
		for (auto& slot : m_authoredSlots)
		{
			if (slot.cooldownRemaining > 0.0f)
			{
				slot.cooldownRemaining = std::max(0.0f, slot.cooldownRemaining - deltaTime);
			}
		}
	}

	void QuickSlotHUDComponent::Draw2D(GameContext& gameContext)
	{
		if (!m_isVisible || !gameContext.showUI || gameContext.isSceneViewPass || !m_owner || !m_owner->IsActive())
		{
			return;
		}

		const bool isEditingThis =
#if HEIN_WITH_EDITOR
			(gameContext.isEditorMode && HEIN::g_ActiveGizmoTarget == this);
#else
			false;
#endif
		if (!isEditingThis && !ShouldRenderActorHUD(m_owner, m_visibilityMode, gameContext))
		{
			return;
		}

		static const std::vector<QuickSlotDef> kEditorPreviewSlots = []()
		{
			std::vector<QuickSlotDef> slots(3);
			slots[0].displayName = "Slot 1 (Preview)";
			slots[0].iconStyle = "Sword";
			slots[0].badgeText = "1";
			slots[1].displayName = "Slot 2";
			slots[1].iconStyle = "Flask";
			slots[1].badgeText = "x3";
			slots[2].displayName = "Slot 3";
			slots[2].iconStyle = "Bolt";
			slots[2].badgeText = "20";
			return slots;
		}();

		QuickSlotSyncState state;
		const bool hasRealSlots = ResolveLiveSyncState(state);
		if (!hasRealSlots)
		{
			if (!isEditingThis)
			{
				return;
			}
			state.slots = kEditorPreviewSlots;
			state.activeIndex = 0;
		}
		if (state.slots.empty())
		{
			return;
		}
		const bool isPreviewOnly = !hasRealSlots;

		ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		if (!device || !context)
		{
			return;
		}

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
		if (vp.Width <= 0.0f || vp.Height <= 0.0f)
		{
			return;
		}

		EnsureResources(gameContext);
		if (!m_resources || !m_resources->spriteBatch || !m_resources->whiteTex)
		{
			return;
		}

		const float scaleX = vp.Width / kRefWidth;
		const float scaleY = vp.Height / kRefHeight;
		const float uiScale = std::max(0.45f, std::min(scaleX, scaleY));

		const int activeIdx = std::clamp(state.activeIndex, 0, static_cast<int>(state.slots.size()) - 1);
		const QuickSlotDef& active = state.slots[static_cast<size_t>(activeIdx)];
		const bool isFlashingAlert = (state.alertFlashTimer > 0.0f);

		DirectX::SimpleMath::Vector4 frameColor = m_selectedBorderColor;
		if (isFlashingAlert)
		{
			const float pulse = 0.65f + 0.35f * std::sin(state.alertFlashTimer * 36.0f);
			frameColor = DirectX::SimpleMath::Vector4(
				state.alertFlashColor.x, state.alertFlashColor.y, state.alertFlashColor.z,
				std::clamp(pulse, 0.55f, 1.0f));
		}
		else if (!active.isAffordable)
		{
			frameColor = DirectX::SimpleMath::Vector4(0.45f, 0.45f, 0.48f, 0.88f);
		}

		const auto toRect = [](float x, float y, float w, float h) -> RECT
		{
			RECT r;
			r.left = static_cast<LONG>(std::round(x));
			r.top = static_cast<LONG>(std::round(y));
			r.right = static_cast<LONG>(std::round(x + w));
			r.bottom = static_cast<LONG>(std::round(y + h));
			return r;
		};

		const auto drawBox = [&](float x, float y, float w, float h, float borderPx,
			const DirectX::SimpleMath::Vector4& bgCol, const DirectX::SimpleMath::Vector4& borderCol)
		{
			ID3D11ShaderResourceView* white = m_resources->whiteTex.Get();
			if (bgCol.w > 0.001f)
			{
				m_resources->spriteBatch->Draw(white, toRect(x, y, w, h), nullptr, bgCol);
			}
			const float b = std::max(1.0f, borderPx);
			if (borderCol.w > 0.001f)
			{
				m_resources->spriteBatch->Draw(white, toRect(x, y, w, b), nullptr, borderCol);
				m_resources->spriteBatch->Draw(white, toRect(x, y + h - b, w, b), nullptr, borderCol);
				m_resources->spriteBatch->Draw(white, toRect(x, y, b, h), nullptr, borderCol);
				m_resources->spriteBatch->Draw(white, toRect(x + w - b, y, b, h), nullptr, borderCol);
			}
		};

		const auto getCrestSRV = [&](const std::string& style) -> ID3D11ShaderResourceView*
		{
			auto it = m_resources->crestTextures.find(style);
			if (it != m_resources->crestTextures.end() && it->second)
			{
				return it->second.Get();
			}
			auto defIt = m_resources->crestTextures.find("Generic");
			return (defIt != m_resources->crestTextures.end()) ? defIt->second.Get() : nullptr;
		};

		ID3D11ShaderResourceView* customBgTex = m_resources->GetOrLoadTexture(m_slotBgTexPath);
		ID3D11ShaderResourceView* customFrameTex = m_resources->GetOrLoadTexture(m_slotFrameTexPath);
		ID3D11ShaderResourceView* customSelectedFrameTex = m_resources->GetOrLoadTexture(m_selectedFrameTexPath);

		const float slotSizePx = m_slotSize * uiScale;
		const float padPx = m_slotPadding * uiScale;
		const float borderPx = std::max(1.0f, m_borderThickness * uiScale);

		context->OMSetDepthStencilState(gameContext.commonStates.DepthNone(), 0);
		m_resources->spriteBatch->Begin(DirectX::SpriteSortMode_Deferred, gameContext.commonStates.NonPremultiplied());

		const auto drawText = [&](const wchar_t* text, float x, float y, float fontScale, const DirectX::SimpleMath::Vector4& col)
		{
			if (!m_resources->font || !text || !*text) return;
			const DirectX::SimpleMath::Vector4 shadowCol(0.0f, 0.0f, 0.0f, 0.90f);
			const float shadowOff = std::max(1.0f, 1.5f * uiScale);
			m_resources->font->DrawString(
				m_resources->spriteBatch.get(), text,
				DirectX::SimpleMath::Vector2(x + shadowOff, y + shadowOff),
				shadowCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, fontScale);
			m_resources->font->DrawString(
				m_resources->spriteBatch.get(), text,
				DirectX::SimpleMath::Vector2(x, y),
				col, 0.0f, DirectX::SimpleMath::Vector2::Zero, fontScale);
		};

		float groupRefX = 0.0f, groupRefY = 0.0f, groupRefW = 0.0f, groupRefH = 0.0f;
		ComputeGroupRefRect(state.slots.size(), groupRefX, groupRefY, groupRefW, groupRefH);

		for (size_t i = 0; i < state.slots.size(); ++i)
		{
			const QuickSlotDef& entry = state.slots[i];
			const bool isSelected = (static_cast<int>(i) == activeIdx);

			float refSlotX = 0.0f, refSlotY = 0.0f;
			ComputeSlotRefPos(i, refSlotX, refSlotY);

			const float sx = refSlotX * scaleX;
			const float sy = (refSlotY * scaleY) - (isSelected ? 6.0f * uiScale : 0.0f);

			const DirectX::SimpleMath::Vector4 slotBorder = isSelected ? frameColor : m_unselectedBorderColor;
			if (customBgTex != nullptr)
			{
				m_resources->spriteBatch->Draw(customBgTex, toRect(sx, sy, slotSizePx, slotSizePx), nullptr,
					DirectX::SimpleMath::Vector4(1.0f, 1.0f, 1.0f, isPreviewOnly ? 0.65f : 1.0f));
			}
			else
			{
				DirectX::SimpleMath::Vector4 bg = m_slotBgColor;
				if (isPreviewOnly) bg.w *= 0.65f;
				drawBox(sx, sy, slotSizePx, slotSizePx, isSelected ? borderPx : std::max(1.0f, borderPx * 0.7f), bg, slotBorder);
			}

			if (isSelected && customSelectedFrameTex == nullptr && customFrameTex == nullptr)
			{
				const DirectX::SimpleMath::Vector4 innerBevel(slotBorder.x * 0.55f, slotBorder.y * 0.55f, slotBorder.z * 0.55f, 0.50f);
				drawBox(sx + borderPx * 1.5f, sy + borderPx * 1.5f, slotSizePx - borderPx * 3.0f, slotSizePx - borderPx * 3.0f, 1.0f,
					DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f), innerBevel);
			}

			ID3D11ShaderResourceView* iconTex = m_resources->GetOrLoadTexture(entry.iconTexPath);
			DirectX::SimpleMath::Vector4 crestTint = (iconTex != nullptr)
				? DirectX::SimpleMath::Vector4(1.0f, 1.0f, 1.0f, 1.0f)
				: entry.accentColor;
			if (iconTex == nullptr)
			{
				iconTex = getCrestSRV(entry.iconStyle);
			}

			if (iconTex != nullptr)
			{
				if (isSelected && isFlashingAlert)
				{
					crestTint = state.alertFlashColor;
				}
				else if (!entry.isAffordable)
				{
					crestTint.x *= 0.42f;
					crestTint.y *= 0.42f;
					crestTint.z *= 0.42f;
					crestTint.w *= 0.65f;
				}
				else if (!isSelected)
				{
					crestTint.w *= 0.78f;
				}
				if (isPreviewOnly)
				{
					crestTint.w *= 0.7f;
				}
				m_resources->spriteBatch->Draw(
					iconTex,
					toRect(sx + padPx, sy + padPx, std::max(4.0f, slotSizePx - padPx * 2.0f), std::max(4.0f, slotSizePx - padPx * 2.0f)),
					nullptr,
					crestTint);
			}

			ID3D11ShaderResourceView* frameTex = (isSelected && customSelectedFrameTex) ? customSelectedFrameTex : customFrameTex;
			if (frameTex != nullptr)
			{
				m_resources->spriteBatch->Draw(frameTex, toRect(sx, sy, slotSizePx, slotSizePx), nullptr, slotBorder);
			}

			if (entry.cooldownDuration > 0.0f && entry.cooldownRemaining > 0.0f)
			{
				const float cdRatio = std::clamp(entry.cooldownRemaining / entry.cooldownDuration, 0.0f, 1.0f);
				const float cdH = slotSizePx * cdRatio;
				m_resources->spriteBatch->Draw(
					m_resources->whiteTex.Get(),
					toRect(sx, sy + (slotSizePx - cdH), slotSizePx, cdH),
					nullptr,
					DirectX::SimpleMath::Vector4(0.02f, 0.02f, 0.04f, 0.68f));
			}

			if (m_showSlotKeys)
			{
				std::wstring keyLabel;
				if (!entry.keybindLabel.empty())
				{
					keyLabel = StringUtils::ToWString(entry.keybindLabel);
				}
				else
				{
					wchar_t slotKeyBuf[16];
					swprintf_s(slotKeyBuf, L"[%zu]", i + 1);
					keyLabel = slotKeyBuf;
				}
				drawText(keyLabel.c_str(), sx + slotSizePx - 24.0f * uiScale * m_fontScale, sy + slotSizePx - 20.0f * uiScale * m_fontScale,
					0.46f * uiScale * m_fontScale,
					isSelected ? DirectX::SimpleMath::Vector4(0.98f, 0.88f, 0.48f, 1.0f) : DirectX::SimpleMath::Vector4(0.75f, 0.72f, 0.64f, 0.85f));
			}

			if (m_showBadge && !entry.badgeText.empty())
			{
				const std::wstring wBadge = StringUtils::ToWString(entry.badgeText);
				const DirectX::SimpleMath::Vector4 badgeCol = (isSelected && isFlashingAlert)
					? state.alertFlashColor
					: (entry.isAffordable ? DirectX::SimpleMath::Vector4(0.45f, 0.88f, 1.0f, 0.98f)
						: DirectX::SimpleMath::Vector4(0.95f, 0.42f, 0.38f, 0.95f));
				drawText(wBadge.c_str(), sx + 5.0f * uiScale, sy + 3.0f * uiScale, 0.50f * uiScale * m_fontScale, badgeCol);
			}
		}

		const float textBaseX = groupRefX * scaleX;
		float textNextY = (groupRefY + groupRefH) * scaleY + 6.0f * uiScale;
		if (m_showActiveTitle && !active.displayName.empty())
		{
			const std::wstring wName = StringUtils::ToWString(active.displayName);
			drawText(wName.c_str(), textBaseX, textNextY, 0.72f * uiScale * m_fontScale, m_titleColor);
			textNextY += 32.0f * uiScale * m_fontScale;
		}

		if (m_showControlHint && !m_hintText.empty())
		{
			std::string formattedHint = m_hintText;
			const size_t phPos = formattedHint.find("%d");
			if (phPos != std::string::npos)
			{
				formattedHint.replace(phPos, 2, std::to_string(state.slots.size()));
			}
			const std::wstring wHint = StringUtils::ToWString(formattedHint);
			drawText(wHint.c_str(), textBaseX, textNextY, 0.48f * uiScale * m_fontScale, m_hintColor);
		}

		m_resources->spriteBatch->End();
		context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
	}

	nlohmann::json QuickSlotHUDComponent::Serialize()
	{
		nlohmann::json data = IComponent::Serialize();
		data["SlotGroupKey"] = m_slotGroupKey;
		data["UseExternalProvider"] = m_useExternalProvider;
		data["ActiveIndex"] = m_activeIndex;
		data["IsVisible"] = m_isVisible;
		data["VisibilityMode"] = static_cast<int>(m_visibilityMode);
		data["Layout"] = static_cast<int>(m_layout);
		data["GridColumns"] = m_gridColumns;
		data["PosX"] = m_position.x;
		data["PosY"] = m_position.y;
		data["SlotSize"] = m_slotSize;
		data["SlotGap"] = m_slotGap;
		data["SlotPadding"] = m_slotPadding;
		data["BorderThickness"] = m_borderThickness;
		data["FontScale"] = m_fontScale;
		data["ShowSlotKeys"] = m_showSlotKeys;
		data["ShowBadge"] = m_showBadge;
		data["ShowActiveTitle"] = m_showActiveTitle;
		data["ShowControlHint"] = m_showControlHint;
		data["HintText"] = m_hintText;

		nlohmann::json authoredArr = nlohmann::json::array();
		for (const auto& s : m_authoredSlots)
		{
			nlohmann::json item;
			item["DisplayName"] = s.displayName;
			item["BadgeText"] = s.badgeText;
			item["KeybindLabel"] = s.keybindLabel;
			item["IconStyle"] = s.iconStyle;
			item["IconTexPath"] = StringUtils::ToString(s.iconTexPath);
			item["CooldownDuration"] = s.cooldownDuration;
			item["IsAffordable"] = s.isAffordable;
			item["AccentColor"] = { s.accentColor.x, s.accentColor.y, s.accentColor.z, s.accentColor.w };
			authoredArr.push_back(item);
		}
		data["AuthoredSlots"] = authoredArr;

		data["SlotBgColor"] = { m_slotBgColor.x, m_slotBgColor.y, m_slotBgColor.z, m_slotBgColor.w };
		data["SelectedBorderColor"] = { m_selectedBorderColor.x, m_selectedBorderColor.y, m_selectedBorderColor.z, m_selectedBorderColor.w };
		data["UnselectedBorderColor"] = { m_unselectedBorderColor.x, m_unselectedBorderColor.y, m_unselectedBorderColor.z, m_unselectedBorderColor.w };
		data["TitleColor"] = { m_titleColor.x, m_titleColor.y, m_titleColor.z, m_titleColor.w };
		data["HintColor"] = { m_hintColor.x, m_hintColor.y, m_hintColor.z, m_hintColor.w };

		data["SlotBgTexPath"] = StringUtils::ToString(m_slotBgTexPath);
		data["SlotFrameTexPath"] = StringUtils::ToString(m_slotFrameTexPath);
		data["SelectedFrameTexPath"] = StringUtils::ToString(m_selectedFrameTexPath);
		data["SpriteFontPath"] = StringUtils::ToString(m_spriteFontPath);
		return data;
	}

	void QuickSlotHUDComponent::Deserialize(const nlohmann::json& data)
	{
		IComponent::Deserialize(data);
		if (!data.is_object()) return;

		if (data.contains("SlotGroupKey") && data["SlotGroupKey"].is_string()) m_slotGroupKey = data["SlotGroupKey"].get<std::string>();
		if (data.contains("UseExternalProvider")) m_useExternalProvider = data["UseExternalProvider"].get<bool>();
		if (data.contains("ActiveIndex")) m_activeIndex = data["ActiveIndex"].get<int>();
		if (data.contains("IsVisible")) m_isVisible = data["IsVisible"];
		if (data.contains("VisibilityMode")) m_visibilityMode = static_cast<HudVisibilityMode>(data["VisibilityMode"].get<int>());
		if (data.contains("Layout")) m_layout = static_cast<QuickSlotLayout>(data["Layout"].get<int>());
		if (data.contains("GridColumns")) m_gridColumns = std::max(1, data["GridColumns"].get<int>());
		if (data.contains("PosX")) m_position.x = data["PosX"];
		if (data.contains("PosY")) m_position.y = data["PosY"];
		if (data.contains("SlotSize")) m_slotSize = std::max(16.0f, data["SlotSize"].get<float>());
		if (data.contains("SlotGap")) m_slotGap = data["SlotGap"];
		if (data.contains("SlotPadding")) m_slotPadding = data["SlotPadding"];
		if (data.contains("BorderThickness")) m_borderThickness = data["BorderThickness"];
		if (data.contains("FontScale")) m_fontScale = std::max(0.2f, data["FontScale"].get<float>());
		if (data.contains("ShowSlotKeys")) m_showSlotKeys = data["ShowSlotKeys"];
		if (data.contains("ShowBadge")) m_showBadge = data["ShowBadge"];
		else if (data.contains("ShowManaCost")) m_showBadge = data["ShowManaCost"];
		if (data.contains("ShowActiveTitle")) m_showActiveTitle = data["ShowActiveTitle"];
		if (data.contains("ShowControlHint")) m_showControlHint = data["ShowControlHint"];
		if (data.contains("HintText") && data["HintText"].is_string()) m_hintText = data["HintText"].get<std::string>();

		auto readVec4 = [](const nlohmann::json& obj, const char* key, DirectX::SimpleMath::Vector4& outVec)
		{
			if (obj.contains(key) && obj[key].is_array() && obj[key].size() >= 4)
			{
				outVec = DirectX::SimpleMath::Vector4(
					obj[key][0].get<float>(),
					obj[key][1].get<float>(),
					obj[key][2].get<float>(),
					obj[key][3].get<float>());
			}
		};

		if (data.contains("AuthoredSlots") && data["AuthoredSlots"].is_array())
		{
			m_authoredSlots.clear();
			for (const auto& item : data["AuthoredSlots"])
			{
				if (!item.is_object()) continue;
				QuickSlotDef def;
				def.displayName = item.value("DisplayName", def.displayName);
				def.badgeText = item.value("BadgeText", def.badgeText);
				def.keybindLabel = item.value("KeybindLabel", def.keybindLabel);
				def.iconStyle = item.value("IconStyle", def.iconStyle);
				def.iconTexPath = StringUtils::ToWString(item.value("IconTexPath", std::string("")));
				def.cooldownDuration = item.value("CooldownDuration", 0.0f);
				def.isAffordable = item.value("IsAffordable", true);
				readVec4(item, "AccentColor", def.accentColor);
				m_authoredSlots.push_back(def);
			}
		}

		readVec4(data, "SlotBgColor", m_slotBgColor);
		readVec4(data, "SelectedBorderColor", m_selectedBorderColor);
		readVec4(data, "UnselectedBorderColor", m_unselectedBorderColor);
		readVec4(data, "TitleColor", m_titleColor);
		readVec4(data, "HintColor", m_hintColor);

		if (data.contains("SlotBgTexPath") && data["SlotBgTexPath"].is_string())
			m_slotBgTexPath = StringUtils::ToWString(data["SlotBgTexPath"].get<std::string>());
		if (data.contains("SlotFrameTexPath") && data["SlotFrameTexPath"].is_string())
			m_slotFrameTexPath = StringUtils::ToWString(data["SlotFrameTexPath"].get<std::string>());
		if (data.contains("SelectedFrameTexPath") && data["SelectedFrameTexPath"].is_string())
			m_selectedFrameTexPath = StringUtils::ToWString(data["SelectedFrameTexPath"].get<std::string>());
		if (data.contains("SpriteFontPath") && data["SpriteFontPath"].is_string())
			m_spriteFontPath = StringUtils::ToWString(data["SpriteFontPath"].get<std::string>());
	}

	void QuickSlotHUDComponent::InitializeAfterDeserialize(GameContext& gameContext)
	{
		Start();
		if (m_resources)
		{
			m_resources->customTextures.clear();
			m_resources->loadedFontPath.clear();
		}
		EnsureResources(gameContext);
	}

#if HEIN_WITH_EDITOR
	void QuickSlotHUDComponent::OnInspectorGUI(GameContext& gameContext)
	{
		const bool isActive = (HEIN::g_ActiveGizmoTarget == this);
		if (ImGui::RadioButton("Edit Quick Slots with Gizmo", isActive))
		{
			HEIN::g_ActiveGizmoTarget = this;
		}

		if (ImGui::CollapsingHeader("Quick Slot HUD", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Visible##QuickSlot", &m_isVisible);

			char keyBuf[64] = {};
			strncpy_s(keyBuf, m_slotGroupKey.c_str(), sizeof(keyBuf) - 1);
			if (ImGui::InputText("Slot Group Key", keyBuf, sizeof(keyBuf)))
			{
				m_slotGroupKey = keyBuf;
			}
			const char* presetKeys[] = { "Spells", "Items", "Skills", "Custom" };
			for (int k = 0; k < IM_ARRAYSIZE(presetKeys); ++k)
			{
				if (k > 0) ImGui::SameLine();
				if (ImGui::SmallButton(presetKeys[k]))
				{
					m_slotGroupKey = presetKeys[k];
				}
			}

			ImGui::Checkbox("Sync From Gameplay Provider", &m_useExternalProvider);
			QuickSlotSyncState liveState;
			const bool hasProviderData = m_useExternalProvider && HasSlotProvider(m_slotGroupKey) && ResolveLiveSyncState(liveState);
			if (m_useExternalProvider && HasSlotProvider(m_slotGroupKey))
			{
				ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f),
					hasProviderData ? "Provider '%s' connected (%zu live slots)." : "Provider '%s' registered (0 live slots on this actor; using Authored Slots fallback).",
					m_slotGroupKey.c_str(), liveState.slots.size());
			}
			else
			{
				ImGui::TextDisabled("Mode: Standalone Authored Slots (%zu defined).", m_authoredSlots.size());
			}

			const char* visModes[] = { "Always (Shared)", "Active / Selected Character Only" };
			int visIdx = static_cast<int>(m_visibilityMode);
			if (ImGui::Combo("HUD Visibility##QuickSlot", &visIdx, visModes, IM_ARRAYSIZE(visModes)))
			{
				m_visibilityMode = static_cast<HudVisibilityMode>(visIdx);
			}

			const char* layoutNames[] = { "Horizontal Row", "Vertical Column", "Grid", "Cross (4-Way D-Pad)" };
			int layoutIdx = static_cast<int>(m_layout);
			if (ImGui::Combo("Slot Layout", &layoutIdx, layoutNames, IM_ARRAYSIZE(layoutNames)))
			{
				m_layout = static_cast<QuickSlotLayout>(layoutIdx);
			}
			if (m_layout == QuickSlotLayout::Grid)
			{
				ImGui::SliderInt("Grid Columns", &m_gridColumns, 1, 8);
			}

			ImGui::DragFloat2("Screen Position (1280x720)", &m_position.x, 1.0f);
			ImGui::DragFloat("Slot Size", &m_slotSize, 0.5f, 16.0f, 300.0f);
			ImGui::DragFloat("Slot Gap", &m_slotGap, 0.5f, 0.0f, 100.0f);
			ImGui::DragFloat("Icon Padding", &m_slotPadding, 0.25f, 0.0f, 40.0f);
			ImGui::DragFloat("Border Thickness", &m_borderThickness, 0.1f, 0.5f, 12.0f);
			ImGui::DragFloat("Font Scale", &m_fontScale, 0.02f, 0.25f, 3.0f);

			ImGui::Checkbox("Show Key Labels", &m_showSlotKeys);
			ImGui::SameLine();
			ImGui::Checkbox("Show Badge / Cost", &m_showBadge);
			ImGui::Checkbox("Show Active Title", &m_showActiveTitle);
			ImGui::SameLine();
			ImGui::Checkbox("Show Control Hint", &m_showControlHint);

			char hintBuf[256] = {};
			strncpy_s(hintBuf, m_hintText.c_str(), sizeof(hintBuf) - 1);
			if (ImGui::InputText("Control Hint Text (%d = Slots)", hintBuf, sizeof(hintBuf)))
			{
				m_hintText = hintBuf;
			}

			if (ImGui::TreeNode("Authored Standalone Slots"))
			{
				if (!m_authoredSlots.empty())
				{
					ImGui::SliderInt("Active Authored Slot", &m_activeIndex, 0, static_cast<int>(m_authoredSlots.size() - 1));
				}
				if (ImGui::Button("+ Add Authored Slot"))
				{
					m_authoredSlots.push_back(QuickSlotDef());
				}
				HWND hwnd = gameContext.deviceResources.GetWindow();
				for (size_t i = 0; i < m_authoredSlots.size(); ++i)
				{
					ImGui::PushID(static_cast<int>(i));
					auto& s = m_authoredSlots[i];
					if (ImGui::TreeNode((s.displayName + "###QSlot_" + std::to_string(i)).c_str()))
					{
						char nBuf[64] = {};
						strncpy_s(nBuf, s.displayName.c_str(), sizeof(nBuf) - 1);
						if (ImGui::InputText("Display Name", nBuf, sizeof(nBuf))) s.displayName = nBuf;

						char bBuf[32] = {};
						strncpy_s(bBuf, s.badgeText.c_str(), sizeof(bBuf) - 1);
						if (ImGui::InputText("Badge Text (Cost/Qty)", bBuf, sizeof(bBuf))) s.badgeText = bBuf;

						char kBuf[32] = {};
						strncpy_s(kBuf, s.keybindLabel.c_str(), sizeof(kBuf) - 1);
						if (ImGui::InputText("Key Label Override", kBuf, sizeof(kBuf))) s.keybindLabel = kBuf;

						const char* kStyles[] = { "Generic", "Bolt", "Fan", "Barrier", "Fireball", "Meteor", "Flask", "Sword", "Shield" };
						int sIdx = 0;
						for (int k = 0; k < IM_ARRAYSIZE(kStyles); ++k)
						{
							if (s.iconStyle == kStyles[k]) { sIdx = k; break; }
						}
						if (ImGui::Combo("Procedural Icon Style", &sIdx, kStyles, IM_ARRAYSIZE(kStyles)))
						{
							s.iconStyle = kStyles[sIdx];
						}

						const std::string texUtf8 = StringUtils::ToString(s.iconTexPath);
						ImGui::Text("Custom Icon: %s", texUtf8.empty() ? "<Procedural>" : texUtf8.c_str());
						ImGui::SameLine();
						if (ImGui::SmallButton("Browse..."))
						{
							std::wstring picked = EditorUtils::OpenFileDialog(
								L"Image / DDS Files (*.dds;*.png;*.jpg;*.tga)\0*.dds;*.png;*.jpg;*.tga\0All Files\0*.*\0", hwnd);
							if (!picked.empty())
							{
								s.iconTexPath = EditorUtils::MakeRelativePath(picked);
								if (m_resources) m_resources->customTextures.clear();
							}
						}
						ImGui::SameLine();
						if (ImGui::SmallButton("Clear"))
						{
							s.iconTexPath.clear();
						}

						ImGui::Checkbox("Affordable / Enabled", &s.isAffordable);
						ImGui::DragFloat("Cooldown (s)", &s.cooldownDuration, 0.05f, 0.0f, 60.0f);
						ImGui::ColorEdit4("Accent Color", &s.accentColor.x);

						if (i > 0 && ImGui::SmallButton("Up"))
						{
							std::swap(m_authoredSlots[i], m_authoredSlots[i - 1]);
							ImGui::TreePop();
							ImGui::PopID();
							break;
						}
						ImGui::SameLine();
						if (i + 1 < m_authoredSlots.size() && ImGui::SmallButton("Down"))
						{
							std::swap(m_authoredSlots[i], m_authoredSlots[i + 1]);
							ImGui::TreePop();
							ImGui::PopID();
							break;
						}
						ImGui::SameLine();
						if (ImGui::SmallButton("Delete"))
						{
							m_authoredSlots.erase(m_authoredSlots.begin() + static_cast<ptrdiff_t>(i));
							m_activeIndex = m_authoredSlots.empty() ? 0 : std::clamp(m_activeIndex, 0, static_cast<int>(m_authoredSlots.size() - 1));
							ImGui::TreePop();
							ImGui::PopID();
							break;
						}
						ImGui::TreePop();
					}
					ImGui::PopID();
				}
				ImGui::TreePop();
			}

			ImGui::Separator();
			if (ImGui::TreeNode("Colors & Styling"))
			{
				ImGui::ColorEdit4("Slot Background", &m_slotBgColor.x);
				ImGui::ColorEdit4("Selected Frame Color", &m_selectedBorderColor.x);
				ImGui::ColorEdit4("Unselected Frame Color", &m_unselectedBorderColor.x);
				ImGui::ColorEdit4("Active Title Color", &m_titleColor.x);
				ImGui::ColorEdit4("Control Hint Color", &m_hintColor.x);
				ImGui::TreePop();
			}

			if (ImGui::TreeNode("Custom Textures & Font"))
			{
				HWND hwnd = gameContext.deviceResources.GetWindow();
				auto editTexField = [&](const char* label, std::wstring& texPath)
				{
					ImGui::PushID(label);
					const std::string utf8Path = StringUtils::ToString(texPath);
					ImGui::Text("%s: %s", label, utf8Path.empty() ? "<Procedural Default>" : utf8Path.c_str());
					if (ImGui::SmallButton("Browse..."))
					{
						std::wstring picked = EditorUtils::OpenFileDialog(
							L"Image / DDS Files (*.dds;*.png;*.jpg;*.tga)\0*.dds;*.png;*.jpg;*.tga\0All Files\0*.*\0",
							hwnd);
						if (!picked.empty())
						{
							texPath = EditorUtils::MakeRelativePath(picked);
							if (m_resources) m_resources->customTextures.clear();
						}
					}
					ImGui::SameLine();
					if (ImGui::SmallButton("Clear"))
					{
						texPath.clear();
						if (m_resources) m_resources->customTextures.clear();
					}
					ImGui::PopID();
				};

				editTexField("Slot Background Texture", m_slotBgTexPath);
				editTexField("Slot Frame Texture", m_slotFrameTexPath);
				editTexField("Selected Frame Texture", m_selectedFrameTexPath);

				UIButtonComponent::RefreshDiscoveredFonts();
				const auto fontPaths = UIButtonComponent::GetDiscoveredFontPaths();
				const std::string curFontStr = StringUtils::ToString(m_spriteFontPath);
				if (ImGui::BeginCombo("SpriteFont", curFontStr.empty() ? "<Default>" : curFontStr.c_str()))
				{
					for (const auto& fp : fontPaths)
					{
						const std::string fpStr = StringUtils::ToString(fp);
						const bool sel = (fp == m_spriteFontPath);
						if (ImGui::Selectable(fpStr.c_str(), sel))
						{
							m_spriteFontPath = fp;
							if (m_resources) m_resources->loadedFontPath.clear();
						}
						if (sel) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}
				ImGui::TreePop();
			}
		}
	}

	void QuickSlotHUDComponent::DrawGizmo(
		const DirectX::SimpleMath::Matrix& /*view*/,
		const DirectX::SimpleMath::Matrix& /*proj*/,
		int operation,
		int mode
	)
	{
		ImGuizmo::SetOrthographic(true);
		float vpX = 0.0f, vpY = 0.0f, displayW = kRefWidth, displayH = kRefHeight;
		HEIN::DebugUIManager::GetActiveViewportRect(vpX, vpY, displayW, displayH);

		const float scaleX = std::max(0.001f, displayW / kRefWidth);
		const float scaleY = std::max(0.001f, displayH / kRefHeight);

		ImDrawList* drawList = ImGui::GetWindowDrawList();
		ImGuizmo::SetDrawlist(drawList);
		ImGuizmo::SetRect(vpX, vpY, displayW, displayH);
		ImGuizmo::SetGizmoSizeClipSpace(0.12f);

		DirectX::SimpleMath::Matrix orthoView = DirectX::SimpleMath::Matrix::Identity;
		DirectX::SimpleMath::Matrix orthoProj = DirectX::SimpleMath::Matrix::CreateOrthographicOffCenter(
			vpX, vpX + displayW, vpY + displayH, vpY, -1000.0f, 1000.0f
		);

		const size_t slotCount = GetEffectiveSlotCount();

		float refX = 0.0f, refY = 0.0f, refW = 0.0f, refH = 0.0f;
		ComputeGroupRefRect(slotCount, refX, refY, refW, refH);

		const float screenX = vpX + refX * scaleX;
		const float screenY = vpY + refY * scaleY;
		const float screenW = std::max(16.0f, refW * scaleX);
		const float screenH = std::max(16.0f, refH * scaleY);

		DirectX::SimpleMath::Vector3 centerPos(screenX + screenW * 0.5f, screenY + screenH * 0.5f, 0.0f);
		DirectX::SimpleMath::Vector3 scale(screenW, screenH, 1.0f);
		DirectX::SimpleMath::Matrix worldMat = DirectX::SimpleMath::Matrix::CreateScale(scale) *
			DirectX::SimpleMath::Matrix::CreateTranslation(centerPos);

		ImGuizmo::Manipulate(
			(float*)&orthoView.m[0][0],
			(float*)&orthoProj.m[0][0],
			(ImGuizmo::OPERATION)operation,
			(ImGuizmo::MODE)mode,
			(float*)&worldMat.m[0][0]
		);

		if (ImGuizmo::IsUsing())
		{
			DirectX::SimpleMath::Vector3 newScale, newPos;
			DirectX::SimpleMath::Quaternion newRot;
			if (worldMat.Decompose(newScale, newRot, newPos))
			{
				const float newScreenW = std::max(16.0f, std::abs(newScale.x));
				const float newScreenH = std::max(16.0f, std::abs(newScale.y));
				const float newMinX = (newPos.x - vpX) - newScreenW * 0.5f;
				const float newMinY = (newPos.y - vpY) - newScreenH * 0.5f;
				m_position.x = newMinX / scaleX;
				m_position.y = newMinY / scaleY;

				const float ratioW = newScreenW / screenW;
				if (std::abs(ratioW - 1.0f) > 0.001f)
				{
					m_slotSize = std::clamp(m_slotSize * ratioW, 16.0f, 300.0f);
				}
			}
		}

		for (size_t i = 0; i < slotCount; ++i)
		{
			float sxRef = 0.0f, syRef = 0.0f;
			ComputeSlotRefPos(i, sxRef, syRef);
			const float sx = vpX + sxRef * scaleX;
			const float sy = vpY + syRef * scaleY;
			drawList->AddRect(
				ImVec2(sx, sy),
				ImVec2(sx + m_slotSize * scaleX, sy + m_slotSize * scaleY),
				IM_COL32(0, 240, 255, 160), 0.0f, 0, 1.0f);
		}

		const ImU32 borderColor = IM_COL32(0, 240, 255, 255);
		drawList->AddRect(ImVec2(screenX, screenY), ImVec2(screenX + screenW, screenY + screenH), borderColor, 0.0f, 0, 2.0f);

		char badgeBuf[128];
		sprintf_s(badgeBuf, "QuickSlots[%s]  Pos:(%.0f, %.0f)  Size:%.0f  Count:%zu", m_slotGroupKey.c_str(), m_position.x, m_position.y, m_slotSize, slotCount);
		ImVec2 badgeSize = ImGui::CalcTextSize(badgeBuf);
		ImVec2 bMin(screenX, screenY - badgeSize.y - 6.0f);
		ImVec2 bMax(screenX + badgeSize.x + 8.0f, screenY - 2.0f);
		drawList->AddRectFilled(bMin, bMax, IM_COL32(10, 20, 35, 220), 4.0f);
		drawList->AddText(ImVec2(bMin.x + 4.0f, bMin.y + 1.0f), borderColor, badgeBuf);
	}
#else
	void QuickSlotHUDComponent::OnInspectorGUI(GameContext&) {}
	void QuickSlotHUDComponent::DrawGizmo(const DirectX::SimpleMath::Matrix&, const DirectX::SimpleMath::Matrix&, int, int) {}
#endif
}
