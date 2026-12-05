#include "Fields.h"

namespace LTR
{
	namespace
	{
		using Plugin::Sig;
		using Kind = StringTables::Kind;

		constexpr std::array kFields{
			FieldInfo{ Field::kName, "FULL", Kind::kStrings },
			FieldInfo{ Field::kDesc, "DESC", Kind::kDL },
			FieldInfo{ Field::kObjective, "NNAM", Kind::kStrings },
			FieldInfo{ Field::kLogEntry, "CNAM", Kind::kDL },
			FieldInfo{ Field::kText, "", Kind::kStrings },
			FieldInfo{ Field::kResponse, "NAM1", Kind::kIL },
			FieldInfo{ Field::kMenuItem, "ITXT", Kind::kStrings },
		};

		// Fields that are a plain subrecord of the record.
		enum class Applies
		{
			kNameTypes,   // record types listed in RecordTypes
			kNotQuest,    // every scanned type except QUST
			kRecordType,  // only PlainField::record
		};
		enum class Index
		{
			kFirst,    // only the first occurrence, index 0
			kSig,      // only the first occurrence, index = subrecord signature
			kOrdinal,  // every occurrence, index = 0, 1, 2...
		};
		struct PlainField
		{
			Field         field;
			std::uint32_t sig;
			Applies       applies;
			std::uint32_t record;
			Index         index;
		};
		constexpr std::array kPlainFields{
			PlainField{ Field::kName, Sig("FULL"), Applies::kNameTypes, 0, Index::kFirst },
			PlainField{ Field::kDesc, Sig("DESC"), Applies::kNotQuest, 0, Index::kFirst },
			PlainField{ Field::kText, Sig("SHRT"), Applies::kRecordType, Sig("NPC_"), Index::kSig },
			PlainField{ Field::kText, Sig("ENAM"), Applies::kRecordType, Sig("BOOK"), Index::kSig },
			PlainField{ Field::kText, Sig("FNAM"), Applies::kRecordType, Sig("BOOK"), Index::kSig },
			PlainField{ Field::kText, Sig("ATTX"), Applies::kNotQuest, 0, Index::kSig },
			PlainField{ Field::kText, Sig("FULL"), Applies::kRecordType, Sig("REFR"), Index::kSig },
			PlainField{ Field::kResponse, Sig("NAM1"), Applies::kRecordType, Sig("INFO"), Index::kOrdinal },
			PlainField{ Field::kMenuItem, Sig("ITXT"), Applies::kRecordType, Sig("TMLM"), Index::kOrdinal },
		};

		// Quest objectives and log entries depend on the subrecords before them.
		class QuestParser
		{
		public:
			void Feed(const Plugin::Subrecord& a_sub, std::uint64_t a_chunk, std::vector<TextField>& a_out)
			{
				switch (a_sub.sig) {
				case Sig("INDX"):
					ResetStage();
					if (const auto idx = ReadU16(a_sub)) {
						// The engine only reads the first INDX block of a stage index.
						if (_seenStages.insert(*idx).second) {
							_stage = *idx;
							_item = 0;
						}
					}
					break;
				case Sig("QSDT"):
					if (_stage && _item < 256) {
						_logKey = (static_cast<std::uint32_t>(*_stage) << 8) | _item++;
					} else {
						_logKey.reset();
					}
					break;
				case Sig("QOBJ"):
					ResetStage();
					if (const auto idx = ReadU16(a_sub)) {
						_objective = *idx;
					}
					break;
				case Sig("ANAM"):
				case Sig("ALST"):
				case Sig("ALLS"):
				case Sig("ALCS"):
					// The alias section starts: no more objectives or stages.
					_objective.reset();
					ResetStage();
					break;
				case Sig("NNAM"):
					if (_objective) {
						a_out.push_back({ Field::kObjective, *_objective, a_sub.data, a_chunk });
					}
					break;
				case Sig("CNAM"):
					if (_logKey) {
						a_out.push_back({ Field::kLogEntry, *_logKey, a_sub.data, a_chunk });
						_logKey.reset();  // only the first CNAM after a QSDT is read
					}
					break;
				default:
					break;
				}
			}

		private:
			static std::optional<std::uint16_t> ReadU16(const Plugin::Subrecord& a_sub)
			{
				if (a_sub.data.size() < 2) {
					return std::nullopt;
				}
				std::uint16_t v;
				std::memcpy(&v, a_sub.data.data(), 2);
				return v;
			}

			void ResetStage()
			{
				_stage.reset();
				_logKey.reset();
			}

			std::optional<std::uint32_t>      _objective;
			std::optional<std::uint16_t>      _stage;   // current INDX stage index
			std::uint32_t                     _item{ 0 };  // QSDT ordinal within the stage
			std::optional<std::uint32_t>      _logKey;  // (stage << 8) | item of the current QSDT
			std::unordered_set<std::uint16_t> _seenStages;
		};
	}

	const FieldInfo& GetFieldInfo(Field a_field)
	{
		return kFields[static_cast<std::size_t>(a_field)];
	}

	std::string FieldTag(Field a_field, std::uint32_t a_index)
	{
		return a_field == Field::kText ? Plugin::SigToString(a_index) : std::string(GetFieldInfo(a_field).tag);
	}

	std::vector<TextField> ExtractTexts(const Plugin::Record& a_record, const std::unordered_set<std::uint32_t>& a_nameTypes)
	{
		static_assert([] {
			for (std::size_t i = 0; i < kFields.size(); ++i) {
				if (static_cast<std::size_t>(kFields[i].field) != i) {
					return false;
				}
			}
			return kFields.size() == static_cast<std::size_t>(Field::kCount);
		}(), "kFields must list every Field in order");

		std::vector<TextField> out;
		const bool             compressed = (a_record.flags & Plugin::kFlagCompressed) != 0;
		const bool             isQuest = a_record.sig == Sig("QUST");
		const bool             isNameType = a_nameTypes.contains(a_record.sig);

		std::array<std::uint32_t, kPlainFields.size()> seen{};
		QuestParser                                    quest;

		for (const auto& sub : a_record.subrecords) {
			const std::uint64_t chunk = compressed ? 0 : a_record.fileOffset + 24 + sub.offset - 6;
			for (std::size_t i = 0; i < kPlainFields.size(); ++i) {
				const auto& pf = kPlainFields[i];
				if (sub.sig != pf.sig) {
					continue;
				}
				const bool applies = pf.applies == Applies::kNameTypes ? isNameType :
				                     pf.applies == Applies::kNotQuest  ? !isQuest :
				                                                         a_record.sig == pf.record;
				if (!applies || (pf.index != Index::kOrdinal && seen[i] != 0)) {
					continue;
				}
				const std::uint32_t index = pf.index == Index::kSig ? pf.sig : pf.index == Index::kOrdinal ? seen[i] : 0;
				out.push_back({ pf.field, index, sub.data, chunk });
				++seen[i];
			}
			if (isQuest) {
				quest.Feed(sub, chunk, out);
			}
		}
		return out;
	}
}
