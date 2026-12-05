#include "Restorer.h"

#include "Engine.h"
#include "Fields.h"
#include "Hooks.h"
#include "Language.h"
#include "PluginFile.h"
#include "ScanCache.h"
#include "StringTables.h"

namespace LTR
{
	namespace
	{
		using Plugin::Sig;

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

		// Some runtime strings carry a "<ID=XXXXXXXX>" prefix (13 chars) in front of the text.
		std::string_view StripIdPrefix(std::string_view a_str)
		{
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

		// -----------------------------------------------------------------------------------
		// Reading plugins
		// -----------------------------------------------------------------------------------

		std::optional<Plugin::Header> ReadPluginHeader(const fs::path& a_path, std::string_view a_name)
		{
			Plugin::Header header;
			std::string    error;
			if (!Plugin::ReadHeader(a_path, header, error)) {
				REX::WARN("{}: {}", a_name, error);
				return std::nullopt;
			}
			return header;
		}

		void ScanRecords(const fs::path& a_path, std::string_view a_name, const std::unordered_set<std::uint32_t>& a_types, const Plugin::RecordCallback& a_callback,
			const Plugin::ChildGroupFilter& a_childGroups = {})
		{
			std::string error;
			if (!Plugin::ForEachRecord(a_path, a_types, a_callback, error, a_childGroups)) {
				REX::WARN("{}: {}", a_name, error);
			}
		}

		// -----------------------------------------------------------------------------------
		// Data collected in the passes
		// -----------------------------------------------------------------------------------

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
			std::size_t            plugin;  // index into Collected::plugins
			std::uint32_t          sig;
			std::uint32_t          localID;
			std::string            owner;  // lower-case file name that owns the form
			std::vector<PatchText> texts;
		};

		struct Collected
		{
			std::vector<NonLocalizedPlugin>                          plugins;
			std::vector<Override>                                    overrides;
			std::map<std::string, std::unordered_set<std::uint32_t>> needed;   // owner -> local IDs
			std::map<std::string, std::unordered_set<std::uint32_t>> parents;  // owner -> CELL / DIAL whose child groups hold needed records
			std::set<std::string>                                    sources;  // masters to read
		};

		// -----------------------------------------------------------------------------------
		// Outcome of one text, counted per plugin
		// -----------------------------------------------------------------------------------

		enum class Outcome : std::uint8_t
		{
			kRestored,
			kPending,        // decided later (objectives are matched after the record)
			kOnLoad,         // replaced whenever the game loads it (dialogue)
			kChanged,        // the patch changed the text on purpose
			kNotWinner,      // a later plugin overrides it
			kNoSource,       // no localized master has the text
			kNoTranslation,  // the master has no translation in this language
			kNoForm,         // the form does not exist at run time
			kNoName,         // the form has no name data
			kCompressed,     // description in a compressed record (offsets unknown)
			kDisabled,       // the feature's run-time check failed
			kNotFound,       // the text was not found in the form's memory
			kCount
		};

		constexpr std::string_view OutcomeText(Outcome a_outcome)
		{
			constexpr std::array<std::string_view, static_cast<std::size_t>(Outcome::kCount)> text{
				"restored", "pending", "restored on load", "intentionally changed", "overridden later", "no localized source",
				"no translation", "form missing", "no name data", "compressed", "disabled", "not in memory"
			};
			return text[static_cast<std::size_t>(a_outcome)];
		}

		struct Stats
		{
			std::size_t                                                    texts{ 0 };
			std::array<std::size_t, static_cast<std::size_t>(Outcome::kCount)> outcomes{};
			std::array<std::size_t, static_cast<std::size_t>(Field::kCount)> restored{};  // by Field

			void Add(Field a_field, Outcome a_outcome)
			{
				++outcomes[static_cast<std::size_t>(a_outcome)];
				if (a_outcome == Outcome::kRestored || a_outcome == Outcome::kOnLoad) {
					++restored[static_cast<std::size_t>(a_field)];
				}
			}
		};

		// -----------------------------------------------------------------------------------
		// Applying one text
		// -----------------------------------------------------------------------------------

		struct Context
		{
			const Settings&                            settings;
			std::string                                language;
			const std::map<std::string, RE::TESFile*>& loaded;
			bool                                       descriptionsUsable;
		};

		struct Target
		{
			const Override&           o;
			const NonLocalizedPlugin& plugin;
			const MasterRecord&       master;
			const MasterText&         mt;
			const PatchText&          pt;
			RE::TESForm*              form;
			const std::string&        translation;
		};

		Outcome ApplyName(const Target& a_t)
		{
			const auto fullName = Engine::GetFullName(a_t.form);
			if (!fullName) {
				return Outcome::kNoName;
			}
			// Only touch the form if this plugin's text is still what the game shows.
			if (StripIdPrefix(static_cast<std::string_view>(fullName->fullName)) != a_t.pt.text) {
				return Outcome::kNotWinner;
			}
			fullName->fullName = std::string_view(a_t.translation);
			return Outcome::kRestored;
		}

		Outcome ApplyDescription(const Context& a_ctx, const Target& a_t)
		{
			if (!a_ctx.descriptionsUsable) {
				return Outcome::kDisabled;
			}
			const auto desc = starfield_cast<RE::TESDescription*>(a_t.form);
			if (!desc) {
				return Outcome::kNoForm;
			}
			if (a_t.pt.chunkOffset == 0 || a_t.mt.chunkOffset == 0 || a_t.master.recordOffset > 0xFFFFFFFF || a_t.mt.chunkOffset > 0xFFFFFFFF) {
				return Outcome::kCompressed;
			}
			// The engine currently reads this plugin's DESC chunk (this also checks the TESDescription layout).
			if (desc->chunkOffset != a_t.pt.chunkOffset || a_t.form->GetDescriptionOwnerFile() != a_t.plugin.file) {
				return Outcome::kNotWinner;
			}
			const auto masterFile = a_ctx.loaded.find(a_t.master.file);
			if (masterFile == a_ctx.loaded.end()) {
				return Outcome::kNoSource;
			}
			desc->fileOffset = static_cast<std::uint32_t>(a_t.master.recordOffset);
			desc->chunkOffset = static_cast<std::uint32_t>(a_t.mt.chunkOffset);
			desc->descriptionText.id = a_t.mt.stringID;
			Hooks::RedirectDescription(a_t.form, masterFile->second);
			return Outcome::kRestored;
		}

		Outcome ApplyLogEntry(const Target& a_t)
		{
			// The engine reads log entries from this plugin's record.
			if (Engine::GetQuestOwnerFile(a_t.form) != a_t.plugin.file) {
				return Outcome::kNotWinner;
			}
			Hooks::SetLogEntry(a_t.form, a_t.pt.index, a_t.translation);
			return Outcome::kRestored;
		}

		void LogText(const Settings& a_settings, Outcome a_outcome, const Override& a_o, const PatchText& a_pt, const std::string* a_translation)
		{
			if (!a_settings.verbose || a_outcome == Outcome::kPending) {
				return;
			}
			const auto tag = FieldTag(a_pt.field, a_pt.index);
			const auto sig = Plugin::SigToString(a_o.sig);
			if ((a_outcome == Outcome::kRestored || a_outcome == Outcome::kOnLoad) && a_translation) {
				REX::INFO("  fix   {} {} {}:{:06X} \"{:.60}\" -> \"{:.60}\"", sig, tag, a_o.owner, a_o.localID, a_pt.text, *a_translation);
			} else if (a_outcome == Outcome::kChanged) {
				REX::INFO("  keep  {} {} {}:{:06X} \"{:.60}\" (text differs from master)", sig, tag, a_o.owner, a_o.localID, a_pt.text);
			} else {
				REX::INFO("  skip  {} {} {}:{:06X} ({})", sig, tag, a_o.owner, a_o.localID, OutcomeText(a_outcome));
			}
		}

		// -----------------------------------------------------------------------------------
		// Passes
		// -----------------------------------------------------------------------------------

		// Pass 1: text overrides in non-localized plugins.
		Collected CollectOverrides(const Settings& a_settings, const fs::path& a_dataDir, const std::vector<RE::TESFile*>& a_loadOrder,
			const std::unordered_set<std::uint32_t>& a_scanTypes)
		{
			Collected out;
			for (const auto file : a_loadOrder) {
				if (file->fileFlags.any(RE::TESFile::Flags::kLocalized)) {
					continue;
				}
				const auto path = a_dataDir / file->fileName;
				const auto header = ReadPluginHeader(path, file->fileName);
				if (!header || header->IsLocalized() || header->masters.empty()) {
					continue;
				}

				NonLocalizedPlugin plugin{ file->fileName, file, header->MastersLower() };
				const auto         index = out.plugins.size();
				const auto         before = out.overrides.size();

				// Non-localized plugins are small: read all their child groups if they can hold wanted records.
				const auto childGroups = [&](std::int32_t, std::uint32_t) {
					return a_scanTypes.contains(Sig("INFO")) || a_scanTypes.contains(Sig("REFR"));
				};
				ScanRecords(path, file->fileName, a_scanTypes, [&](const Plugin::Record& a_rec) {
					const auto masterIndex = a_rec.formID >> 24;
					if (masterIndex >= plugin.mastersLower.size()) {
						return;  // new record, not an override
					}
					Override o{ index, a_rec.sig, a_rec.formID & 0xFFFFFF, plugin.mastersLower[masterIndex], {} };
					for (const auto& t : ExtractTexts(a_rec, a_settings.recordTypes)) {
						PatchText pt{ t.field, t.index, std::string(TrimNul(t.data)), t.chunkOffset };
						if (!pt.text.empty() && a_settings.IsEnabled(t.field)) {
							o.texts.push_back(std::move(pt));
						}
					}
					if (!o.texts.empty()) {
						out.needed[o.owner].insert(o.localID);
						for (const auto parent : a_rec.parentIDs) {
							if (const auto parentIndex = parent >> 24; parentIndex < plugin.mastersLower.size()) {
								out.parents[plugin.mastersLower[parentIndex]].insert(parent & 0xFFFFFF);
							}
						}
						out.overrides.push_back(std::move(o));
					}
				}, childGroups);

				if (out.overrides.size() != before) {
					REX::INFO("{}: non-localized, {} overridden master records with text", file->fileName, out.overrides.size() - before);
					out.sources.insert(plugin.mastersLower.begin(), plugin.mastersLower.end());
					out.plugins.push_back(std::move(plugin));
				}
			}
			return out;
		}

		// Pass 2: the string IDs of each overridden record in the localized masters (cached).
		Providers ReadMasters(const Settings& a_settings, const fs::path& a_dataDir, const std::map<std::string, RE::TESFile*>& a_loaded,
			const Collected& a_collected, const std::unordered_set<std::uint32_t>& a_scanTypes)
		{
			const auto cachePath = a_settings.useCache ? CachePath() : std::nullopt;
			const auto cacheKey = MakeCacheKey({ a_dataDir, a_loaded, a_collected.sources, a_collected.needed, a_collected.parents, a_scanTypes, a_settings.recordTypes });
			if (cachePath) {
				if (auto cached = LoadCache(*cachePath, cacheKey)) {
					REX::INFO("Using cached scan results ({})", cachePath->string());
					return std::move(*cached);
				}
			}

			Providers providers;
			for (const auto& source : a_collected.sources) {
				const auto it = a_loaded.find(source);
				if (it == a_loaded.end()) {
					continue;
				}
				const auto path = a_dataDir / it->second->fileName;
				const auto header = ReadPluginHeader(path, it->second->fileName);
				if (!header || !header->IsLocalized()) {
					continue;
				}
				const auto masters = header->MastersLower();
				const auto t0 = std::chrono::steady_clock::now();
				// Only enter the child groups of the CELLs / DIALs that hold overridden records.
				const auto childGroups = [&](std::int32_t, std::uint32_t a_parentID) {
					const auto  masterIndex = a_parentID >> 24;
					const auto& owner = masterIndex < masters.size() ? masters[masterIndex] : source;
					const auto  p = a_collected.parents.find(owner);
					return p != a_collected.parents.end() && p->second.contains(a_parentID & 0xFFFFFF);
				};
				ScanRecords(path, it->second->fileName, a_scanTypes, [&](const Plugin::Record& a_rec) {
					const auto  masterIndex = a_rec.formID >> 24;
					const auto& owner = masterIndex < masters.size() ? masters[masterIndex] : source;
					const auto  localID = a_rec.formID & 0xFFFFFF;
					const auto  n = a_collected.needed.find(owner);
					if (n == a_collected.needed.end() || !n->second.contains(localID)) {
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
				}, childGroups);
				REX::INFO("Scanned {} in {} ms", it->second->fileName, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
			}
			if (cachePath) {
				SaveCache(*cachePath, cacheKey, providers);
			}
			return providers;
		}

		// The last localized master of the plugin (in its master order) that has the record.
		const MasterRecord* FindMaster(const Providers& a_providers, const Override& a_o, const NonLocalizedPlugin& a_plugin)
		{
			const auto p = a_providers.find(a_o.owner);
			if (p == a_providers.end()) {
				return nullptr;
			}
			const auto l = p->second.find(a_o.localID);
			if (l == p->second.end()) {
				return nullptr;
			}
			for (auto m = a_plugin.mastersLower.rbegin(); m != a_plugin.mastersLower.rend(); ++m) {
				for (const auto& candidate : l->second) {
					if (candidate.file == *m) {
						return &candidate;
					}
				}
			}
			return nullptr;
		}

		const MasterText* FindMasterText(const MasterRecord* a_master, const PatchText& a_pt)
		{
			if (a_master) {
				for (const auto& t : a_master->texts) {
					if (t.field == a_pt.field && t.index == a_pt.index) {
						return &t;
					}
				}
			}
			return nullptr;
		}

		// Pass 3: compare each text with the master's English text and apply the translation.
		std::vector<Stats> ApplyAll(const Context& a_ctx, const Collected& a_collected, const Providers& a_providers, StringTables& a_tables)
		{
			std::vector<Stats> stats(a_collected.plugins.size());

			const auto lookup = [&](const std::string& a_file, std::string_view a_lang, Field a_field, std::uint32_t a_id) -> const std::string* {
				const auto table = a_tables.Get(a_file, a_lang, GetFieldInfo(a_field).table);
				if (!table) {
					return nullptr;
				}
				const auto it = table->find(a_id);
				return it != table->end() ? &it->second : nullptr;
			};

			for (const auto& o : a_collected.overrides) {
				auto&       st = stats[o.plugin];
				const auto& plugin = a_collected.plugins[o.plugin];
				const auto  master = FindMaster(a_providers, o, plugin);

				const auto ownerFile = a_ctx.loaded.find(o.owner);
				const auto formID = ownerFile != a_ctx.loaded.end() ? Engine::ToRuntimeFormID(ownerFile->second, o.localID) : std::nullopt;
				const auto form = formID ? RE::TESForm::LookupByID(*formID) : nullptr;

				// Texts found in memory by their English text (identical English shares one translation).
				std::array<std::unordered_map<std::string, std::string>, static_cast<std::size_t>(Field::kCount)> pending;

				for (const auto& pt : o.texts) {
					++st.texts;
					const std::string* tr = nullptr;
					const auto         outcome = [&] {
						const auto mt = FindMasterText(master, pt);
						if (!mt) {
							return Outcome::kNoSource;
						}
						const auto en = lookup(master->file, "en", pt.field, mt->stringID);
						if (!en || *en != pt.text) {
							return Outcome::kChanged;
						}
						tr = lookup(master->file, a_ctx.language, pt.field, mt->stringID);
						if (!tr || tr->empty()) {
							return Outcome::kNoTranslation;
						}
						if (pt.field == Field::kResponse && formID) {
							// Infos are often not loaded yet; the load hook replaces them later.
							pending[static_cast<std::size_t>(pt.field)].emplace(pt.text, *tr);
							return Outcome::kPending;
						}
						if (!form) {
							return Outcome::kNoForm;
						}
						if (IsMatchedInMemory(pt.field)) {
							pending[static_cast<std::size_t>(pt.field)].emplace(pt.text, *tr);
							return Outcome::kPending;
						}
						const Target t{ o, plugin, *master, *mt, pt, form, *tr };
						switch (pt.field) {
						case Field::kName:
							return ApplyName(t);
						case Field::kDesc:
							return ApplyDescription(a_ctx, t);
						case Field::kLogEntry:
							return ApplyLogEntry(t);
						default:
							return Outcome::kNoSource;
						}
					}();
					if (outcome != Outcome::kPending) {
						st.Add(pt.field, outcome);
					}
					LogText(a_ctx.settings, outcome, o, pt, tr);
				}

				if (auto& lines = pending[static_cast<std::size_t>(Field::kResponse)]; !lines.empty()) {
					for (const auto& [en, tr] : lines) {
						st.Add(Field::kResponse, Outcome::kOnLoad);
						LogText(a_ctx.settings, Outcome::kOnLoad, o, { Field::kResponse, 0, en, 0 }, &tr);
					}
					Hooks::SetDialogue(*formID, std::move(lines));
					lines.clear();
				}
				for (std::size_t f = 0; f < pending.size(); ++f) {
					const auto& texts = pending[f];
					if (texts.empty() || !form) {
						continue;
					}
					const auto  field = static_cast<Field>(f);
					std::size_t maxLength = 0;
					for (const auto& [en, tr] : texts) {
						maxLength = std::max(maxLength, en.size());
					}
					std::unordered_set<std::string> found;
					const auto                      replaceIn = [&](const std::vector<void*>& a_slots, bool a_onlyMissing) {
						for (const auto slot : a_slots) {
							const auto current = Engine::ReadSlotText(slot, maxLength);
							if (!current || (a_onlyMissing && found.contains(*current))) {
								continue;
							}
							if (const auto it = texts.find(*current); it != texts.end()) {
								Engine::WriteSlotText(slot, it->second);
								st.Add(field, Outcome::kRestored);
								found.insert(it->first);
								if (a_ctx.settings.verbose) {
									REX::INFO("  fix   {} {} {:08X} \"{:.60}\" -> \"{:.60}\"", Plugin::SigToString(o.sig), FieldTag(field, 0), *formID, it->first, it->second);
								}
							}
						}
					};
					replaceIn(Engine::TextSlots(form, field), false);
					if (found.size() < texts.size() && (field == Field::kText || field == Field::kMenuItem)) {
						replaceIn(Engine::TextSlotsDeep(form), true);
					}
					for (const auto& [en, tr] : texts) {
						if (!found.contains(en)) {
							st.Add(field, Outcome::kNotFound);
							if (a_ctx.settings.verbose) {
								REX::INFO("  skip  {} {} {:08X} \"{:.60}\" (not in memory)", Plugin::SigToString(o.sig), GetFieldInfo(field).tag, *formID, en);
							}
						}
					}
				}
			}
			return stats;
		}

		void Report(const Collected& a_collected, const std::vector<Stats>& a_stats, std::chrono::steady_clock::time_point a_started)
		{
			std::array<std::size_t, static_cast<std::size_t>(Field::kCount)> total{};
			for (std::size_t i = 0; i < a_collected.plugins.size(); ++i) {
				const auto& st = a_stats[i];
				std::string skipped;
				for (std::size_t k = static_cast<std::size_t>(Outcome::kChanged); k < st.outcomes.size(); ++k) {
					if (st.outcomes[k] != 0) {
						skipped += std::format(" | {} {}", st.outcomes[k], OutcomeText(static_cast<Outcome>(k)));
					}
				}
				for (std::size_t f = 0; f < total.size(); ++f) {
					total[f] += st.restored[f];
				}
				REX::INFO("{}: {} texts | restored {} names, {} descriptions, {} objectives, {} log entries, {} dialogue lines, {} menu items, {} other{}",
					a_collected.plugins[i].name, st.texts, st.restored[0], st.restored[1], st.restored[2], st.restored[3], st.restored[5], st.restored[6], st.restored[4], skipped);
			}
			REX::INFO("Restored {} names, {} descriptions, {} quest objectives, {} quest log entries, {} dialogue lines, {} menu items, {} other texts in {} ms",
				total[0], total[1], total[2], total[3], total[5], total[6], total[4],
				std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - a_started).count());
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
		s.dialogue = REX::W32::GetPrivateProfileIntA("General", "RestoreDialogue", 1, ini.c_str()) != 0;
		s.otherTexts = REX::W32::GetPrivateProfileIntA("General", "RestoreOtherTexts", 1, ini.c_str()) != 0;
		s.useCache = REX::W32::GetPrivateProfileIntA("General", "UseCache", 1, ini.c_str()) != 0;

		REX::W32::GetPrivateProfileStringA("General", "RecordTypes", "", buf, sizeof(buf), ini.c_str());
		s.recordTypes = ParseTypes(buf[0] ? std::string_view(buf) : kDefaultTypes);
		return s;
	}

	void RestoreLocalizedTexts(const Settings& a_settings)
	{
		const auto started = std::chrono::steady_clock::now();

		const auto gameDir = GetModulePath(nullptr).parent_path();
		const auto dataDir = gameDir / "Data";
		const auto language = a_settings.languageOverride.empty() ? GetGameLanguage(gameDir) : a_settings.languageOverride;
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
		// If the load order cannot be read, the game's data structures changed: do nothing.
		if (!loaded.contains("starfield.esm")) {
			REX::WARN("Starfield.esm not found in the load order; this game version is not supported. Nothing to do.");
			return;
		}

		// Record types to read: everything with a restorable name, plus quests.
		auto scanTypes = a_settings.recordTypes;
		scanTypes.insert(Sig("QUST"));
		if (a_settings.dialogue) {
			scanTypes.insert({ Sig("DIAL"), Sig("INFO") });  // infos live in the DIAL group
		}
		if (a_settings.otherTexts) {
			scanTypes.insert({ Sig("CELL"), Sig("WRLD"), Sig("REFR"), Sig("NPC_"), Sig("BOOK"), Sig("TMLM") });  // references live in the CELL / WRLD groups
		}

		const auto collected = CollectOverrides(a_settings, dataDir, loadOrder, scanTypes);
		if (collected.overrides.empty()) {
			REX::INFO("No non-localized plugin overrides any text. Done.");
			return;
		}
		const auto providers = ReadMasters(a_settings, dataDir, loaded, collected, scanTypes);

		const bool descriptionsUsable = a_settings.descriptions && Engine::CheckDescriptionVfunc();
		if (a_settings.descriptions && !descriptionsUsable) {
			REX::WARN("TESForm::GetDescriptionOwnerFile is not where expected; descriptions are not restored on this game version");
		}

		StringTables tables(dataDir);
		const auto   stats = ApplyAll({ a_settings, language, loaded, descriptionsUsable }, collected, providers, tables);

		Hooks::InstallDescriptionHooks();
		if (Hooks::HasDialogue() && Hooks::InstallDialogueHook(a_settings.verbose)) {
			// Infos that are already loaded.
			std::size_t now = 0;
			for (const auto& o : collected.overrides) {
				if (o.sig != Sig("INFO")) {
					continue;
				}
				const auto owner = loaded.find(o.owner);
				const auto formID = owner != loaded.end() ? Engine::ToRuntimeFormID(owner->second, o.localID) : std::nullopt;
				if (const auto form = formID ? RE::TESForm::LookupByID(*formID) : nullptr) {
					now += Hooks::ApplyDialogue(form, a_settings.verbose);
				}
			}
			REX::INFO("Dialogue: {} lines replaced now, the rest when the game loads them", now);
		}
		if (Hooks::HasLogEntries()) {
			const auto sites = Hooks::InstallLogEntryHooks();
			REX::INFO("Hooked {} GetLogEntry call sites", sites);
			if (sites == 0) {
				REX::WARN("No call to GetLogEntry found; quest log entries are not restored on this game version");
			}
		}

		Report(collected, stats, started);
	}
}
