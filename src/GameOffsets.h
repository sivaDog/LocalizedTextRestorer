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
}
