#pragma once

#include "Fields.h"

// Reading the big localized masters (Starfield.esm, ShatteredSpace.esm) takes most of the
// start-up time. What we need from them only depends on the files themselves and on which records
// the non-localized plugins override, so it is cached in
// Documents\My Games\Starfield\SFSE\LocalizedTextRestorer.cache and reused while the key
// (file sizes, timestamps, record set, settings) stays the same.

namespace LTR
{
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

	// owner file (lower case) -> local form ID -> the localized masters' versions of the record
	using Providers = std::map<std::string, std::unordered_map<std::uint32_t, std::vector<MasterRecord>>>;

	struct CacheKeyInput
	{
		const fs::path&                                                 dataDir;
		const std::map<std::string, RE::TESFile*>&                      loaded;
		const std::set<std::string>&                                    sources;
		const std::map<std::string, std::unordered_set<std::uint32_t>>& needed;
		const std::map<std::string, std::unordered_set<std::uint32_t>>& parents;
		const std::unordered_set<std::uint32_t>&                        scanTypes;
		const std::unordered_set<std::uint32_t>&                        nameTypes;
	};

	[[nodiscard]] std::optional<fs::path>  CachePath();
	[[nodiscard]] std::string              MakeCacheKey(const CacheKeyInput& a_input);
	[[nodiscard]] std::optional<Providers> LoadCache(const fs::path& a_path, const std::string& a_key);
	void                                   SaveCache(const fs::path& a_path, const std::string& a_key, const Providers& a_providers);
}
