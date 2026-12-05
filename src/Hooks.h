#pragma once

// Texts that the engine re-reads from the plugin file every time they are shown. Both hooks
// answer from tables that are filled once at data load, before the hook is installed.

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
}
