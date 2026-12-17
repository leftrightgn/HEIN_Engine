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
	class ActorManager;

	/**
	 * @brief Generic UI slot state populated by any game-layer SlotProvider without coupling HEIN_Engine to gameplay headers.
	 */
	struct UISlotBindingState
	{
		std::string iconTexPath;
		std::string statusLabel;
		std::string keyHint;
		DirectX::SimpleMath::Vector4 accentColor{ 0.30f, 0.94f, 1.00f, 0.96f };
		bool overrideAccentColor = false;
		float cooldownRemaining = 0.0f;
		float cooldownMax = 1.0f;
		float progressBarRatio = 0.0f;
		bool isReady = true;
		bool isActive = false;
		bool isAlerting = false;
		bool isDanger = false;
		bool hasEntry = true;
	};

	/**
	 * @brief Generic string-keyed data binding registry so UI gauges and icon slots can pull values
	 * from any game or engine component without coupling HEIN_Engine to gameplay headers.
	 */
	class UIBindingRegistry
	{
	public:
		using RangeProvider = std::function<bool(Actor* owner, float& outCurrent, float& outMax)>;
		using SlotProvider = std::function<bool(Actor* owner, const std::string& arg, UISlotBindingState& outState)>;

		static void RegisterRangeProvider(const std::string& key, RangeProvider provider);
		static bool QueryRange(const std::string& key, Actor* owner, float& outCurrent, float& outMax);
		static std::vector<std::string> GetRegisteredKeys();

		static void RegisterSlotProvider(const std::string& key, SlotProvider provider);
		static bool QuerySlot(const std::string& key, Actor* owner, const std::string& arg, UISlotBindingState& outState);
		static std::vector<std::string> GetRegisteredSlotKeys();

		static void ClearAll();

	private:
		static std::unordered_map<std::string, RangeProvider>& GetRegistry();
		static std::unordered_map<std::string, SlotProvider>& GetSlotRegistry();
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
		// Optional semantic role/action identifier so scenes bind UI by role instead of hardcoded actor names.
		std::string actionId;
		DirectX::SimpleMath::Vector2 position{ 100.0f, 100.0f };
		DirectX::SimpleMath::Vector2 size{ 200.0f, 48.0f };
		bool worldToScreen = false;
		DirectX::SimpleMath::Vector3 worldOffset{ 0.0f, 20.0f, 0.0f };
		int zOrder = 0;
		bool visible = true;
		HudVisibilityMode visibilityMode = HudVisibilityMode::Always;
		std::string fontPath = "Resources/Font/Cinzel-Bold.spritefont";
	};

	enum class UIButtonActionType : int
	{
		None = 0,
		LoadScene = 1,
		ReloadScene = 2,
		QuitGame = 3
	};

	struct UIButtonData
	{
		std::string text = "Button";
		float fontScale = 0.55f;
		DirectX::SimpleMath::Vector2 textOffset{ 0.0f, 0.0f };
		float borderThickness = 2.0f;
		bool drawBackgroundBox = true;
		bool useOrnamentalGlow = false;
		bool drawDiamonds = true;
		float beamWidthScale = 1.35f;
		float beamHeightScale = 1.40f;
		std::string normalTexPath;
		std::string hoverTexPath;
		std::string pressedTexPath;
		DirectX::SimpleMath::Vector4 tintColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::SimpleMath::Vector4 normalBgColor{ 0.08f, 0.09f, 0.12f, 0.88f };
		DirectX::SimpleMath::Vector4 hoverBgColor{ 0.16f, 0.20f, 0.26f, 0.94f };
		DirectX::SimpleMath::Vector4 pressedBgColor{ 0.05f, 0.12f, 0.18f, 0.96f };
		DirectX::SimpleMath::Vector4 borderColor{ 0.72f, 0.65f, 0.48f, 0.90f };
		DirectX::SimpleMath::Vector4 normalTextColor{ 0.88f, 0.86f, 0.80f, 0.96f };
		DirectX::SimpleMath::Vector4 hoverTextColor{ 1.00f, 0.96f, 0.82f, 1.00f };
		DirectX::SimpleMath::Vector4 glowColor{ 1.00f, 0.82f, 0.35f, 0.70f };
		std::string hoverSoundCue = "UI_Hover";
		std::string clickSoundCue = "UI_Click";
		// Built-in engine action executed on click in Play Mode (optional; None leaves handling to gameplay components).
		UIButtonActionType actionType = UIButtonActionType::None;
		std::string actionTarget;
		// Keyboard keys (ImGuiKey values) that also activate this button; empty = mouse only.
		std::vector<int> submitKeys;

		// Runtime interaction state (not serialized).
		bool isHovered = false;
		bool isPressed = false;
		bool isClicked = false;
		bool wasMouseDown = false;
		float hoverProgress = 0.0f;
		bool isCapturingSubmitKey = false;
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
		DirectX::SimpleMath::Vector2 textOffset{ 0.0f, 0.0f };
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
		float lagDelay = 0.45f;
		float lagSpeed = 4.0f;
		float lagTimer = 0.0f;
		float borderThickness = 2.0f;
		bool fillRightToLeft = false;
		float fillStartPoint = 0.0f;
		float fillEndPoint = 1.0f;
		bool clipTexture = true;
		bool fillTexMatchesFrame = true;
		bool useBevelShader = true;
		bool showDamageTrail = true;
		bool useProceduralFrame = true;
		float bevelIntensity = 0.85f;
		float meniscusGlow = 0.65f;
		float lowThreshold = 0.25f;
		DirectX::SimpleMath::Vector4 lowColor{ 0.90f, 0.10f, 0.10f, 1.0f };
		DirectX::SimpleMath::Vector4 backgroundColor{ 0.06f, 0.07f, 0.09f, 0.88f };
		DirectX::SimpleMath::Vector4 fillColor{ 0.85f, 0.18f, 0.22f, 1.00f };
		DirectX::SimpleMath::Vector4 lagColor{ 0.95f, 0.76f, 0.26f, 0.95f };
		DirectX::SimpleMath::Vector4 borderColor{ 0.72f, 0.66f, 0.52f, 0.88f };
		std::string bgTexPath;
		std::string frameTexPath;
		std::string fillTexPath;
		bool showLabel = false;
		bool showNumericLabel = false;
		bool showDamageNumbers = false;
		float damageDisplayDuration = 1.8f;
		float fontScale = 0.80f;
		DirectX::SimpleMath::Vector2 textOffset{ 0.0f, 0.0f };
		DirectX::SimpleMath::Vector4 labelColor{ 0.96f, 0.96f, 0.96f, 1.00f };

		// Runtime tracking state (not serialized).
		bool trailInitialized = false;
		float prevValue = 100.0f;
		float damageAccumulator = 0.0f;
		float damageDisplayTimer = 0.0f;
	};

	struct UIIconData
	{
		std::string bindingKey;
		std::string bindingArg;
		bool hideWhenEmpty = false;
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

		// Runtime data-bound overrides (never overwrite authored Inspector fallbacks)
		bool hasBoundEntry = true;
		std::string runtimeIconTexPath;
		std::string runtimeKeyHint;
		DirectX::SimpleMath::Vector4 runtimeAccentColor{ 0.30f, 0.94f, 1.00f, 0.96f };
		bool hasRuntimeAccent = false;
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
		bool m_wasRenderedLastFrame = true;
		HudVisibilityMode m_hudVisibilityMode = HudVisibilityMode::Always;
		bool m_useRangeActivation = false;
		uint32_t m_rangeTargetActorID = 0;
		float m_activationRange = 20.0f;
		float m_deactivationRange = 25.0f;
		bool m_isInRange = false;
		std::vector<UIElement> m_elements;
		int m_selectedElementIndex = -1;
		float m_pulseTime = 0.0f;

		float m_lastScaleX = 0.0f;
		float m_lastScaleY = 0.0f;
		float m_lastVpX = 0.0f;
		float m_lastVpY = 0.0f;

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
			const std::string& iconTexPath = "",
			const std::string& bindingKey = "",
			const std::string& bindingArg = ""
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
		bool SetIconBinding(const std::string& id, const std::string& bindingKey, const std::string& bindingArg = "");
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
		bool IsActionClicked(const std::string& actionId);
		bool IsAnyButtonClicked();
		bool HasButtonWidget() const;
		bool HasActionId(const std::string& actionId) const;
		DirectX::SimpleMath::Vector2 GetPrimaryPosition() const;

		void SetVisible(bool visible) noexcept { m_isVisible = visible; }
		bool IsVisible() const noexcept { return m_isVisible; }

		void SetHudVisibilityMode(HudVisibilityMode mode) noexcept { m_hudVisibilityMode = mode; }
		HudVisibilityMode GetHudVisibilityMode() const noexcept { return m_hudVisibilityMode; }

		void SetUseRangeActivation(bool use) noexcept { m_useRangeActivation = use; }
		bool GetUseRangeActivation() const noexcept { return m_useRangeActivation; }
		void SetActivationRange(float range) noexcept { m_activationRange = range; }
		float GetActivationRange() const noexcept { return m_activationRange; }
		void SetDeactivationRange(float range) noexcept { m_deactivationRange = range; }
		float GetDeactivationRange() const noexcept { return m_deactivationRange; }
		void RemapActorReferences(const ActorRemapTable& remap) override
		{
			if (m_rangeTargetActorID != 0)
			{
				m_rangeTargetActorID = remap.RemapID(m_rangeTargetActorID);
			}
		}

		void SetPulseTime(float unscaledTime) noexcept { m_pulseTime = unscaledTime; }

		// Shared engine UI services (font cache/discovery, active UI viewport, and semantic ActionId lookup).
		static void SetActiveUIViewport(const D3D11_VIEWPORT& vp);
		static D3D11_VIEWPORT GetActiveUIViewport();
		static std::shared_ptr<DirectX::SpriteFont> GetOrCreateFont(ID3D11Device* device, const std::wstring& path);
		static std::vector<std::wstring> GetDiscoveredFontPaths();
		static void RegisterDiscoveredFont(const std::wstring& path);
		static void RefreshDiscoveredFonts();
		static bool DoesFontExist(const std::wstring& path);
		static Actor* FindActorByActionId(
			ActorManager& actorManager,
			const std::string& actionId,
			const std::wstring& legacyFallbackName = L""
		);
		static void ReleaseStaticGPUResources();
	};
}
