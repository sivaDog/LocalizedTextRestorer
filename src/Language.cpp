#include "Language.h"

namespace LTR
{
	namespace
	{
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
			const auto    manifest = a_gameDir.parent_path().parent_path() / "appmanifest_1716740.acf";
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
	}

	std::string GetGameLanguage(const fs::path& a_gameDir)
	{
		if (auto lang = LanguageFromSettings(RE::INISettingCollection::GetSingleton(), "INISettingCollection"); !lang.empty()) {
			return ToLower(lang);
		}
		if (auto lang = LanguageFromSettings(RE::INIPrefSettingCollection::GetSingleton(), "INIPrefSettingCollection"); !lang.empty()) {
			return ToLower(lang);
		}
		return LanguageFromSteamManifest(a_gameDir);
	}
}
