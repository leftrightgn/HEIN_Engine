#pragma once
#include "SimpleMath.h"
#include "SpriteBatch.h"
#include "SpriteFont.h"
#include "Components/IComponent.h"
#include "DebugingTools/IGizmoEditable.h"
#include "Framework/GameContext.h"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>
#include <wrl/client.h>

namespace HEIN
{
	class Actor;

	/**
	 * @brief Generic string-keyed data binding registry so UI gauges can pull values from any game or engine component
	 * without coupling HEIN_Engine to gameplay headers.
	 */
	class UIBindingRegistry
	{
	public:
		using RangeProvider = std::function<bool(Actor* owner, float& outCurrent, float& outMax)>;

		static void RegisterRangeProvider(const std::string& key, RangeProvider provider);
		static bool QueryRange(const std::string& key, Actor* owner, float& outCurrent, float& outMax);
		static std::vector<std::string> GetRegisteredKeys();
		static void ClearAll();

	private:
		static std::unordered_map<std::string, RangeProvider>& GetRegistry();
	};

	enum class UIWidgetType : int
	{
		Button = 0,
		Image = 1,
		Text = 2,
		Gauge = 3,
		IconSlot = 4
	};

	struct UIRectLayout
	{
		std::string id = "Widget";
		DirectX::SimpleMath::Vector2 position{ 100.0f, 100.0f };
		DirectX::SimpleMath::Vector2 size{ 200.0f, 48.0f };
		bool worldToScreen = false;
		DirectX::SimpleMath::Vector3 worldOffset{ 0.0f, 20.0f, 0.0f };
		int zOrder = 0;
		bool visible = true;
		HudVisibilityMode visibilityMode = HudVisibilityMode::Always;
		std::string fontPath = "Resources/Font/Cinzel-Bold.spritefont";
	};

	struct UIButtonData
	{
		std::string text = "Button";
		float fontScale = 0.55f;
		float borderThickness = 2.0f;
		std::string normalTexPath;
		std::string hoverTexPath;
		std::string pressedTexPath;
		DirectX::SimpleMath::Vector4 normalBgColor{ 0.08f, 0.09f, 0.12f, 0.88f };
		DirectX::SimpleMath::Vector4 hoverBgColor{ 0.16f, 0.20f, 0.26f, 0.94f };
		DirectX::SimpleMath::Vector4 pressedBgColor{ 0.05f, 0.12f, 0.18f, 0.96f };
		DirectX::SimpleMath::Vector4 borderColor{ 0.72f, 0.65f, 0.48f, 0.90f };
		DirectX::SimpleMath::Vector4 normalTextColor{ 0.88f, 0.86f, 0.80f, 0.96f };
		DirectX::SimpleMath::Vector4 hoverTextColor{ 1.00f, 0.96f, 0.82f, 1.00f };
		std::string hoverSoundCue = "UI_Hover";
		std::string clickSoundCue = "UI_Click";

		// Runtime interaction state (not serialized).
		bool isHovered = false;
		bool isPressed = false;
		bool isClicked = false;
		bool wasMouseDown = false;
	};

	struct UIImageData
	{
		std::string texturePath;
		DirectX::SimpleMath::Vector4 tint{ 1.0f, 1.0f, 1.0f, 1.0f };
		float borderThickness = 0.0f;
		DirectX::SimpleMath::Vector4 borderColor{ 1.0f, 1.0f, 1.0f, 0.85f };
	};

	struct UITextData
	{
		std::string text = "Text";
		float fontScale = 0.60f;
		DirectX::SimpleMath::Vector4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::SimpleMath::Vector4 shadowColor{ 0.0f, 0.0f, 0.0f, 0.90f };
		bool drawShadow = true;
		bool centered = false;
	};

	struct UIGaugeData
	{
		std::string bindingKey;
		float currentValue = 100.0f;
		float maxValue = 100.0f;
		float displayValue = 100.0f;
		float lagValue = 100.0f;
		float smoothSpeed = 14.0f;
		float lagDelay = 0.35f;
		float lagSpeed = 5.0f;
		float lagTimer = 0.0f;
		float borderThickness = 2.0f;
		DirectX::SimpleMath::Vector4 backgroundColor{ 0.06f, 0.07f, 0.09f, 0.88f };
		DirectX::SimpleMath::Vector4 fillColor{ 0.85f, 0.18f, 0.22f, 1.00f };
		DirectX::SimpleMath::Vector4 lagColor{ 0.96f, 0.72f, 0.22f, 0.92f };
		DirectX::SimpleMath::Vector4 borderColor{ 0.72f, 0.66f, 0.52f, 0.88f };
		std::string frameTexPath;
		std::string fillTexPath;
		bool showNumericLabel = false;
		float fontScale = 0.36f;
		DirectX::SimpleMath::Vector4 labelColor{ 0.96f, 0.96f, 0.96f, 1.00f };
	};

	struct UIIconData
	{
		std::string iconTexPath;
		int placeholderStyle = 0; // 0 = TetherCrest, 1 = Diamond, 2 = Ring
		std::string keyHint;
		std::string statusLabel;
		float fontScale = 1.0f;
		float borderThickness = 2.5f;
		DirectX::SimpleMath::Vector4 bgColor{ 0.05f, 0.07f, 0.10f, 0.88f };
		DirectX::SimpleMath::Vector4 borderColor{ 0.18f, 0.84f, 0.92f, 0.94f };
		DirectX::SimpleMath::Vector4 iconTint{ 0.30f, 0.94f, 1.00f, 0.96f };
		DirectX::SimpleMath::Vector4 alertColor{ 0.35f, 1.00f, 1.00f, 1.00f };
		DirectX::SimpleMath::Vector4 dangerColor{ 1.00f, 0.20f, 0.18f, 1.00f };
		float cooldownRemaining = 0.0f;
		float cooldownMax = 1.0f;
		float progressBarRatio = 0.0f;
		bool isReady = true;
		bool isAlerting = false;
		bool isDanger = false;
		bool isActive = false;
	};

	using UIWidgetPayload = std::variant<UIButtonData, UIImageData, UITextData, UIGaugeData, UIIconData>;

	struct UIElement
	{
		UIWidgetType type = UIWidgetType::Image;
		UIRectLayout layout;
		UIWidgetPayload data = UIImageData{};
	};

	/**
	 * @class UIComponent
	 * @brief Unified, zero-dependency 2D UI canvas component supporting Button, Image, Text, Gauge, and IconSlot widgets.
	 */
	class UIComponent : public IComponent, public IGizmoEditable
	{
	private:
		static constexpr float kRefWidth = 1280.0f;
		static constexpr float kRefHeight = 720.0f;

		bool m_isVisible = true;
		HudVisibilityMode m_hudVisibilityMode = HudVisibilityMode::Always;
		std::vector<UIElement> m_elements;
		int m_selectedElementIndex = -1;
		float m_pulseTime = 0.0f;

		ID3D11Device* m_cachedDevice = nullptr;
		std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> m_textureCache;

		ID3D11ShaderResourceView* ResolveTextureSRV(ID3D11Device* device, const std::string& path);
		void DrawBorderRect(
			DirectX::SpriteBatch* spriteBatch,
			ID3D11ShaderResourceView* whiteTex,
			const RECT& rect,
			LONG thickness,
			const DirectX::SimpleMath::Vector4& color
		) const;
		bool ComputeElementScreenRect(
			const UIElement& elem,
			const GameContext& gameContext,
			const D3D11_VIEWPORT& vp,
			float& outX,
			float& outY,
			float& outW,
			float& outH
		) const;

	public:
		UIComponent(Actor* owner);

		std::string GetComponentName() const override { return "UIComponent"; }
		bool Is2D() const override { return true; }
		bool Is2DGizmo() const override { return true; }

		void Start() override;
		void Update(float deltaTime) override;
		void Draw(
			GameContext& /*gameContext*/,
			const DirectX::SimpleMath::Matrix& /*world*/,
			const DirectX::SimpleMath::Matrix& /*view*/,
			const DirectX::SimpleMath::Matrix& /*proj*/
		) override {}
		void Draw2D(GameContext& gameContext) override;

		bool HitTest2D(float refX, float refY) override;
		void ClearSubSelection() override { m_selectedElementIndex = -1; }
		void DrawGizmo(
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj,
			int operation,
			int mode
		) override;

		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void OnInspectorGUI(GameContext& gameContext) override;

		// Zero-boilerplate creation API: attach UIComponent and add any widget in one call.
		UIElement& AddButton(
			const std::string& id,
			const DirectX::SimpleMath::Vector2& pos,
			const DirectX::SimpleMath::Vector2& size,
			const std::string& label
		);
		UIElement& AddImage(
			const std::string& id,
			const DirectX::SimpleMath::Vector2& pos,
			const DirectX::SimpleMath::Vector2& size,
			const std::string& texPath = ""
		);
		UIElement& AddText(
			const std::string& id,
			const DirectX::SimpleMath::Vector2& pos,
			const std::string& text,
			float fontScale = 0.60f
		);
		UIElement& AddGauge(
			const std::string& id,
			const DirectX::SimpleMath::Vector2& pos,
			const DirectX::SimpleMath::Vector2& size,
			const std::string& bindingKey = "",
			const DirectX::SimpleMath::Vector4& fillColor = { 0.85f, 0.18f, 0.22f, 1.0f }
		);
		UIElement& AddIconSlot(
			const std::string& id,
			const DirectX::SimpleMath::Vector2& pos,
			const DirectX::SimpleMath::Vector2& size,
			const std::string& keyHint = "",
			const std::string& iconTexPath = ""
		);

		UIElement* FindElement(const std::string& id);
		const UIElement* FindElement(const std::string& id) const;
		bool RemoveElement(const std::string& id);
		void ClearElements() { m_elements.clear(); m_selectedElementIndex = -1; }

		std::vector<UIElement>& GetElements() noexcept { return m_elements; }
		const std::vector<UIElement>& GetElements() const noexcept { return m_elements; }

		// Convenience element setters and queries without variant boilerplate.
		bool SetElementVisible(const std::string& id, bool visible);
		bool SetText(const std::string& id, const std::string& text);
		bool SetGaugeValue(const std::string& id, float current, float max);
		bool SetGaugeBinding(const std::string& id, const std::string& bindingKey);
		bool SetIconTexturePath(const std::string& id, const std::string& texPath);
		bool SetIconState(
			const std::string& id,
			bool isReady,
			bool isActive,
			bool isAlerting,
			bool isDanger,
			float cooldownRemaining,
			float cooldownMax,
			float progressBarRatio = 0.0f,
			const std::string& statusLabel = ""
		);
		bool IsButtonClicked(const std::string& id);

		void SetVisible(bool visible) noexcept { m_isVisible = visible; }
		bool IsVisible() const noexcept { return m_isVisible; }

		void SetHudVisibilityMode(HudVisibilityMode mode) noexcept { m_hudVisibilityMode = mode; }
		HudVisibilityMode GetHudVisibilityMode() const noexcept { return m_hudVisibilityMode; }

		void SetPulseTime(float unscaledTime) noexcept { m_pulseTime = unscaledTime; }

		static void ReleaseStaticGPUResources();
	};
}
