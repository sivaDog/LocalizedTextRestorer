#pragma once

namespace LTR
{
	// The game's text language code ("ja", "de", ...): sLanguage:General, or the Steam app manifest.
	// Empty if it cannot be determined.
	[[nodiscard]] std::string GetGameLanguage(const fs::path& a_gameDir);
}
