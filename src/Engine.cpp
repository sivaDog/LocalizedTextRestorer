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

	namespace
	{
		constexpr std::size_t kIdPrefixLength = 13;  // "<ID=XXXXXXXX>"

		bool IsPlausiblePointer(std::uintptr_t a_value) noexcept
		{
			return a_value >= 0x10000 && a_value < 0x00007FFFFFFFFFFF;
		}

		void AddRegion(std::vector<void*>& a_out, const void* a_base, std::size_t a_size)
		{
			const auto base = reinterpret_cast<std::uintptr_t>(a_base);
			if (!IsPlausiblePointer(base)) {
				return;
			}
			for (std::size_t off = 0; off + sizeof(void*) <= a_size; off += sizeof(void*)) {
				a_out.push_back(reinterpret_cast<void*>(base + off));
			}
		}

		void* ReadPointer(const void* a_address) noexcept
		{
			void* p = nullptr;
			return SafeCopy(&p, a_address, sizeof(p)) ? p : nullptr;
		}

		// The text of a BSStringPool::Entry, if it is at most a_max bytes long.
		std::optional<std::string> ReadPoolEntry(const RE::BSStringPool::Entry* a_entry, std::size_t a_max)
		{
			// Follow external entries to the one that holds the characters.
			RE::BSStringPool::Entry header{};
			for (int hops = 0;; ++hops) {
				if (hops > 4 || !IsPlausiblePointer(reinterpret_cast<std::uintptr_t>(a_entry)) || !SafeCopy(&header, a_entry, sizeof(header))) {
					return std::nullopt;
				}
				if (!header.external()) {
					break;
				}
				a_entry = header._right;
			}
			const std::size_t length = header._length;
			if (length == 0 || length > a_max) {
				return std::nullopt;
			}
			std::string buf(length + 1, '\0');
			if (!SafeCopy(buf.data(), a_entry + 1, buf.size())) {
				return std::nullopt;
			}
			// The length may or may not count the terminating NUL.
			const auto nul = buf.find('\0');
			if (nul == 0 || (nul != length && nul + 1 != length)) {
				return std::nullopt;
			}
			buf.resize(nul);
			return buf;
		}
	}

	std::vector<void*> TextSlotsDeep(RE::TESForm* a_form)
	{
		std::vector<void*>            out;
		std::unordered_set<uintptr_t> visited;
		std::vector<const void*>      level{ a_form };
		for (int depth = 0; depth <= Game::kDeepSearchLevels && !level.empty(); ++depth) {
			std::vector<const void*> next;
			for (const auto base : level) {
				const auto address = reinterpret_cast<std::uintptr_t>(base);
				if (!visited.insert(address).second) {
					continue;
				}
				const auto first = out.size();
				AddRegion(out, base, depth == 0 ? Game::kFormSearchSize : Game::kDeepSearchSize);
				if (out.size() >= Game::kDeepSearchMaxSlots) {
					return out;
				}
				for (auto i = first; i < out.size(); ++i) {
					if (const auto p = ReadPointer(out[i]); p && IsPlausiblePointer(reinterpret_cast<std::uintptr_t>(p))) {
						next.push_back(p);
					}
				}
			}
			level = std::move(next);
		}
		return out;
	}

	std::vector<void*> TextSlots(RE::TESForm* a_form, Field a_field)
	{
		std::vector<void*> out;
		const auto         base = reinterpret_cast<std::byte*>(a_form);
		switch (a_field) {
		case Field::kObjective:
			for (const auto text : GetObjectiveTexts(a_form)) {
				out.push_back(text);
			}
			break;
		case Field::kResponse:
			{
				auto response = ReadPointer(base + Game::kTopicInfoResponsesOffset);
				for (int i = 0; i < 64 && response && IsPlausiblePointer(reinterpret_cast<std::uintptr_t>(response)); ++i) {
					out.push_back(response);
					response = ReadPointer(static_cast<std::byte*>(response) + Game::kResponseNextOffset);
				}
			}
			break;
		case Field::kMenuItem:
			for (const auto offset : Game::kTerminalMenuItemArrays) {
				struct
				{
					std::uint32_t size;
					std::uint32_t capacity;
					void**        data;
				} array{};
				if (!SafeCopy(&array, base + offset, sizeof(array))) {
					continue;
				}
				// Which of the two counts is the size differs between arrays; use the larger one.
				array.size = std::min(std::max(array.size, array.capacity), 256u);
				if (array.size == 0) {
					continue;
				}
				// Items may be stored inline or as pointers; search both ways.
				AddRegion(out, array.data, array.size * Game::kItemSearchSize);
				for (std::uint32_t i = 0; i < array.size; ++i) {
					AddRegion(out, ReadPointer(array.data + i), Game::kItemSearchSize);
				}
			}
			break;
		case Field::kText:
			if (a_form->GetFormType() == RE::FormType::kREFR) {
				// Placed references keep their own names in extra data (map markers, display names),
				// sometimes one pointer further away.
				const auto ref = static_cast<RE::TESObjectREFR*>(a_form);
				if (const auto extra = ref->extraDataList.get()) {
					for (const auto type : { RE::ExtraDataType::kMapMarker, RE::ExtraDataType::kTextDisplayData }) {
						const auto data = extra->GetByType(type);
						if (!data) {
							continue;
						}
						AddRegion(out, data, Game::kItemSearchSize);
						for (std::size_t off = 0; off < Game::kItemSearchSize; off += sizeof(void*)) {
							AddRegion(out, ReadPointer(reinterpret_cast<std::byte*>(data) + off), Game::kItemSearchSize);
						}
					}
				}
			} else {
				AddRegion(out, a_form, Game::kFormSearchSize);
			}
			break;
		default:
			break;
		}
		return out;
	}

	std::optional<std::string> ReadSlotText(const void* a_slot, std::size_t a_maxLength)
	{
		// A BSFixedString is a pointer to a BSStringPool::Entry, followed by the characters.
		const auto entry = static_cast<const RE::BSStringPool::Entry*>(ReadPointer(a_slot));
		const auto full = ReadPoolEntry(entry, a_maxLength + kIdPrefixLength);
		if (!full) {
			return std::nullopt;
		}
		// Only engine strings: the pool (case-sensitive or not) must hand out this very entry for this text.
		const RE::BSFixedStringCS pooledCS(*full);
		const RE::BSFixedString   pooledCI(*full);
		static_assert(sizeof(pooledCS) == sizeof(void*) && sizeof(pooledCI) == sizeof(void*));
		if (*reinterpret_cast<const void* const*>(&pooledCS) != entry && *reinterpret_cast<const void* const*>(&pooledCI) != entry) {
			return std::nullopt;
		}
		std::string_view text(*full);
		if (text.size() >= kIdPrefixLength && text.starts_with("<ID=") && text[kIdPrefixLength - 1] == '>') {
			text.remove_prefix(kIdPrefixLength);
		}
		if (text.size() > a_maxLength) {
			return std::nullopt;
		}
		return std::string(text);
	}

	void WriteSlotText(void* a_slot, std::string_view a_text)
	{
		*static_cast<RE::BGSLocalizedString*>(a_slot) = a_text;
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
