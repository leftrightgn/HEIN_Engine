#pragma once
#include "SimpleMath.h"
#include "Components/IComponent.h"
#include "DebugingTools/IGizmoEditable.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace HEIN
{
	enum class QuickSlotLayout
	{
		Horizontal = 0,
		Vertical = 1,
		Grid = 2,
		Cross = 3
	};

	/// @brief Generic data record for one quick-slot cell (spell, item, flask, skill, weapon, etc.).
	struct QuickSlotDef
	{
		std::string displayName = "Slot";
		std::string badgeText = "";
		std::string keybindLabel = "";
		std::string iconStyle = "Generic";
		std::wstring iconTexPath;
		DirectX::SimpleMath::Vector4 accentColor = { 0.45f, 0.85f, 1.0f, 1.0f };
		float cooldownDuration = 0.0f;
		float cooldownRemaining = 0.0f;
		bool isAffordable = true;
	};

	/// @brief Live snapshot pushed from any registered gameplay or UI provider into QuickSlotHUDComponent.
	struct QuickSlotSyncState
	{
		std::vector<QuickSlotDef> slots;
		int activeIndex = 0;
		float alertFlashTimer = 0.0f;
		DirectX::SimpleMath::Vector4 alertFlashColor = { 1.0f, 0.24f, 0.20f, 1.0f };
	};

	/**
	 * @class QuickSlotHUDComponent
	 * @brief Universal engine-level 2D quick-slot HUD supporting authored standalone slots or
	 * external data providers by slotGroupKey (e.g., "Spells", "Items", "Skills", "Custom"),
	 * with custom textures/fonts, layouts, and Game View 2D ImGuizmo editing.
	 */
	class QuickSlotHUDComponent : public IComponent, public IGizmoEditable
	{
	public:
		using SlotProviderFn = std::function<bool(Actor* owner, const std::string& groupKey, QuickSlotSyncState& outState)>;

		static void RegisterSlotProvider(const std::string& groupKey, SlotProviderFn provider);
		static void UnregisterSlotProvider(const std::string& groupKey);
		static bool HasSlotProvider(const std::string& groupKey);
		static QuickSlotHUDComponent* EnsureGroupBar(Actor* actor, const std::string& groupKey);

	private:
		static constexpr float kRefWidth = 1280.0f;
		static constexpr float kRefHeight = 720.0f;

		struct QuickSlotResources;
		std::shared_ptr<QuickSlotResources> m_resources;

		std::string m_slotGroupKey = "Spells";
		bool m_useExternalProvider = true;
		std::vector<QuickSlotDef> m_authoredSlots;
		int m_activeIndex = 0;

		bool m_isVisible = true;
		HudVisibilityMode m_visibilityMode = HudVisibilityMode::ActiveViewerOnly;
		QuickSlotLayout m_layout = QuickSlotLayout::Horizontal;
		int m_gridColumns = 2;
		DirectX::SimpleMath::Vector2 m_position = { 48.0f, 530.0f };
		float m_slotSize = 74.0f;
		float m_slotGap = 10.0f;
		float m_slotPadding = 6.0f;
		float m_borderThickness = 2.2f;
		float m_fontScale = 1.0f;
		bool m_showSlotKeys = true;
		bool m_showBadge = true;
		bool m_showActiveTitle = true;
		bool m_showControlHint = true;
		std::string m_hintText = "[C] Switch (Hold: 1)   [1-%d] Select";

		DirectX::SimpleMath::Vector4 m_slotBgColor = { 0.05f, 0.05f, 0.08f, 0.88f };
		DirectX::SimpleMath::Vector4 m_selectedBorderColor = { 0.78f, 0.64f, 0.30f, 0.96f };
		DirectX::SimpleMath::Vector4 m_unselectedBorderColor = { 0.42f, 0.36f, 0.24f, 0.78f };
		DirectX::SimpleMath::Vector4 m_titleColor = { 0.96f, 0.92f, 0.80f, 0.98f };
		DirectX::SimpleMath::Vector4 m_hintColor = { 0.76f, 0.70f, 0.56f, 0.86f };

		std::wstring m_slotBgTexPath;
		std::wstring m_slotFrameTexPath;
		std::wstring m_selectedFrameTexPath;
		std::wstring m_spriteFontPath = L"Resources/Font/Cinzel-Bold.spritefont";

		void EnsureResources(GameContext& gameContext);
		bool ResolveLiveSyncState(QuickSlotSyncState& outState) const;

	public:
		explicit QuickSlotHUDComponent(Actor* owner);
		~QuickSlotHUDComponent() override = default;

		void Start() override;
		void Update(float deltaTime) override;
		bool Is2D() const override { return true; }
		bool Is2DGizmo() const override { return true; }
		void Draw2D(GameContext& gameContext) override;

		void ComputeSlotRefPos(size_t index, float& outX, float& outY) const;
		void ComputeGroupRefRect(size_t slotCount, float& outX, float& outY, float& outW, float& outH) const;
		size_t GetEffectiveSlotCount() const;

		std::string GetComponentName() const override { return "QuickSlotHUDComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void InitializeAfterDeserialize(GameContext& gameContext) override;
		void OnInspectorGUI(GameContext& gameContext) override;
		void DrawGizmo(
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj,
			int operation,
			int mode
		) override;

		const std::string& GetSlotGroupKey() const { return m_slotGroupKey; }
		void SetSlotGroupKey(const std::string& key) { m_slotGroupKey = key; }

		bool UsesExternalProvider() const { return m_useExternalProvider; }
		void SetUseExternalProvider(bool use) { m_useExternalProvider = use; }

		const std::vector<QuickSlotDef>& GetAuthoredSlots() const { return m_authoredSlots; }
		std::vector<QuickSlotDef>& GetMutableAuthoredSlots() { return m_authoredSlots; }
		void AddAuthoredSlot(const QuickSlotDef& slot) { m_authoredSlots.push_back(slot); }

		int GetActiveIndex() const { return m_activeIndex; }
		void SetActiveIndex(int index) { m_activeIndex = index; }

		bool IsVisible() const { return m_isVisible; }
		void SetVisible(bool visible) { m_isVisible = visible; }

		HudVisibilityMode GetVisibilityMode() const { return m_visibilityMode; }
		void SetVisibilityMode(HudVisibilityMode mode) { m_visibilityMode = mode; }

		QuickSlotLayout GetLayout() const { return m_layout; }
		void SetLayout(QuickSlotLayout layout) { m_layout = layout; }

		DirectX::SimpleMath::Vector2 GetPosition() const { return m_position; }
		void SetPosition(const DirectX::SimpleMath::Vector2& pos) { m_position = pos; }

		float GetSlotSize() const { return m_slotSize; }
		void SetSlotSize(float size) { m_slotSize = size; }
	};
}
