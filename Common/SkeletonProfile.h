#pragma once
#include <cwctype>
#include <string>
#include <vector>

namespace HEIN
{
	enum class SkeletonPreset
	{
		Auto = 0,
		Mixamo = 1,
		UnrealMannequin = 2,
		Custom = 3
	};
	enum class HumanoidBone
	{
		Hips,
		Spine,
		Spine1,
		Spine2,
		Neck,
		Head,
		HeadTop,
		LeftShoulder,
		LeftArm,
		LeftForeArm,
		LeftHand,
		RightShoulder,
		RightArm,
		RightForeArm,
		RightHand,
		LeftUpLeg,
		LeftLeg,
		LeftFoot,
		LeftToe,
		RightUpLeg,
		RightLeg,
		RightFoot,
		RightToe
	};

	/**
	 * @brief Modular bone profile mapping logical humanoid bones to model-specific rig bone names.
	 * Decouples game logic, weapon sockets, and collider attachments from rig-specific prefixes ("mixamorig:").
	 */
	struct SkeletonProfile
	{
		std::wstring hips = L"mixamorig:Hips";
		std::wstring spine = L"mixamorig:Spine";
		std::wstring spine1 = L"mixamorig:Spine1";
		std::wstring spine2 = L"mixamorig:Spine2";
		std::wstring neck = L"mixamorig:Neck";
		std::wstring head = L"mixamorig:Head";
		std::wstring headTop = L"mixamorig:HeadTop_End";

		std::wstring leftShoulder = L"mixamorig:LeftShoulder";
		std::wstring leftArm = L"mixamorig:LeftArm";
		std::wstring leftForeArm = L"mixamorig:LeftForeArm";
		std::wstring leftHand = L"mixamorig:LeftHand";

		std::wstring rightShoulder = L"mixamorig:RightShoulder";
		std::wstring rightArm = L"mixamorig:RightArm";
		std::wstring rightForeArm = L"mixamorig:RightForeArm";
		std::wstring rightHand = L"mixamorig:RightHand";

		std::wstring leftUpLeg = L"mixamorig:LeftUpLeg";
		std::wstring leftLeg = L"mixamorig:LeftLeg";
		std::wstring leftFoot = L"mixamorig:LeftFoot";
		std::wstring leftToe = L"mixamorig:LeftToe_End";

		std::wstring rightUpLeg = L"mixamorig:RightUpLeg";
		std::wstring rightLeg = L"mixamorig:RightLeg";
		std::wstring rightFoot = L"mixamorig:RightFoot";
		std::wstring rightToe = L"mixamorig:RightToe_End";

		const std::wstring& GetBone(HumanoidBone bone) const
		{
			switch (bone)
			{
			case HumanoidBone::Hips:          return hips;
			case HumanoidBone::Spine:         return spine;
			case HumanoidBone::Spine1:        return spine1;
			case HumanoidBone::Spine2:        return spine2;
			case HumanoidBone::Neck:          return neck;
			case HumanoidBone::Head:          return head;
			case HumanoidBone::HeadTop:       return headTop;
			case HumanoidBone::LeftShoulder:  return leftShoulder;
			case HumanoidBone::LeftArm:       return leftArm;
			case HumanoidBone::LeftForeArm:   return leftForeArm;
			case HumanoidBone::LeftHand:      return leftHand;
			case HumanoidBone::RightShoulder: return rightShoulder;
			case HumanoidBone::RightArm:      return rightArm;
			case HumanoidBone::RightForeArm:  return rightForeArm;
			case HumanoidBone::RightHand:     return rightHand;
			case HumanoidBone::LeftUpLeg:     return leftUpLeg;
			case HumanoidBone::LeftLeg:       return leftLeg;
			case HumanoidBone::LeftFoot:      return leftFoot;
			case HumanoidBone::LeftToe:       return leftToe;
			case HumanoidBone::RightUpLeg:    return rightUpLeg;
			case HumanoidBone::RightLeg:      return rightLeg;
			case HumanoidBone::RightFoot:     return rightFoot;
			case HumanoidBone::RightToe:      return rightToe;
			default:                          return hips;
			}
		}

		static const SkeletonProfile& DefaultMixamo()
		{
			static SkeletonProfile s_defaultMixamo;
			return s_defaultMixamo;
		}

		static const SkeletonProfile& UnrealMannequin()
		{
			static SkeletonProfile s_unreal;
			s_unreal.hips = L"pelvis";
			s_unreal.spine = L"spine_01";
			s_unreal.spine1 = L"spine_02";
			s_unreal.spine2 = L"spine_03";
			s_unreal.neck = L"neck_01";
			s_unreal.head = L"head";
			s_unreal.headTop = L"head";
			s_unreal.leftShoulder = L"clavicle_l";
			s_unreal.leftArm = L"upperarm_l";
			s_unreal.leftForeArm = L"lowerarm_l";
			s_unreal.leftHand = L"hand_l";
			s_unreal.rightShoulder = L"clavicle_r";
			s_unreal.rightArm = L"upperarm_r";
			s_unreal.rightForeArm = L"lowerarm_r";
			s_unreal.rightHand = L"hand_r";
			s_unreal.leftUpLeg = L"thigh_l";
			s_unreal.leftLeg = L"calf_l";
			s_unreal.leftFoot = L"foot_l";
			s_unreal.leftToe = L"ball_l";
			s_unreal.rightUpLeg = L"thigh_r";
			s_unreal.rightLeg = L"calf_r";
			s_unreal.rightFoot = L"foot_r";
			s_unreal.rightToe = L"ball_r";
			return s_unreal;
		}

		static bool EqualsIgnoreCaseW(const std::wstring& a, const wchar_t* b)
		{
			if (!b) return false;
			size_t i = 0;
			while (b[i] != L'\0' && i < a.size())
			{
				if (std::towlower(a[i]) != std::towlower(b[i])) return false;
				++i;
			}
			return b[i] == L'\0' && i == a.size();
		}

		static bool ContainsBoneIgnoreCase(const std::vector<std::wstring>& boneNames, const wchar_t* target)
		{
			for (const std::wstring& name : boneNames)
			{
				if (EqualsIgnoreCaseW(name, target)) return true;
			}
			return false;
		}

		static const char* SkeletonPresetToString(SkeletonPreset preset)
		{
			switch (preset)
			{
			case SkeletonPreset::Mixamo:          return "Mixamo";
			case SkeletonPreset::UnrealMannequin: return "UnrealMannequin";
			case SkeletonPreset::Custom:          return "Custom";
			case SkeletonPreset::Auto:
			default:                              return "Auto";
			}
		}

		static bool TryParseSkeletonPreset(const std::string& name, SkeletonPreset& outPreset)
		{
			if (_stricmp(name.c_str(), "Auto") == 0)
			{
				outPreset = SkeletonPreset::Auto;
				return true;
			}
			if (_stricmp(name.c_str(), "Mixamo") == 0)
			{
				outPreset = SkeletonPreset::Mixamo;
				return true;
			}
			if (_stricmp(name.c_str(), "UnrealMannequin") == 0)
			{
				outPreset = SkeletonPreset::UnrealMannequin;
				return true;
			}
			if (_stricmp(name.c_str(), "Custom") == 0)
			{
				outPreset = SkeletonPreset::Custom;
				return true;
			}
			return false;
		}

		// Detect Unreal or prefix-free humanoid hierarchies directly from loaded model bone names.
		static SkeletonProfile AutoDetectFromBoneNames(const std::vector<std::wstring>& boneNames)
		{
			if (ContainsBoneIgnoreCase(boneNames, L"pelvis") &&
				(ContainsBoneIgnoreCase(boneNames, L"spine_01") ||
				 ContainsBoneIgnoreCase(boneNames, L"foot_l") ||
				 ContainsBoneIgnoreCase(boneNames, L"upperarm_l") ||
				 ContainsBoneIgnoreCase(boneNames, L"thigh_l")))
			{
				SkeletonProfile prof = UnrealMannequin();
				if (ContainsBoneIgnoreCase(boneNames, L"spine_05"))
				{
					prof.spine = L"spine_01";
					prof.spine1 = L"spine_03";
					prof.spine2 = L"spine_05";
				}
				if (!ContainsBoneIgnoreCase(boneNames, L"ball_l"))
				{
					prof.leftToe = L"foot_l";
				}
				if (!ContainsBoneIgnoreCase(boneNames, L"ball_r"))
				{
					prof.rightToe = L"foot_r";
				}
				return prof;
			}

			if (ContainsBoneIgnoreCase(boneNames, L"mixamorigHips") && !ContainsBoneIgnoreCase(boneNames, L"mixamorig:Hips"))
			{
				SkeletonProfile prof;
				prof.hips = L"mixamorigHips";
				prof.spine = L"mixamorigSpine";
				prof.spine1 = L"mixamorigSpine1";
				prof.spine2 = L"mixamorigSpine2";
				prof.neck = L"mixamorigNeck";
				prof.head = L"mixamorigHead";
				prof.headTop = ContainsBoneIgnoreCase(boneNames, L"mixamorigHeadTop_End") ? L"mixamorigHeadTop_End" : L"mixamorigHead";
				prof.leftShoulder = L"mixamorigLeftShoulder";
				prof.leftArm = L"mixamorigLeftArm";
				prof.leftForeArm = L"mixamorigLeftForeArm";
				prof.leftHand = L"mixamorigLeftHand";
				prof.rightShoulder = L"mixamorigRightShoulder";
				prof.rightArm = L"mixamorigRightArm";
				prof.rightForeArm = L"mixamorigRightForeArm";
				prof.rightHand = L"mixamorigRightHand";
				prof.leftUpLeg = L"mixamorigLeftUpLeg";
				prof.leftLeg = L"mixamorigLeftLeg";
				prof.leftFoot = L"mixamorigLeftFoot";
				prof.leftToe = ContainsBoneIgnoreCase(boneNames, L"mixamorigLeftToe_End") ? L"mixamorigLeftToe_End" : L"mixamorigLeftToeBase";
				prof.rightUpLeg = L"mixamorigRightUpLeg";
				prof.rightLeg = L"mixamorigRightLeg";
				prof.rightFoot = L"mixamorigRightFoot";
				prof.rightToe = ContainsBoneIgnoreCase(boneNames, L"mixamorigRightToe_End") ? L"mixamorigRightToe_End" : L"mixamorigRightToeBase";
				return prof;
			}

			if (ContainsBoneIgnoreCase(boneNames, L"Hips") && !ContainsBoneIgnoreCase(boneNames, L"mixamorig:Hips"))
			{
				SkeletonProfile prof;
				prof.hips = L"Hips";
				prof.spine = L"Spine";
				prof.spine1 = L"Spine1";
				prof.spine2 = L"Spine2";
				prof.neck = L"Neck";
				prof.head = L"Head";
				prof.headTop = ContainsBoneIgnoreCase(boneNames, L"HeadTop_End") ? L"HeadTop_End" : L"Head";
				prof.leftShoulder = L"LeftShoulder";
				prof.leftArm = L"LeftArm";
				prof.leftForeArm = L"LeftForeArm";
				prof.leftHand = L"LeftHand";
				prof.rightShoulder = L"RightShoulder";
				prof.rightArm = L"RightArm";
				prof.rightForeArm = L"RightForeArm";
				prof.rightHand = L"RightHand";
				prof.leftUpLeg = L"LeftUpLeg";
				prof.leftLeg = L"LeftLeg";
				prof.leftFoot = L"LeftFoot";
				prof.leftToe = ContainsBoneIgnoreCase(boneNames, L"LeftToe_End") ? L"LeftToe_End" : L"LeftFoot";
				prof.rightUpLeg = L"RightUpLeg";
				prof.rightLeg = L"RightLeg";
				prof.rightFoot = L"RightFoot";
				prof.rightToe = ContainsBoneIgnoreCase(boneNames, L"RightToe_End") ? L"RightToe_End" : L"RightFoot";
				return prof;
			}

			return DefaultMixamo();
		}

		struct BoneNameEntry
		{
			HumanoidBone bone;
			const char* name;
		};

		/**
		 * @brief Canonical table mapping HumanoidBone enum values to serialized/editor string names.
		 */
		static const BoneNameEntry* GetBoneTable(size_t& outCount)
		{
			static const BoneNameEntry s_table[] =
			{
				{ HumanoidBone::Spine,         "Spine" },
				{ HumanoidBone::Spine1,        "Spine1" },
				{ HumanoidBone::Spine2,        "Spine2" },
				{ HumanoidBone::Neck,          "Neck" },
				{ HumanoidBone::Head,          "Head" },
				{ HumanoidBone::LeftShoulder,  "LeftShoulder" },
				{ HumanoidBone::LeftArm,       "LeftArm" },
				{ HumanoidBone::LeftForeArm,   "LeftForeArm" },
				{ HumanoidBone::LeftHand,      "LeftHand" },
				{ HumanoidBone::RightShoulder, "RightShoulder" },
				{ HumanoidBone::RightArm,      "RightArm" },
				{ HumanoidBone::RightForeArm,  "RightForeArm" },
				{ HumanoidBone::RightHand,     "RightHand" },
				{ HumanoidBone::Hips,          "Hips" },
				{ HumanoidBone::LeftUpLeg,     "LeftUpLeg" },
				{ HumanoidBone::LeftLeg,       "LeftLeg" },
				{ HumanoidBone::LeftFoot,      "LeftFoot" },
				{ HumanoidBone::LeftToe,       "LeftToe" },
				{ HumanoidBone::RightUpLeg,    "RightUpLeg" },
				{ HumanoidBone::RightLeg,      "RightLeg" },
				{ HumanoidBone::RightFoot,     "RightFoot" },
				{ HumanoidBone::RightToe,      "RightToe" },
				{ HumanoidBone::HeadTop,       "HeadTop" }
			};
			outCount = sizeof(s_table) / sizeof(s_table[0]);
			return s_table;
		}

		/**
		 * @brief Returns the canonical string name for a HumanoidBone value.
		 */
		static const char* BoneToString(HumanoidBone bone)
		{
			size_t count = 0;
			const BoneNameEntry* table = GetBoneTable(count);
			for (size_t i = 0; i < count; ++i)
			{
				if (table[i].bone == bone) return table[i].name;
			}
			return "Spine";
		}

		/**
		 * @brief Parses a case-insensitive bone identifier (e.g. "Spine", "RightArm") into HumanoidBone.
		 */
		static bool TryParseBoneName(const std::string& name, HumanoidBone& outBone)
		{
			if (name.empty()) return false;
			size_t count = 0;
			const BoneNameEntry* table = GetBoneTable(count);
			for (size_t i = 0; i < count; ++i)
			{
				const char* entryName = table[i].name;
				size_t j = 0;
				while (entryName[j] != '\0' && j < name.size())
				{
					const char ca = (entryName[j] >= 'A' && entryName[j] <= 'Z')
						? static_cast<char>(entryName[j] + ('a' - 'A'))
						: entryName[j];
					const char cb = (name[j] >= 'A' && name[j] <= 'Z')
						? static_cast<char>(name[j] + ('a' - 'A'))
						: name[j];
					if (ca != cb) break;
					++j;
				}
				if (entryName[j] == '\0' && j == name.size())
				{
					outBone = table[i].bone;
					return true;
				}
			}
			return false;
		}
	};
}
