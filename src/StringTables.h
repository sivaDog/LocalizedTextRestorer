#pragma once

// Loads the game's own string tables (<plugin>_<language>.strings) for localized plugins.
// Looks for loose files in Data\Strings first, then inside "<plugin> - *.ba2" archives (GNRL, zlib).

namespace LTR
{
	class StringTables
	{
	public:
		using Table = std::unordered_map<std::uint32_t, std::string>;

		enum class Kind
		{
			kStrings,  // .strings   (names, quest objectives)
			kDL,       // .dlstrings (descriptions, quest log entries, book text)
			kIL        // .ilstrings (dialogue)
		};

		explicit StringTables(fs::path a_dataDir) :
			_dataDir(std::move(a_dataDir))
		{}

		// Returns nullptr when the table cannot be found. Results (including misses) are cached.
		const Table* Get(std::string_view a_plugin, std::string_view a_language, Kind a_kind = Kind::kStrings);

	private:
		std::optional<std::vector<char>> FindFile(const std::string& a_pluginBase, const std::string& a_fileName);
		std::optional<std::vector<char>> FindInArchive(const fs::path& a_archive, const std::string& a_entryName);

		fs::path                                   _dataDir;
		std::map<std::string, std::optional<Table>> _cache;
		std::optional<std::vector<fs::path>>       _archives;
	};
}
