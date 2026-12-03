#include "pch.h"
#include "UIComponent.h"
#include "Common/StringUtils.h"
#include "Components/HealthComponent.h"
#include "Components/HudVisibility.h"
#include "Components/SoundComponent.h"
#include "Components/StaticModelComponent.h"
#include "Components/TransformComponent.h"
#include "Components/UIButtonComponent.h"
#include "Entities/Actor.h"
#include "Framework/Game.h"
#include "Camera/CameraController.h"
#include "Mouse.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

#if HEIN_WITH_EDITOR
#include "DebugingTools/DebugUIManager.h"
#include "ImGui/imgui.h"
#include "ImGui/ImGuizmo.h"
#endif

namespace HEIN
{
	static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_uiWhiteTex;
	static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_uiPlaceholderCrest;
	static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_uiPlaceholderDiamond;
	static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_uiPlaceholderRing;
	static bool s_uiCleanupRegistered = false;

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
		// Built-in engine Health fallback so Health gauges work out of the box with zero game setup.
		if (key == "Health" || key == "HP")
		{
			if (const auto* health = owner->GetComponent<HealthComponent>())
			{
				outCurrent = std::max(0.0f, health->GetCurrentHealth());
				outMax = std::max(1.0f, health->GetMaxHealth());
				return true;
			}
		}
		return false;
	}

	std::vector<std::string> UIBindingRegistry::GetRegisteredKeys()
	{
		std::vector<std::string> keys;
		const auto& reg = GetRegistry();
		keys.reserve(reg.size() + 1);
		bool hasHealth = false;
		for (const auto& pair : reg)
		{
			keys.push_back(pair.first);
			if (pair.first == "Health") hasHealth = true;
		}
		if (!hasHealth) keys.push_back("Health");
		std::sort(keys.begin(), keys.end());
		return keys;
	}

	void UIBindingRegistry::ClearAll()
	{
		GetRegistry().clear();
	}

	// -------------------------------------------------------------------------
	// UIComponent
	// -------------------------------------------------------------------------
	void UIComponent::ReleaseStaticGPUResources()
	{
		s_uiWhiteTex.Reset();
		s_uiPlaceholderCrest.Reset();
		s_uiPlaceholderDiamond.Reset();
		s_uiPlaceholderRing.Reset();
	}

	UIComponent::UIComponent(Actor* owner)
		: IComponent(owner)
	{
	}

	void UIComponent::Start()
	{
		UIButtonComponent::RefreshDiscoveredFonts();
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
		if (!m_isVisible) return;

		// Compute mouse position in 1280x720 reference canvas once for all interactive Button widgets.
		const D3D11_VIEWPORT vp = UIButtonComponent::GetActiveUIViewport();
		float mouseRefX = -9999.0f;
		float mouseRefY = -9999.0f;
		bool mouseDown = false;
		if (vp.Width > 1.0f && vp.Height > 1.0f)
		{
			try
			{
				const auto ms = DirectX::Mouse::Get().GetState();
				mouseRefX = (static_cast<float>(ms.x) - vp.TopLeftX) * (kRefWidth / vp.Width);
				mouseRefY = (static_cast<float>(ms.y) - vp.TopLeftY) * (kRefHeight / vp.Height);
				mouseDown = ms.leftButton;
			}
			catch (...)
			{
			}
		}

		for (UIElement& elem : m_elements)
		{
			if (!elem.layout.visible) continue;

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
						const float prevVal = gauge->currentValue;
						gauge->maxValue = std::max(0.0001f, pulledMax);
						gauge->currentValue = std::clamp(pulledCur, 0.0f, gauge->maxValue);
						if (gauge->currentValue < prevVal - 0.01f)
						{
							gauge->lagTimer = gauge->lagDelay;
						}
					}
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
					gauge->lagValue += (gauge->displayValue - gauge->lagValue) * lagAlpha;
				}
			}
			else if (elem.type == UIWidgetType::Button)
			{
				auto* btn = std::get_if<UIButtonData>(&elem.data);
				if (!btn) continue;

				const bool wasHovered = btn->isHovered;
				const bool inside = (!elem.layout.worldToScreen) &&
					mouseRefX >= elem.layout.position.x &&
					mouseRefX <= elem.layout.position.x + elem.layout.size.x &&
					mouseRefY >= elem.layout.position.y &&
					mouseRefY <= elem.layout.position.y + elem.layout.size.y;

				btn->isHovered = inside;
				btn->isPressed = inside && mouseDown;
				if (inside && !wasHovered && !btn->hoverSoundCue.empty() && m_owner != nullptr)
				{
					if (auto* sound = m_owner->GetComponent<SoundComponent>())
					{
						sound->PlayCue(btn->hoverSoundCue);
					}
				}
				if (inside && !mouseDown && btn->wasMouseDown)
				{
					btn->isClicked = true;
					if (!btn->clickSoundCue.empty() && m_owner != nullptr)
					{
						if (auto* sound = m_owner->GetComponent<SoundComponent>())
						{
							sound->PlayCue(btn->clickSoundCue);
						}
					}
				}
				btn->wasMouseDown = mouseDown;
			}
		}
	}

	void UIComponent::Draw2D(GameContext& gameContext)
	{
		if (!m_isVisible || !gameContext.showUI || gameContext.isSceneViewPass) return;
		if (!ShouldRenderActorHUD(m_owner, m_hudVisibilityMode, gameContext)) return;

		ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
		DirectX::SpriteBatch* spriteBatch = gameContext.spriteBatch;
		if (!device || !spriteBatch) return;

		ID3D11ShaderResourceView* whiteTex = GetOrCreateUIWhiteTex(device);
		if (!whiteTex) return;

		const D3D11_VIEWPORT vp = (gameContext.gameViewport.Width > 0.0f && gameContext.gameViewport.Height > 0.0f)
			? gameContext.gameViewport
			: gameContext.deviceResources.GetScreenViewport();
		const float scaleX = vp.Width / kRefWidth;
		const float scaleY = vp.Height / kRefHeight;
		const float minScale = std::min(scaleX, scaleY);

		// Draw elements in ascending zOrder without mutating the authored vector order.
		std::vector<size_t> order(m_elements.size());
		for (size_t i = 0; i < order.size(); ++i) order[i] = i;
		std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b)
		{
			return m_elements[a].layout.zOrder < m_elements[b].layout.zOrder;
		});

		spriteBatch->Begin(DirectX::SpriteSortMode_Deferred, gameContext.commonStates.NonPremultiplied());

		for (size_t idx : order)
		{
			const UIElement& elem = m_elements[idx];
			if (!elem.layout.visible) continue;
			if (!ShouldRenderActorHUD(m_owner, elem.layout.visibilityMode, gameContext)) continue;

			float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
			if (!ComputeElementScreenRect(elem, gameContext, vp, x, y, w, h)) continue;

			const RECT fullRect = {
				static_cast<LONG>(x),
				static_cast<LONG>(y),
				static_cast<LONG>(x + w),
				static_cast<LONG>(y + h)
			};

			std::shared_ptr<DirectX::SpriteFont> font;
			if (!elem.layout.fontPath.empty())
			{
				font = UIButtonComponent::GetOrCreateFont(device, StringUtils::ToWString(elem.layout.fontPath));
			}

			if (elem.type == UIWidgetType::Image)
			{
				const auto* img = std::get_if<UIImageData>(&elem.data);
				if (!img) continue;
				ID3D11ShaderResourceView* srv = ResolveTextureSRV(device, img->texturePath);
				spriteBatch->Draw(srv ? srv : whiteTex, fullRect, nullptr, img->tint);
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
				DirectX::SimpleMath::Vector2 drawPos(x, y);
				if (txt->centered)
				{
					const DirectX::SimpleMath::Vector2 measured = font->MeasureString(wText.c_str());
					drawPos.x = x + (w - measured.x * fScale) * 0.5f;
					drawPos.y = y + (h - measured.y * fScale) * 0.5f;
				}
				if (txt->drawShadow)
				{
					font->DrawString(spriteBatch, wText.c_str(), DirectX::SimpleMath::Vector2(drawPos.x + 1.5f, drawPos.y + 1.5f), txt->shadowColor, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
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
				const DirectX::SimpleMath::Vector4 bg = btn->isPressed
					? btn->pressedBgColor
					: (btn->isHovered ? btn->hoverBgColor : btn->normalBgColor);
				spriteBatch->Draw(srv ? srv : whiteTex, fullRect, nullptr, srv ? DirectX::SimpleMath::Vector4(1.0f, 1.0f, 1.0f, 1.0f) : bg);
				if (!srv && btn->borderThickness > 0.0f)
				{
					DrawBorderRect(spriteBatch, whiteTex, fullRect, std::max<LONG>(1, static_cast<LONG>(btn->borderThickness * minScale)), btn->borderColor);
				}
				if (font && !btn->text.empty())
				{
					const std::wstring wText = StringUtils::ToWString(btn->text);
					const float fScale = std::max(0.05f, btn->fontScale * minScale);
					const DirectX::SimpleMath::Vector2 measured = font->MeasureString(wText.c_str());
					const DirectX::SimpleMath::Vector2 tPos(x + (w - measured.x * fScale) * 0.5f, y + (h - measured.y * fScale) * 0.5f);
					const DirectX::SimpleMath::Vector4 txtCol = btn->isHovered ? btn->hoverTextColor : btn->normalTextColor;
					font->DrawString(spriteBatch, wText.c_str(), DirectX::SimpleMath::Vector2(tPos.x + 1.0f, tPos.y + 1.0f), DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.9f), 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
					font->DrawString(spriteBatch, wText.c_str(), tPos, txtCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
				}
			}
			else if (elem.type == UIWidgetType::Gauge)
			{
				const auto* gauge = std::get_if<UIGaugeData>(&elem.data);
				if (!gauge) continue;
				const float safeMax = std::max(0.0001f, gauge->maxValue);
				const float fillRatio = std::clamp(gauge->displayValue / safeMax, 0.0f, 1.0f);
				const float lagRatio = std::clamp(gauge->lagValue / safeMax, 0.0f, 1.0f);

				spriteBatch->Draw(whiteTex, fullRect, nullptr, gauge->backgroundColor);

				const LONG lagW = static_cast<LONG>(w * lagRatio);
				if (lagW > 0)
				{
					RECT lagRect = { fullRect.left, fullRect.top, fullRect.left + lagW, fullRect.bottom };
					spriteBatch->Draw(whiteTex, lagRect, nullptr, gauge->lagColor);
				}

				const LONG fillW = static_cast<LONG>(w * fillRatio);
				if (fillW > 0)
				{
					ID3D11ShaderResourceView* fillSRV = ResolveTextureSRV(device, gauge->fillTexPath);
					RECT fillRect = { fullRect.left, fullRect.top, fullRect.left + fillW, fullRect.bottom };
					spriteBatch->Draw(fillSRV ? fillSRV : whiteTex, fillRect, nullptr, gauge->fillColor);
				}

				if (ID3D11ShaderResourceView* frameSRV = ResolveTextureSRV(device, gauge->frameTexPath))
				{
					spriteBatch->Draw(frameSRV, fullRect, nullptr, DirectX::SimpleMath::Vector4(1.0f, 1.0f, 1.0f, 1.0f));
				}
				else if (gauge->borderThickness > 0.0f)
				{
					DrawBorderRect(spriteBatch, whiteTex, fullRect, std::max<LONG>(1, static_cast<LONG>(gauge->borderThickness * minScale)), gauge->borderColor);
				}

				if (gauge->showNumericLabel && font)
				{
					wchar_t buf[64] = L"";
					swprintf_s(buf, L"%.0f / %.0f", std::round(gauge->currentValue), std::round(gauge->maxValue));
					const float fScale = std::max(0.05f, gauge->fontScale * minScale);
					const DirectX::SimpleMath::Vector2 m = font->MeasureString(buf);
					const DirectX::SimpleMath::Vector2 tPos(x + (w - m.x * fScale) * 0.5f, y + (h - m.y * fScale) * 0.5f);
					font->DrawString(spriteBatch, buf, DirectX::SimpleMath::Vector2(tPos.x + 1.0f, tPos.y + 1.0f), DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.9f), 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
					font->DrawString(spriteBatch, buf, tPos, gauge->labelColor, 0.0f, DirectX::SimpleMath::Vector2::Zero, fScale);
				}
			}
			else if (elem.type == UIWidgetType::IconSlot)
			{
				const auto* icon = std::get_if<UIIconData>(&elem.data);
				if (!icon) continue;

				ID3D11ShaderResourceView* iconSRV = ResolveTextureSRV(device, icon->iconTexPath);
				if (!iconSRV)
				{
					iconSRV = GetOrCreateUIPlaceholderIcon(device, icon->placeholderStyle);
				}

				const bool onCooldown = (!icon->isActive && icon->cooldownRemaining > 0.01f);
				const float pulse = 0.5f + 0.5f * std::sin(m_pulseTime * 10.0f);
				const float fastFlash = 0.5f + 0.5f * std::sin(m_pulseTime * 22.0f);

				DirectX::SimpleMath::Vector4 bgCol = icon->bgColor;
				DirectX::SimpleMath::Vector4 borderCol = icon->borderColor;
				DirectX::SimpleMath::Vector4 iconTint = icon->iconTint;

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

					if (!icon->keyHint.empty())
					{
						const std::wstring wHint = StringUtils::ToWString(icon->keyHint);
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
		const std::string& iconTexPath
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

	nlohmann::json UIComponent::Serialize()
	{
		nlohmann::json data = IComponent::Serialize();
		data["Visible"] = m_isVisible;
		data["HudVisibilityMode"] = static_cast<int>(m_hudVisibilityMode);

		nlohmann::json arr = nlohmann::json::array();
		for (const UIElement& elem : m_elements)
		{
			nlohmann::json item;
			item["Type"] = WidgetTypeToName(elem.type);
			item["Id"] = elem.layout.id;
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
				item["BorderThickness"] = btn->borderThickness;
				item["NormalTexPath"] = btn->normalTexPath;
				item["HoverTexPath"] = btn->hoverTexPath;
				item["PressedTexPath"] = btn->pressedTexPath;
				item["NormalBgColor"] = Vec4ToJson(btn->normalBgColor);
				item["HoverBgColor"] = Vec4ToJson(btn->hoverBgColor);
				item["PressedBgColor"] = Vec4ToJson(btn->pressedBgColor);
				item["BorderColor"] = Vec4ToJson(btn->borderColor);
				item["NormalTextColor"] = Vec4ToJson(btn->normalTextColor);
				item["HoverTextColor"] = Vec4ToJson(btn->hoverTextColor);
				item["HoverSoundCue"] = btn->hoverSoundCue;
				item["ClickSoundCue"] = btn->clickSoundCue;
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
				item["BackgroundColor"] = Vec4ToJson(gauge->backgroundColor);
				item["FillColor"] = Vec4ToJson(gauge->fillColor);
				item["LagColor"] = Vec4ToJson(gauge->lagColor);
				item["BorderColor"] = Vec4ToJson(gauge->borderColor);
				item["FrameTexPath"] = gauge->frameTexPath;
				item["FillTexPath"] = gauge->fillTexPath;
				item["ShowNumericLabel"] = gauge->showNumericLabel;
				item["FontScale"] = gauge->fontScale;
				item["LabelColor"] = Vec4ToJson(gauge->labelColor);
			}
			else if (const auto* icon = std::get_if<UIIconData>(&elem.data))
			{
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
		if (data.contains("HudVisibilityMode")) m_hudVisibilityMode = static_cast<HudVisibilityMode>(data["HudVisibilityMode"].get<int>());

		m_elements.clear();
		if (!data.contains("Elements") || !data["Elements"].is_array()) return;

		for (const auto& item : data["Elements"])
		{
			UIElement elem;
			elem.type = item.contains("Type") && item["Type"].is_string()
				? NameToWidgetType(item["Type"].get<std::string>())
				: UIWidgetType::Image;
			if (item.contains("Id") && item["Id"].is_string()) elem.layout.id = item["Id"].get<std::string>();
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
				if (item.contains("BorderThickness")) btn.borderThickness = item["BorderThickness"];
				if (item.contains("NormalTexPath")) btn.normalTexPath = item["NormalTexPath"];
				if (item.contains("HoverTexPath")) btn.hoverTexPath = item["HoverTexPath"];
				if (item.contains("PressedTexPath")) btn.pressedTexPath = item["PressedTexPath"];
				if (item.contains("NormalBgColor")) btn.normalBgColor = JsonToVec4(item["NormalBgColor"], btn.normalBgColor);
				if (item.contains("HoverBgColor")) btn.hoverBgColor = JsonToVec4(item["HoverBgColor"], btn.hoverBgColor);
				if (item.contains("PressedBgColor")) btn.pressedBgColor = JsonToVec4(item["PressedBgColor"], btn.pressedBgColor);
				if (item.contains("BorderColor")) btn.borderColor = JsonToVec4(item["BorderColor"], btn.borderColor);
				if (item.contains("NormalTextColor")) btn.normalTextColor = JsonToVec4(item["NormalTextColor"], btn.normalTextColor);
				if (item.contains("HoverTextColor")) btn.hoverTextColor = JsonToVec4(item["HoverTextColor"], btn.hoverTextColor);
				if (item.contains("HoverSoundCue")) btn.hoverSoundCue = item["HoverSoundCue"];
				if (item.contains("ClickSoundCue")) btn.clickSoundCue = item["ClickSoundCue"];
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
				if (item.contains("BackgroundColor")) gauge.backgroundColor = JsonToVec4(item["BackgroundColor"], gauge.backgroundColor);
				if (item.contains("FillColor")) gauge.fillColor = JsonToVec4(item["FillColor"], gauge.fillColor);
				if (item.contains("LagColor")) gauge.lagColor = JsonToVec4(item["LagColor"], gauge.lagColor);
				if (item.contains("BorderColor")) gauge.borderColor = JsonToVec4(item["BorderColor"], gauge.borderColor);
				if (item.contains("FrameTexPath")) gauge.frameTexPath = item["FrameTexPath"];
				if (item.contains("FillTexPath")) gauge.fillTexPath = item["FillTexPath"];
				if (item.contains("ShowNumericLabel")) gauge.showNumericLabel = item["ShowNumericLabel"];
				if (item.contains("FontScale")) gauge.fontScale = item["FontScale"];
				if (item.contains("LabelColor")) gauge.labelColor = JsonToVec4(item["LabelColor"], gauge.labelColor);
				elem.data = gauge;
			}
			else if (elem.type == UIWidgetType::IconSlot)
			{
				UIIconData icon;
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
		if (!ImGui::CollapsingHeader("UIComponent (Unified Canvas)", ImGuiTreeNodeFlags_DefaultOpen)) return;

		ImGui::Checkbox("Canvas Visible", &m_isVisible);
		int visMode = static_cast<int>(m_hudVisibilityMode);
		const char* visLabels[] = { "Always", "Active Viewer Only" };
		if (ImGui::Combo("HUD Scope", &visMode, visLabels, 2))
		{
			m_hudVisibilityMode = static_cast<HudVisibilityMode>(visMode);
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

				ImGui::Checkbox("Visible", &elem.layout.visible);
				ImGui::SameLine();
				ImGui::Checkbox("World Space", &elem.layout.worldToScreen);
				ImGui::DragFloat2("Position (1280x720)", &elem.layout.position.x, 1.0f);
				ImGui::DragFloat2("Size", &elem.layout.size.x, 1.0f, 4.0f, 1280.0f);
				if (elem.layout.worldToScreen)
				{
					ImGui::DragFloat3("World Offset", &elem.layout.worldOffset.x, 0.25f);
				}
				ImGui::DragInt("Z-Order", &elem.layout.zOrder, 1, -100, 100);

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
					ImGui::ColorEdit4("Fill Color", &gauge->fillColor.x);
					ImGui::ColorEdit4("Lag Color", &gauge->lagColor.x);
					ImGui::ColorEdit4("Bg Color", &gauge->backgroundColor.x);
					ImGui::Checkbox("Show Numeric", &gauge->showNumericLabel);
				}
				else if (auto* icon = std::get_if<UIIconData>(&elem.data))
				{
					char keyBuf[32] = {};
					std::snprintf(keyBuf, sizeof(keyBuf), "%s", icon->keyHint.c_str());
					if (ImGui::InputText("Key Hint", keyBuf, sizeof(keyBuf))) icon->keyHint = keyBuf;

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
					ImGui::ColorEdit4("Bg Color", &btn->normalBgColor.x);
					ImGui::ColorEdit4("Hover Bg", &btn->hoverBgColor.x);
					ImGui::ColorEdit4("Text Color", &btn->normalTextColor.x);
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
