#include "Hooks.h"

#include "Engine.h"
#include "GameOffsets.h"

namespace LTR::Hooks
{
	namespace
	{
		// -----------------------------------------------------------------------------------
		// Descriptions
		//
		// TESDescription keeps the owner file's record offset and the absolute offset of the DESC
		// chunk; the engine re-reads the chunk from the file returned by
		// TESForm::GetDescriptionOwnerFile() whenever the text is shown. The restorer points those
		// offsets at the master's record, and this hook makes the virtual return the master file,
		// so the engine resolves the master's .dlstrings entry itself (every DESC of the record,
		// including perk ranks).
		// -----------------------------------------------------------------------------------

		using OwnerFn = RE::TESFile* (*)(const RE::TESForm*);

		std::unordered_map<const RE::TESForm*, RE::TESFile*> g_descOwner;  // read-only once hooks exist

		struct VTableHook
		{
			std::uintptr_t vtable;
			OwnerFn        original;
		};
		std::array<VTableHook, 128> g_vtableHooks{};
		std::atomic<std::size_t>    g_vtableHookCount{ 0 };

		RE::TESFile* GetDescriptionOwnerFileThunk(const RE::TESForm* a_this)
		{
			if (const auto it = g_descOwner.find(a_this); it != g_descOwner.end()) {
				return it->second;
			}
			const auto vtable = *reinterpret_cast<const std::uintptr_t*>(a_this);
			const auto count = g_vtableHookCount.load(std::memory_order_acquire);
			for (std::size_t i = 0; i < count; ++i) {
				if (g_vtableHooks[i].vtable == vtable) {
					return g_vtableHooks[i].original(a_this);
				}
			}
			return nullptr;  // unreachable: only hooked vtables call this thunk
		}

		// 1 = patched now, 0 = already patched, -1 = out of slots
		int PatchVtable(std::uintptr_t a_vtable)
		{
			const auto count = g_vtableHookCount.load(std::memory_order_acquire);
			for (std::size_t i = 0; i < count; ++i) {
				if (g_vtableHooks[i].vtable == a_vtable) {
					return 0;
				}
			}
			if (count >= g_vtableHooks.size()) {
				return -1;
			}
			const auto slot = a_vtable + sizeof(void*) * Game::kGetDescriptionOwnerFileVfunc;
			g_vtableHooks[count] = { a_vtable, *reinterpret_cast<OwnerFn*>(slot) };
			g_vtableHookCount.store(count + 1, std::memory_order_release);
			REL::WriteSafeData(slot, reinterpret_cast<std::uintptr_t>(&GetDescriptionOwnerFileThunk));
			return 1;
		}

		// -----------------------------------------------------------------------------------
		// Quest log entries
		//
		// GetLogEntry asks GetQuestOwnerFile for the quest's file; for a non-localized owner it
		// re-reads the quest record and returns the CNAM that follows QSDT #item of the first INDX
		// block of the item's stage. Every call to it is redirected to this hook, which answers
		// from the table and otherwise falls through to the original.
		// -----------------------------------------------------------------------------------

		using GetLogEntryFn = const char* (*)(void*, RE::TESForm*);

		std::unordered_map<const RE::TESForm*, std::unordered_map<std::uint32_t, std::string>> g_logEntries;  // read-only once hooks exist
		GetLogEntryFn                                                                         g_getLogEntry = nullptr;

		const char* GetLogEntryHook(void* a_item, RE::TESForm* a_quest)
		{
			if (a_item && a_quest) {
				if (const auto q = g_logEntries.find(a_quest); q != g_logEntries.end()) {
					if (const auto key = Engine::GetStageItemKey(a_item)) {
						if (const auto e = q->second.find(*key); e != q->second.end()) {
							return e->second.c_str();
						}
					}
				}
			}
			return g_getLogEntry(a_item, a_quest);
		}

		// -----------------------------------------------------------------------------------
		// Dialogue
		//
		// TESTopicInfo::Load reads an info's responses from its plugin when the game needs them.
		// The hook replaces their lines, matched by English text, right after the original.
		// -----------------------------------------------------------------------------------

		using LoadFn = std::uint64_t (*)(RE::TESForm*, void*, void*, void*);

		std::unordered_map<RE::TESFormID, TextMap> g_dialogue;  // read-only once the hook exists
		LoadFn                                     g_topicInfoLoad = nullptr;
		bool                                       g_dialogueVerbose = false;

		std::size_t ApplyDialogue(RE::TESForm* a_info)
		{
			const auto it = g_dialogue.find(a_info->GetFormID());
			if (it == g_dialogue.end()) {
				return 0;
			}
			std::size_t maxLength = 0;
			for (const auto& [en, tr] : it->second) {
				maxLength = std::max(maxLength, en.size());
			}
			std::size_t replaced = 0;
			for (const auto slot : Engine::TextSlots(a_info, Field::kResponse)) {
				const auto current = Engine::ReadSlotText(slot, maxLength);
				if (!current) {
					continue;
				}
				if (const auto line = it->second.find(*current); line != it->second.end()) {
					Engine::WriteSlotText(slot, line->second);
					++replaced;
					if (g_dialogueVerbose) {
						REX::INFO("  fix   INFO NAM1 {:08X} \"{:.60}\" -> \"{:.60}\"", a_info->GetFormID(), line->first, line->second);
					}
				}
			}
			return replaced;
		}

		std::uint64_t TopicInfoLoadHook(RE::TESForm* a_this, void* a_file, void* a_r8, void* a_r9)
		{
			const auto result = g_topicInfoLoad(a_this, a_file, a_r8, a_r9);
			if (a_this) {
				ApplyDialogue(a_this);
			}
			return result;
		}
	}

	void RedirectDescription(const RE::TESForm* a_form, RE::TESFile* a_file)
	{
		g_descOwner[a_form] = a_file;
	}

	std::size_t InstallDescriptionHooks()
	{
		if (g_descOwner.empty()) {
			return 0;
		}
		std::size_t patched = 0;
		for (const auto& [form, file] : g_descOwner) {
			const auto result = PatchVtable(*reinterpret_cast<const std::uintptr_t*>(form));
			if (result < 0) {
				REX::WARN("Too many vtables to hook; some descriptions stay in the patch's language");
				break;
			}
			if (result > 0) {
				REX::INFO("Hooked GetDescriptionOwnerFile in vtable {:#x}", Engine::ToRVA(g_vtableHooks[g_vtableHookCount - 1].vtable));
				++patched;
			}
		}
		return patched;
	}

	void SetLogEntry(const RE::TESForm* a_quest, std::uint32_t a_key, std::string a_text)
	{
		g_logEntries[a_quest][a_key] = std::move(a_text);
	}

	bool HasLogEntries()
	{
		return !g_logEntries.empty();
	}

	std::size_t InstallLogEntryHooks()
	{
		const auto target = Game::kGetLogEntry.address();
		auto       sites = Engine::FindCallsTo(target);
		if (sites.size() > kMaxLogEntryCallSites) {
			REX::WARN("Found {} calls to GetLogEntry (expected a few); quest log entries are not restored", sites.size());
			sites.clear();
		}
		for (const auto site : sites) {
			const auto original = REL::GetTrampoline().write_call<5>(site, &GetLogEntryHook);
			if (!g_getLogEntry) {
				g_getLogEntry = reinterpret_cast<GetLogEntryFn>(original);
			}
		}
		if (sites.empty()) {
			g_logEntries.clear();
		}
		return sites.size();
	}

	void SetDialogue(RE::TESFormID a_info, TextMap a_lines)
	{
		auto& lines = g_dialogue[a_info];
		lines.merge(a_lines);
	}

	bool HasDialogue()
	{
		return !g_dialogue.empty();
	}

	bool InstallDialogueHook(bool a_verbose)
	{
		g_dialogueVerbose = a_verbose;
		const auto vtable = REL::ID(RE::VTABLE::TESTopicInfo[0]).address();
		const auto load = Game::kTopicInfoLoad.address();
		for (std::size_t i = 0; i < Game::kVtableSearchSlots; ++i) {
			const auto slot = vtable + sizeof(void*) * i;
			if (*reinterpret_cast<const std::uintptr_t*>(slot) == load) {
				g_topicInfoLoad = reinterpret_cast<LoadFn>(load);
				REL::WriteSafeData(slot, reinterpret_cast<std::uintptr_t>(&TopicInfoLoadHook));
				REX::INFO("Hooked TESTopicInfo::Load (vtable slot {:#x})", i);
				return true;
			}
		}
		REX::WARN("TESTopicInfo::Load not found; dialogue is restored only for lines already loaded");
		return false;
	}

	std::size_t ApplyLoadedDialogue()
	{
		std::size_t replaced = 0;
		for (const auto& [formID, lines] : g_dialogue) {
			if (const auto info = RE::TESForm::LookupByID(formID)) {
				replaced += ApplyDialogue(info);
			}
		}
		return replaced;
	}
}
