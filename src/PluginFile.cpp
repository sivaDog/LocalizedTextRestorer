#include "PluginFile.h"

#include <zlib.h>

namespace LTR::Plugin
{
	namespace
	{
		constexpr std::uint32_t kGRUP = Sig("GRUP");
		constexpr std::uint32_t kTES4 = Sig("TES4");
		constexpr std::uint32_t kMAST = Sig("MAST");
		constexpr std::uint32_t kFULL = Sig("FULL");
		constexpr std::uint32_t kXXXX = Sig("XXXX");

		// Group types whose contents are placed references, navmeshes, dialogue infos etc.
		// None of them carry FULL names we care about, and skipping them saves a lot of I/O.
		constexpr bool IsSkippedChildGroup(std::int32_t a_type) noexcept
		{
			return a_type >= 6 && a_type <= 10;
		}

#pragma pack(push, 1)
		struct RecordHeader
		{
			std::uint32_t sig;
			std::uint32_t dataSize;  // GRUP: total size including this header
			std::uint32_t flags;     // GRUP: label
			std::uint32_t formID;    // GRUP: group type
			std::uint32_t vc1;
			std::uint16_t version;
			std::uint16_t vc2;
		};
#pragma pack(pop)
		static_assert(sizeof(RecordHeader) == 24);

		template <class F>
		void ForEachSubrecord(std::span<const char> a_data, F&& a_func)
		{
			std::size_t   pos = 0;
			std::uint32_t bigSize = 0;
			while (pos + 6 <= a_data.size()) {
				std::uint32_t sig;
				std::uint16_t size16;
				std::memcpy(&sig, a_data.data() + pos, 4);
				std::memcpy(&size16, a_data.data() + pos + 4, 2);
				pos += 6;
				std::uint32_t size = size16;
				if (bigSize != 0) {
					size = bigSize;
					bigSize = 0;
				}
				if (pos + size > a_data.size()) {
					return;
				}
				if (sig == kXXXX && size == 4) {
					std::memcpy(&bigSize, a_data.data() + pos, 4);
					pos += 4;
					continue;
				}
				if (!a_func(sig, a_data.subspan(pos, size))) {
					return;
				}
				pos += size;
			}
		}

		bool ReadExact(std::ifstream& a_file, void* a_buf, std::size_t a_size)
		{
			a_file.read(static_cast<char*>(a_buf), static_cast<std::streamsize>(a_size));
			return static_cast<std::size_t>(a_file.gcount()) == a_size;
		}

		bool ReadHeaderImpl(std::ifstream& a_file, Header& a_out, std::uint64_t& a_bodyEnd, std::string& a_error)
		{
			RecordHeader hdr{};
			if (!ReadExact(a_file, &hdr, sizeof(hdr)) || hdr.sig != kTES4) {
				a_error = "not a plugin file (missing TES4 header)";
				return false;
			}
			std::vector<char> body(hdr.dataSize);
			if (!ReadExact(a_file, body.data(), body.size())) {
				a_error = "truncated TES4 header";
				return false;
			}
			a_out.flags = hdr.flags;
			a_out.masters.clear();
			ForEachSubrecord(std::span<const char>(body), [&](std::uint32_t a_sig, std::span<const char> a_sub) {
				if (a_sig == kMAST) {
					std::string_view name(a_sub.data(), a_sub.size());
					if (const auto nul = name.find('\0'); nul != std::string_view::npos) {
						name = name.substr(0, nul);
					}
					a_out.masters.emplace_back(name);
				}
				return true;
			});
			a_bodyEnd = sizeof(RecordHeader) + hdr.dataSize;
			return true;
		}
	}

	std::string SigToString(std::uint32_t a_sig)
	{
		std::string s(4, '\0');
		std::memcpy(s.data(), &a_sig, 4);
		return s;
	}

	std::optional<std::uint32_t> StringToSig(std::string_view a_str)
	{
		if (a_str.size() != 4) {
			return std::nullopt;
		}
		std::uint32_t sig;
		std::memcpy(&sig, a_str.data(), 4);
		return sig;
	}

	bool ReadHeader(const fs::path& a_path, Header& a_out, std::string& a_error)
	{
		std::ifstream file(a_path, std::ios::binary);
		if (!file) {
			a_error = "cannot open file";
			return false;
		}
		std::uint64_t end = 0;
		return ReadHeaderImpl(file, a_out, end, a_error);
	}

	bool ForEachRecord(const fs::path& a_path, const std::unordered_set<std::uint32_t>& a_types, const RecordCallback& a_callback, std::string& a_error)
	{
		std::ifstream file(a_path, std::ios::binary);
		if (!file) {
			a_error = "cannot open file";
			return false;
		}

		Header        header;
		std::uint64_t pos = 0;
		if (!ReadHeaderImpl(file, header, pos, a_error)) {
			return false;
		}

		std::error_code ec;
		const auto      fileSize = fs::file_size(a_path, ec);
		if (ec) {
			a_error = "cannot stat file";
			return false;
		}

		std::vector<char> raw;
		std::vector<char> inflated;

		while (pos + sizeof(RecordHeader) <= fileSize) {
			file.seekg(static_cast<std::streamoff>(pos));
			RecordHeader hdr{};
			if (!ReadExact(file, &hdr, sizeof(hdr))) {
				break;
			}

			if (hdr.sig == kGRUP) {
				const auto groupType = static_cast<std::int32_t>(hdr.formID);
				const bool skip = groupType == 0 ? !a_types.contains(hdr.flags) : IsSkippedChildGroup(groupType);
				if (hdr.dataSize < sizeof(RecordHeader)) {
					a_error = "corrupt group header";
					return false;
				}
				pos += skip ? hdr.dataSize : sizeof(RecordHeader);
				continue;
			}

			const auto next = pos + sizeof(RecordHeader) + hdr.dataSize;
			if (a_types.contains(hdr.sig) && hdr.dataSize > 0) {
				raw.resize(hdr.dataSize);
				if (!ReadExact(file, raw.data(), raw.size())) {
					a_error = "truncated record";
					return false;
				}

				std::span<const char> data(raw);
				if ((hdr.flags & kFlagCompressed) != 0 && raw.size() >= 4) {
					std::uint32_t outSize;
					std::memcpy(&outSize, raw.data(), 4);
					inflated.resize(outSize);
					uLongf destLen = outSize;
					const auto rc = ::uncompress(
						reinterpret_cast<Bytef*>(inflated.data()), &destLen,
						reinterpret_cast<const Bytef*>(raw.data() + 4), static_cast<uLong>(raw.size() - 4));
					if (rc != Z_OK) {
						pos = next;
						continue;  // ignore a single broken record rather than aborting
					}
					data = std::span<const char>(inflated.data(), destLen);
				}

				Record rec{ hdr.sig, hdr.formID, hdr.flags, pos, data, {} };
				ForEachSubrecord(data, [&](std::uint32_t a_sub, std::span<const char> a_payload) {
					rec.subrecords.push_back({ a_sub, static_cast<std::uint32_t>(a_payload.data() - data.data()), a_payload });
					return true;
				});
				a_callback(rec);
			}
			pos = next;
		}
		return true;
	}

	bool ForEachFull(const fs::path& a_path, const std::unordered_set<std::uint32_t>& a_types, const FullCallback& a_callback, std::string& a_error)
	{
		return ForEachRecord(a_path, a_types, [&](const Record& a_rec) {
			for (const auto& sub : a_rec.subrecords) {
				if (sub.sig == kFULL) {
					a_callback(a_rec.sig, a_rec.formID, sub.data);
					return;  // first FULL only
				}
			}
		}, a_error);
	}
}
