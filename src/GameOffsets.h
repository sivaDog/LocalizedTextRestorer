#pragma once

// Every engine-specific value the plugin depends on, in one place.
//
// Functions are referenced by Address Library ID, so they follow the game across updates once
// the Address Library is updated. Structure offsets and virtual function indices were
// reverse-engineered on Starfield 1.16.244; each one is checked at run time before it is used
// (see Engine.cpp), and a feature whose check fails is switched off instead of guessing.

namespace LTR::Game
{
	// The game version all values below were verified on.
	inline constexpr REL::Version kTestedRuntime{ 1, 16, 244, 0 };

	// TESForm::GetDescriptionOwnerFile() is virtual function 0x21. Its TESForm implementation is
	// ID 47420; if the TESForm vtable no longer holds that function at 0x21, the layout changed.
	inline constexpr std::size_t kGetDescriptionOwnerFileVfunc = 0x21;
	inline constexpr REL::ID     kTESFormGetDescriptionOwnerFile{ 47420 };

	// TESQuest + 0x148: BSTArray<BGSQuestObjective*> (uint32 size, uint32 capacity, pointer data).
	// BGSQuestObjective + 0x0: display text (BGSLocalizedString).
	// Checked by content: an objective is only replaced when its text equals the patch's English text.
	inline constexpr std::size_t kQuestObjectivesOffset = 0x148;

	// const char* TESQuestStageItem::GetLogEntry(TESQuestStageItem*, TESQuest*)
	// Its call sites are found at run time by scanning the code for calls to it.
	inline constexpr REL::ID kGetLogEntry{ 68753 };

	// TESFile* GetQuestOwnerFile(TESQuest*): the file GetLogEntry re-reads the quest record from.
	inline constexpr REL::ID kGetQuestOwnerFile{ 68523 };

	// TESQuestStageItem + 0x48: owning stage; stage + 0x10: stage index (uint16);
	// TESQuestStageItem + 0x50: item index within the stage (uint8).
	inline constexpr std::size_t kStageItemStageOffset = 0x48;
	inline constexpr std::size_t kStageIndexOffset = 0x10;
	inline constexpr std::size_t kStageItemIndexOffset = 0x50;

	// Form component lookup, first on the form, then in BSComponentDB2 by form ID:
	// void** (const TESForm*, void* out[2] {component, db handle}, nullptr, const BSFixedString* type)
	// The handle is released with ID 37938. Used for names that are not stored on the form (PNDT).
	inline constexpr REL::ID kGetFormComponent{ 47393 };
	inline constexpr REL::ID kReleaseComponentHandle{ 37938 };

	// The texts below are found by content: a slot is only written when it holds an engine string
	// (BSFixedString from the string pool) whose text equals the patch's English text, so a changed
	// layout makes the text "not found" instead of corrupting memory.

	// TESTopicInfo + 0x70: first TESResponse (set while TRDT is read, ID 68969); TESResponse + 0x0: text, + 0x8: next.
	inline constexpr std::size_t kTopicInfoResponsesOffset = 0x70;
	inline constexpr std::size_t kResponseNextOffset = 0x8;

	// BGSTerminalMenu + 0x68: array of menu item pointers (two uint32 counts, pointer data), filled
	// while ITXT is read (ID 64861); each item starts with its text. 0x40 / 0x50 are other arrays
	// of the form that are searched as well.
	inline constexpr std::array<std::size_t, 3> kTerminalMenuItemArrays{ 0x40, 0x50, 0x68 };

	// bool TESTopicInfo::Load(TESFile*): dialogue infos are read from their plugin when needed.
	// Its slot in the TESTopicInfo vtable is found at run time by looking for this function.
	inline constexpr REL::ID     kTopicInfoLoad{ 68969 };
	inline constexpr std::size_t kVtableSearchSlots = 0x60;

	// How much of a form, a menu item or extra data is searched for single strings.
	inline constexpr std::size_t kFormSearchSize = 0x480;  // > sizeof(TESNPC) (0x458) on 1.16.244
	inline constexpr std::size_t kItemSearchSize = 0x80;

	// Deep search (fallback): pointers are followed this many levels, kDeepSearchSize bytes each,
	// at most kDeepSearchMaxSlots slots in all. Terminal menu items sit two pointers away and
	// activation prompts in a separate object.
	inline constexpr int         kDeepSearchLevels = 3;
	inline constexpr std::size_t kDeepSearchSize = 0x100;
	inline constexpr std::size_t kDeepSearchMaxSlots = 200000;
}
