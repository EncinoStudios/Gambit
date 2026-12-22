#include "gbpch.h"

#include "Gambit/Asset/AssetReferences.h"

#include "Gambit/Asset/AssetManager.h"

namespace Gambit
{
	namespace
	{
		Result<void>
		CheckHandle(const AssetManager& assets, const FieldAttributes& attributes, std::string_view path, UUID id)
		{
			const AssetHandle handle(id);
			const AssetType type = assets.GetType(handle);
			if (!id.IsValid() || type == AssetType::None || attributes.AcceptsAssetType(ToString(type)))
			{
				return {};
			}
			return Error::Format(
				"'{}' takes a {} asset; {} ('{}') is a {}", path, attributes.DescribeAssetTypes(), id.ToString(),
				assets.GetPath(handle), ToString(type));
		}

		Result<void> CheckStruct(
			const AssetManager& assets, const StructInfo& info, const std::string& path, const StructValue& value,
			const StructValue* previous);

		Result<void> CheckValue(
			const AssetManager& assets, const FieldInfo& field, const std::string& path, const FieldValue& value,
			const FieldValue* previous)
		{
			if (previous != nullptr && *previous == value)
			{
				return {};
			}
			if (const UUID* id = std::get_if<UUID>(&value); id != nullptr && field.Type == FieldType::AssetHandle)
			{
				return CheckHandle(assets, field.Attributes, path, *id);
			}
			if (const auto* ids = std::get_if<std::vector<UUID>>(&value);
			    ids != nullptr && field.ElementType == FieldType::AssetHandle)
			{
				const auto* before = previous != nullptr ? std::get_if<std::vector<UUID>>(previous) : nullptr;
				for (size_t index = 0; index < ids->size(); ++index)
				{
					if (before != nullptr && index < before->size() && (*before)[index] == (*ids)[index])
					{
						continue;
					}
					if (Result<void> checked =
					        CheckHandle(assets, field.Attributes, std::format("{}[{}]", path, index), (*ids)[index]);
					    !checked)
					{
						return checked;
					}
				}
				return {};
			}
			if (const StructValue* nested = std::get_if<StructValue>(&value);
			    nested != nullptr && field.Attributes.Struct != nullptr)
			{
				return CheckStruct(
					assets, *field.Attributes.Struct, path, *nested,
					previous != nullptr ? std::get_if<StructValue>(previous) : nullptr);
			}
			if (const auto* elements = std::get_if<std::vector<StructValue>>(&value);
			    elements != nullptr && field.Attributes.Struct != nullptr)
			{
				const auto* before = previous != nullptr ? std::get_if<std::vector<StructValue>>(previous) : nullptr;
				for (size_t index = 0; index < elements->size(); ++index)
				{
					if (Result<void> checked = CheckStruct(
							assets, *field.Attributes.Struct, std::format("{}[{}]", path, index), (*elements)[index],
							before != nullptr && index < before->size() ? &(*before)[index] : nullptr);
					    !checked)
					{
						return checked;
					}
				}
			}
			return {};
		}

		Result<void> CheckStruct(
			const AssetManager& assets, const StructInfo& info, const std::string& path, const StructValue& value,
			const StructValue* previous)
		{
			const std::span<const FieldInfo> fields = info.GetFields();
			for (size_t index = 0; index < fields.size() && index < value.Values.size(); ++index)
			{
				if (Result<void> checked = CheckValue(
						assets, fields[index], std::format("{}.{}", path, fields[index].Name), value.Values[index],
						previous != nullptr && index < previous->Values.size() ? &previous->Values[index] : nullptr);
				    !checked)
				{
					return checked;
				}
			}
			return {};
		}
	}

	Result<void> CheckAssetReferences(
		const AssetManager& assets, const FieldInfo& field, const FieldValue& value, const FieldValue* previous)
	{
		return CheckValue(assets, field, field.Name, value, previous);
	}
}
