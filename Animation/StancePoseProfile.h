#pragma once
#include "../Assets/AssetRegistry.h"
#include "../Common/SkeletonProfile.h"
#include "../Common/json.hpp"
#include "SimpleMath.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace HEIN
{
	// Ordered 1:1 with enum class HumanoidBone in SkeletonProfile.h for data-driven bone mapping and UI combos.
	inline constexpr const char* kHumanoidBoneNames[] =
	{
		"Hips",
		"Spine",
		"Spine1",
		"Spine2",
		"Neck",
		"Head",
		"HeadTop",
		"LeftShoulder",
		"LeftArm",
		"LeftForeArm",
		"LeftHand",
		"RightShoulder",
		"RightArm",
		"RightForeArm",
		"RightHand",
		"LeftUpLeg",
		"LeftLeg",
		"LeftFoot",
		"LeftToe",
		"RightUpLeg",
		"RightLeg",
		"RightFoot",
		"RightToe"
	};
	inline constexpr int kHumanoidBoneCount = static_cast<int>(sizeof(kHumanoidBoneNames) / sizeof(kHumanoidBoneNames[0]));

	// Reusable per-bone local rotation offset (degrees) applied on top of a pose layer, scaled by layer weight.
	struct BoneRotationOffset
	{
		HumanoidBone bone = HumanoidBone::RightHand;
		DirectX::SimpleMath::Vector3 rotationDeg = DirectX::SimpleMath::Vector3::Zero;

		bool operator==(const BoneRotationOffset& other) const noexcept
		{
			return bone == other.bone &&
				rotationDeg.x == other.rotationDeg.x &&
				rotationDeg.y == other.rotationDeg.y &&
				rotationDeg.z == other.rotationDeg.z;
		}
		bool operator!=(const BoneRotationOffset& other) const noexcept
		{
			return !(*this == other);
		}
	};

	// Pose clip, blend weight, split override, mesh-space lock, freeze option, and bone offsets for one state.
	struct StancePoseState
	{
		std::string clipName;
		float weight = 0.85f;
		bool overrideSplitBone = false;
		HumanoidBone splitBone = HumanoidBone::RightShoulder;
		bool meshSpaceBlend = false;
		bool freezeClip = false;
		float referenceTime = 0.0f;
		std::vector<BoneRotationOffset> boneOffsets;
	};

	// Sparse tag or clip-name exception applied on top of Idle / Walk / Run defaults.
	struct StanceClipRule
	{
		std::string matchTagOrToken;
		bool overrideMeshSpace = true;
		bool meshSpaceBlend = false;
		bool overrideWeight = false;
		float weight = 1.0f;
		bool overrideFreeze = false;
		bool freezeClip = false;
		bool overrideSplitBone = false;
		HumanoidBone splitBone = HumanoidBone::RightShoulder;
	};

	// Normalize asset paths consistently across working directories (matches Resources/... style).
	inline std::string NormalizeStanceAssetPath(std::string path)
	{
		path = NormalizeVirtualPath(std::move(path));
		const std::string lower = ToLowerAscii(path);
		const size_t resPos = lower.find("resources/");
		if (resPos != std::string::npos && (resPos == 0 || lower[resPos - 1] == '/'))
		{
			return "Resources/" + path.substr(resPos + 10);
		}
		return path;
	}

	// Resolve write path relative to the active Resources folder regardless of launch CWD.
	inline std::string ResolveStanceWritePath(const std::string& path)
	{
		const std::string target = NormalizeStanceAssetPath(path);
		if (target.empty()) return target;
		return AssetRegistry::ResolveWritePath(target);
	}

	// Reusable Idle / Walk / Run upper-body stance definition usable by any actor in the engine.
	struct StancePoseProfile
	{
		std::string id;
		std::string assetPath;
		HumanoidBone splitBone = HumanoidBone::RightShoulder;
		bool isAdditive = false;
		bool featherSpine = false;
		bool stabilizeHeadInMeshSpace = true;
		bool applyDuringJump = false;
		float walkRefSpeed = 12.0f;
		float runSpeedThreshold = 26.0f;
		float meshSpaceMaxTwistDeg = 75.0f;
		StancePoseState idle;
		StancePoseState walk;
		StancePoseState run;
		std::vector<StanceClipRule> clipRules;
	};

	inline HumanoidBone ResolveEffectiveSplitBone(const StancePoseProfile& profile, int stateIndex) noexcept
	{
		const HumanoidBone idleBone = profile.idle.overrideSplitBone ? profile.idle.splitBone : profile.splitBone;
		if (stateIndex <= 0) return idleBone;
		const HumanoidBone walkBone = profile.walk.overrideSplitBone ? profile.walk.splitBone : idleBone;
		if (stateIndex == 1) return walkBone;
		return profile.run.overrideSplitBone ? profile.run.splitBone : walkBone;
	}

	inline std::string ToLowerStanceAscii(const std::string& value)
	{
		std::string lowered = value;
		for (char& ch : lowered)
		{
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		}
		return lowered;
	}

	inline int ResolveHumanoidBoneIndex(const std::string& boneName)
	{
		const std::string low = ToLowerStanceAscii(boneName);
		for (int i = 0; i < kHumanoidBoneCount; ++i)
		{
			if (ToLowerStanceAscii(kHumanoidBoneNames[i]) == low)
			{
				return i;
			}
		}
		return static_cast<int>(HumanoidBone::Spine);
	}

	inline const char* GetHumanoidBoneName(int index)
	{
		if (index >= 0 && index < kHumanoidBoneCount)
		{
			return kHumanoidBoneNames[index];
		}
		return "Spine";
	}

	inline DirectX::SimpleMath::Vector3 FindBoneOffsetOrZero(
		const std::vector<BoneRotationOffset>& list,
		HumanoidBone bone
	)
	{
		for (const auto& item : list)
		{
			if (item.bone == bone) return item.rotationDeg;
		}
		return DirectX::SimpleMath::Vector3::Zero;
	}

	inline bool ContainsBoneOffset(const std::vector<BoneRotationOffset>& list, HumanoidBone bone)
	{
		for (const auto& item : list)
		{
			if (item.bone == bone) return true;
		}
		return false;
	}

	// Interpolate per-bone Euler angles smoothly between two locomotion states so transitions never pop.
	inline std::vector<BoneRotationOffset> BlendBoneOffsetLists(
		const std::vector<BoneRotationOffset>& fromList,
		const std::vector<BoneRotationOffset>& toList,
		float alpha
	)
	{
		if (&fromList == &toList || fromList == toList) return fromList;
		if (alpha <= 0.001f) return fromList;
		if (alpha >= 0.999f) return toList;

		std::vector<BoneRotationOffset> result;
		result.reserve(fromList.size() + toList.size());
		for (const auto& item : fromList)
		{
			BoneRotationOffset blended;
			blended.bone = item.bone;
			blended.rotationDeg = DirectX::SimpleMath::Vector3::Lerp(
				item.rotationDeg,
				FindBoneOffsetOrZero(toList, item.bone),
				alpha
			);
			result.push_back(blended);
		}
		for (const auto& item : toList)
		{
			if (!ContainsBoneOffset(fromList, item.bone))
			{
				BoneRotationOffset blended;
				blended.bone = item.bone;
				blended.rotationDeg = DirectX::SimpleMath::Vector3::Lerp(
					DirectX::SimpleMath::Vector3::Zero,
					item.rotationDeg,
					alpha
				);
				result.push_back(blended);
			}
		}
		return result;
	}

	inline void BoneOffsetsFromJson(const nlohmann::json& j, const char* key, std::vector<BoneRotationOffset>& outOffsets)
	{
		outOffsets.clear();
		if (!j.contains(key) || !j[key].is_array()) return;
		for (const auto& item : j[key])
		{
			if (!item.is_object()) continue;
			BoneRotationOffset offset;
			offset.bone = static_cast<HumanoidBone>(ResolveHumanoidBoneIndex(item.value("Bone", std::string("RightHand"))));
			if (item.contains("RotationDeg") && item["RotationDeg"].is_array() && item["RotationDeg"].size() >= 3)
			{
				offset.rotationDeg = DirectX::SimpleMath::Vector3(
					item["RotationDeg"][0].get<float>(),
					item["RotationDeg"][1].get<float>(),
					item["RotationDeg"][2].get<float>()
				);
			}
			outOffsets.push_back(offset);
		}
	}

	inline nlohmann::json BoneOffsetsToJson(const std::vector<BoneRotationOffset>& offsets)
	{
		nlohmann::json arr = nlohmann::json::array();
		for (const auto& offset : offsets)
		{
			nlohmann::json item;
			item["Bone"] = GetHumanoidBoneName(static_cast<int>(offset.bone));
			item["RotationDeg"] = { offset.rotationDeg.x, offset.rotationDeg.y, offset.rotationDeg.z };
			arr.push_back(item);
		}
		return arr;
	}

	inline nlohmann::json StancePoseStateToJson(const StancePoseState& state)
	{
		nlohmann::json j;
		j["ClipName"] = state.clipName;
		j["Weight"] = state.weight;
		j["OverrideSplitBone"] = state.overrideSplitBone;
		if (state.overrideSplitBone)
		{
			j["SplitBone"] = GetHumanoidBoneName(static_cast<int>(state.splitBone));
		}
		j["MeshSpaceBlend"] = state.meshSpaceBlend;
		j["FreezeClip"] = state.freezeClip;
		j["ReferenceTime"] = state.referenceTime;
		j["BoneOffsets"] = BoneOffsetsToJson(state.boneOffsets);
		return j;
	}

	inline StancePoseState StancePoseStateFromJson(const nlohmann::json& j, float defaultWeight = 0.85f)
	{
		StancePoseState state;
		state.clipName = j.value("ClipName", std::string(""));
		state.weight = std::clamp(j.value("Weight", defaultWeight), 0.0f, 1.0f);
		state.overrideSplitBone = j.value("OverrideSplitBone", false);
		if (j.contains("SplitBone") && j["SplitBone"].is_string())
		{
			state.splitBone = static_cast<HumanoidBone>(ResolveHumanoidBoneIndex(j["SplitBone"].get<std::string>()));
		}
		state.meshSpaceBlend = j.value("MeshSpaceBlend", false);
		state.freezeClip = j.value("FreezeClip", false);
		state.referenceTime = std::max(0.0f, j.value("ReferenceTime", 0.0f));
		BoneOffsetsFromJson(j, "BoneOffsets", state.boneOffsets);
		return state;
	}

	inline nlohmann::json StanceClipRuleToJson(const StanceClipRule& rule)
	{
		nlohmann::json j;
		j["MatchTagOrToken"] = rule.matchTagOrToken;
		j["OverrideMeshSpace"] = rule.overrideMeshSpace;
		j["MeshSpaceBlend"] = rule.meshSpaceBlend;
		j["OverrideWeight"] = rule.overrideWeight;
		j["Weight"] = rule.weight;
		j["OverrideFreeze"] = rule.overrideFreeze;
		j["FreezeClip"] = rule.freezeClip;
		j["OverrideSplitBone"] = rule.overrideSplitBone;
		if (rule.overrideSplitBone)
		{
			j["SplitBone"] = GetHumanoidBoneName(static_cast<int>(rule.splitBone));
		}
		return j;
	}

	inline StanceClipRule StanceClipRuleFromJson(const nlohmann::json& j)
	{
		StanceClipRule rule;
		rule.matchTagOrToken = j.value("MatchTagOrToken", std::string(""));
		rule.overrideMeshSpace = j.value("OverrideMeshSpace", true);
		rule.meshSpaceBlend = j.value("MeshSpaceBlend", false);
		rule.overrideWeight = j.value("OverrideWeight", false);
		rule.weight = std::clamp(j.value("Weight", 1.0f), 0.0f, 1.0f);
		rule.overrideFreeze = j.value("OverrideFreeze", false);
		rule.freezeClip = j.value("FreezeClip", false);
		rule.overrideSplitBone = j.value("OverrideSplitBone", false);
		if (j.contains("SplitBone") && j["SplitBone"].is_string())
		{
			rule.splitBone = static_cast<HumanoidBone>(ResolveHumanoidBoneIndex(j["SplitBone"].get<std::string>()));
		}
		return rule;
	}

	inline nlohmann::json StancePoseProfileToJson(const StancePoseProfile& profile)
	{
		nlohmann::json j;
		j["Id"] = profile.id;
		if (!profile.assetPath.empty())
		{
			j["AssetPath"] = NormalizeStanceAssetPath(profile.assetPath);
		}
		j["SplitBone"] = GetHumanoidBoneName(static_cast<int>(profile.splitBone));
		j["IsAdditive"] = profile.isAdditive;
		j["FeatherSpine"] = profile.featherSpine;
		j["StabilizeHeadInMeshSpace"] = profile.stabilizeHeadInMeshSpace;
		j["ApplyDuringJump"] = profile.applyDuringJump;
		j["WalkRefSpeed"] = profile.walkRefSpeed;
		j["RunSpeedThreshold"] = profile.runSpeedThreshold;
		j["MeshSpaceMaxTwistDeg"] = profile.meshSpaceMaxTwistDeg;
		j["Idle"] = StancePoseStateToJson(profile.idle);
		j["Walk"] = StancePoseStateToJson(profile.walk);
		j["Run"] = StancePoseStateToJson(profile.run);
		if (!profile.clipRules.empty())
		{
			nlohmann::json rulesArr = nlohmann::json::array();
			for (const auto& rule : profile.clipRules)
			{
				rulesArr.push_back(StanceClipRuleToJson(rule));
			}
			j["ClipRules"] = rulesArr;
		}
		return j;
	}

	inline StancePoseProfile StancePoseProfileFromJson(const nlohmann::json& j)
	{
		StancePoseProfile p;
		p.id = j.value("Id", std::string(""));
		p.assetPath = NormalizeStanceAssetPath(j.value("AssetPath", std::string("")));
		p.splitBone = static_cast<HumanoidBone>(ResolveHumanoidBoneIndex(j.value("SplitBone", std::string("RightShoulder"))));
		p.isAdditive = j.value("IsAdditive", false);
		p.featherSpine = j.value("FeatherSpine", false);
		p.stabilizeHeadInMeshSpace = j.value("StabilizeHeadInMeshSpace", true);
		p.applyDuringJump = j.value("ApplyDuringJump", false);
		p.walkRefSpeed = std::max(0.5f, j.value("WalkRefSpeed", 12.0f));
		p.runSpeedThreshold = std::max(p.walkRefSpeed + 1.0f, j.value("RunSpeedThreshold", 26.0f));
		p.meshSpaceMaxTwistDeg = std::clamp(j.value("MeshSpaceMaxTwistDeg", 75.0f), 0.0f, 180.0f);
		if (j.contains("Idle") && j["Idle"].is_object())
		{
			p.idle = StancePoseStateFromJson(j["Idle"], 0.85f);
		}
		if (j.contains("Walk") && j["Walk"].is_object())
		{
			p.walk = StancePoseStateFromJson(j["Walk"], p.idle.weight);
		}
		else
		{
			p.walk.weight = p.idle.weight;
		}
		if (j.contains("Run") && j["Run"].is_object())
		{
			p.run = StancePoseStateFromJson(j["Run"], p.idle.weight);
		}
		else
		{
			p.run.weight = p.idle.weight;
		}
		if (j.contains("ClipRules") && j["ClipRules"].is_array())
		{
			for (const auto& rj : j["ClipRules"])
			{
				if (!rj.is_object()) continue;
				p.clipRules.push_back(StanceClipRuleFromJson(rj));
			}
		}
		return p;
	}

	inline bool SaveStanceProfileToFile(const StancePoseProfile& profile, const std::string& path)
	{
		const std::string writePath = ResolveStanceWritePath(path);
		if (writePath.empty()) return false;
		try
		{
			std::filesystem::path fsPath(writePath);
			if (fsPath.has_parent_path())
			{
				std::filesystem::create_directories(fsPath.parent_path());
			}
			std::ofstream out(fsPath);
			if (!out.is_open()) return false;
			out << StancePoseProfileToJson(profile).dump(2);
			return out.good();
		}
		catch (...)
		{
			return false;
		}
	}

	inline bool LoadStanceProfileFromFile(const std::string& path, StancePoseProfile& outProfile)
	{
		if (path.empty()) return false;
		const std::string norm = NormalizeStanceAssetPath(path);
		const std::vector<std::string> candidates = {
			AssetRegistry::ResolvePath(norm),
			path
		};
		for (const std::string& cand : candidates)
		{
			try
			{
				std::ifstream in(cand);
				if (!in.is_open()) continue;
				nlohmann::json j;
				in >> j;
				if (!j.is_object()) continue;
				outProfile = StancePoseProfileFromJson(j);
				if (outProfile.assetPath.empty())
				{
					outProfile.assetPath = norm;
				}
				return true;
			}
			catch (...)
			{
			}
		}
		return false;
	}
}
