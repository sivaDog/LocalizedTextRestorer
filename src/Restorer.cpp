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

		struct NonLocalizedPlugin
		{
			std::string              name;
			std::vector<std::string> mastersLower;
		};

		struct Override
		{
			std::size_t   plugin;  // index into NonLocalizedPlugin list
			std::uint32_t sig;
			std::uint32_t localID;
			std::string   owner;  // lower-case file name that owns the form
			std::string   text;   // inline FULL text in the non-localized plugin
		};

		struct Provider
		{
			std::string   file;  // lower-case localized plugin that has the record
			std::uint32_t stringID;
		};

		struct Stats
		{
			std::size_t overrides{ 0 };
			std::size_t noSource{ 0 };
			std::size_t changed{ 0 };
			std::size_t notWinner{ 0 };
			std::size_t noForm{ 0 };
			std::size_t missingTranslation{ 0 };
			std::size_t replaced{ 0 };
		};
	}

	Settings Settings::Load(const fs::path& a_iniPath)
	{
		Settings   s;
		const auto ini = a_iniPath.string();
		char       buf[2048]{};

		REX::W32::GetPrivateProfileStringA("General", "Language", "", buf, sizeof(buf), ini.c_str());
		s.languageOverride = ToLower(buf);

		s.verbose = REX::W32::GetPrivateProfileIntA("General", "VerboseLog", 0, ini.c_str()) != 0;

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

		// Pass 1: collect FULL overrides from non-localized plugins.
		std::vector<NonLocalizedPlugin>                                    plugins;
		std::vector<Override>                                              overrides;
		std::map<std::string, std::unordered_set<std::uint32_t>>          needed;  // owner -> local IDs
		std::set<std::string>                                              sourceFiles;

		for (const auto file : loadOrder) {
			if (file->fileFlags.any(RE::TESFile::Flags::kLocalized)) {
				continue;
			}
			const auto        path = dataDir / file->fileName;
			Plugin::Header    header;
			std::string       error;
			if (!Plugin::ReadHeader(path, header, error)) {
				REX::WARN("{}: {}", file->fileName, error);
				continue;
			}
			if (header.IsLocalized() || header.masters.empty()) {
				continue;
			}

			NonLocalizedPlugin plugin{ file->fileName, {} };
			for (const auto& m : header.masters) {
				plugin.mastersLower.push_back(ToLower(m));
			}
			const auto index = plugins.size();
			const auto before = overrides.size();

			const bool ok = Plugin::ForEachFull(path, a_settings.recordTypes, [&](std::uint32_t a_sig, std::uint32_t a_formID, std::span<const char> a_full) {
				const auto masterIndex = a_formID >> 24;
				if (masterIndex >= plugin.mastersLower.size()) {
					return;  // new record, not an override
				}
				const auto text = TrimNul(a_full);
				if (text.empty()) {
					return;
				}
				Override o{ index, a_sig, a_formID & 0xFFFFFF, plugin.mastersLower[masterIndex], std::string(text) };
				needed[o.owner].insert(o.localID);
				overrides.push_back(std::move(o));
			}, error);
			if (!ok) {
				REX::WARN("{}: {}", file->fileName, error);
			}
			if (overrides.size() != before) {
				REX::INFO("{}: non-localized, {} FULL overrides of master records", file->fileName, overrides.size() - before);
				sourceFiles.insert(plugin.mastersLower.begin(), plugin.mastersLower.end());
				plugins.push_back(std::move(plugin));
			}
		}

		if (overrides.empty()) {
			REX::INFO("No non-localized plugin overrides any FULL text. Done.");
			return;
		}

		// Pass 2: read the localized masters and find each overridden record's string ID.
		std::map<std::string, std::unordered_map<std::uint32_t, std::vector<Provider>>> providers;  // owner -> local ID -> providers
		for (const auto& source : sourceFiles) {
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
			const bool ok = Plugin::ForEachFull(path, a_settings.recordTypes, [&](std::uint32_t, std::uint32_t a_formID, std::span<const char> a_full) {
				if (a_full.size() != 4) {
					return;
				}
				const auto  masterIndex = a_formID >> 24;
				const auto& owner = masterIndex < masters.size() ? masters[masterIndex] : source;
				const auto  localID = a_formID & 0xFFFFFF;
				const auto  n = needed.find(owner);
				if (n == needed.end() || !n->second.contains(localID)) {
					return;
				}
				std::uint32_t id;
				std::memcpy(&id, a_full.data(), 4);
				providers[owner][localID].push_back({ source, id });
			}, error);
			if (!ok) {
				REX::WARN("{}: {}", it->second->fileName, error);
			}
			REX::INFO("Scanned {} in {} ms", it->second->fileName, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
		}

		// Pass 3: compare and replace.
		StringTables          tables(dataDir);
		std::vector<Stats>    stats(plugins.size());
		for (const auto& o : overrides) {
			auto&       st = stats[o.plugin];
			const auto& plugin = plugins[o.plugin];
			++st.overrides;

			// Pick the last localized master of this plugin (in its master order) that has the record.
			const Provider* provider = nullptr;
			if (const auto p = providers.find(o.owner); p != providers.end()) {
				if (const auto l = p->second.find(o.localID); l != p->second.end()) {
					for (auto m = plugin.mastersLower.rbegin(); m != plugin.mastersLower.rend() && !provider; ++m) {
						for (const auto& candidate : l->second) {
							if (candidate.file == *m) {
								provider = &candidate;
								break;
							}
						}
					}
				}
			}
			if (!provider) {
				++st.noSource;
				continue;
			}

			const auto english = tables.Get(provider->file, "en");
			if (!english) {
				++st.noSource;
				continue;
			}
			const auto en = english->find(provider->stringID);
			if (en == english->end() || en->second != o.text) {
				++st.changed;
				if (a_settings.verbose) {
					REX::INFO("  keep  {} {}:{:06X} \"{}\" (text differs from master)", Plugin::SigToString(o.sig), o.owner, o.localID, o.text);
				}
				continue;
			}

			const std::string* translation = nullptr;
			if (const auto localized = tables.Get(provider->file, language)) {
				if (const auto tr = localized->find(provider->stringID); tr != localized->end() && !tr->second.empty()) {
					translation = &tr->second;
				}
			}
			if (!translation) {
				++st.missingTranslation;
				continue;
			}

			const auto ownerFile = loaded.find(o.owner);
			const auto formID = ownerFile != loaded.end() ? ToRuntimeFormID(ownerFile->second, o.localID) : std::nullopt;
			const auto form = formID ? RE::TESForm::LookupByID(*formID) : nullptr;
			const auto fullName = form ? starfield_cast<RE::TESFullName*>(form) : nullptr;
			if (!fullName) {
				++st.noForm;
				if (a_settings.verbose) {
					REX::INFO("  skip  {} {}:{:06X} (form or TESFullName not found)", Plugin::SigToString(o.sig), o.owner, o.localID);
				}
				continue;
			}

			// Only touch the form if this plugin's text is still what the game shows,
			// i.e. no later plugin replaced it with something else.
			const std::string_view current = StripIdPrefix(static_cast<std::string_view>(fullName->fullName));
			if (current != o.text) {
				++st.notWinner;
				continue;
			}

			fullName->fullName = std::string_view(*translation);
			++st.replaced;
			if (a_settings.verbose) {
				REX::INFO("  fix   {} {:08X} \"{}\" -> \"{}\"", Plugin::SigToString(o.sig), *formID, o.text, *translation);
			}
		}

		std::size_t total = 0;
		for (std::size_t i = 0; i < plugins.size(); ++i) {
			const auto& st = stats[i];
			total += st.replaced;
			REX::INFO("{}: {} overrides | {} restored | {} intentionally changed | {} overridden by a later plugin | {} no localized source | {} no translation | {} form not found",
				plugins[i].name, st.overrides, st.replaced, st.changed, st.notWinner, st.noSource, st.missingTranslation, st.noForm);
		}
		REX::INFO("Restored {} names in {} ms", total, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
	}
}
