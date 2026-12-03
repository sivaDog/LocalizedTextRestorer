// Diagnostic mode (DiagnosticMode=1 in the ini).
// Logs how description text (DESC) and quest texts (NNAM objectives, CNAM log entries) are stored
// at runtime, so the restore logic for those fields can be written against real data.

#include "Probe.h"

#include "PluginFile.h"

namespace LTR
{
	namespace
	{
		using Plugin::Sig;

		bool SafeCopy(void* a_dst, const void* a_src, std::size_t a_size) noexcept
		{
			__try {
				std::memcpy(a_dst, a_src, a_size);
				return true;
			} __except (1) {
				return false;
			}
		}

		bool LooksLikePointer(std::uintptr_t a_value) noexcept
		{
			return a_value >= 0x10000 && a_value < 0x7FF000000000ull && (a_value & 7) == 0;
		}

		struct Target
		{
			std::string label;
			std::string text;
		};

		struct Scanner
		{
			const std::vector<Target>&         targets;
			std::vector<std::pair<std::uint32_t, std::string>> dwordTargets;
			std::unordered_set<std::uintptr_t> visited;
			std::size_t                        budget{ 8'000'000 };
			std::vector<std::string>           hits;

			std::optional<std::string> MatchText(std::uintptr_t a_ptr)
			{
				char buf[600]{};
				if (!SafeCopy(buf, reinterpret_cast<const void*>(a_ptr), sizeof(buf) - 1)) {
					return std::nullopt;
				}
				std::string_view s(buf, ::strnlen(buf, sizeof(buf) - 1));
				if (s.size() >= 13 && s.starts_with("<ID=") && s[12] == '>') {
					s = s.substr(13);
				}
				for (const auto& t : targets) {
					if (!t.text.empty() && s == t.text) {
						return t.label;
					}
				}
				return std::nullopt;
			}

			void Scan(std::uintptr_t a_base, std::size_t a_size, int a_depth, const std::string& a_path)
			{
				if (!visited.insert(a_base).second) {
					return;
				}
				for (std::size_t off = 0; off < a_size && budget > 0; off += 4) {
					--budget;
					std::uint32_t dw = 0;
					if (!SafeCopy(&dw, reinterpret_cast<const void*>(a_base + off), 4)) {
						return;
					}
					for (const auto& [d, label] : dwordTargets) {
						if (dw == d && d != 0) {
							hits.push_back(std::format("{}+{:#x} = {} ({:#x})", a_path, off, label, d));
						}
					}
					if (off % 8 != 0) {
						continue;
					}
					std::uintptr_t q = 0;
					if (!SafeCopy(&q, reinterpret_cast<const void*>(a_base + off), 8) || !LooksLikePointer(q)) {
						continue;
					}
					if (auto m = MatchText(q + 0x18)) {
						hits.push_back(std::format("{}+{:#x} -> BSStringPool entry = {}", a_path, off, *m));
						continue;
					}
					if (auto m = MatchText(q)) {
						hits.push_back(std::format("{}+{:#x} -> char* = {}", a_path, off, *m));
						continue;
					}
					if (a_depth > 0) {
						Scan(q, a_depth >= 3 ? 0x200 : 0x100, a_depth - 1, std::format("{}+{:#x}>", a_path, off));
					}
				}
			}
		};

		std::string_view TextOf(std::span<const char> a_data)
		{
			std::string_view s(a_data.data(), a_data.size());
			if (const auto nul = s.find('\0'); nul != std::string_view::npos) {
				s = s.substr(0, nul);
			}
			return s;
		}

		std::optional<RE::TESFormID> RuntimeID(const std::map<std::string, RE::TESFile*>& a_loaded, const std::string& a_owner, std::uint32_t a_local)
		{
			const auto it = a_loaded.find(a_owner);
			if (it == a_loaded.end()) {
				return std::nullopt;
			}
			const auto f = it->second;
			if (f->fileFlags.any(RE::TESFile::Flags::kSmall)) {
				return 0xFE000000u | (static_cast<std::uint32_t>(f->fileIndex.smallIndex) << 12) | (a_local & 0xFFF);
			}
			if (f->fileFlags.any(RE::TESFile::Flags::kMedium)) {
				return 0xFD000000u | (static_cast<std::uint32_t>(f->fileIndex.mediumIndex) << 16) | (a_local & 0xFFFF);
			}
			return (static_cast<std::uint32_t>(f->compileIndex) << 24) | (a_local & 0xFFFFFF);
		}

		void LogDescription(const char* a_what, RE::TESForm* a_form, const Plugin::Record& a_rec, const std::string& a_file)
		{
			const auto desc = starfield_cast<RE::TESDescription*>(a_form);
			const auto owner = a_form->GetDescriptionOwnerFile();
			std::uint32_t diskDescOffset = 0;
			std::string   diskText;
			for (const auto& sub : a_rec.subrecords) {
				if (sub.sig == Sig("DESC")) {
					diskDescOffset = sub.offset;
					if (sub.data.size() == 4) {
						std::uint32_t id;
						std::memcpy(&id, sub.data.data(), 4);
						diskText = std::format("id {:#x}", id);
					} else {
						diskText = std::string(TextOf(sub.data));
					}
					break;
				}
			}
			REX::INFO("[DESC] {} {:08X} {}: runtime fileOffset={:#x} chunkOffset={:#x} id={:#x} owner={} | disk {} record@{:#x} flags={:#x} DESC payload@data+{:#x} ({})",
				a_what, a_form->GetFormID(), Plugin::SigToString(a_rec.sig),
				desc ? desc->fileOffset : 0, desc ? desc->chunkOffset : 0, desc ? desc->descriptionText.id : 0,
				owner ? owner->fileName : "(null)", a_file, a_rec.fileOffset, a_rec.flags, diskDescOffset, diskText);
			if (!desc) {
				REX::INFO("[DESC]   (no TESDescription component)");
			}
		}
	}

	void RunProbe(const fs::path& a_dataDir)
	{
		REX::INFO("==== Diagnostic probe ====");
		const auto dataHandler = RE::TESDataHandler::GetSingleton();
		std::map<std::string, RE::TESFile*> loaded;
		for (const auto* list : { &dataHandler->compiledFileCollection.files, &dataHandler->compiledFileCollection.mediumFiles, &dataHandler->compiledFileCollection.smallFiles }) {
			for (const auto file : *list) {
				if (file) {
					loaded.emplace(ToLower(file->fileName), file);
				}
			}
		}

		const std::string patchName = "unofficial starfield patch.esm";
		const auto        patchIt = loaded.find(patchName);
		if (patchIt == loaded.end()) {
			REX::WARN("probe: {} not loaded", patchName);
			return;
		}

		Plugin::Header header;
		std::string    error;
		const auto     patchPath = a_dataDir / patchIt->second->fileName;
		if (!Plugin::ReadHeader(patchPath, header, error)) {
			REX::WARN("probe: {}", error);
			return;
		}
		std::vector<std::string> masters;
		for (const auto& m : header.masters) {
			masters.push_back(ToLower(m));
		}

		// Quest log entries (CNAM): find where the runtime keeps them.
		struct LogInfo
		{
			std::uint32_t local;
			RE::TESForm*  form;
			std::vector<std::pair<std::uint32_t, std::string>> targets;
			std::string   label;
		};
		std::vector<LogInfo> quests;
		(void)Plugin::ForEachRecord(patchPath, { Sig("QUST") }, [&](const Plugin::Record& a_rec) {
			const auto mi = a_rec.formID >> 24;
			if (quests.size() >= 3 || mi >= masters.size() || masters[mi] != "starfield.esm") {
				return;
			}
			const auto form = RE::TESForm::LookupByID(a_rec.formID & 0xFFFFFF);
			if (!form) {
				return;
			}
			LogInfo q{ a_rec.formID & 0xFFFFFF, form, {}, std::format("patch quest {:08X}", a_rec.formID & 0xFFFFFF) };
			int n = 0;
			for (const auto& sub : a_rec.subrecords) {
				if (sub.sig == Sig("CNAM")) {
					const auto abs = static_cast<std::uint32_t>(a_rec.fileOffset + 24 + sub.offset - 6);
					q.targets.push_back({ abs, std::format("patch CNAM#{} chunk", n) });
					q.targets.push_back({ abs + 6, std::format("patch CNAM#{} payload", n) });
					q.targets.push_back({ sub.offset - 6, std::format("patch CNAM#{} rel-chunk", n) });
					q.targets.push_back({ sub.offset, std::format("patch CNAM#{} rel-payload", n) });
					++n;
				}
			}
			if (n >= 2) {
				REX::INFO("[CNAM] {} record@{:#x} logEntries={} owner={}", q.label, a_rec.fileOffset, n,
					form->GetDescriptionOwnerFile() ? form->GetDescriptionOwnerFile()->fileName : "(null)");
				quests.push_back(std::move(q));
			}
		}, error);

		std::unordered_set<std::uint32_t> wantedLocals;
		for (const auto& q : quests) {
			wantedLocals.insert(q.local);
		}
		std::optional<LogInfo> vanillaQuest;
		const auto             sfPath = a_dataDir / "Starfield.esm";
		(void)Plugin::ForEachRecord(sfPath, { Sig("QUST") }, [&](const Plugin::Record& a_rec) {
			if ((a_rec.formID >> 24) != 0) {
				return;
			}
			const auto local = a_rec.formID & 0xFFFFFF;
			const bool isPatched = wantedLocals.contains(local);
			if (!isPatched && vanillaQuest) {
				return;
			}
			std::vector<std::pair<std::uint32_t, std::string>> t;
			int n = 0;
			for (const auto& sub : a_rec.subrecords) {
				if (sub.sig == Sig("CNAM") && sub.data.size() == 4) {
					std::uint32_t id;
					std::memcpy(&id, sub.data.data(), 4);
					const auto abs = static_cast<std::uint32_t>(a_rec.fileOffset + 24 + sub.offset - 6);
					t.push_back({ id, std::format("master CNAM#{} id", n) });
					t.push_back({ abs, std::format("master CNAM#{} chunk", n) });
					t.push_back({ abs + 6, std::format("master CNAM#{} payload", n) });
					++n;
				}
			}
			if (isPatched) {
				for (auto& q : quests) {
					if (q.local == local) {
						q.targets.insert(q.targets.end(), t.begin(), t.end());
					}
				}
				return;
			}
			const auto form = RE::TESForm::LookupByID(local);
			if (n >= 3 && form && form->GetDescriptionOwnerFile() && ToLower(form->GetDescriptionOwnerFile()->fileName) == "starfield.esm" && (a_rec.flags & Plugin::kFlagCompressed) == 0) {
				REX::INFO("[CNAM] vanilla quest {:08X} record@{:#x} logEntries={}", local, a_rec.fileOffset, n);
				vanillaQuest = LogInfo{ local, form, std::move(t), std::format("vanilla quest {:08X}", local) };
			}
		}, error);
		if (vanillaQuest) {
			quests.push_back(std::move(*vanillaQuest));
		}

		static const std::vector<Target> noText;
		for (const auto& q : quests) {
			Scanner scanner{ noText };
			scanner.dwordTargets = q.targets;
			scanner.Scan(reinterpret_cast<std::uintptr_t>(q.form), 0x400, 4, "quest");
			REX::INFO("[CNAM] {}: {} hits (budget left {})", q.label, scanner.hits.size(), scanner.budget);
			for (std::size_t i = 0; i < scanner.hits.size() && i < 80; ++i) {
				REX::INFO("[CNAM]   {}", scanner.hits[i]);
			}
		}
		REX::INFO("==== probe done ====");
	}
}
