#pragma once

#include "RE/Starfield.h"
#include "SFSE/SFSE.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace LTR
{
	inline std::string ToLower(std::string_view a_str)
	{
		std::string out(a_str);
		std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
		return out;
	}

	// Full path of a loaded module; nullptr = the game executable.
	inline fs::path GetModulePath(REX::W32::HMODULE a_module)
	{
		std::wstring buf(1024, L'\0');
		const auto   len = REX::W32::GetModuleFileNameW(a_module, buf.data(), static_cast<std::uint32_t>(buf.size()));
		buf.resize(len);
		return fs::path(buf);
	}
}
