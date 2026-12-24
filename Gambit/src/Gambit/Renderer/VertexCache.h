#pragma once

#include "Gambit/Asset/IAssetImporter.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Math/Bounds.h"
#include "Gambit/Math/Math.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Vertex caches (D-141): positions and normals of a mesh's vertices for every frame of a baked animation, in the
// `.gvcache` format of docs/guides/FileFormats.md. Vertex i of a cache is source vertex i of the mesh it deforms
// (MeshData::SourceVertices).

namespace Gambit
{
	inline constexpr uint32_t MaxVertexCacheVertices = 1u << 22;
	inline constexpr uint32_t MaxVertexCacheFrames = 100000;
	inline constexpr float MaxVertexCacheFrameRate = 1000.0f;
	inline constexpr float MaxVertexCacheCoordinate = 1.0e6f;

	// One frame as it is stored: positions as 16 bits per axis within the bounds of the frame, normals octahedral.
	struct VertexCacheFrame
	{
		std::vector<uint16_t> Positions; // three per vertex
		std::vector<int16_t> Normals;    // two per vertex
		AABB Bounds;

		[[nodiscard]] glm::vec3 GetPosition(uint32_t vertex) const;
		[[nodiscard]] glm::vec3 GetNormal(uint32_t vertex) const;
	};

	// The two frames that a time of a cache lies between, and how far it is towards the second.
	struct VertexCacheSample
	{
		uint32_t From = 0;
		uint32_t To = 0;
		float Blend = 0.0f;
	};

	// Seconds from the first frame to the end: a loop goes on from the last frame to the first one, a cache that does
	// not loop stops at the last.
	[[nodiscard]] double GetVertexCacheDuration(uint32_t frames, float frameRate, bool loop) noexcept;
	// The sample of `time`, which is wrapped for a loop and clamped otherwise.
	[[nodiscard]] VertexCacheSample
	SampleVertexCache(double time, uint32_t frames, float frameRate, bool loop) noexcept;

	// A vertex cache asset: the file, checked as a whole when it is loaded, of which frames are decoded as needed.
	class VertexCache final : public Asset
	{
	public:
		static constexpr AssetType StaticType = AssetType::VertexCache;

		// The bytes of a `.gvcache` file. An error says what is wrong with it.
		[[nodiscard]] static Result<Ref<VertexCache>> Parse(std::vector<std::byte> file);

		[[nodiscard]] AssetType GetType() const noexcept override { return StaticType; }
		[[nodiscard]] uint32_t GetVertexCount() const noexcept { return m_VertexCount; }
		[[nodiscard]] uint32_t GetFrameCount() const noexcept { return static_cast<uint32_t>(m_Frames.size()); }
		[[nodiscard]] float GetFrameRate() const noexcept { return m_FrameRate; }
		[[nodiscard]] size_t GetFileSize() const noexcept { return m_File.size(); }
		[[nodiscard]] const AABB& GetFrameBounds(uint32_t frame) const { return m_Frames[frame].Bounds; }
		// Around all frames.
		[[nodiscard]] const AABB& GetBounds() const noexcept { return m_Bounds; }
		[[nodiscard]] double GetDuration(bool loop) const noexcept
		{
			return GetVertexCacheDuration(GetFrameCount(), m_FrameRate, loop);
		}
		// Decodes frame `frame` into `out`, whose storage is reused.
		void DecodeFrame(uint32_t frame, VertexCacheFrame& out) const;

	private:
		struct Frame
		{
			size_t Offset = 0;
			size_t Size = 0;
			AABB Bounds;
		};

		VertexCache() = default;
		[[nodiscard]] bool Decompress(const Frame& frame, std::vector<std::byte>& raw) const;

		std::vector<std::byte> m_File;
		std::vector<Frame> m_Frames;
		AABB m_Bounds;
		uint32_t m_VertexCount = 0;
		float m_FrameRate = 0.0f;
	};

	// The `.gvcache` file of an animation: `positions` and `normals` hold `vertexCount` entries per frame, one frame
	// after the other. The same input gives the same bytes. Fails for numbers beyond the limits above or not finite.
	[[nodiscard]] Result<std::vector<std::byte>> EncodeVertexCache(
		uint32_t vertexCount, float frameRate, std::span<const glm::vec3> positions,
		std::span<const glm::vec3> normals);

	// Loads .gvcache files, through the VFS.
	class VertexCacheImporter final : public IAssetImporter
	{
	public:
		[[nodiscard]] AssetType GetType() const noexcept override { return AssetType::VertexCache; }
		[[nodiscard]] Result<Ref<Asset>> Load(const AssetLoadContext& context) const override;
	};
}
