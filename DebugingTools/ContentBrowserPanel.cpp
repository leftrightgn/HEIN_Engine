#include "pch.h"
#include "DebugingTools/ContentBrowserPanel.h"
#include "DebugingTools/AssetPickerWidget.h"
#include "DebugingTools/EditorUtils.h"
#include "Assets/AssetRegistry.h"
#include "Assets/PrefabAsset.h"
#include "Common/StringUtils.h"
#include "Components/StaticModelComponent.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Framework/GameContext.h"
#include <algorithm>
#include <cstring>
#include <shellapi.h>
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#endif

namespace HEIN
{
	void ContentBrowserPanel::ReleaseGPUResources()
	{
		m_thumbnails.clear();
		m_thumbnailFailed.clear();
		m_thumbnailDevice = nullptr;
	}

	void ContentBrowserPanel::SetCurrentFolder(const std::string& virtualFolder)
	{
		m_currentFolder = virtualFolder.empty() ? "Resources" : NormalizeVirtualPath(virtualFolder);
	}

	void ContentBrowserPanel::NotifyStatus(const std::string& message, float durationSec)
	{
		m_statusMessage = message;
		m_statusTimer = durationSec;
	}

#if HEIN_WITH_EDITOR
	static ImVec4 GetBadgeColorForAssetType(AssetType type) noexcept
	{
		switch (type)
		{
		case AssetType::Prefab:        return ImVec4(0.24f, 0.78f, 0.42f, 1.0f);
		case AssetType::Scene:         return ImVec4(0.92f, 0.72f, 0.22f, 1.0f);
		case AssetType::StaticMesh:    return ImVec4(0.32f, 0.68f, 0.96f, 1.0f);
		case AssetType::SkinnedMesh:   return ImVec4(0.55f, 0.48f, 0.96f, 1.0f);
		case AssetType::Animation:     return ImVec4(0.84f, 0.45f, 0.88f, 1.0f);
		case AssetType::Texture:       return ImVec4(0.25f, 0.80f, 0.76f, 1.0f);
		case AssetType::Audio:         return ImVec4(0.96f, 0.48f, 0.30f, 1.0f);
		case AssetType::SoundBank:     return ImVec4(0.98f, 0.64f, 0.24f, 1.0f);
		case AssetType::Font:          return ImVec4(0.82f, 0.82f, 0.86f, 1.0f);
		case AssetType::CombatConfig:  return ImVec4(0.92f, 0.30f, 0.34f, 1.0f);
		case AssetType::Stance:        return ImVec4(0.76f, 0.62f, 0.96f, 1.0f);
		case AssetType::AnimSet:
		case AssetType::MotionDB:      return ImVec4(0.68f, 0.42f, 0.86f, 1.0f);
		case AssetType::VFX:           return ImVec4(0.96f, 0.60f, 0.20f, 1.0f);
		case AssetType::PostProcess:   return ImVec4(0.45f, 0.84f, 0.56f, 1.0f);
		case AssetType::FoliageData:   return ImVec4(0.32f, 0.88f, 0.36f, 1.0f);
		case AssetType::Shader:        return ImVec4(0.54f, 0.62f, 0.72f, 1.0f);
		default:                       return ImVec4(0.48f, 0.52f, 0.58f, 1.0f);
		}
	}

	ID3D11ShaderResourceView* ContentBrowserPanel::GetOrQueueThumbnail(
		ID3D11Device* device,
		const AssetMetadata& meta,
		int& remainingLoadsThisFrame
	)
	{
		if (!device || meta.type != AssetType::Texture) return nullptr;
		// Skip raw 16-bit heightmap binaries that WIC/DDS cannot preview directly.
		if (ToLowerAscii(meta.extension) == ".r16") return nullptr;

		if (m_thumbnailDevice != device)
		{
			ReleaseGPUResources();
			m_thumbnailDevice = device;
		}

		auto it = m_thumbnails.find(meta.id);
		if (it != m_thumbnails.end()) return it->second.Get();
		if (m_thumbnailFailed.find(meta.id) != m_thumbnailFailed.end()) return nullptr;
		if (remainingLoadsThisFrame <= 0) return nullptr;

		--remainingLoadsThisFrame;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
		const std::wstring wPath = StringUtils::ToWString(meta.virtualPath);
		if (HEIN::TryLoadCachedTextureFile(device, wPath, srv.ReleaseAndGetAddressOf(), 128) && srv)
		{
			ID3D11ShaderResourceView* raw = srv.Get();
			m_thumbnails.emplace(meta.id, std::move(srv));
			return raw;
		}

		m_thumbnailFailed[meta.id] = true;
		return nullptr;
	}

	void ContentBrowserPanel::DrawFolderTreeNode(const std::string& virtualFolder, GameContext& gameContext)
	{
		AssetRegistry* registry = gameContext.assetRegistry ? gameContext.assetRegistry : AssetRegistry::GetActiveInstance();
		if (!registry) return;

		const std::vector<std::string> children = registry->GetSubfolders(virtualFolder);
		const size_t slashPos = virtualFolder.find_last_of('/');
		const std::string displayName = (slashPos != std::string::npos) ? virtualFolder.substr(slashPos + 1) : virtualFolder;

		ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
		if (children.empty()) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
		if (ToLowerAscii(m_currentFolder) == ToLowerAscii(virtualFolder)) flags |= ImGuiTreeNodeFlags_Selected;
		if (virtualFolder == "Resources") flags |= ImGuiTreeNodeFlags_DefaultOpen;

		const bool open = ImGui::TreeNodeEx(virtualFolder.c_str(), flags, "%s", displayName.c_str());
		if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
		{
			m_currentFolder = virtualFolder;
		}

		// Allow dragging any asset onto a folder in the tree to move it while keeping its AssetID intact.
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(HEIN_ASSET_DRAG_PAYLOAD))
			{
				if (payload->DataSize == sizeof(AssetDragPayload))
				{
					const auto* drag = static_cast<const AssetDragPayload*>(payload->Data);
					std::string err;
					if (registry->MoveAsset(drag->id, virtualFolder, &err))
					{
						NotifyStatus("Moved asset to " + virtualFolder);
					}
					else if (!err.empty())
					{
						NotifyStatus("Move failed: " + err);
					}
				}
			}
			ImGui::EndDragDropTarget();
		}

		if (open && !children.empty())
		{
			for (const std::string& child : children)
			{
				DrawFolderTreeNode(child, gameContext);
			}
			ImGui::TreePop();
		}
	}

	void ContentBrowserPanel::DrawBreadcrumbs()
	{
		std::string accumulated;
		size_t start = 0;
		bool first = true;
		while (start < m_currentFolder.size())
		{
			const size_t slash = m_currentFolder.find('/', start);
			const std::string part = (slash == std::string::npos)
				? m_currentFolder.substr(start)
				: m_currentFolder.substr(start, slash - start);
			accumulated = accumulated.empty() ? part : (accumulated + "/" + part);

			if (!first)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("/");
				ImGui::SameLine();
			}
			first = false;

			ImGui::PushID(accumulated.c_str());
			if (ImGui::SmallButton(part.c_str()))
			{
				m_currentFolder = accumulated;
			}
			ImGui::PopID();

			if (slash == std::string::npos) break;
			start = slash + 1;
		}
	}

	void ContentBrowserPanel::DrawModals(GameContext& gameContext)
	{
		AssetRegistry* registry = gameContext.assetRegistry ? gameContext.assetRegistry : AssetRegistry::GetActiveInstance();
		if (!registry) return;

		if (m_openRenameModal)
		{
			ImGui::OpenPopup("Rename Asset");
			m_openRenameModal = false;
		}
		if (ImGui::BeginPopupModal("Rename Asset", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("New file name:");
			ImGui::SetNextItemWidth(280.0f);
			const bool enterPressed = ImGui::InputText("##RenameInput", m_renameBuffer, sizeof(m_renameBuffer), ImGuiInputTextFlags_EnterReturnsTrue);
			if (ImGui::Button("Rename", ImVec2(110.0f, 0.0f)) || enterPressed)
			{
				std::string err;
				if (registry->RenameAsset(m_pendingRenameID, m_renameBuffer, &err))
				{
					NotifyStatus(std::string("Renamed asset to ") + m_renameBuffer);
				}
				else
				{
					NotifyStatus("Rename failed: " + err);
				}
				m_pendingRenameID = INVALID_ASSET_ID;
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(110.0f, 0.0f)))
			{
				m_pendingRenameID = INVALID_ASSET_ID;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		if (m_openNewFolderModal)
		{
			ImGui::OpenPopup("New Folder");
			m_openNewFolderModal = false;
		}
		if (ImGui::BeginPopupModal("New Folder", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("Create folder inside: %s", m_currentFolder.c_str());
			ImGui::SetNextItemWidth(280.0f);
			const bool enterPressed = ImGui::InputText("##NewFolderInput", m_newFolderBuffer, sizeof(m_newFolderBuffer), ImGuiInputTextFlags_EnterReturnsTrue);
			if ((ImGui::Button("Create", ImVec2(110.0f, 0.0f)) || enterPressed) && m_newFolderBuffer[0] != '\0')
			{
				const std::string target = m_currentFolder + "/" + m_newFolderBuffer;
				if (registry->CreateFolder(target))
				{
					NotifyStatus("Created folder " + target);
				}
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(110.0f, 0.0f)))
			{
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		if (m_openDeleteModal)
		{
			ImGui::OpenPopup("Delete Asset?");
			m_openDeleteModal = false;
		}
		if (ImGui::BeginPopupModal("Delete Asset?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("Permanently delete '%s' from disk?", m_pendingDeleteName.c_str());
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.16f, 0.16f, 1.0f));
			if (ImGui::Button("Delete", ImVec2(110.0f, 0.0f)))
			{
				std::string err;
				if (registry->DeleteAsset(m_pendingDeleteID, &err))
				{
					m_thumbnails.erase(m_pendingDeleteID);
					NotifyStatus("Deleted " + m_pendingDeleteName);
				}
				else
				{
					NotifyStatus("Delete failed: " + err);
				}
				m_pendingDeleteID = INVALID_ASSET_ID;
				ImGui::CloseCurrentPopup();
			}
			ImGui::PopStyleColor();
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(110.0f, 0.0f)))
			{
				m_pendingDeleteID = INVALID_ASSET_ID;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	ContentBrowserAction ContentBrowserPanel::Draw(
		GameContext& gameContext,
		ActorManager& actorManager,
		Actor* selectedActor,
		bool* pOpen
	)
	{
		ContentBrowserAction action;
		AssetRegistry* registry = gameContext.assetRegistry ? gameContext.assetRegistry : AssetRegistry::GetActiveInstance();

		if (m_statusTimer > 0.0f)
		{
			const float dt = static_cast<float>(std::clamp(gameContext.timer.GetElapsedSeconds(), 0.0, 0.1));
			m_statusTimer = std::max(0.0f, m_statusTimer - ((dt > 0.0f) ? dt : 0.016f));
			if (m_statusTimer <= 0.0f) m_statusMessage.clear();
		}

		if (!ImGui::Begin("Content Browser", pOpen))
		{
			ImGui::End();
			return action;
		}

		if (!registry || !registry->IsInitialized())
		{
			ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "AssetRegistry is not initialized.");
			ImGui::End();
			return action;
		}

		// Top action & navigation bar.
		if (ImGui::SmallButton("Up"))
		{
			const size_t slash = m_currentFolder.find_last_of('/');
			if (slash != std::string::npos && slash >= 9)
			{
				m_currentFolder = m_currentFolder.substr(0, slash);
			}
		}
		ImGui::SameLine();
		DrawBreadcrumbs();

		ImGui::SameLine();
		ImGui::TextDisabled("(%zu assets)", registry->GetAssetCount());

		ImGui::SameLine();
		if (ImGui::SmallButton("Refresh"))
		{
			registry->Refresh();
			NotifyStatus("Asset registry refreshed.");
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("+ Import"))
		{
			const std::wstring chosen = EditorUtils::OpenFileDialog(L"All Files\0*.*\0", gameContext.deviceResources.GetWindow());
			if (!chosen.empty())
			{
				std::string err;
				if (registry->ImportExternalFile(chosen, m_currentFolder, &err) != INVALID_ASSET_ID)
				{
					NotifyStatus("Imported file into " + m_currentFolder);
				}
				else
				{
					NotifyStatus("Import failed: " + err);
				}
			}
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("+ Folder"))
		{
			strcpy_s(m_newFolderBuffer, "NewFolder");
			m_openNewFolderModal = true;
		}
		ImGui::SameLine();
		const bool canSavePrefab = (selectedActor != nullptr);
		if (!canSavePrefab) ImGui::BeginDisabled();
		if (ImGui::SmallButton("+ Prefab"))
		{
			const std::string actorName = StringUtils::ToString(selectedActor->GetTag());
			const std::string targetPath = "Resources/Prefabs/" + (actorName.empty() ? "Actor" : actorName) + ".prefab.json";
			std::string err;
			AssetID newID = INVALID_ASSET_ID;
			if (PrefabAsset::SaveActorTreeToPrefab(selectedActor, actorManager, *registry, targetPath, &newID, &err))
			{
				m_currentFolder = "Resources/Prefabs";
				NotifyStatus("Saved prefab: " + targetPath);
			}
			else
			{
				NotifyStatus("Prefab save failed: " + err);
			}
		}
		if (!canSavePrefab) ImGui::EndDisabled();

		// Search & type filter row.
		ImGui::SetNextItemWidth(220.0f);
		ImGui::InputTextWithHint("##CBSearch", "Search all assets...", m_searchBuffer, sizeof(m_searchBuffer));
		ImGui::SameLine();
		static const char* kTypeFilters[] = {
			"All Types", "Prefab", "Scene", "StaticMesh", "SkinnedMesh", "Animation",
			"Texture", "Audio", "SoundBank", "Font", "Combat", "Stance", "AnimSet", "MotionDB", "VFX", "PostProcess", "Foliage", "Shader"
		};
		static const AssetType kFilterMap[] = {
			AssetType::Unknown, AssetType::Prefab, AssetType::Scene, AssetType::StaticMesh, AssetType::SkinnedMesh, AssetType::Animation,
			AssetType::Texture, AssetType::Audio, AssetType::SoundBank, AssetType::Font, AssetType::CombatConfig, AssetType::Stance, AssetType::AnimSet,
			AssetType::MotionDB, AssetType::VFX, AssetType::PostProcess, AssetType::FoliageData, AssetType::Shader
		};
		ImGui::SetNextItemWidth(130.0f);
		ImGui::Combo("##CBTypeFilter", &m_typeFilterIndex, kTypeFilters, IM_ARRAYSIZE(kTypeFilters));
		ImGui::SameLine();
		ImGui::SetNextItemWidth(90.0f);
		ImGui::SliderFloat("##CBTileSize", &m_tileSize, 64.0f, 128.0f, "Tile %.0f");
		if (!m_statusMessage.empty())
		{
			ImGui::SameLine();
			ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f), "| %s", m_statusMessage.c_str());
		}
		ImGui::Separator();

		// Two-pane layout: folder tree on left, responsive asset tile grid on right.
		if (ImGui::BeginTable("ContentBrowserSplit", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
		{
			ImGui::TableSetupColumn("Folders", ImGuiTableColumnFlags_WidthFixed, 195.0f);
			ImGui::TableSetupColumn("Assets", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableNextRow();

			ImGui::TableSetColumnIndex(0);
			ImGui::BeginChild("CBFolderTree", ImVec2(0.0f, 0.0f), false);
			DrawFolderTreeNode("Resources", gameContext);
			ImGui::EndChild();

			ImGui::TableSetColumnIndex(1);
			ImGui::BeginChild("CBAssetGrid", ImVec2(0.0f, 0.0f), false);

			const AssetType activeFilter = kFilterMap[std::clamp(m_typeFilterIndex, 0, static_cast<int>(IM_ARRAYSIZE(kFilterMap)) - 1)];
			const bool usingGlobalFilter = (m_searchBuffer[0] != '\0' || activeFilter != AssetType::Unknown);

			const float cellSize = m_tileSize + 18.0f;
			const float panelWidth = ImGui::GetContentRegionAvail().x;
			const int columnCount = std::max(1, static_cast<int>(panelWidth / cellSize));

			if (ImGui::BeginTable("CBGridTable", columnCount))
			{
				// Show immediate subfolders first when browsing normally without an active search filter.
				if (!usingGlobalFilter)
				{
					for (const std::string& sub : registry->GetSubfolders(m_currentFolder))
					{
						ImGui::TableNextColumn();
						ImGui::PushID(sub.c_str());
						const size_t slash = sub.find_last_of('/');
						const std::string folderName = (slash != std::string::npos) ? sub.substr(slash + 1) : sub;

						ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.21f, 0.14f, 1.0f));
						ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.36f, 0.30f, 0.18f, 1.0f));
						ImGui::Button("[DIR]", ImVec2(m_tileSize, m_tileSize));
						ImGui::PopStyleColor(2);

						if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
						{
							m_currentFolder = sub;
						}
						if (ImGui::BeginDragDropTarget())
						{
							if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(HEIN_ASSET_DRAG_PAYLOAD))
							{
								if (payload->DataSize == sizeof(AssetDragPayload))
								{
									const auto* drag = static_cast<const AssetDragPayload*>(payload->Data);
									std::string err;
									if (registry->MoveAsset(drag->id, sub, &err))
									{
										NotifyStatus("Moved asset to " + sub);
									}
								}
							}
							ImGui::EndDragDropTarget();
						}
						ImGui::TextWrapped("%s", folderName.c_str());
						ImGui::PopID();
					}
				}

				const std::vector<const AssetMetadata*> items = usingGlobalFilter
					? registry->SearchAssets(m_searchBuffer, activeFilter)
					: registry->GetAssetsInFolder(m_currentFolder, false);

				int remainingThumbLoads = 4;
				ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();

				for (const AssetMetadata* meta : items)
				{
					if (!meta) continue;
					ImGui::TableNextColumn();
					ImGui::PushID(static_cast<int>(meta->id & 0x7FFFFFFFull));
					ImGui::PushID(meta->virtualPath.c_str());

					ID3D11ShaderResourceView* thumb = GetOrQueueThumbnail(device, *meta, remainingThumbLoads);
					const ImVec4 badgeCol = GetBadgeColorForAssetType(meta->type);

					if (thumb)
					{
						ImGui::ImageButton("##Thumb", reinterpret_cast<ImTextureID>(thumb), ImVec2(m_tileSize - 8.0f, m_tileSize - 8.0f));
					}
					else
					{
						ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(badgeCol.x * 0.28f, badgeCol.y * 0.28f, badgeCol.z * 0.28f, 1.0f));
						ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(badgeCol.x * 0.45f, badgeCol.y * 0.45f, badgeCol.z * 0.45f, 1.0f));
						ImGui::Button(AssetTypeToShortBadge(meta->type), ImVec2(m_tileSize, m_tileSize));
						ImGui::PopStyleColor(2);
					}

					// Emit drag-and-drop payload usable by both Scene View and Inspector AssetPickerWidget slots.
					if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
					{
						AssetDragPayload drag = {};
						drag.id = meta->id;
						drag.type = meta->type;
						strncpy_s(drag.virtualPath, meta->virtualPath.c_str(), _TRUNCATE);
						ImGui::SetDragDropPayload(HEIN_ASSET_DRAG_PAYLOAD, &drag, sizeof(drag));
						ImGui::TextColored(badgeCol, "[%s] %s", AssetTypeToShortBadge(meta->type), meta->fileName.c_str());
						ImGui::EndDragDropSource();
					}

					if (ImGui::IsItemHovered())
					{
						ImGui::BeginTooltip();
						ImGui::TextColored(badgeCol, "%s (%s)", meta->fileName.c_str(), AssetTypeToDisplayName(meta->type));
						ImGui::TextDisabled("%s", meta->virtualPath.c_str());
						ImGui::TextDisabled("AssetID: %llu  |  %.1f KB", static_cast<unsigned long long>(meta->id), static_cast<double>(meta->fileSizeBytes) / 1024.0);
						ImGui::EndTooltip();

						if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
						{
							if (meta->type == AssetType::Prefab)
							{
								action.kind = ContentBrowserAction::Kind::InstantiatePrefab;
								action.assetID = meta->id;
								action.virtualPath = meta->virtualPath;
							}
							else if (meta->type == AssetType::Scene)
							{
								action.kind = ContentBrowserAction::Kind::OpenScene;
								action.assetID = meta->id;
								action.virtualPath = meta->virtualPath;
							}
							else if (meta->type == AssetType::StaticMesh)
							{
								action.kind = ContentBrowserAction::Kind::InstantiateStaticMesh;
								action.assetID = meta->id;
								action.virtualPath = meta->virtualPath;
							}
							else if (meta->type == AssetType::SkinnedMesh)
							{
								action.kind = ContentBrowserAction::Kind::InstantiateSkinnedMesh;
								action.assetID = meta->id;
								action.virtualPath = meta->virtualPath;
							}
						}
					}

					if (ImGui::BeginPopupContextItem("CBAssetCtx"))
					{
						if (meta->type == AssetType::Prefab && ImGui::MenuItem("Instantiate in Scene"))
						{
							action.kind = ContentBrowserAction::Kind::InstantiatePrefab;
							action.assetID = meta->id;
							action.virtualPath = meta->virtualPath;
						}
						if (meta->type == AssetType::StaticMesh && ImGui::MenuItem("Spawn as Static Mesh Actor"))
						{
							action.kind = ContentBrowserAction::Kind::InstantiateStaticMesh;
							action.assetID = meta->id;
							action.virtualPath = meta->virtualPath;
						}
						if (meta->type == AssetType::SkinnedMesh && ImGui::MenuItem("Spawn as Skinned Mesh Actor"))
						{
							action.kind = ContentBrowserAction::Kind::InstantiateSkinnedMesh;
							action.assetID = meta->id;
							action.virtualPath = meta->virtualPath;
						}
						if (meta->type == AssetType::Scene && ImGui::MenuItem("Open Scene"))
						{
							action.kind = ContentBrowserAction::Kind::OpenScene;
							action.assetID = meta->id;
							action.virtualPath = meta->virtualPath;
						}
						ImGui::Separator();
						if (ImGui::MenuItem("Rename"))
						{
							m_pendingRenameID = meta->id;
							strncpy_s(m_renameBuffer, meta->fileName.c_str(), _TRUNCATE);
							m_openRenameModal = true;
						}
						if (ImGui::MenuItem("Copy Virtual Path"))
						{
							ImGui::SetClipboardText(meta->virtualPath.c_str());
							NotifyStatus("Copied path: " + meta->virtualPath);
						}
						if (ImGui::MenuItem("Copy AssetID"))
						{
							const std::string idStr = std::to_string(meta->id);
							ImGui::SetClipboardText(idStr.c_str());
							NotifyStatus("Copied AssetID: " + idStr);
						}
						if (ImGui::MenuItem("Show in Explorer"))
						{
							const std::filesystem::path dp = registry->ResolveDiskPath(meta->id);
							const std::wstring arg = L"/select,\"" + dp.wstring() + L"\"";
							ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
						}
						ImGui::Separator();
						if (ImGui::MenuItem("Delete"))
						{
							m_pendingDeleteID = meta->id;
							m_pendingDeleteName = meta->fileName;
							m_openDeleteModal = true;
						}
						ImGui::EndPopup();
					}

					ImGui::TextWrapped("%s", meta->fileName.c_str());
					ImGui::PopID();
					ImGui::PopID();
				}

				ImGui::EndTable();
			}

			ImGui::EndChild();
			ImGui::EndTable();
		}

		DrawModals(gameContext);
		ImGui::End();
		return action;
	}
#else
	ID3D11ShaderResourceView* ContentBrowserPanel::GetOrQueueThumbnail(ID3D11Device*, const AssetMetadata&, int&) { return nullptr; }
	void ContentBrowserPanel::DrawFolderTreeNode(const std::string&, GameContext&) {}
	void ContentBrowserPanel::DrawBreadcrumbs() {}
	void ContentBrowserPanel::DrawModals(GameContext&) {}
	ContentBrowserAction ContentBrowserPanel::Draw(GameContext&, ActorManager&, Actor*, bool*) { return {}; }
#endif
}
