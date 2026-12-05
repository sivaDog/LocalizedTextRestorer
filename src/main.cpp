#include "GameOffsets.h"
#include "Restorer.h"

namespace
{
	LTR::Settings g_settings;

	void OnMessage(SFSE::MessagingInterface::Message* a_msg)
	{
		if (a_msg && a_msg->type == SFSE::MessagingInterface::kPostDataLoad) {
			try {
				LTR::RestoreLocalizedTexts(g_settings);
			} catch (const std::exception& e) {
				REX::ERROR("Unhandled exception: {}", e.what());
			}
		}
	}
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse, { .trampoline = true, .trampolineSize = 256 });

	// There is no hard version check: functions are found through the Address Library and every
	// hook or structure access checks itself at run time, turning the feature off if it does not fit.
	const auto runtime = a_sfse->RuntimeVersion();
	if (runtime != LTR::Game::kTestedRuntime) {
		REX::INFO("Game version {} differs from the tested {}; features check themselves and turn off if needed",
			runtime.string(), LTR::Game::kTestedRuntime.string());
	}

	const auto ini = LTR::GetModulePath(REX::W32::GetCurrentModule()).replace_extension(".ini");
	g_settings = LTR::Settings::Load(ini);
	REX::INFO("LocalizedTextRestorer loaded (game {}, config: {}, {} record types, verbose={})",
		runtime.string(), ini.string(), g_settings.recordTypes.size(), g_settings.verbose);

	if (!SFSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
		REX::ERROR("Failed to register SFSE message listener");
		return false;
	}
	return true;
}
