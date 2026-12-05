#include "Restorer.h"

#include "PluginFile.h"
#include "StringTables.h"

namespace LTR
{
	namespace
	{
		constexpr std::string_view kDefaultTypes =
			"WEAP ARMO NPC_ PERK QUST LCTN CELL WRLD BOOK MISC CONT SPEL ALCH ACTI FLOR FURN DOOR TERM "
			"KEYM AMMO GBFM MGEF PNDT IRES PROJ FLST TMLM DIAL FACT RACE OMOD";

		std::unordered_set<std::uint32_t> ParseTypes(std::string_view a_list)
		{
			std::unordered_set<std::uint32_t> out;
			std::size_t                       pos = 0;
			while (pos < a_list.size()) {
				const auto end = a_list.find_first_of(" ,;\t", pos);
				const auto tok = a_list.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos);
				if (const auto sig = Plugin::StringToSig(tok)) {
					out.insert(*sig);
				}
				if (end == std::string_view::npos) {
					break;
				}
				pos = end + 1;
			}
			return out;
		}

		std::string_view StripIdPrefix(std::string_view a_str)
		{
			// Some runtime strings carry a "<ID=XXXXXXXX>" prefix (13 chars) in front of the text.
			if (a_str.size() >= 13 && a_str.starts_with("<ID=") && a_str[12] == '>') {
				return a_str.substr(13);
			}
			return a_str;
		}

		std::string_view TrimNul(std::span<const char> a_data)
		{
			std::string_view s(a_data.data(), a_data.size());
			if (const auto nul = s.find('\0'); nul != std::string_view::npos) {
				s = s.substr(0, nul);
			}
			return s;
		}

		fs::path GetModuleDir(REX::W32::HMODULE a_module)
		{
			std::wstring buf(1024, L'\0');
			const auto   len = REX::W32::GetModuleFileNameW(a_module, buf.data(), static_cast<std::uint32_t>(buf.size()));
			buf.resize(len);
			return fs::path(buf).parent_path();
		}

		std::string LanguageFromSettings(RE::INISettingCollection* a_collection, const char* a_name)
		{
			if (!a_collection) {
				return {};
			}
			for (const auto setting : a_collection->settings) {
				if (!setting) {
					continue;
				}
				const auto key = ToLower(setting->GetKey());
				if (key != "slanguage:general" || setting->GetType() != RE::Setting::Type::kString) {
					continue;
				}
				const auto value = std::string(setting->GetString());
				REX::INFO("{}: sLanguage:General = \"{}\"", a_name, value);
				if (!value.empty()) {
					return value;
				}
			}
			return {};
		}

		// Steam decides the game language and records it in the app manifest:
		// <library>\steamapps\appmanifest_1716740.acf -> "language" "japanese"
		std::string LanguageFromSteamManifest(const fs::path& a_gameDir)
		{
			static const std::map<std::string, std::string, std::less<>> steamToGame{
				{ "english", "en" }, { "german", "de" }, { "french", "fr" }, { "spanish", "es" },
				{ "italian", "it" }, { "japanese", "ja" }, { "polish", "pl" }, { "brazilian", "ptbr" },
				{ "schinese", "zhhans" }
			};
			const auto manifest = a_gameDir.parent_path().parent_path() / "appmanifest_1716740.acf";
			std::ifstream f(manifest);
			std::string   line;
			while (std::getline(f, line)) {
				const auto k = line.find("\"language\"");
				if (k == std::string::npos) {
					continue;
				}
				const auto q1 = line.find('"', k + 10);
				const auto q2 = q1 == std::string::npos ? q1 : line.find('"', q1 + 1);
				if (q2 == std::string::npos) {
					continue;
				}
				const auto steamLang = ToLower(std::string_view(line).substr(q1 + 1, q2 - q1 - 1));
				REX::INFO("Steam manifest language: {}", steamLang);
				if (const auto it = steamToGame.find(steamLang); it != steamToGame.end()) {
					return it->second;
				}
			}
			return {};
		}

		std::string GetGameLanguage(const fs::path& a_gameDir)
		{
			if (auto lang = LanguageFromSettings(RE::INISettingCollection::GetSingleton(), "INISettingCollection"); !lang.empty()) {
				return lang;
			}
			if (auto lang = LanguageFromSettings(RE::INIPrefSettingCollection::GetSingleton(), "INIPrefSettingCollection"); !lang.empty()) {
				return lang;
			}
			return LanguageFromSteamManifest(a_gameDir);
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

		using Plugin::Sig;

		// ---------------------------------------------------------------------------------------
		// Text fields we know how to restore
		// ---------------------------------------------------------------------------------------

		enum class Field : std::uint8_t
		{
			kName,       // FULL           (.strings)   - TESFullName
			kDesc,       // DESC           (.dlstrings) - TESDescription, read lazily from the owner file
			kObjective,  // QUST NNAM      (.strings)   - quest objective display text
			kLogEntry    // QUST CNAM      (.dlstrings) - quest log entry, served through a GetLogEntry hook
		};

		constexpr std::string_view FieldName(Field a_field)
		{
			switch (a_field) {
			case Field::kName:
				return "FULL";
			case Field::kDesc:
				return "DESC";
			case Field::kObjective:
				return "NNAM";
			default:
				return "CNAM";
			}
		}

		struct TextField
		{
			Field                 field;
			std::uint32_t         index;        // objective index for NNAM, (stage << 8) | item for CNAM, 0 otherwise
			std::span<const char> data;         // inline text (non-localized) or 4-byte string ID (localized)
			std::uint64_t         chunkOffset;  // absolute file offset of the subrecord header, 0 if compressed
		};

		std::vector<TextField> ExtractTexts(const Plugin::Record& a_rec, const std::unordered_set<std::uint32_t>& a_nameTypes)
		{
			std::vector<TextField> out;
			const bool             compressed = (a_rec.flags & Plugin::kFlagCompressed) != 0;
			const auto             chunk = [&](const Plugin::Subrecord& a_sub) -> std::uint64_t {
                return compressed ? 0 : a_rec.fileOffset + 24 + a_sub.offset - 6;
			};

			bool haveName = false;
			bool haveDesc = false;
			if (a_rec.sig != Sig("QUST")) {
				for (const auto& sub : a_rec.subrecords) {
					if (sub.sig == Sig("FULL") && !haveName && a_nameTypes.contains(a_rec.sig)) {
						out.push_back({ Field::kName, 0, sub.data, chunk(sub) });
						haveName = true;
					} else if (sub.sig == Sig("DESC") && !haveDesc) {
						out.push_back({ Field::kDesc, 0, sub.data, chunk(sub) });
						haveDesc = true;
					}
				}
				return out;
			}

			std::optional<std::uint32_t> objective;
			std::optional<std::uint16_t> stage;       // current INDX stage index
			std::uint32_t                item = 0;    // QSDT ordinal within the stage
			std::optional<std::uint32_t> logKey;      // (stage << 8) | item of the current QSDT
			std::unordered_set<std::uint16_t> seenStages;
			for (const auto& sub : a_rec.subrecords) {
				switch (sub.sig) {
				case Sig("INDX"):
					stage.reset();
					logKey.reset();
					if (sub.data.size() >= 2) {
						std::uint16_t idx;
						std::memcpy(&idx, sub.data.data(), 2);
						// The engine only reads the first INDX block of a stage index.
						if (seenStages.insert(idx).second) {
							stage = idx;
							item = 0;
						}
					}
					break;
				case Sig("QSDT"):
					if (stage && item < 256) {
						logKey = (static_cast<std::uint32_t>(*stage) << 8) | item++;
					} else {
						logKey.reset();
					}
					break;
				case Sig("FULL"):
					if (!haveName && a_nameTypes.contains(a_rec.sig)) {
						out.push_back({ Field::kName, 0, sub.data, chunk(sub) });
						haveName = true;
					}
					break;
				case Sig("QOBJ"):
					stage.reset();
					logKey.reset();
					if (sub.data.size() >= 2) {
						std::uint16_t idx;
						std::memcpy(&idx, sub.data.data(), 2);
						objective = idx;
					}
					break;
				case Sig("ANAM"):
				case Sig("ALST"):
				case Sig("ALLS"):
				case Sig("ALCS"):
					objective.reset();  // alias section starts, no more objectives
					stage.reset();
					logKey.reset();
					break;
				case Sig("NNAM"):
					if (objective) {
						out.push_back({ Field::kObjective, *objective, sub.data, chunk(sub) });
					}
					break;
				case Sig("CNAM"):
					if (logKey) {
						out.push_back({ Field::kLogEntry, *logKey, sub.data, chunk(sub) });
						logKey.reset();  // only the first CNAM after a QSDT is read
					}
					break;
				default:
					break;
				}
			}
			return out;
		}

		// ---------------------------------------------------------------------------------------
		// GetDescriptionOwnerFile() redirect
		//
		// Descriptions are not kept in memory. TESDescription stores the owner file's record offset
		// and the absolute offset of the DESC chunk; the engine re-reads the chunk whenever the text
		// is shown, from the file returned by TESForm::GetDescriptionOwnerFile() (vfunc 0x21).
		// For a restored form we point those offsets at the master's record and make the virtual
		// return the master file, so the engine resolves the master's .dlstrings entry itself.
		// ---------------------------------------------------------------------------------------

		constexpr std::size_t kGetDescriptionOwnerFile = 0x21;

		using OwnerFn = RE::TESFile* (*)(const RE::TESForm*);

		std::unordered_map<const RE::TESForm*, RE::TESFile*> g_descOwner;  // filled before any hook is written

		struct VTableHook
		{
			std::uintptr_t vtable;
			OwnerFn        original;
		};
		std::array<VTableHook, 128> g_hooks{};
		std::atomic<std::size_t>    g_hookCount{ 0 };

		RE::TESFile* GetDescriptionOwnerFileThunk(const RE::TESForm* a_this)
		{
			if (const auto it = g_descOwner.find(a_this); it != g_descOwner.end()) {
				return it->second;
			}
			const auto vtable = *reinterpret_cast<const std::uintptr_t*>(a_this);
			const auto count = g_hookCount.load(std::memory_order_acquire);
			for (std::size_t i = 0; i < count; ++i) {
				if (g_hooks[i].vtable == vtable) {
					return g_hooks[i].original(a_this);
				}
			}
			return nullptr;  // unreachable: only hooked vtables call this thunk
		}

		bool InstallOwnerHook(const RE::TESForm* a_form)
		{
			const auto vtable = *reinterpret_cast<const std::uintptr_t*>(a_form);
			const auto count = g_hookCount.load(std::memory_order_acquire);
			for (std::size_t i = 0; i < count; ++i) {
				if (g_hooks[i].vtable == vtable) {
					return true;
				}
			}
			if (count >= g_hooks.size()) {
				return false;
			}
			const auto slot = vtable + sizeof(void*) * kGetDescriptionOwnerFile;
			g_hooks[count] = { vtable, *reinterpret_cast<OwnerFn*>(slot) };
			g_hookCount.store(count + 1, std::memory_order_release);
			REL::WriteSafeData(slot, reinterpret_cast<std::uintptr_t>(&GetDescriptionOwnerFileThunk));
			REX::INFO("Hooked GetDescriptionOwnerFile in vtable {:#x}", vtable);
			return true;
		}

		// ---------------------------------------------------------------------------------------
		// Quest objectives
		//
		// Observed layout (1.16.244): TESQuest+0x148 is a BSTArray<BGSQuestObjective*>
		// (uint32 size, uint32 capacity, pointer data); BGSQuestObjective+0x0 is the display text
		// (BGSLocalizedString).
		// ---------------------------------------------------------------------------------------

		constexpr std::size_t kQuestObjectivesOffset = 0x148;

		bool SafeCopy(void* a_dst, const void* a_src, std::size_t a_size) noexcept
		{
			__try {
				std::memcpy(a_dst, a_src, a_size);
				return true;
			} __except (1) {
				return false;
			}
		}

		// ---------------------------------------------------------------------------------------
		// Names kept outside the form object (BSComponentDB2), e.g. planets (PNDT).
		// ID 47393 looks up a form component, first on the form, then in BSComponentDB2 by form ID:
		// (form, out {component, db handle}, nullptr, component type name). ID 37938 releases the handle.
		// The type name is taken from a real TESFullName so it is the engine's own string.
		// ---------------------------------------------------------------------------------------

		using ComponentLookup = void** (*)(const RE::TESForm*, void**, const void*, const RE::BSFixedString*);
		using HandleRelease = void (*)(void**);

		RE::BaseFormComponent* SafeLookupComponent(ComponentLookup a_fn, HandleRelease a_release, const RE::TESForm* a_form, const RE::BSFixedString* a_type) noexcept
		{
			__try {
				void* out[2]{};
				a_fn(a_form, out, nullptr, a_type);
				const auto component = static_cast<RE::BaseFormComponent*>(out[0]);
				a_release(&out[1]);
				return component;
			} __except (1) {
				return nullptr;
			}
		}

		RE::TESFullName* GetFullName(RE::TESForm* a_form)
		{
			if (const auto fullName = starfield_cast<RE::TESFullName*>(a_form)) {
				return fullName;
			}
			static const RE::BSFixedString* type = []() -> const RE::BSFixedString* {
				const auto player = RE::TESForm::LookupByID(0x7);
				const auto fullName = player ? starfield_cast<RE::TESFullName*>(player) : nullptr;
				return fullName ? &fullName->GetFormComponentType() : nullptr;
			}();
			if (!type) {
				return nullptr;
			}
			static const auto lookup = reinterpret_cast<ComponentLookup>(REL::ID(47393).address());
			static const auto release = reinterpret_cast<HandleRelease>(REL::ID(37938).address());
			const auto        component = SafeLookupComponent(lookup, release, a_form, type);
			if (!component) {
				REX::INFO("Form {:08X}: no name component found", a_form->GetFormID());
			}
			if (!component) {
				return nullptr;
			}
			static const auto vtable = REL::ID(RE::VTABLE::TESFullName[0]).address();
			if (*reinterpret_cast<const std::uintptr_t*>(component) != vtable) {
				REX::WARN("Form {:08X}: name component has unexpected vtable {:#x}", a_form->GetFormID(),
					*reinterpret_cast<const std::uintptr_t*>(component) - REX::FModule::GetExecutingModule().GetBaseAddress());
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
			if (!SafeCopy(&array, reinterpret_cast<const std::byte*>(a_quest) + kQuestObjectivesOffset, sizeof(array)) ||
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

		// ---------------------------------------------------------------------------------------
		// Quest log entries
		//
		// Log entries are not kept in memory either. TESQuestStageItem::GetLogEntry (ID 68753,
		// 1.16.244: "const char* (TESQuestStageItem*, TESQuest*)") asks ID 68523 for the quest's
		// owner file; for a non-localized owner it re-reads the quest record and returns the CNAM
		// that follows QSDT #item (item+0x50) of the first INDX block whose index equals the
		// stage's (item+0x48 -> stage+0x10). We hook the three call sites and answer from a table
		// built at load time, keyed by quest and (stage << 8) | item.
		// ---------------------------------------------------------------------------------------

		constexpr REL::ID kGetLogEntry{ 68753 };
		constexpr REL::ID kGetQuestOwnerFile{ 68523 };

		using GetLogEntryFn = const char* (*)(void*, RE::TESForm*);

		std::unordered_map<const RE::TESForm*, std::unordered_map<std::uint32_t, std::string>> g_logEntries;  // read-only after install
		GetLogEntryFn                                                                         g_getLogEntry = nullptr;

		RE::TESFile* GetQuestOwnerFile(RE::TESForm* a_quest)
		{
			using Fn = RE::TESFile* (*)(RE::TESForm*);
			return reinterpret_cast<Fn>(kGetQuestOwnerFile.address())(a_quest);
		}

		std::optional<std::uint32_t> LogEntryKey(const void* a_item) noexcept
		{
			const auto base = static_cast<const std::byte*>(a_item);
			const void*   stage = nullptr;
			std::uint16_t stageIndex = 0;
			std::uint8_t  itemIndex = 0;
			if (!SafeCopy(&stage, base + 0x48, sizeof(stage)) || !stage ||
				!SafeCopy(&stageIndex, static_cast<const std::byte*>(stage) + 0x10, sizeof(stageIndex)) ||
				!SafeCopy(&itemIndex, base + 0x50, sizeof(itemIndex))) {
				return std::nullopt;
			}
			return (static_cast<std::uint32_t>(stageIndex) << 8) | itemIndex;
		}

		const char* GetLogEntryHook(void* a_item, RE::TESForm* a_quest)
		{
			if (a_item && a_quest) {
				if (const auto q = g_logEntries.find(a_quest); q != g_logEntries.end()) {
					if (const auto key = LogEntryKey(a_item)) {
						if (const auto e = q->second.find(*key); e != q->second.end()) {
							return e->second.c_str();
						}
					}
				}
			}
			return g_getLogEntry(a_item, a_quest);
		}

		// Call sites of GetLogEntry in 1.16.244. Each one is verified before it is patched.
		struct CallSite
		{
			std::uint64_t id;      // function containing the call (0 = raw offset)
			std::uintptr_t offset;  // from the function, or from the image base when id == 0
		};
		constexpr std::array kLogEntryCallSites{
			CallSite{ 66862, 0xAD },
			CallSite{ 66863, 0xAC },
			CallSite{ 0, 0xD1E0BB },
		};

		std::size_t InstallLogEntryHooks()
		{
			const auto target = kGetLogEntry.address();
			std::size_t installed = 0;
			for (const auto& site : kLogEntryCallSites) {
				const auto src = site.id ? REL::ID(site.id).address() + site.offset : REL::Offset(site.offset).address();
				std::uint8_t  op = 0;
				std::int32_t  rel = 0;
				if (!SafeCopy(&op, reinterpret_cast<const void*>(src), 1) || !SafeCopy(&rel, reinterpret_cast<const void*>(src + 1), 4) ||
					op != 0xE8 || src + 5 + rel != target) {
					REX::WARN("GetLogEntry call site {:#x} does not match; skipped", src - REX::FModule::GetExecutingModule().GetBaseAddress());
					continue;
				}
				const auto original = REL::GetTrampoline().write_call<5>(src, &GetLogEntryHook);
				if (!g_getLogEntry) {
					g_getLogEntry = reinterpret_cast<GetLogEntryFn>(original);
				}
				++installed;
			}
			return installed;
		}

		// ---------------------------------------------------------------------------------------

		struct NonLocalizedPlugin
		{
			std::string              name;
			RE::TESFile*             file;
			std::vector<std::string> mastersLower;
		};

		struct PatchText
		{
			Field         field;
			std::uint32_t index;
			std::string   text;
			std::uint64_t chunkOffset;
		};

		struct Override
		{
			std::size_t            plugin;  // index into NonLocalizedPlugin list
			std::uint32_t          sig;
			std::uint32_t          localID;
			std::string            owner;  // lower-case file name that owns the form
			std::vector<PatchText> texts;
		};

		struct MasterText
		{
			Field         field;
			std::uint32_t index;
			std::uint32_t stringID;
			std::uint64_t chunkOffset;
		};

		struct MasterRecord
		{
			std::string             file;  // lower-case localized plugin that has the record
			std::uint64_t           recordOffset;
			std::vector<MasterText> texts;
		};

		struct Stats
		{
			std::size_t texts{ 0 };
			std::size_t noSource{ 0 };
			std::size_t changed{ 0 };
			std::size_t notWinner{ 0 };
			std::size_t noForm{ 0 };
			std::size_t missingTranslation{ 0 };
			std::size_t compressed{ 0 };
			std::size_t names{ 0 };
			std::size_t descriptions{ 0 };
			std::size_t objectives{ 0 };
			std::size_t logEntries{ 0 };
		};

		// ---------------------------------------------------------------------------------------
		// Scan cache
		//
		// Reading the big localized masters (Starfield.esm, ShatteredSpace.esm) takes most of the
		// start-up time. Their pass-2 result only depends on the files themselves and on which
		// records the non-localized plugins override, so it is cached in
		// Documents\My Games\Starfield\SFSE\LocalizedTextRestorer.cache and reused while the
		// key (file sizes, timestamps, record set, settings) stays the same.
		// ---------------------------------------------------------------------------------------

		using Providers = std::map<std::string, std::unordered_map<std::uint32_t, std::vector<MasterRecord>>>;  // owner -> local ID -> records

		constexpr std::uint32_t kCacheMagic = 0x4352544C;  // "LTRC"
		constexpr std::uint32_t kCacheVersion = 1;

		std::optional<fs::path> CachePath()
		{
			const auto logs = SFSE::log::log_directory();
			if (!logs) {
				return std::nullopt;
			}
			return logs->parent_path() / "LocalizedTextRestorer.cache";
		}

		std::uint64_t Fnv1a(std::uint64_t a_hash, const void* a_data, std::size_t a_size)
		{
			const auto bytes = static_cast<const unsigned char*>(a_data);
			for (std::size_t i = 0; i < a_size; ++i) {
				a_hash = (a_hash ^ bytes[i]) * 0x100000001B3ull;
			}
			return a_hash;
		}

		class Writer
		{
		public:
			void U8(std::uint8_t a_v) { _buf.push_back(static_cast<char>(a_v)); }
			void U32(std::uint32_t a_v) { _buf.append(reinterpret_cast<const char*>(&a_v), 4); }
			void U64(std::uint64_t a_v) { _buf.append(reinterpret_cast<const char*>(&a_v), 8); }
			void Str(std::string_view a_v)
			{
				U32(static_cast<std::uint32_t>(a_v.size()));
				_buf.append(a_v);
			}
			const std::string& Data() const { return _buf; }

		private:
			std::string _buf;
		};

		class Reader
		{
		public:
			explicit Reader(std::string_view a_data) :
				_data(a_data)
			{}
			bool Ok() const { return _ok; }
			std::uint8_t  U8() { return Get<std::uint8_t>(); }
			std::uint32_t U32() { return Get<std::uint32_t>(); }
			std::uint64_t U64() { return Get<std::uint64_t>(); }
			std::string   Str()
			{
				const auto n = U32();
				if (!_ok || n > _data.size() - _pos) {
					_ok = false;
					return {};
				}
				std::string out(_data.substr(_pos, n));
				_pos += n;
				return out;
			}

		private:
			template <class T>
			T Get()
			{
				T v{};
				if (!_ok || sizeof(T) > _data.size() - _pos) {
					_ok = false;
					return v;
				}
				std::memcpy(&v, _data.data() + _pos, sizeof(T));
				_pos += sizeof(T);
				return v;
			}

			std::string_view _data;
			std::size_t      _pos{ 0 };
			bool             _ok{ true };
		};

		std::string CacheKey(const fs::path& a_dataDir, const std::map<std::string, RE::TESFile*>& a_loaded, const std::set<std::string>& a_sources,
			const std::map<std::string, std::unordered_set<std::uint32_t>>& a_needed, const std::unordered_set<std::uint32_t>& a_scanTypes,
			const std::unordered_set<std::uint32_t>& a_nameTypes)
		{
			std::string key = std::format("v{};", kCacheVersion);
			for (const auto* types : { &a_scanTypes, &a_nameTypes }) {
				std::vector<std::uint32_t> sorted(types->begin(), types->end());
				std::ranges::sort(sorted);
				for (const auto t : sorted) {
					key += Plugin::SigToString(t);
				}
				key += ';';
			}
			for (const auto& source : a_sources) {
				const auto it = a_loaded.find(source);
				if (it == a_loaded.end()) {
					continue;
				}
				std::error_code ec;
				const auto      path = a_dataDir / it->second->fileName;
				const auto      size = fs::file_size(path, ec);
				const auto      time = fs::last_write_time(path, ec).time_since_epoch().count();
				key += std::format("{}|{}|{};", source, size, time);
			}
			std::uint64_t hash = 0xCBF29CE484222325ull;
			for (const auto& [owner, ids] : a_needed) {
				std::vector<std::uint32_t> sorted(ids.begin(), ids.end());
				std::ranges::sort(sorted);
				hash = Fnv1a(hash, owner.data(), owner.size() + 0);
				hash = Fnv1a(hash, sorted.data(), sorted.size() * sizeof(std::uint32_t));
			}
			key += std::format("{:016X}", hash);
			return key;
		}

		std::optional<Providers> LoadCache(const fs::path& a_path, const std::string& a_key)
		{
			std::ifstream f(a_path, std::ios::binary);
			if (!f) {
				return std::nullopt;
			}
			const std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			Reader            r(data);
			if (r.U32() != kCacheMagic || r.U32() != kCacheVersion || r.Str() != a_key || !r.Ok()) {
				return std::nullopt;
			}
			Providers  out;
			const auto owners = r.U32();
			for (std::uint32_t o = 0; o < owners && r.Ok(); ++o) {
				auto&      byID = out[r.Str()];
				const auto ids = r.U32();
				for (std::uint32_t i = 0; i < ids && r.Ok(); ++i) {
					auto&      records = byID[r.U32()];
					const auto count = r.U32();
					for (std::uint32_t c = 0; c < count && r.Ok(); ++c) {
						MasterRecord mr;
						mr.file = r.Str();
						mr.recordOffset = r.U64();
						const auto texts = r.U32();
						for (std::uint32_t t = 0; t < texts && r.Ok(); ++t) {
							MasterText mt;
							mt.field = static_cast<Field>(r.U8());
							mt.index = r.U32();
							mt.stringID = r.U32();
							mt.chunkOffset = r.U64();
							mr.texts.push_back(mt);
						}
						records.push_back(std::move(mr));
					}
				}
			}
			if (!r.Ok()) {
				return std::nullopt;
			}
			return out;
		}

		void SaveCache(const fs::path& a_path, const std::string& a_key, const Providers& a_providers)
		{
			Writer w;
			w.U32(kCacheMagic);
			w.U32(kCacheVersion);
			w.Str(a_key);
			w.U32(static_cast<std::uint32_t>(a_providers.size()));
			for (const auto& [owner, byID] : a_providers) {
				w.Str(owner);
				w.U32(static_cast<std::uint32_t>(byID.size()));
				for (const auto& [id, records] : byID) {
					w.U32(id);
					w.U32(static_cast<std::uint32_t>(records.size()));
					for (const auto& mr : records) {
						w.Str(mr.file);
						w.U64(mr.recordOffset);
						w.U32(static_cast<std::uint32_t>(mr.texts.size()));
						for (const auto& mt : mr.texts) {
							w.U8(static_cast<std::uint8_t>(mt.field));
							w.U32(mt.index);
							w.U32(mt.stringID);
							w.U64(mt.chunkOffset);
						}
					}
				}
			}
			const auto    tmp = fs::path(a_path).concat(".tmp");
			std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
			f.write(w.Data().data(), static_cast<std::streamsize>(w.Data().size()));
			f.close();
			std::error_code ec;
			if (f) {
				fs::rename(tmp, a_path, ec);
			}
			if (!f || ec) {
				REX::WARN("Could not write cache {}", a_path.string());
				fs::remove(tmp, ec);
			}
		}
	}

	Settings Settings::Load(const fs::path& a_iniPath)
	{
		Settings   s;
		const auto ini = a_iniPath.string();
		char       buf[2048]{};

		REX::W32::GetPrivateProfileStringA("General", "Language", "", buf, sizeof(buf), ini.c_str());
		s.languageOverride = ToLower(buf);

		s.verbose = REX::W32::GetPrivateProfileIntA("General", "VerboseLog", 0, ini.c_str()) != 0;
		s.descriptions = REX::W32::GetPrivateProfileIntA("General", "RestoreDescriptions", 1, ini.c_str()) != 0;
		s.objectives = REX::W32::GetPrivateProfileIntA("General", "RestoreQuestObjectives", 1, ini.c_str()) != 0;
		s.logEntries = REX::W32::GetPrivateProfileIntA("General", "RestoreQuestLog", 1, ini.c_str()) != 0;
		s.useCache = REX::W32::GetPrivateProfileIntA("General", "UseCache", 1, ini.c_str()) != 0;

		REX::W32::GetPrivateProfileStringA("General", "RecordTypes", "", buf, sizeof(buf), ini.c_str());
		s.recordTypes = ParseTypes(buf[0] ? std::string_view(buf) : kDefaultTypes);
		return s;
	}

	void RestoreLocalizedNames(const Settings& a_settings)
	{
		const auto started = std::chrono::steady_clock::now();

		const auto gameDir = GetModuleDir(nullptr);
		const auto dataDir = gameDir / "Data";
		auto       language = a_settings.languageOverride.empty() ? ToLower(GetGameLanguage(gameDir)) : a_settings.languageOverride;
		if (language.empty()) {
			REX::WARN("Could not determine the game language (sLanguage:General). Nothing to do.");
			return;
		}
		REX::INFO("Game language: {}", language);
		if (language == "en") {
			REX::INFO("Language is English; nothing to restore.");
			return;
		}

		const auto dataHandler = RE::TESDataHandler::GetSingleton();
		if (!dataHandler) {
			REX::ERROR("TESDataHandler not available");
			return;
		}

		// Loaded plugins, by lower-case file name.
		std::map<std::string, RE::TESFile*> loaded;
		std::vector<RE::TESFile*>           loadOrder;
		for (const auto* list : { &dataHandler->compiledFileCollection.files, &dataHandler->compiledFileCollection.mediumFiles, &dataHandler->compiledFileCollection.smallFiles }) {
			for (const auto file : *list) {
				if (file) {
					loaded.emplace(ToLower(file->fileName), file);
					loadOrder.push_back(file);
				}
			}
		}
		REX::INFO("{} plugins loaded", loadOrder.size());

		// Record types to read: everything with a restorable name, plus types that carry descriptions / quest texts.
		auto scanTypes = a_settings.recordTypes;
		scanTypes.insert(Sig("QUST"));

		const auto wanted = [&](const PatchText& a_text) {
			switch (a_text.field) {
			case Field::kName:
				return true;
			case Field::kDesc:
				return a_settings.descriptions;
			case Field::kObjective:
				return a_settings.objectives;
			case Field::kLogEntry:
				return a_settings.logEntries;
			default:
				return false;
			}
		};

		// Pass 1: collect text overrides from non-localized plugins.
		std::vector<NonLocalizedPlugin>                          plugins;
		std::vector<Override>                                    overrides;
		std::map<std::string, std::unordered_set<std::uint32_t>> needed;  // owner -> local IDs
		std::set<std::string>                                    sourceFiles;

		for (const auto file : loadOrder) {
			if (file->fileFlags.any(RE::TESFile::Flags::kLocalized)) {
				continue;
			}
			const auto     path = dataDir / file->fileName;
			Plugin::Header header;
			std::string    error;
			if (!Plugin::ReadHeader(path, header, error)) {
				REX::WARN("{}: {}", file->fileName, error);
				continue;
			}
			if (header.IsLocalized() || header.masters.empty()) {
				continue;
			}

			NonLocalizedPlugin plugin{ file->fileName, file, {} };
			for (const auto& m : header.masters) {
				plugin.mastersLower.push_back(ToLower(m));
			}
			const auto index = plugins.size();
			const auto before = overrides.size();

			const bool ok = Plugin::ForEachRecord(path, scanTypes, [&](const Plugin::Record& a_rec) {
				const auto masterIndex = a_rec.formID >> 24;
				if (masterIndex >= plugin.mastersLower.size()) {
					return;  // new record, not an override
				}
				Override o{ index, a_rec.sig, a_rec.formID & 0xFFFFFF, plugin.mastersLower[masterIndex], {} };
				for (const auto& t : ExtractTexts(a_rec, a_settings.recordTypes)) {
					PatchText pt{ t.field, t.index, std::string(TrimNul(t.data)), t.chunkOffset };
					if (!pt.text.empty() && wanted(pt)) {
						o.texts.push_back(std::move(pt));
					}
				}
				if (!o.texts.empty()) {
					needed[o.owner].insert(o.localID);
					overrides.push_back(std::move(o));
				}
			}, error);
			if (!ok) {
				REX::WARN("{}: {}", file->fileName, error);
			}
			if (overrides.size() != before) {
				REX::INFO("{}: non-localized, {} overridden master records with text", file->fileName, overrides.size() - before);
				sourceFiles.insert(plugin.mastersLower.begin(), plugin.mastersLower.end());
				plugins.push_back(std::move(plugin));
			}
		}

		if (overrides.empty()) {
			REX::INFO("No non-localized plugin overrides any text. Done.");
			return;
		}

		// Pass 2: read the localized masters and find each overridden record's string IDs.
		const auto cachePath = CachePath();
		const auto cacheKey = CacheKey(dataDir, loaded, sourceFiles, needed, scanTypes, a_settings.recordTypes);
		auto       cached = (cachePath && a_settings.useCache) ? LoadCache(*cachePath, cacheKey) : std::nullopt;
		if (cached) {
			REX::INFO("Using cached scan results ({})", cachePath->string());
		}
		Providers providers = cached ? std::move(*cached) : Providers{};
		for (const auto& source : cached ? std::set<std::string>{} : sourceFiles) {
			const auto it = loaded.find(source);
			if (it == loaded.end()) {
				continue;
			}
			const auto     path = dataDir / it->second->fileName;
			Plugin::Header header;
			std::string    error;
			if (!Plugin::ReadHeader(path, header, error)) {
				REX::WARN("{}: {}", it->second->fileName, error);
				continue;
			}
			if (!header.IsLocalized()) {
				continue;
			}
			std::vector<std::string> masters;
			for (const auto& m : header.masters) {
				masters.push_back(ToLower(m));
			}
			const auto t0 = std::chrono::steady_clock::now();
			const bool ok = Plugin::ForEachRecord(path, scanTypes, [&](const Plugin::Record& a_rec) {
				const auto  masterIndex = a_rec.formID >> 24;
				const auto& owner = masterIndex < masters.size() ? masters[masterIndex] : source;
				const auto  localID = a_rec.formID & 0xFFFFFF;
				const auto  n = needed.find(owner);
				if (n == needed.end() || !n->second.contains(localID)) {
					return;
				}
				MasterRecord mr{ source, a_rec.fileOffset, {} };
				for (const auto& t : ExtractTexts(a_rec, a_settings.recordTypes)) {
					if (t.data.size() == 4) {
						std::uint32_t id;
						std::memcpy(&id, t.data.data(), 4);
						mr.texts.push_back({ t.field, t.index, id, t.chunkOffset });
					}
				}
				providers[owner][localID].push_back(std::move(mr));
			}, error);
			if (!ok) {
				REX::WARN("{}: {}", it->second->fileName, error);
			}
			REX::INFO("Scanned {} in {} ms", it->second->fileName, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
		}
		if (!cached && cachePath && a_settings.useCache) {
			SaveCache(*cachePath, cacheKey, providers);
		}

		// Pass 3: compare and replace.
		StringTables       tables(dataDir);
		std::vector<Stats> stats(plugins.size());

		const auto lookup = [&](const std::string& a_file, std::string_view a_lang, Field a_field, std::uint32_t a_id) -> const std::string* {
			const auto kind = (a_field == Field::kDesc || a_field == Field::kLogEntry) ? StringTables::Kind::kDL : StringTables::Kind::kStrings;
			const auto table = tables.Get(a_file, a_lang, kind);
			if (!table) {
				return nullptr;
			}
			const auto it = table->find(a_id);
			return it != table->end() ? &it->second : nullptr;
		};

		std::vector<std::pair<RE::TESForm*, RE::TESFile*>> descRedirects;

		for (const auto& o : overrides) {
			auto&       st = stats[o.plugin];
			const auto& plugin = plugins[o.plugin];

			// The last localized master of this plugin (in its master order) that has the record.
			const MasterRecord* master = nullptr;
			if (const auto p = providers.find(o.owner); p != providers.end()) {
				if (const auto l = p->second.find(o.localID); l != p->second.end()) {
					for (auto m = plugin.mastersLower.rbegin(); m != plugin.mastersLower.rend() && !master; ++m) {
						for (const auto& candidate : l->second) {
							if (candidate.file == *m) {
								master = &candidate;
								break;
							}
						}
					}
				}
			}

			const auto ownerFile = loaded.find(o.owner);
			const auto formID = ownerFile != loaded.end() ? ToRuntimeFormID(ownerFile->second, o.localID) : std::nullopt;
			const auto form = formID ? RE::TESForm::LookupByID(*formID) : nullptr;

			// Objectives are matched by text: identical English objectives share one translation.
			std::unordered_map<std::string, std::string> objectiveMap;

			for (const auto& pt : o.texts) {
				++st.texts;
				const MasterText* mt = nullptr;
				if (master) {
					for (const auto& t : master->texts) {
						if (t.field == pt.field && t.index == pt.index) {
							mt = &t;
							break;
						}
					}
				}
				if (!mt) {
					++st.noSource;
					continue;
				}

				const auto en = lookup(master->file, "en", pt.field, mt->stringID);
				if (!en || *en != pt.text) {
					++st.changed;
					if (a_settings.verbose) {
						REX::INFO("  keep  {} {} {}:{:06X} \"{}\" (text differs from master)", Plugin::SigToString(o.sig), FieldName(pt.field), o.owner, o.localID, pt.text);
					}
					continue;
				}
				const auto tr = lookup(master->file, language, pt.field, mt->stringID);
				if (!tr || tr->empty()) {
					++st.missingTranslation;
					continue;
				}
				if (!form) {
					++st.noForm;
					if (a_settings.verbose) {
						REX::INFO("  skip  {} {} {}:{:06X} (form not found)", Plugin::SigToString(o.sig), FieldName(pt.field), o.owner, o.localID);
					}
					continue;
				}

				switch (pt.field) {
				case Field::kName:
					{
						const auto fullName = GetFullName(form);
						if (!fullName) {
							++st.noForm;
							if (a_settings.verbose) {
								REX::INFO("  skip  {} FULL {:08X} (no TESFullName)", Plugin::SigToString(o.sig), *formID);
							}
							break;
						}
						// Only touch the form if this plugin's text is still what the game shows.
						if (StripIdPrefix(static_cast<std::string_view>(fullName->fullName)) != pt.text) {
							++st.notWinner;
							break;
						}
						fullName->fullName = std::string_view(*tr);
						++st.names;
						if (a_settings.verbose) {
							REX::INFO("  fix   {} FULL {:08X} \"{}\" -> \"{}\"", Plugin::SigToString(o.sig), *formID, pt.text, *tr);
						}
						break;
					}
				case Field::kDesc:
					{
						const auto desc = starfield_cast<RE::TESDescription*>(form);
						if (!desc) {
							++st.noForm;
							break;
						}
						if (pt.chunkOffset == 0 || mt->chunkOffset == 0 || master->recordOffset > 0xFFFFFFFF || mt->chunkOffset > 0xFFFFFFFF) {
							++st.compressed;
							break;
						}
						// Winner check: the engine currently reads this plugin's DESC chunk.
						if (form->GetDescriptionOwnerFile() != plugin.file || desc->chunkOffset != pt.chunkOffset) {
							++st.notWinner;
							break;
						}
						const auto masterFile = loaded.find(master->file);
						if (masterFile == loaded.end()) {
							++st.noSource;
							break;
						}
						desc->fileOffset = static_cast<std::uint32_t>(master->recordOffset);
						desc->chunkOffset = static_cast<std::uint32_t>(mt->chunkOffset);
						desc->descriptionText.id = mt->stringID;
						descRedirects.emplace_back(form, masterFile->second);
						++st.descriptions;
						if (a_settings.verbose) {
							REX::INFO("  fix   {} DESC {:08X} -> {} id {:#x} \"{:.60}\"", Plugin::SigToString(o.sig), *formID, master->file, mt->stringID, *tr);
						}
						break;
					}
				case Field::kObjective:
					objectiveMap.emplace(pt.text, *tr);
					break;
				case Field::kLogEntry:
					// Winner check: the engine reads log entries from this plugin's record.
					if (GetQuestOwnerFile(form) != plugin.file) {
						++st.notWinner;
						break;
					}
					g_logEntries[form][pt.index] = *tr;
					++st.logEntries;
					if (a_settings.verbose) {
						REX::INFO("  fix   QUST CNAM {:08X} stage {} item {} \"{:.60}\" -> \"{:.60}\"", *formID, pt.index >> 8, pt.index & 0xFF, pt.text, *tr);
					}
					break;
				default:
					break;
				}
			}

			if (!objectiveMap.empty() && form) {
				for (const auto text : GetObjectiveTexts(form)) {
					const auto current = std::string(StripIdPrefix(static_cast<std::string_view>(*text)));
					if (const auto it = objectiveMap.find(current); it != objectiveMap.end()) {
						*text = std::string_view(it->second);
						++st.objectives;
						if (a_settings.verbose) {
							REX::INFO("  fix   QUST NNAM {:08X} \"{}\" -> \"{}\"", *formID, current, it->second);
						}
					}
				}
			}
		}

		// Install the description redirects: fill the lookup table first, then patch the vtables.
		for (const auto& [form, file] : descRedirects) {
			g_descOwner[form] = file;
		}
		for (const auto& [form, file] : descRedirects) {
			if (!InstallOwnerHook(form)) {
				REX::WARN("Too many vtables to hook; some descriptions stay in English");
				break;
			}
		}

		if (!g_logEntries.empty()) {
			const auto sites = InstallLogEntryHooks();
			REX::INFO("Hooked {}/{} GetLogEntry call sites", sites, kLogEntryCallSites.size());
			if (sites == 0) {
				g_logEntries.clear();
			}
		}

		Stats total;
		for (std::size_t i = 0; i < plugins.size(); ++i) {
			const auto& st = stats[i];
			total.names += st.names;
			total.descriptions += st.descriptions;
			total.objectives += st.objectives;
			total.logEntries += st.logEntries;
			REX::INFO("{}: {} texts | restored {} names, {} descriptions, {} objectives, {} log entries | {} intentionally changed | {} overridden later | {} no localized source | {} no translation | {} form missing | {} compressed",
				plugins[i].name, st.texts, st.names, st.descriptions, st.objectives, st.logEntries, st.changed, st.notWinner, st.noSource, st.missingTranslation, st.noForm, st.compressed);
		}
		REX::INFO("Restored {} names, {} descriptions, {} quest objectives, {} quest log entries in {} ms", total.names, total.descriptions, total.objectives, total.logEntries,
			std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
	}
}
