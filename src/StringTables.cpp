#include "StringTables.h"

#include "Inflate.h"

namespace LTR
{
	namespace
	{
		bool ParseStrings(const std::vector<char>& a_buf, bool a_lengthPrefixed, StringTables::Table& a_out)
		{
			if (a_buf.size() < 8) {
				return false;
			}
			std::uint32_t count, dataSize;
			std::memcpy(&count, a_buf.data(), 4);
			std::memcpy(&dataSize, a_buf.data() + 4, 4);
			const std::size_t base = 8 + static_cast<std::size_t>(count) * 8;
			if (base > a_buf.size()) {
				return false;
			}
			a_out.reserve(count);
			for (std::uint32_t i = 0; i < count; ++i) {
				std::uint32_t id, offset;
				std::memcpy(&id, a_buf.data() + 8 + i * 8, 4);
				std::memcpy(&offset, a_buf.data() + 12 + i * 8, 4);
				const std::size_t start = base + offset;
				if (start >= a_buf.size()) {
					continue;
				}
				if (a_lengthPrefixed) {
					// .dlstrings / .ilstrings: uint32 length (including the terminating NUL) + data
					if (start + 4 > a_buf.size()) {
						continue;
					}
					std::uint32_t len;
					std::memcpy(&len, a_buf.data() + start, 4);
					const char* begin = a_buf.data() + start + 4;
					const auto  avail = a_buf.size() - start - 4;
					a_out.emplace(id, std::string(begin, ::strnlen(begin, std::min<std::size_t>(len, avail))));
				} else {
					const char* begin = a_buf.data() + start;
					const auto  len = ::strnlen(begin, a_buf.size() - start);
					a_out.emplace(id, std::string(begin, len));
				}
			}
			return true;
		}

#pragma pack(push, 1)
		struct BA2Header
		{
			char          magic[4];
			std::uint32_t version;
			char          type[4];
			std::uint32_t fileCount;
			std::uint64_t nameTableOffset;
		};
		struct GNRLEntry
		{
			std::uint32_t nameHash;
			char          ext[4];
			std::uint32_t dirHash;
			std::uint32_t flags;
			std::uint64_t offset;
			std::uint32_t packedSize;  // 0 = stored uncompressed
			std::uint32_t unpackedSize;
			std::uint32_t align;
		};
#pragma pack(pop)
		static_assert(sizeof(BA2Header) == 24 && sizeof(GNRLEntry) == 36);

		// The file list of a general (GNRL) BA2 archive.
		struct BA2Index
		{
			std::vector<GNRLEntry> entries;
			std::uint64_t          nameTableOffset;
			std::uint32_t          compression;  // 0 = zlib, 3 = lz4
		};

		std::optional<BA2Index> ReadBA2Index(std::ifstream& a_file)
		{
			BA2Header hdr{};
			a_file.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
			if (!a_file || std::memcmp(hdr.magic, "BTDX", 4) != 0 || std::memcmp(hdr.type, "GNRL", 4) != 0) {
				return std::nullopt;
			}
			BA2Index index{ std::vector<GNRLEntry>(hdr.fileCount), hdr.nameTableOffset, 0 };
			if (hdr.version >= 2) {
				std::uint64_t unk;
				a_file.read(reinterpret_cast<char*>(&unk), 8);
				if (hdr.version == 3) {
					a_file.read(reinterpret_cast<char*>(&index.compression), 4);
				}
			}
			a_file.read(reinterpret_cast<char*>(index.entries.data()), static_cast<std::streamsize>(index.entries.size() * sizeof(GNRLEntry)));
			if (!a_file) {
				return std::nullopt;
			}
			return index;
		}

		// Position in the file list of the file named a_name (lower case, '/' separators).
		std::optional<std::size_t> FindEntry(std::ifstream& a_file, const BA2Index& a_index, std::string_view a_name)
		{
			a_file.seekg(static_cast<std::streamoff>(a_index.nameTableOffset));
			for (std::size_t i = 0; i < a_index.entries.size(); ++i) {
				std::uint16_t len = 0;
				a_file.read(reinterpret_cast<char*>(&len), 2);
				std::string name(len, '\0');
				a_file.read(name.data(), len);
				if (!a_file) {
					return std::nullopt;
				}
				std::ranges::replace(name, '\\', '/');
				if (ToLower(name) == a_name) {
					return i;
				}
			}
			return std::nullopt;
		}

		std::optional<std::vector<char>> ReadEntry(std::ifstream& a_file, const GNRLEntry& a_entry)
		{
			std::vector<char> packed(a_entry.packedSize ? a_entry.packedSize : a_entry.unpackedSize);
			a_file.seekg(static_cast<std::streamoff>(a_entry.offset));
			a_file.read(packed.data(), static_cast<std::streamsize>(packed.size()));
			if (!a_file) {
				return std::nullopt;
			}
			if (a_entry.packedSize == 0) {
				return packed;
			}
			std::vector<char> out;
			if (!Inflate(packed, a_entry.unpackedSize, out)) {
				return std::nullopt;
			}
			return out;
		}
	}

	const StringTables::Table* StringTables::Get(std::string_view a_plugin, std::string_view a_language, Kind a_kind)
	{
		auto base = ToLower(a_plugin);
		if (const auto dot = base.rfind('.'); dot != std::string::npos) {
			base.resize(dot);
		}
		const auto fileName = std::format("{}_{}.{}", base, ToLower(a_language), a_kind == Kind::kDL ? "dlstrings" : a_kind == Kind::kIL ? "ilstrings" : "strings");

		if (const auto it = _cache.find(fileName); it != _cache.end()) {
			return it->second ? &*it->second : nullptr;
		}

		auto& slot = _cache[fileName];
		if (auto buf = FindFile(base, fileName)) {
			Table table;
			if (ParseStrings(*buf, a_kind != Kind::kStrings, table)) {
				REX::INFO("Loaded {} ({} strings)", fileName, table.size());
				slot = std::move(table);
				return &*slot;
			}
		}
		REX::WARN("String table {} not found", fileName);
		return nullptr;
	}

	std::optional<std::vector<char>> StringTables::FindFile(const std::string& a_pluginBase, const std::string& a_fileName)
	{
		// 1) loose file
		const auto loose = _dataDir / "Strings" / a_fileName;
		if (std::error_code ec; fs::exists(loose, ec)) {
			std::ifstream f(loose, std::ios::binary);
			std::vector<char> buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			return buf;
		}

		// 2) archives named after the plugin ("Starfield - Localization.ba2", "SFBGS003 - Main.ba2", ...)
		if (!_archives) {
			_archives.emplace();
			std::error_code ec;
			for (const auto& entry : fs::directory_iterator(_dataDir, ec)) {
				if (entry.is_regular_file() && ToLower(entry.path().extension().string()) == ".ba2") {
					_archives->push_back(entry.path());
				}
			}
			std::ranges::sort(*_archives);
		}

		const auto entryName = "strings/" + a_fileName;
		const auto prefix = a_pluginBase + " - ";
		for (const auto& archive : *_archives) {
			const auto name = ToLower(archive.filename().string());
			if (!name.starts_with(prefix)) {
				continue;
			}
			if (auto buf = FindInArchive(archive, entryName)) {
				return buf;
			}
		}
		return std::nullopt;
	}

	std::optional<std::vector<char>> StringTables::FindInArchive(const fs::path& a_archive, const std::string& a_entryName)
	{
		std::ifstream f(a_archive, std::ios::binary);
		const auto    index = f ? ReadBA2Index(f) : std::nullopt;
		const auto    i = index ? FindEntry(f, *index, a_entryName) : std::nullopt;
		if (!i) {
			return std::nullopt;
		}
		const auto& entry = index->entries[*i];
		if (entry.packedSize != 0 && index->compression != 0) {
			REX::WARN("{}: {} uses unsupported compression {}", a_archive.filename().string(), a_entryName, index->compression);
			return std::nullopt;
		}
		return ReadEntry(f, entry);
	}
}
