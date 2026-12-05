#pragma once

#include "Fields.h"

namespace LTR
{
	struct Settings
	{
		std::string                       languageOverride;  // empty = use the game's sLanguage:General
		bool                              verbose{ false };
		bool                              descriptions{ true };
		bool                              objectives{ true };
		bool                              logEntries{ true };
		bool                              useCache{ true };
		std::unordered_set<std::uint32_t> recordTypes;  // record types whose FULL is restored

		static Settings Load(const fs::path& a_iniPath);

		[[nodiscard]] bool IsEnabled(Field a_field) const
		{
			switch (a_field) {
			case Field::kDesc:
				return descriptions;
			case Field::kObjective:
				return objectives;
			case Field::kLogEntry:
				return logEntries;
			default:
				return true;  // names are always restored
			}
		}
	};

	// Runs once after data load. See README.md for the rules.
	void RestoreLocalizedTexts(const Settings& a_settings);
}
