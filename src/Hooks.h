#pragma once

// Texts that the engine reads from the plugin file again later: descriptions and quest log
// entries every time they are shown, dialogue when an info is loaded. The hooks answer from
// tables that are filled once at data load, before the hooks are installed.

namespace LTR::Hooks
{
	// Descriptions (DESC): TESForm::GetDescriptionOwnerFile() returns a_file for a_form.
	void RedirectDescription(const RE::TESForm* a_form, RE::TESFile* a_file);
	// Returns the number of vtables patched; 0 if the check of the virtual function failed.
	std::size_t InstallDescriptionHooks();

	// Each patched call site uses 14 bytes of the SFSE trampoline (see main.cpp).
	inline constexpr std::size_t kMaxLogEntryCallSites = 16;

	// Quest log entries (QUST CNAM), keyed by quest and (stage << 8) | item.
	void SetLogEntry(const RE::TESForm* a_quest, std::uint32_t a_key, std::string a_text);
	[[nodiscard]] bool HasLogEntries();
	// Returns the number of call sites patched.
	std::size_t InstallLogEntryHooks();

	// Dialogue (INFO NAM1): infos are read from their plugin when they are needed, so their lines
	// are replaced (matched by English text) right after TESTopicInfo::Load, and once now for infos
	// that are already loaded.
	using TextMap = std::unordered_map<std::string, std::string>;  // English -> translation
	void SetDialogue(RE::TESFormID a_info, TextMap a_lines);
	[[nodiscard]] bool HasDialogue();
	// Returns false if TESTopicInfo::Load was not found in the vtable.
	bool InstallDialogueHook(bool a_verbose);
	// Replaces the lines of infos that are already loaded; returns how many were replaced.
	std::size_t ApplyLoadedDialogue();
}
