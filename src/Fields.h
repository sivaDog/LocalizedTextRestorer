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
	};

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
		std::uint32_t         index;        // objective index for NNAM, (stage << 8) | item for CNAM, 0 otherwise
		std::span<const char> data;         // inline text (non-localized) or 4-byte string ID (localized)
		std::uint64_t         chunkOffset;  // absolute file offset of the subrecord header, 0 if compressed
	};

	// All known text fields of a record. a_nameTypes: record types whose FULL is restored.
	[[nodiscard]] std::vector<TextField> ExtractTexts(const Plugin::Record& a_record, const std::unordered_set<std::uint32_t>& a_nameTypes);
}
