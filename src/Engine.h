#pragma once

#include "Fields.h"

// Access to game objects that CommonLibSF does not cover, with run-time checks.

namespace LTR::Engine
{
	// Some engine strings carry a "<ID=XXXXXXXX>" prefix in front of the text.
	inline constexpr std::size_t kIdPrefixLength = 13;

	[[nodiscard]] constexpr std::string_view StripIdPrefix(std::string_view a_text) noexcept
	{
		if (a_text.size() >= kIdPrefixLength && a_text.starts_with("<ID=") && a_text[kIdPrefixLength - 1] == '>') {
			a_text.remove_prefix(kIdPrefixLength);
		}
		return a_text;
	}

	// Copies memory that may be invalid; returns false instead of crashing.
	// Unreadable memory is detected with VirtualQuery first, so normally no exception is raised.
	[[nodiscard]] bool SafeCopy(void* a_dst, const void* a_src, std::size_t a_size) noexcept;

	// How many SafeCopy calls still hit an access violation (memory freed right after the check).
	[[nodiscard]] std::size_t SafeCopyFaults() noexcept;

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

	// Addresses that may hold the given field's display text in memory (see GameOffsets.h).
	[[nodiscard]] std::vector<void*> TextSlots(RE::TESForm* a_form, Field a_field);

	// The text of a slot that holds a pooled engine string, without any "<ID=...>" prefix,
	// if it is at most a_maxLength characters long.
	[[nodiscard]] std::optional<std::string> ReadSlotText(const void* a_slot, std::size_t a_maxLength);

	// Replaces the text in a slot that ReadSlotText accepted, keeping any "<ID=...>" prefix.
	void WriteSlotText(void* a_slot, std::string_view a_text);

	// Offset from the game's image base, for log messages.
	[[nodiscard]] std::uintptr_t ToRVA(std::uintptr_t a_address) noexcept;
}
