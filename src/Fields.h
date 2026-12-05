#pragma once

#include "PluginFile.h"
#include "StringTables.h"

// The text fields the restorer knows, and how they are found in a record.
// To support a new field: add it to Field, describe it in kFields and (for a plain subrecord)
// in kPlainFields in Fields.cpp, then add how it is applied in Restorer.cpp.

namespace LTR
{
	// Stored in the scan cache: append only, do not reorder.
	enum class Field : std::uint8_t
	{
		kName,       // FULL                    - TESFullName
		kDesc,       // DESC                    - TESDescription, read lazily from the owner file
		kObjective,  // QUST NNAM after QOBJ    - quest objective display text
		kLogEntry,   // QUST CNAM after QSDT    - quest log entry, served through a GetLogEntry hook
		kText,       // other single strings (NPC_ SHRT, BOOK ENAM/FNAM, ATTX, REFR FULL); index = subrecord signature
		kResponse,   // INFO NAM1               - dialogue line; index = response number
		kMenuItem,   // TMLM ITXT               - terminal menu item; index = item number
		kCount
	};

	// Fields whose text is found in the form's memory by comparing it with the English text.
	[[nodiscard]] constexpr bool IsMatchedInMemory(Field a_field) noexcept
	{
		return a_field == Field::kObjective || a_field == Field::kText || a_field == Field::kResponse || a_field == Field::kMenuItem;
	}

	struct FieldInfo
	{
		Field              field;
		std::string_view   tag;      // for log messages
		StringTables::Kind table;    // which string table holds the localized text
	};

	[[nodiscard]] const FieldInfo& GetFieldInfo(Field a_field);

	struct TextField
	{
		Field                 field;
		std::uint32_t         index;        // see Field
		std::span<const char> data;         // inline text (non-localized) or 4-byte string ID (localized)
		std::uint64_t         chunkOffset;  // absolute file offset of the subrecord header, 0 if compressed
	};

	// Short label for log messages, e.g. "FULL" or "SHRT".
	[[nodiscard]] std::string FieldTag(Field a_field, std::uint32_t a_index);

	// All known text fields of a record. a_nameTypes: record types whose FULL is restored.
	[[nodiscard]] std::vector<TextField> ExtractTexts(const Plugin::Record& a_record, const std::unordered_set<std::uint32_t>& a_nameTypes);
}
