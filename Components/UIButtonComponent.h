#pragma once
#include "SimpleMath.h"
#include "SpriteBatch.h"
#include "SpriteFont.h"
#include <unordered_map>
#include "Components/IComponent.h"
#include "DebugingTools/IGizmoEditable.h"
#include "Framework/GameContext.h"
#include <memory>
#include <string>
#include <vector>

namespace HEIN
{
    enum class UIElementType
    {
        Button = 0,
        Image = 1,
        Text = 2
    };

    class UIButtonComponent : public IComponent, public IGizmoEditable
    {
    public:
        enum class ButtonState
        {
            Normal,
            Hover,
            Pressed
        };

    private:
        std::unique_ptr<DirectX::SpriteBatch> m_spriteBatch;

        UIElementType m_elementType = UIElementType::Button;

        // Visual States & Textures
        std::wstring m_normalTexPath;
        std::wstring m_hoverTexPath;
        std::wstring m_pressedTexPath;

        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_normalTexture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_hoverTexture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_pressedTexture;

        ButtonState m_currentState = ButtonState::Normal;
        ButtonState m_previousState = ButtonState::Normal;

        // Sound Cue Bindings (queries owning Actor's SoundComponent)
        std::string m_hoverSoundCue = "UI_Hover";
        std::string m_clickSoundCue = "UI_Click";

        // Screen Space Coordinates
        DirectX::SimpleMath::Vector2 m_position = DirectX::SimpleMath::Vector2(100.0f, 100.0f);
        DirectX::SimpleMath::Vector2 m_size = DirectX::SimpleMath::Vector2(200.0f, 50.0f);

        // Text & Typography Properties
        std::string m_text = "";
        DirectX::SimpleMath::Vector4 m_textColor = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        float m_fontSize = 1.0f;
        DirectX::SimpleMath::Vector2 m_textOffset = DirectX::SimpleMath::Vector2(0.0f, 0.0f);
        std::wstring m_spriteFontPath = L"";
        std::shared_ptr<DirectX::SpriteFont> m_spriteFont;

        // Elden Ring Visual Styling & Light Effects
        bool m_useEldenStyle = true;
        bool m_drawFallbackBox = false;
        bool m_drawDiamonds = true;
        float m_hoverProgress = 0.0f;
        float m_animTime = 0.0f;
        float m_beamWidthScale = 1.35f;
        float m_beamHeightScale = 1.4f;

        DirectX::SimpleMath::Vector4 m_normalTextColor = DirectX::SimpleMath::Vector4(0.72f, 0.68f, 0.60f, 0.90f);
        DirectX::SimpleMath::Vector4 m_hoverTextColor = DirectX::SimpleMath::Vector4(1.0f, 0.96f, 0.82f, 1.0f);
        DirectX::SimpleMath::Vector4 m_glowColor = DirectX::SimpleMath::Vector4(1.0f, 0.82f, 0.35f, 0.70f);

        // Tint / Color Overlay
        DirectX::SimpleMath::Vector4 m_tintColor = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 1.0f, 1.0f);

        bool m_wasMouseDown = false;
        bool m_isClicked = false;
        bool m_isVisible = true;
        bool m_wasRenderedLastFrame = true;
        HudVisibilityMode m_hudVisibilityMode = HudVisibilityMode::Always;

        // Keyboard keys (ImGuiKey values) that also activate this button. Empty = mouse only.
        std::vector<int> m_submitKeys;
        // Editor-only: inspector is waiting for the next key press to add to m_submitKeys (not serialized)
        bool m_isCapturingSubmitKey = false;

        static constexpr float kRefWidth = 1280.0f;
        static constexpr float kRefHeight = 720.0f;

        float m_lastScaleX = 0.0f;
        float m_lastScaleY = 0.0f;
        float m_lastVpX = 0.0f;
        float m_lastVpY = 0.0f;

    public:
        static D3D11_VIEWPORT s_activeUIViewport;

        static void SetActiveUIViewport(const D3D11_VIEWPORT& vp);
        static D3D11_VIEWPORT GetActiveUIViewport();

        UIButtonComponent(Actor* owner);

        static std::shared_ptr<DirectX::SpriteFont> GetOrCreateFont(ID3D11Device* device, const std::wstring& path);
        static std::vector<std::wstring> GetDiscoveredFontPaths();
        static void RegisterDiscoveredFont(const std::wstring& path);
        static void RefreshDiscoveredFonts();
        static bool DoesFontExist(const std::wstring& path);
        void LoadFont(ID3D11Device* device, const std::wstring& path);

        void Initialize(GameContext& gameContext,
            const wchar_t* normalTex = nullptr,
            const wchar_t* hoverTex = nullptr,
            const wchar_t* pressedTex = nullptr);

        void Start() override;
        void Update(float deltaTime) override;
        void Draw(GameContext& gameContext,
            const DirectX::SimpleMath::Matrix& world,
            const DirectX::SimpleMath::Matrix& view,
            const DirectX::SimpleMath::Matrix& proj) override;

        bool Is2D() const override { return true; }
        bool Is2DGizmo() const override { return true; }
        void Draw2D(GameContext& gameContext) override;

        std::string GetComponentName() const override { return "UIButtonComponent"; }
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

        // Interaction checks
        bool IsClicked();

        // Getters & Setters
        UIElementType GetElementType() const { return m_elementType; }
        void SetElementType(UIElementType type) { m_elementType = type; }

        const std::string& GetText() const { return m_text; }
        void SetText(const std::string& text) { m_text = text; }

        DirectX::SimpleMath::Vector4 GetTextColor() const { return m_textColor; }
        void SetTextColor(const DirectX::SimpleMath::Vector4& color) { m_textColor = color; }

        float GetFontSize() const { return m_fontSize; }
        void SetFontSize(float size) { m_fontSize = size; }

        DirectX::SimpleMath::Vector2 GetTextOffset() const { return m_textOffset; }
        void SetTextOffset(const DirectX::SimpleMath::Vector2& offset) { m_textOffset = offset; }

        const std::wstring& GetSpriteFontPath() const { return m_spriteFontPath; }
        void SetSpriteFontPath(const std::wstring& path, ID3D11Device* device = nullptr);

        // Elden Ring Visual Styling Getters & Setters
        bool GetUseEldenStyle() const { return m_useEldenStyle; }
        void SetUseEldenStyle(bool enable) { m_useEldenStyle = enable; }

        bool GetDrawFallbackBox() const { return m_drawFallbackBox; }
        void SetDrawFallbackBox(bool enable) { m_drawFallbackBox = enable; }

        bool GetDrawDiamonds() const { return m_drawDiamonds; }
        void SetDrawDiamonds(bool enable) { m_drawDiamonds = enable; }

        DirectX::SimpleMath::Vector4 GetNormalTextColor() const { return m_normalTextColor; }
        void SetNormalTextColor(const DirectX::SimpleMath::Vector4& col) { m_normalTextColor = col; }

        DirectX::SimpleMath::Vector4 GetHoverTextColor() const { return m_hoverTextColor; }
        void SetHoverTextColor(const DirectX::SimpleMath::Vector4& col) { m_hoverTextColor = col; }

        DirectX::SimpleMath::Vector4 GetGlowColor() const { return m_glowColor; }
        void SetGlowColor(const DirectX::SimpleMath::Vector4& col) { m_glowColor = col; }

        float GetBeamWidthScale() const { return m_beamWidthScale; }
        void SetBeamWidthScale(float scale) { m_beamWidthScale = scale; }

        float GetBeamHeightScale() const { return m_beamHeightScale; }
        void SetBeamHeightScale(float scale) { m_beamHeightScale = scale; }

        DirectX::SimpleMath::Vector4 GetTintColor() const { return m_tintColor; }
        void SetTintColor(const DirectX::SimpleMath::Vector4& tint) { m_tintColor = tint; }

        DirectX::SimpleMath::Vector2 GetPosition() const { return m_position; }
        DirectX::SimpleMath::Vector2 GetSize() const { return m_size; }
        void SetPosition(const DirectX::SimpleMath::Vector2& pos) { m_position = pos; }
        void SetSize(const DirectX::SimpleMath::Vector2& size) { m_size = size; }

        bool IsVisible() const { return m_isVisible; }
        void SetVisible(bool visible) { m_isVisible = visible; }

        HudVisibilityMode GetHudVisibilityMode() const { return m_hudVisibilityMode; }
        void SetHudVisibilityMode(HudVisibilityMode mode) { m_hudVisibilityMode = mode; }

        const std::vector<int>& GetSubmitKeys() const { return m_submitKeys; }
        void SetSubmitKeys(const std::vector<int>& keys) { m_submitKeys = keys; }

        const std::string& GetHoverSoundCue() const { return m_hoverSoundCue; }
        void SetHoverSoundCue(const std::string& cue) { m_hoverSoundCue = cue; }

        const std::string& GetClickSoundCue() const { return m_clickSoundCue; }
        void SetClickSoundCue(const std::string& cue) { m_clickSoundCue = cue; }

        static void ReleaseStaticGPUResources();
    };
}
