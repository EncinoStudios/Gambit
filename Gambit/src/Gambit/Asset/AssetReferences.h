#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Reflection/FieldInfo.h"

namespace Gambit
{
	class AssetManager;

	// Refuses a value of `field` that refers to an asset of a type the field does not accept (D-047), in the handle
	// itself, in arrays and in structs. Only handles that differ from `previous` (the value being replaced; null:
	// every handle) are checked, so an edit is not refused for what it leaves alone. Null handles and handles the
	// manager does not know pass: a reference to a missing asset is reported where it is used. The error names both
	// types.
	[[nodiscard]] Result<void> CheckAssetReferences(
		const AssetManager& assets, const FieldInfo& field, const FieldValue& value,
		const FieldValue* previous = nullptr);
}
