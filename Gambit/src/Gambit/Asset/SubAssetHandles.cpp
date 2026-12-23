#include "gbpch.h"

#include "Gambit/Asset/SubAssetHandles.h"

namespace Gambit
{
	SubAssetHandles::SubAssetHandles(std::vector<SubAssetEntry> known, std::function<AssetHandle()> generate)
		: m_Entries(std::move(known)), m_Generate(std::move(generate))
	{
		GB_CORE_VERIFY(m_Generate != nullptr, "SubAssetHandles needs a handle generator");
		for (size_t index = 0; index < m_Entries.size(); ++index)
		{
			m_IndexOfKey.try_emplace(m_Entries[index].Key, index);
			m_Handles.insert(m_Entries[index].Handle);
		}
	}

	AssetHandle SubAssetHandles::Acquire(std::string_view key, AssetType type)
	{
		GB_CORE_VERIFY(!key.empty() && type != AssetType::None, "a sub-asset needs a key and a type");
		const auto found = m_IndexOfKey.find(key);
		SubAssetEntry* known = found != m_IndexOfKey.end() ? &m_Entries[found->second] : nullptr;
		if (known != nullptr && known->Type == type)
		{
			return known->Handle;
		}
		// The generator knows the registered assets; the listed handles may not all be registered (a duplicate).
		AssetHandle handle;
		do
		{
			handle = m_Generate();
		} while (!handle.IsValid() || m_Handles.contains(handle));
		m_Handles.insert(handle);
		m_Changed = true;
		if (known != nullptr)
		{
			known->Type = type;
			known->Handle = handle;
			return handle;
		}
		m_IndexOfKey.emplace(key, m_Entries.size());
		m_Entries.push_back({ std::string(key), type, handle });
		return handle;
	}
}
