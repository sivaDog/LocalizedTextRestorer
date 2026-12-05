#include "Engine.h"

#include "GameOffsets.h"

namespace LTR::Engine
{
	namespace
	{
		using ComponentLookup = void** (*)(const RE::TESForm*, void**, const void*, const RE::BSFixedString*);
		using HandleRelease = void (*)(void**);

		// No C++ objects here: __try cannot be used in a function that needs unwinding.
		RE::BaseFormComponent* CallLookupComponent(ComponentLookup a_lookup, HandleRelease a_release, const RE::TESForm* a_form, const RE::BSFixedString* a_type) noexcept
		{
			__try {
				void* out[2]{};
				a_lookup(a_form, out, nullptr, a_type);
				const auto component = static_cast<RE::BaseFormComponent*>(out[0]);
				a_release(&out[1]);
				return component;
			} __except (1) {
				return nullptr;
			}
		}

		RE::BaseFormComponent* SafeLookupComponent(const RE::TESForm* a_form, const RE::BSFixedString* a_type) noexcept
		{
			static const auto lookup = reinterpret_cast<ComponentLookup>(Game::kGetFormComponent.address());
			static const auto release = reinterpret_cast<HandleRelease>(Game::kReleaseComponentHandle.address());
			return CallLookupComponent(lookup, release, a_form, a_type);
		}

		// The engine's own "TESFullName_Component" string, taken from a form that has a name.
		const RE::BSFixedString* FullNameComponentType()
		{
			static const RE::BSFixedString* type = []() -> const RE::BSFixedString* {
				const auto player = RE::TESForm::LookupByID(0x7);
				const auto fullName = player ? starfield_cast<RE::TESFullName*>(player) : nullptr;
				return fullName ? &fullName->GetFormComponentType() : nullptr;
			}();
			return type;
		}

		std::uintptr_t VtableOf(const void* a_object) noexcept
		{
			std::uintptr_t vtable = 0;
			return SafeCopy(&vtable, a_object, sizeof(vtable)) ? vtable : 0;
		}
	}

	bool SafeCopy(void* a_dst, const void* a_src, std::size_t a_size) noexcept
	{
		__try {
			std::memcpy(a_dst, a_src, a_size);
			return true;
		} __except (1) {
			return false;
		}
	}

	std::uintptr_t ToRVA(std::uintptr_t a_address) noexcept
	{
		return a_address - REX::FModule::GetExecutingModule().GetBaseAddress();
	}

	std::optional<RE::TESFormID> ToRuntimeFormID(const RE::TESFile* a_file, std::uint32_t a_localID)
	{
		const auto flags = a_file->fileFlags;
		if (flags.any(RE::TESFile::Flags::kSmall)) {
			return 0xFE000000u | (static_cast<std::uint32_t>(a_file->fileIndex.smallIndex) << 12) | (a_localID & 0xFFF);
		}
		if (flags.any(RE::TESFile::Flags::kMedium)) {
			return 0xFD000000u | (static_cast<std::uint32_t>(a_file->fileIndex.mediumIndex) << 16) | (a_localID & 0xFFFF);
		}
		if (a_file->compileIndex == 0xFF) {
			return std::nullopt;
		}
		return (static_cast<std::uint32_t>(a_file->compileIndex) << 24) | (a_localID & 0xFFFFFF);
	}

	RE::TESFullName* GetFullName(RE::TESForm* a_form)
	{
		if (const auto fullName = starfield_cast<RE::TESFullName*>(a_form)) {
			return fullName;
		}
		const auto type = FullNameComponentType();
		const auto component = type ? SafeLookupComponent(a_form, type) : nullptr;
		if (!component) {
			return nullptr;
		}
		// Only accept the result if it really is a TESFullName.
		static const auto expected = REL::ID(RE::VTABLE::TESFullName[0]).address();
		if (const auto vtable = VtableOf(component); vtable != expected) {
			REX::WARN("Form {:08X}: name component has unexpected vtable {:#x}; skipped", a_form->GetFormID(), ToRVA(vtable));
			return nullptr;
		}
		return static_cast<RE::TESFullName*>(component);
	}

	std::vector<RE::BGSLocalizedString*> GetObjectiveTexts(RE::TESForm* a_quest)
	{
		std::vector<RE::BGSLocalizedString*> out;
		struct
		{
			std::uint32_t size;
			std::uint32_t capacity;
			void**        data;
		} array{};
		if (!SafeCopy(&array, reinterpret_cast<const std::byte*>(a_quest) + Game::kQuestObjectivesOffset, sizeof(array)) ||
			array.size == 0 || array.size > 1024 || array.capacity < array.size || !array.data) {
			return out;
		}
		std::vector<void*> objectives(array.size);
		if (!SafeCopy(objectives.data(), array.data, array.size * sizeof(void*))) {
			return out;
		}
		for (const auto obj : objectives) {
			void* entry = nullptr;
			if (obj && SafeCopy(&entry, obj, sizeof(entry))) {
				out.push_back(static_cast<RE::BGSLocalizedString*>(obj));
			}
		}
		return out;
	}

	RE::TESFile* GetQuestOwnerFile(RE::TESForm* a_quest)
	{
		using Fn = RE::TESFile* (*)(RE::TESForm*);
		return reinterpret_cast<Fn>(Game::kGetQuestOwnerFile.address())(a_quest);
	}

	std::optional<std::uint32_t> GetStageItemKey(const void* a_item) noexcept
	{
		const auto    base = static_cast<const std::byte*>(a_item);
		const void*   stage = nullptr;
		std::uint16_t stageIndex = 0;
		std::uint8_t  itemIndex = 0;
		if (!SafeCopy(&stage, base + Game::kStageItemStageOffset, sizeof(stage)) || !stage ||
			!SafeCopy(&stageIndex, static_cast<const std::byte*>(stage) + Game::kStageIndexOffset, sizeof(stageIndex)) ||
			!SafeCopy(&itemIndex, base + Game::kStageItemIndexOffset, sizeof(itemIndex))) {
			return std::nullopt;
		}
		return (static_cast<std::uint32_t>(stageIndex) << 8) | itemIndex;
	}

	bool CheckDescriptionVfunc()
	{
		const auto     vtable = REL::ID(RE::VTABLE::TESForm[0]).address();
		std::uintptr_t slot = 0;
		if (!SafeCopy(&slot, reinterpret_cast<const void*>(vtable + sizeof(void*) * Game::kGetDescriptionOwnerFileVfunc), sizeof(slot))) {
			return false;
		}
		return slot == Game::kTESFormGetDescriptionOwnerFile.address();
	}

	std::vector<std::uintptr_t> FindCallsTo(std::uintptr_t a_function)
	{
		std::vector<std::uintptr_t> out;
		const auto                  text = REX::FModule::GetExecutingModule().GetSection(".text");
		const auto                  begin = text.GetPointer<const std::uint8_t>();
		const auto                  size = text.GetSize();
		if (!begin || size < 5) {
			return out;
		}
		for (std::size_t i = 0; i + 5 <= size; ++i) {
			if (begin[i] != 0xE8) {
				continue;
			}
			std::int32_t rel;
			std::memcpy(&rel, begin + i + 1, 4);
			const auto site = reinterpret_cast<std::uintptr_t>(begin + i);
			if (site + 5 + rel == a_function) {
				out.push_back(site);
			}
		}
		return out;
	}
}
