#include "pch.h"
#include "DebugingTools/AssetPickerWidget.h"
#include "Assets/AssetRegistry.h"
#include "Common/StringUtils.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#endif

namespace HEIN
{
	bool AssetPickerWidget::IsTypeCompatible(AssetType candidate, AssetType required, bool allowAnyMeshType) noexcept
	{
		if (required == AssetType::Unknown) return true;
		if (candidate == required) return true;
		if (allowAnyMeshType)
		{
			const bool candMesh = (candidate == AssetType::StaticMesh || candidate == AssetType::SkinnedMesh);
			const bool reqMesh = (required == AssetType::StaticMesh || required == AssetType::SkinnedMesh);
			if (candMesh && reqMesh) return true;
		}
		return false;
	}

#if HEIN_WITH_EDITOR
	bool AssetPickerWidget::DrawAssetSlot(
		const char* label,
		std::string& inOutVirtualPath,
		AssetType filterType,
		GameContext& gameContext,
		AssetID* optionalOutID,
		bool allowAnyMeshType
	)
	{
		AssetRegistry* registry = gameContext.assetRegistry ? gameContext.assetRegistry : AssetRegistry::GetActiveInstance();
		bool changed = false;

		ImGui::PushID(label);

		const AssetMetadata* resolved = (registry && !inOutVirtualPath.empty()) ? registry->FindByPath(inOutVirtualPath) : nullptr;
		std::string displayText = "[None]";
		if (resolved)
		{
			displayText = std::string("[") + AssetTypeToShortBadge(resolved->type) + "] " + resolved->fileName;
		}
		else if (!inOutVirtualPath.empty())
		{
			const std::filesystem::path p = StringUtils::Utf8ToPath(inOutVirtualPath);
			displayText = std::string("[") + AssetTypeToShortBadge(filterType) + "] " + StringUtils::PathToUtf8(p.filename());
		}

		const float clearBtnW = 24.0f;
		const float availW = ImGui::GetContentRegionAvail().x;
		const float slotW = std::max(110.0f, availW - clearBtnW - 6.0f);

		ImGui::AlignTextToFramePadding();
		ImGui::Text("%s", label);

		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.20f, 0.27f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.30f, 0.42f, 1.0f));
		if (ImGui::Button(displayText.c_str(), ImVec2(slotW, 0.0f)))
		{
			ImGui::OpenPopup("AssetSlotPickerPopup");
		}
		ImGui::PopStyleColor(2);

		if (ImGui::IsItemHovered() && !inOutVirtualPath.empty())
		{
			ImGui::BeginTooltip();
			ImGui::Text("%s", inOutVirtualPath.c_str());
			ImGui::TextDisabled("Click to browse or drag an asset from Content Browser");
			ImGui::EndTooltip();
		}

		// Accept compatible dragged assets directly from ContentBrowserPanel.
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* peek = ImGui::AcceptDragDropPayload(HEIN_ASSET_DRAG_PAYLOAD, ImGuiDragDropFlags_AcceptPeekOnly))
			{
				if (peek->DataSize == sizeof(AssetDragPayload))
				{
					const auto* drag = static_cast<const AssetDragPayload*>(peek->Data);
					if (IsTypeCompatible(drag->type, filterType, allowAnyMeshType))
					{
						if (const ImGuiPayload* accepted = ImGui::AcceptDragDropPayload(HEIN_ASSET_DRAG_PAYLOAD))
						{
							const auto* finalDrag = static_cast<const AssetDragPayload*>(accepted->Data);
							inOutVirtualPath = finalDrag->virtualPath;
							if (optionalOutID) *optionalOutID = finalDrag->id;
							changed = true;
						}
					}
				}
			}
			ImGui::EndDragDropTarget();
		}

		ImGui::SameLine();
		if (ImGui::Button("X", ImVec2(clearBtnW, 0.0f)))
		{
			if (!inOutVirtualPath.empty())
			{
				inOutVirtualPath.clear();
				if (optionalOutID) *optionalOutID = INVALID_ASSET_ID;
				changed = true;
			}
		}

		if (ImGui::BeginPopup("AssetSlotPickerPopup"))
		{
			ImGui::Text("Pick %s", AssetTypeToDisplayName(filterType));
			ImGui::Separator();

			static char s_searchBuf[128] = {};
			if (ImGui::IsWindowAppearing())
			{
				s_searchBuf[0] = '\0';
				ImGui::SetKeyboardFocusHere();
			}
			ImGui::SetNextItemWidth(260.0f);
			ImGui::InputTextWithHint("##AssetPickerSearch", "Search...", s_searchBuf, sizeof(s_searchBuf));

			std::vector<const AssetMetadata*> candidates;
			if (registry)
			{
				const std::string qLower = ToLowerAscii(s_searchBuf);
				for (const AssetMetadata* meta : registry->GetAssetsByType(AssetType::Unknown))
				{
					if (!meta) continue;
					if (!IsTypeCompatible(meta->type, filterType, allowAnyMeshType)) continue;
					if (!qLower.empty() && ToLowerAscii(meta->virtualPath).find(qLower) == std::string::npos) continue;
					candidates.push_back(meta);
				}
			}

			ImGui::BeginChild("AssetPickerList", ImVec2(320.0f, 240.0f), true);
			if (ImGui::Selectable("[None]", inOutVirtualPath.empty()))
			{
				inOutVirtualPath.clear();
				if (optionalOutID) *optionalOutID = INVALID_ASSET_ID;
				changed = true;
				ImGui::CloseCurrentPopup();
			}
			for (const AssetMetadata* meta : candidates)
			{
				const bool isSelected = (ToLowerAscii(meta->virtualPath) == ToLowerAscii(inOutVirtualPath));
				std::string itemLabel = std::string("[") + AssetTypeToShortBadge(meta->type) + "] " + meta->fileName + "##" + std::to_string(meta->id);
				if (ImGui::Selectable(itemLabel.c_str(), isSelected))
				{
					inOutVirtualPath = meta->virtualPath;
					if (optionalOutID) *optionalOutID = meta->id;
					changed = true;
					ImGui::CloseCurrentPopup();
				}
				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("%s", meta->virtualPath.c_str());
				}
			}
			ImGui::EndChild();
			ImGui::EndPopup();
		}

		ImGui::PopID();
		return changed;
	}

	bool AssetPickerWidget::DrawAssetSlotW(
		const char* label,
		std::wstring& inOutVirtualPath,
		AssetType filterType,
		GameContext& gameContext,
		AssetID* optionalOutID,
		bool allowAnyMeshType
	)
	{
		std::string utf8 = StringUtils::ToString(inOutVirtualPath);
		if (DrawAssetSlot(label, utf8, filterType, gameContext, optionalOutID, allowAnyMeshType))
		{
			inOutVirtualPath = StringUtils::ToWString(utf8);
			return true;
		}
		return false;
	}
#else
	bool AssetPickerWidget::DrawAssetSlot(const char*, std::string&, AssetType, GameContext&, AssetID*, bool)
	{
		return false;
	}

	bool AssetPickerWidget::DrawAssetSlotW(const char*, std::wstring&, AssetType, GameContext&, AssetID*, bool)
	{
		return false;
	}
#endif
}
