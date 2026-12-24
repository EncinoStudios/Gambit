#include "gbpch.h"

#include "Gambit/Renderer/VertexCache.h"

#include <lz4.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace Gambit
{
	namespace
	{
		constexpr std::array<char, 4> Magic = { 'G', 'V', 'C', 'H' };
		constexpr uint32_t Version = 1;
		constexpr size_t HeaderSize = 24;
		constexpr size_t EntrySize = 28; // the size of the block and the bounds
		constexpr size_t Streams = 5;    // x, y, z of positions and the two of normals
		constexpr size_t BytesPerVertex = Streams * sizeof(uint16_t);
		// As for glTF files (D-131): what all frames decode to, against the size of the file.
		constexpr size_t BaseBudget = size_t{ 256 } << 20;
		constexpr size_t BudgetPerByte = 64;

		// Little-endian, whatever the machine.
		void Put32(std::vector<std::byte>& out, uint32_t value)
		{
			for (int shift = 0; shift < 32; shift += 8)
			{
				out.push_back(static_cast<std::byte>(value >> shift));
			}
		}

		void PutFloat(std::vector<std::byte>& out, float value)
		{
			Put32(out, std::bit_cast<uint32_t>(value));
		}

		uint32_t Get32(std::span<const std::byte> bytes, size_t offset)
		{
			uint32_t value = 0;
			for (size_t index = 0; index < 4; ++index)
			{
				value |= std::to_integer<uint32_t>(bytes[offset + index]) << (8 * index);
			}
			return value;
		}

		float GetFloat(std::span<const std::byte> bytes, size_t offset)
		{
			return std::bit_cast<float>(Get32(bytes, offset));
		}

		bool IsCoordinate(float value)
		{
			return std::abs(value) <= MaxVertexCacheCoordinate; // false for NaN
		}

		bool IsBounds(const AABB& bounds)
		{
			for (int axis = 0; axis < 3; ++axis)
			{
				if (!IsCoordinate(bounds.Min[axis]) || !IsCoordinate(bounds.Max[axis])
				    || bounds.Min[axis] > bounds.Max[axis])
				{
					return false;
				}
			}
			return true;
		}

		uint16_t Quantize(float value, float min, float max)
		{
			const float extent = max - min;
			if (!(extent > 0.0f))
			{
				return 0;
			}
			const float scaled = std::clamp((value - min) / extent, 0.0f, 1.0f) * 65535.0f;
			return static_cast<uint16_t>(std::floor(scaled + 0.5f));
		}

		int16_t Snorm(float value)
		{
			return static_cast<int16_t>(std::floor(std::clamp(value, -1.0f, 1.0f) * 32767.0f + 0.5f));
		}

		float SignOf(float value)
		{
			return value >= 0.0f ? 1.0f : -1.0f;
		}

		// The octahedral encoding of a direction; no direction at all gives +Z.
		glm::vec2 ToOctahedron(const glm::vec3& normal)
		{
			const float sum = std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z);
			if (!(sum > 0.0f))
			{
				return glm::vec2(0.0f);
			}
			glm::vec2 result(normal.x / sum, normal.y / sum);
			if (normal.z < 0.0f)
			{
				result = glm::vec2(
					(1.0f - std::abs(result.y)) * SignOf(result.x), (1.0f - std::abs(result.x)) * SignOf(result.y));
			}
			return result;
		}

		glm::vec3 FromOctahedron(const glm::vec2& value)
		{
			glm::vec3 normal(value.x, value.y, 1.0f - std::abs(value.x) - std::abs(value.y));
			if (normal.z < 0.0f)
			{
				normal.x = (1.0f - std::abs(value.y)) * SignOf(value.x);
				normal.y = (1.0f - std::abs(value.x)) * SignOf(value.y);
			}
			return glm::normalize(normal);
		}
	}

	glm::vec3 VertexCacheFrame::GetPosition(uint32_t vertex) const
	{
		const size_t base = size_t{ vertex } * 3;
		const glm::vec3 share(Positions[base], Positions[base + 1], Positions[base + 2]);
		return Bounds.Min + (Bounds.Max - Bounds.Min) * (share / 65535.0f);
	}

	glm::vec3 VertexCacheFrame::GetNormal(uint32_t vertex) const
	{
		const size_t base = size_t{ vertex } * 2;
		return FromOctahedron(glm::max(glm::vec2(Normals[base], Normals[base + 1]) / 32767.0f, glm::vec2(-1.0f)));
	}

	double GetVertexCacheDuration(uint32_t frames, float frameRate, bool loop) noexcept
	{
		const uint32_t steps = loop || frames == 0 ? frames : frames - 1;
		return frameRate > 0.0f ? static_cast<double>(steps) / static_cast<double>(frameRate) : 0.0;
	}

	VertexCacheSample SampleVertexCache(double time, uint32_t frames, float frameRate, bool loop) noexcept
	{
		VertexCacheSample sample;
		if (frames < 2 || !std::isfinite(time))
		{
			return sample;
		}
		double position = time * static_cast<double>(frameRate);
		const double count = static_cast<double>(frames);
		if (loop)
		{
			position -= std::floor(position / count) * count;
		}
		position = std::clamp(position, 0.0, loop ? count : count - 1.0);
		const double first = std::floor(position);
		sample.From = static_cast<uint32_t>(first);
		sample.Blend = static_cast<float>(position - first);
		if (sample.From >= frames)
		{
			// Rounding can leave a loop at its very end, which is its start.
			return VertexCacheSample{};
		}
		sample.To = sample.From + 1 < frames ? sample.From + 1 : (loop ? 0 : sample.From);
		return sample;
	}

	Result<Ref<VertexCache>> VertexCache::Parse(std::vector<std::byte> file)
	{
		const std::span<const std::byte> bytes(file);
		if (bytes.size() < HeaderSize
		    || !std::equal(Magic.begin(), Magic.end(), bytes.begin(), [](char magic, std::byte byte) {
				   return static_cast<std::byte>(magic) == byte;
			   }))
		{
			return Error("not a vertex cache (it does not start with 'GVCH')");
		}
		if (const uint32_t version = Get32(bytes, 4); version != Version)
		{
			return Error::Format("vertex cache version {} is not supported (version {} is)", version, Version);
		}
		const uint32_t vertexCount = Get32(bytes, 8);
		const uint32_t frameCount = Get32(bytes, 12);
		const float frameRate = GetFloat(bytes, 16);
		if (vertexCount == 0 || vertexCount > MaxVertexCacheVertices)
		{
			return Error::Format("{} vertices: a cache has 1 to {}", vertexCount, MaxVertexCacheVertices);
		}
		if (frameCount == 0 || frameCount > MaxVertexCacheFrames)
		{
			return Error::Format("{} frames: a cache has 1 to {}", frameCount, MaxVertexCacheFrames);
		}
		if (!(frameRate > 0.0f && frameRate <= MaxVertexCacheFrameRate))
		{
			return Error::Format("the frame rate is {}, not above 0 and up to {}", frameRate, MaxVertexCacheFrameRate);
		}
		if (Get32(bytes, 20) != 0)
		{
			return Error("the reserved field of the header is not zero");
		}
		const size_t tableEnd = HeaderSize + size_t{ frameCount } * EntrySize;
		if (bytes.size() < tableEnd)
		{
			return Error::Format("the file ends inside the table of its {} frames", frameCount);
		}
		const uint64_t decoded = uint64_t{ vertexCount } * BytesPerVertex * frameCount;
		if (decoded > uint64_t{ BaseBudget } + uint64_t{ BudgetPerByte } * bytes.size())
		{
			return Error::Format(
				"{} frames of {} vertices are too much for a file of {} bytes", frameCount, vertexCount, bytes.size());
		}

		Ref<VertexCache> cache(new VertexCache());
		cache->m_VertexCount = vertexCount;
		cache->m_FrameRate = frameRate;
		cache->m_Frames.resize(frameCount);
		size_t offset = tableEnd;
		for (uint32_t index = 0; index < frameCount; ++index)
		{
			const size_t entry = HeaderSize + size_t{ index } * EntrySize;
			Frame& frame = cache->m_Frames[index];
			frame.Offset = offset;
			frame.Size = Get32(bytes, entry);
			for (int axis = 0; axis < 3; ++axis)
			{
				frame.Bounds.Min[axis] = GetFloat(bytes, entry + 4 + 4 * static_cast<size_t>(axis));
				frame.Bounds.Max[axis] = GetFloat(bytes, entry + 16 + 4 * static_cast<size_t>(axis));
			}
			if (!IsBounds(frame.Bounds))
			{
				return Error::Format("the bounds of frame {} are not a box within {}", index, MaxVertexCacheCoordinate);
			}
			if (frame.Size == 0 || frame.Size > bytes.size() - offset
			    || frame.Size > static_cast<size_t>(LZ4_compressBound(static_cast<int>(vertexCount * BytesPerVertex))))
			{
				return Error::Format("the block of frame {} does not fit into the file", index);
			}
			offset += frame.Size;
			cache->m_Bounds.Expand(frame.Bounds);
		}
		if (offset != bytes.size())
		{
			return Error::Format("{} bytes follow the last frame", bytes.size() - offset);
		}
		cache->m_File = std::move(file);
		// Once over every frame, so that playing never meets a broken one.
		std::vector<std::byte> raw;
		for (uint32_t index = 0; index < frameCount; ++index)
		{
			if (!cache->Decompress(cache->m_Frames[index], raw))
			{
				return Error::Format("frame {} cannot be decompressed", index);
			}
		}
		return cache;
	}

	bool VertexCache::Decompress(const Frame& frame, std::vector<std::byte>& raw) const
	{
		const size_t size = size_t{ m_VertexCount } * BytesPerVertex;
		raw.resize(size);
		const int written = LZ4_decompress_safe(
			reinterpret_cast<const char*>(m_File.data() + frame.Offset), reinterpret_cast<char*>(raw.data()),
			static_cast<int>(frame.Size), static_cast<int>(size));
		return written >= 0 && static_cast<size_t>(written) == size;
	}

	void VertexCache::DecodeFrame(uint32_t index, VertexCacheFrame& out) const
	{
		GB_CORE_ASSERT(index < m_Frames.size(), "a vertex cache has no frame {}", index);
		std::vector<std::byte> raw;
		GB_CORE_VERIFY(Decompress(m_Frames[index], raw), "a checked vertex cache frame does not decompress");
		const size_t count = m_VertexCount;
		out.Positions.resize(count * 3);
		out.Normals.resize(count * 2);
		out.Bounds = m_Frames[index].Bounds;
		for (size_t stream = 0; stream < Streams; ++stream)
		{
			const std::byte* low = raw.data() + stream * 2 * count;
			const std::byte* high = low + count;
			uint16_t value = 0;
			for (size_t vertex = 0; vertex < count; ++vertex)
			{
				value = static_cast<uint16_t>(
					value + (std::to_integer<uint32_t>(low[vertex]) | (std::to_integer<uint32_t>(high[vertex]) << 8)));
				if (stream < 3)
				{
					out.Positions[vertex * 3 + stream] = value;
				}
				else
				{
					out.Normals[vertex * 2 + stream - 3] = static_cast<int16_t>(value);
				}
			}
		}
	}

	Result<std::vector<std::byte>> EncodeVertexCache(
		uint32_t vertexCount, float frameRate, std::span<const glm::vec3> positions, std::span<const glm::vec3> normals)
	{
		if (vertexCount == 0 || vertexCount > MaxVertexCacheVertices)
		{
			return Error::Format("{} vertices: a cache has 1 to {}", vertexCount, MaxVertexCacheVertices);
		}
		if (!(frameRate > 0.0f && frameRate <= MaxVertexCacheFrameRate))
		{
			return Error::Format("the frame rate is {}, not above 0 and up to {}", frameRate, MaxVertexCacheFrameRate);
		}
		const size_t frameCount = positions.size() / vertexCount;
		if (frameCount == 0 || frameCount > MaxVertexCacheFrames || positions.size() % vertexCount != 0
		    || normals.size() != positions.size())
		{
			return Error::Format(
				"{} positions and {} normals are not 1 to {} frames of {} vertices", positions.size(), normals.size(),
				MaxVertexCacheFrames, vertexCount);
		}

		std::vector<std::byte> file;
		for (const char letter : Magic)
		{
			file.push_back(static_cast<std::byte>(letter));
		}
		Put32(file, Version);
		Put32(file, vertexCount);
		Put32(file, static_cast<uint32_t>(frameCount));
		PutFloat(file, frameRate);
		Put32(file, 0);
		file.resize(HeaderSize + frameCount * EntrySize);

		const size_t count = vertexCount;
		std::vector<std::byte> raw(count * BytesPerVertex);
		std::vector<std::byte> packed(static_cast<size_t>(LZ4_compressBound(static_cast<int>(raw.size()))));
		std::vector<uint16_t> values(count * Streams);
		std::vector<std::byte> entry;
		for (size_t frame = 0; frame < frameCount; ++frame)
		{
			const std::span<const glm::vec3> from = positions.subspan(frame * count, count);
			const std::span<const glm::vec3> turned = normals.subspan(frame * count, count);
			const AABB bounds = AABB::FromPoints(from);
			for (size_t vertex = 0; vertex < count; ++vertex)
			{
				const glm::vec3& position = from[vertex];
				const glm::vec3& normal = turned[vertex];
				if (!IsCoordinate(position.x) || !IsCoordinate(position.y) || !IsCoordinate(position.z)
				    || !IsCoordinate(normal.x) || !IsCoordinate(normal.y) || !IsCoordinate(normal.z))
				{
					return Error::Format(
						"vertex {} of frame {} is not within {}", vertex, frame, MaxVertexCacheCoordinate);
				}
				for (int axis = 0; axis < 3; ++axis)
				{
					values[static_cast<size_t>(axis) * count + vertex] =
						Quantize(position[axis], bounds.Min[axis], bounds.Max[axis]);
				}
				const glm::vec2 octahedron = ToOctahedron(normal);
				values[3 * count + vertex] = static_cast<uint16_t>(Snorm(octahedron.x));
				values[4 * count + vertex] = static_cast<uint16_t>(Snorm(octahedron.y));
			}
			// Each stream as differences from the vertex before, low bytes first and then high ones: neighbours are
			// close, so the high bytes are nearly all the same and compress well.
			for (size_t stream = 0; stream < Streams; ++stream)
			{
				std::byte* low = raw.data() + stream * 2 * count;
				std::byte* high = low + count;
				uint16_t previous = 0;
				for (size_t vertex = 0; vertex < count; ++vertex)
				{
					const uint16_t value = values[stream * count + vertex];
					const auto difference = static_cast<uint16_t>(value - previous);
					previous = value;
					low[vertex] = static_cast<std::byte>(difference & 0xFFu);
					high[vertex] = static_cast<std::byte>(difference >> 8);
				}
			}
			const int size = LZ4_compress_default(
				reinterpret_cast<const char*>(raw.data()), reinterpret_cast<char*>(packed.data()),
				static_cast<int>(raw.size()), static_cast<int>(packed.size()));
			GB_CORE_VERIFY(size > 0, "LZ4 cannot compress {} bytes", raw.size());
			entry.clear();
			Put32(entry, static_cast<uint32_t>(size));
			for (int axis = 0; axis < 3; ++axis)
			{
				PutFloat(entry, bounds.Min[axis]);
			}
			for (int axis = 0; axis < 3; ++axis)
			{
				PutFloat(entry, bounds.Max[axis]);
			}
			std::copy(
				entry.begin(), entry.end(), file.begin() + static_cast<std::ptrdiff_t>(HeaderSize + frame * EntrySize));
			file.insert(file.end(), packed.begin(), packed.begin() + size);
		}
		return file;
	}

	Result<Ref<Asset>> VertexCacheImporter::Load(const AssetLoadContext& context) const
	{
		Result<Buffer> bytes = context.Vfs.ReadBinary(context.Record.Path);
		if (!bytes)
		{
			return bytes.GetError();
		}
		const auto* begin = static_cast<const std::byte*>(bytes->Data());
		Result<Ref<VertexCache>> cache = VertexCache::Parse(std::vector<std::byte>(begin, begin + bytes->Size()));
		if (!cache)
		{
			return AddSource(context.Record.Path, cache.GetError());
		}
		return Ref<Asset>(std::move(*cache));
	}
}
