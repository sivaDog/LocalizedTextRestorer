#pragma once

// Minimal, read-only parser for Starfield plugin files (.esm/.esp/.esl).
// It reads straight from disk and only decodes what LocalizedTextRestorer needs:
// the TES4 header (flags + master list) and the first FULL subrecord of selected record types.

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
	};

	// a_full is the raw FULL payload: inline UTF-8 text (non-localized) or a 4-byte string ID (localized).
	using FullCallback = std::function<void(std::uint32_t a_sig, std::uint32_t a_formID, std::span<const char> a_full)>;

	[[nodiscard]] bool ReadHeader(const fs::path& a_path, Header& a_out, std::string& a_error);

	// Calls a_callback for every record whose signature is in a_types and that has a FULL subrecord.
	[[nodiscard]] bool ForEachFull(const fs::path& a_path, const std::unordered_set<std::uint32_t>& a_types, const FullCallback& a_callback, std::string& a_error);
}
