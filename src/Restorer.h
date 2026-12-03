#pragma once

namespace LTR
{
	struct Settings
	{
		std::string                     languageOverride;  // empty = use the game's sLanguage:General
		bool                            verbose{ false };
		bool                            diagnostic{ false };
		bool                            descriptions{ true };
		bool                            objectives{ true };
		bool                            logEntries{ true };
		bool                            useCache{ true };
		std::unordered_set<std::uint32_t> recordTypes;

		static Settings Load(const fs::path& a_iniPath);
	};

	// Runs once after data load. See README.md for the algorithm.
	void RestoreLocalizedNames(const Settings& a_settings);
}
