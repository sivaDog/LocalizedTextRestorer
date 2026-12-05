#include "ScanCache.h"

namespace LTR
{
	namespace
	{
		constexpr std::uint32_t kCacheMagic = 0x4352544C;  // "LTRC"
		constexpr std::uint32_t kCacheVersion = 2;

		std::uint64_t Fnv1a(std::uint64_t a_hash, const void* a_data, std::size_t a_size)
		{
			const auto bytes = static_cast<const unsigned char*>(a_data);
			for (std::size_t i = 0; i < a_size; ++i) {
				a_hash = (a_hash ^ bytes[i]) * 0x100000001B3ull;
			}
			return a_hash;
		}

		class Writer
		{
		public:
			void U8(std::uint8_t a_v) { _buf.push_back(static_cast<char>(a_v)); }
			void U32(std::uint32_t a_v) { _buf.append(reinterpret_cast<const char*>(&a_v), 4); }
			void U64(std::uint64_t a_v) { _buf.append(reinterpret_cast<const char*>(&a_v), 8); }
			void Str(std::string_view a_v)
			{
				U32(static_cast<std::uint32_t>(a_v.size()));
				_buf.append(a_v);
			}
			const std::string& Data() const { return _buf; }

		private:
			std::string _buf;
		};

		class Reader
		{
		public:
			explicit Reader(std::string_view a_data) :
				_data(a_data)
			{}
			bool          Ok() const { return _ok; }
			std::uint8_t  U8() { return Get<std::uint8_t>(); }
			std::uint32_t U32() { return Get<std::uint32_t>(); }
			std::uint64_t U64() { return Get<std::uint64_t>(); }
			std::string   Str()
			{
				const auto n = U32();
				if (!_ok || n > _data.size() - _pos) {
					_ok = false;
					return {};
				}
				std::string out(_data.substr(_pos, n));
				_pos += n;
				return out;
			}

		private:
			template <class T>
			T Get()
			{
				T v{};
				if (!_ok || sizeof(T) > _data.size() - _pos) {
					_ok = false;
					return v;
				}
				std::memcpy(&v, _data.data() + _pos, sizeof(T));
				_pos += sizeof(T);
				return v;
			}

			std::string_view _data;
			std::size_t      _pos{ 0 };
			bool             _ok{ true };
		};
	}

	std::optional<fs::path> CachePath()
	{
		const auto logs = SFSE::log::log_directory();
		if (!logs) {
			return std::nullopt;
		}
		return logs->parent_path() / "LocalizedTextRestorer.cache";
	}

	std::string MakeCacheKey(const CacheKeyInput& a_input)
	{
		std::string key = std::format("v{};", kCacheVersion);
		for (const auto* types : { &a_input.scanTypes, &a_input.nameTypes }) {
			std::vector<std::uint32_t> sorted(types->begin(), types->end());
			std::ranges::sort(sorted);
			for (const auto t : sorted) {
				key += Plugin::SigToString(t);
			}
			key += ';';
		}
		for (const auto& source : a_input.sources) {
			const auto it = a_input.loaded.find(source);
			if (it == a_input.loaded.end()) {
				continue;
			}
			std::error_code ec;
			const auto      path = a_input.dataDir / it->second->fileName;
			const auto      size = fs::file_size(path, ec);
			const auto      time = fs::last_write_time(path, ec).time_since_epoch().count();
			key += std::format("{}|{}|{};", source, size, time);
		}
		std::uint64_t hash = 0xCBF29CE484222325ull;
		for (const auto* set : { &a_input.needed, &a_input.parents }) {
			for (const auto& [owner, ids] : *set) {
				std::vector<std::uint32_t> sorted(ids.begin(), ids.end());
				std::ranges::sort(sorted);
				hash = Fnv1a(hash, owner.data(), owner.size());
				hash = Fnv1a(hash, sorted.data(), sorted.size() * sizeof(std::uint32_t));
			}
			hash = Fnv1a(hash, "|", 1);
		}
		key += std::format("{:016X}", hash);
		return key;
	}

	std::optional<Providers> LoadCache(const fs::path& a_path, const std::string& a_key)
	{
		std::ifstream f(a_path, std::ios::binary);
		if (!f) {
			return std::nullopt;
		}
		const std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
		Reader            r(data);
		if (r.U32() != kCacheMagic || r.U32() != kCacheVersion || r.Str() != a_key || !r.Ok()) {
			return std::nullopt;
		}
		Providers  out;
		const auto owners = r.U32();
		for (std::uint32_t o = 0; o < owners && r.Ok(); ++o) {
			auto&      byID = out[r.Str()];
			const auto ids = r.U32();
			for (std::uint32_t i = 0; i < ids && r.Ok(); ++i) {
				auto&      records = byID[r.U32()];
				const auto count = r.U32();
				for (std::uint32_t c = 0; c < count && r.Ok(); ++c) {
					MasterRecord mr;
					mr.file = r.Str();
					mr.recordOffset = r.U64();
					const auto texts = r.U32();
					for (std::uint32_t t = 0; t < texts && r.Ok(); ++t) {
						MasterText mt;
						mt.field = static_cast<Field>(r.U8());
						mt.index = r.U32();
						mt.stringID = r.U32();
						mt.chunkOffset = r.U64();
						mr.texts.push_back(mt);
					}
					records.push_back(std::move(mr));
				}
			}
		}
		if (!r.Ok()) {
			return std::nullopt;
		}
		return out;
	}

	void SaveCache(const fs::path& a_path, const std::string& a_key, const Providers& a_providers)
	{
		Writer w;
		w.U32(kCacheMagic);
		w.U32(kCacheVersion);
		w.Str(a_key);
		w.U32(static_cast<std::uint32_t>(a_providers.size()));
		for (const auto& [owner, byID] : a_providers) {
			w.Str(owner);
			w.U32(static_cast<std::uint32_t>(byID.size()));
			for (const auto& [id, records] : byID) {
				w.U32(id);
				w.U32(static_cast<std::uint32_t>(records.size()));
				for (const auto& mr : records) {
					w.Str(mr.file);
					w.U64(mr.recordOffset);
					w.U32(static_cast<std::uint32_t>(mr.texts.size()));
					for (const auto& mt : mr.texts) {
						w.U8(static_cast<std::uint8_t>(mt.field));
						w.U32(mt.index);
						w.U32(mt.stringID);
						w.U64(mt.chunkOffset);
					}
				}
			}
		}
		const auto    tmp = fs::path(a_path).concat(".tmp");
		std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
		f.write(w.Data().data(), static_cast<std::streamsize>(w.Data().size()));
		f.close();
		std::error_code ec;
		if (f) {
			fs::rename(tmp, a_path, ec);
		}
		if (!f || ec) {
			REX::WARN("Could not write cache {}", a_path.string());
			fs::remove(tmp, ec);
		}
	}
}
