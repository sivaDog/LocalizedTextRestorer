#include "Probe.h"
#include "Restorer.h"

namespace
{
	LTR::Settings g_settings;

	fs::path GetPluginIniPath()
	{
		std::wstring buf(1024, L'\0');
		const auto   len = REX::W32::GetModuleFileNameW(REX::W32::GetCurrentModule(), buf.data(), static_cast<std::uint32_t>(buf.size()));
		buf.resize(len);
		fs::path p(buf);
		p.replace_extension(L".ini");
		return p;
	}

	void OnMessage(SFSE::MessagingInterface::Message* a_msg)
	{
		if (a_msg && a_msg->type == SFSE::MessagingInterface::kPostDataLoad) {
			try {
				LTR::RestoreLocalizedNames(g_settings);
				if (g_settings.diagnostic) {
					std::wstring buf(1024, L' ');
					buf.resize(REX::W32::GetModuleFileNameW(nullptr, buf.data(), static_cast<std::uint32_t>(buf.size())));
					LTR::RunProbe(fs::path(buf).parent_path() / "Data");
				}
			} catch (const std::exception& e) {
				REX::ERROR("Unhandled exception: {}", e.what());
			}
		}
	}
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse);

	const auto ini = GetPluginIniPath();
	g_settings = LTR::Settings::Load(ini);
	REX::INFO("LocalizedTextRestorer loaded (config: {}, {} record types, verbose={})", ini.string(), g_settings.recordTypes.size(), g_settings.verbose);

	if (!SFSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
		REX::ERROR("Failed to register SFSE message listener");
		return false;
	}
	return true;
}
