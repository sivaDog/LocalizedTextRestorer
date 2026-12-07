#pragma once

#include <zlib.h>

namespace LTR
{
	// Decompresses zlib data of a known decompressed size into a_out. Returns false on corrupt data.
	inline bool Inflate(std::span<const char> a_in, std::uint32_t a_size, std::vector<char>& a_out)
	{
		a_out.resize(a_size);
		uLongf length = a_size;
		if (::uncompress(reinterpret_cast<Bytef*>(a_out.data()), &length, reinterpret_cast<const Bytef*>(a_in.data()), static_cast<uLong>(a_in.size())) != Z_OK) {
			return false;
		}
		a_out.resize(length);
		return true;
	}
}
