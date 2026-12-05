#pragma once

// Minimal, read-only parser for Starfield plugin files (.esm/.esp/.esl).
// It reads straight from disk and only decodes what LocalizedTextRestorer needs:
// the TES4 header (flags + master list) and the subrecords of selected record types.

namespace LTR::Plugin
{
	constexpr std::uint32_t Sig(const char (&a_sig)[5]) noexcept
	{
		return static_cast<std::uint32_t>(static_cast<unsigned char>(a_sig[0])) |
		       static_cast<std::uint32_t>(static_cast<unsigned char>(a_sig[1])) << 8 |
		       static_cast<std::uint32_t>(static_cast<unsigned char>(a_sig[2])) << 16 |
		       static_cast<std::uint32_t>(static_cast<unsigned char>(a_sig[3])) << 24;
	}

	std::string SigToString(std::uint32_t a_sig);
	std::optional<std::uint32_t> StringToSig(std::string_view a_str);

	inline constexpr std::uint32_t kFlagLocalized = 0x80;
	inline constexpr std::uint32_t kFlagCompressed = 0x40000;

	struct Header
	{
		std::uint32_t            flags{ 0 };
		std::vector<std::string> masters;

		[[nodiscard]] bool IsLocalized() const noexcept { return (flags & kFlagLocalized) != 0; }
		[[nodiscard]] std::vector<std::string> MastersLower() const
		{
			std::vector<std::string> out;
			for (const auto& m : masters) {
				out.push_back(ToLower(m));
			}
			return out;
		}
	};

	struct Subrecord
	{
		std::uint32_t         sig;
		std::uint32_t         offset;  // offset of the payload inside the (decompressed) record data
		std::span<const char> data;
	};

	struct Record
	{
		std::uint32_t          sig;
		std::uint32_t          formID;  // file-relative
		std::uint32_t          flags;
		std::uint64_t          fileOffset;  // offset of the record header in the file
		std::span<const char>  data;        // decompressed record data
		std::vector<Subrecord> subrecords;
		std::vector<std::uint32_t> parentIDs;  // file-relative IDs of the QUST / CELL / DIAL whose child groups hold the record, outermost first
	};
	using RecordCallback = std::function<void(const Record& a_record)>;

	// Child groups (types 6 to 10) hold placed references (label = parent CELL), dialogue infos
	// (type 7, label = parent DIAL) and, in Starfield, a quest's topics (label = parent QUST).
	// They are large, so they are skipped unless this returns true.
	using ChildGroupFilter = std::function<bool(std::int32_t a_groupType, std::uint32_t a_parentID)>;

	[[nodiscard]] constexpr bool IsChildGroup(std::int32_t a_type) noexcept { return a_type >= 6 && a_type <= 10; }

	[[nodiscard]] bool ForEachRecord(const fs::path& a_path, const std::unordered_set<std::uint32_t>& a_types, const RecordCallback& a_callback,
		std::string& a_error, const ChildGroupFilter& a_childGroups = {});

	[[nodiscard]] bool ReadHeader(const fs::path& a_path, Header& a_out, std::string& a_error);
}
