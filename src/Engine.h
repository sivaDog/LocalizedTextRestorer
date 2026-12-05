#pragma once

// Access to game objects that CommonLibSF does not cover, with run-time checks.

namespace LTR::Engine
{
	// Copies memory that may be invalid; returns false instead of crashing.
	[[nodiscard]] bool SafeCopy(void* a_dst, const void* a_src, std::size_t a_size) noexcept;

	// Runtime form ID of a record from a_file with the given file-local ID.
	[[nodiscard]] std::optional<RE::TESFormID> ToRuntimeFormID(const RE::TESFile* a_file, std::uint32_t a_localID);

	// The form's name, whether it is stored on the form or in BSComponentDB2 (planets).
	[[nodiscard]] RE::TESFullName* GetFullName(RE::TESForm* a_form);

	// Display texts of a quest's objectives.
	[[nodiscard]] std::vector<RE::BGSLocalizedString*> GetObjectiveTexts(RE::TESForm* a_quest);

	// The file the engine reads the quest's log entries from.
	[[nodiscard]] RE::TESFile* GetQuestOwnerFile(RE::TESForm* a_quest);

	// (stage index << 8) | item index of a TESQuestStageItem.
	[[nodiscard]] std::optional<std::uint32_t> GetStageItemKey(const void* a_item) noexcept;

	// True if TESForm::GetDescriptionOwnerFile() is still the virtual function we expect.
	[[nodiscard]] bool CheckDescriptionVfunc();

	// Addresses of all "call rel32" instructions in the game's code that target a_function.
	[[nodiscard]] std::vector<std::uintptr_t> FindCallsTo(std::uintptr_t a_function);

	// Offset from the game's image base, for log messages.
	[[nodiscard]] std::uintptr_t ToRVA(std::uintptr_t a_address) noexcept;
}
