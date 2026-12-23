#pragma once

#include "Renderer/RendererTestSupport.h"

#include "Gambit/Serialization/Json.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Gambit::Tests
{
	// Writes small glTF documents for tests: the JSON is given as it is, accessors are appended to one buffer that is
	// embedded as a data URI.
	struct GltfBuilder
	{
		static constexpr int Byte = 5120;
		static constexpr int UnsignedByte = 5121;
		static constexpr int Short = 5122;
		static constexpr int UnsignedShort = 5123;
		static constexpr int Float = 5126;

		Json Document = Json::parse(R"({ "asset": { "version": "2.0" }, "bufferViews": [], "accessors": [] })");
		std::vector<std::byte> Bytes;

		template<typename T>
		int Accessor(const std::vector<T>& values, int componentType, const char* type, bool normalized = false)
		{
			const size_t offset = Bytes.size();
			Bytes.resize(offset + values.size() * sizeof(T));
			std::memcpy(Bytes.data() + offset, values.data(), values.size() * sizeof(T));
			Bytes.resize((Bytes.size() + 3) / 4 * 4);
			const std::string_view name = type;
			const size_t width = name == "SCALAR" ? 1 : name == "VEC3" ? 3 : name == "VEC4" ? 4 : 16;
			Document["bufferViews"].push_back(
				Json{ { "buffer", 0 }, { "byteOffset", offset }, { "byteLength", values.size() * sizeof(T) } });
			Json accessor{ { "bufferView", Document["bufferViews"].size() - 1 },
				           { "componentType", componentType },
				           { "count", values.size() / width },
				           { "type", type } };
			if (normalized)
			{
				accessor["normalized"] = true;
			}
			Document["accessors"].push_back(std::move(accessor));
			return static_cast<int>(Document["accessors"].size() - 1);
		}

		[[nodiscard]] std::string Text() const
		{
			constexpr std::string_view Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			std::string base64;
			for (size_t index = 0; index < Bytes.size(); index += 3)
			{
				const size_t left = Bytes.size() - index;
				uint32_t chunk = std::to_integer<uint32_t>(Bytes[index]) << 16;
				chunk |= left > 1 ? std::to_integer<uint32_t>(Bytes[index + 1]) << 8 : 0u;
				chunk |= left > 2 ? std::to_integer<uint32_t>(Bytes[index + 2]) : 0u;
				base64 += Alphabet[(chunk >> 18) & 63];
				base64 += Alphabet[(chunk >> 12) & 63];
				base64 += left > 1 ? Alphabet[(chunk >> 6) & 63] : '=';
				base64 += left > 2 ? Alphabet[chunk & 63] : '=';
			}
			Json document = Document;
			document["buffers"] = Json::array({ Json{ { "byteLength", Bytes.size() },
			                                          { "uri", "data:application/octet-stream;base64," + base64 } } });
			return document.dump();
		}
	};
}
