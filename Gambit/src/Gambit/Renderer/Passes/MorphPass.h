#pragma once

#include "Gambit/Asset/Asset.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Core/UUID.h"
#include "Gambit/Renderer/RenderResources.h"
#include "Gambit/Renderer/VertexCache.h"

#include <nvrhi/nvrhi.h>

#include <compare>
#include <cstdint>
#include <map>
#include <span>
#include <vector>

namespace Gambit
{
	class GraphicsDevice;

	// What draws a mesh with morph targets: an entity, or a node of a model that it draws whole.
	struct MorphInstance
	{
		UUID Entity;
		AssetHandle Mesh;
		uint32_t Node = 0;

		[[nodiscard]] auto operator<=>(const MorphInstance&) const = default;
	};

	// The deformed vertex streams of an instance, laid out like GpuMesh::Positions and Attributes.
	struct MorphStreams
	{
		nvrhi::IBuffer* Positions = nullptr;
		nvrhi::IBuffer* Attributes = nullptr;
	};

	// The compute pass that deforms meshes: it applies morph targets (D-140) or plays a vertex cache (D-141). Every
	// instance has streams of its own, which every later pass of a frame draws instead of the mesh's; they are written
	// again only when what they are made from changed, so several views of one frame and a shape that stands still cost
	// one deformation. Of a cache, the two frames in use are on the GPU. Per render call: BeginRender, Add or AddCache
	// for what is drawn, Record into the frame's command list, and Commit once that list was submitted.
	class MorphPass
	{
	public:
		// Render calls after which the streams of an instance that nobody added are released.
		static constexpr uint64_t IdleRendersBeforeRelease = 120;

		explicit MorphPass(GraphicsDevice& device);

		// Forgets what was added and not committed, and releases idle instances.
		void BeginRender();
		// The streams of `instance` with these weights, one per target of `mesh`, at least one of them not 0. They hold
		// the result once the recorded commands have run. `mesh` must stay alive until Record.
		[[nodiscard]] Result<MorphStreams>
		Add(const MorphInstance& instance, const GpuMesh& mesh, std::span<const float> weights);
		// The streams of `instance` at `sample` of `cache`, whose vertex count is the mesh's source vertex count.
		// `mesh` must stay alive until Record.
		[[nodiscard]] Result<MorphStreams> AddCache(
			const MorphInstance& instance, const GpuMesh& mesh, const Ref<VertexCache>& cache,
			const VertexCacheSample& sample);
		// Records the deformation of every added instance whose streams are out of date.
		[[nodiscard]] Result<void> Record(nvrhi::ICommandList& commandList);
		// The recorded commands were submitted: the streams count as up to date. Returns how many were deformed.
		uint32_t Commit();

		[[nodiscard]] size_t GetInstanceCount() const noexcept { return m_Instances.size(); }

	private:
		struct Instance
		{
			// The mesh the streams were made for, by its buffer: held, so that a new one is never mistaken for it.
			nvrhi::BufferHandle Source;
			nvrhi::BufferHandle Positions;
			nvrhi::BufferHandle Attributes;
			nvrhi::BindingSetHandle Bindings;
			// What the streams hold: the weights of the morph targets (empty: not morphed), or a sample of a cache.
			// Both empty: nothing yet.
			std::vector<float> Weights;
			Ref<VertexCache> Cache;
			VertexCacheSample Sample;
			// Of a cache: its bindings and the frames it has on the GPU, two slots of which SlotFrames says what they
			// hold (no frame: nothing).
			Ref<VertexCache> FramesOf;
			nvrhi::BufferHandle Frames;
			nvrhi::BindingSetHandle CacheBindings;
			std::array<std::optional<uint32_t>, 2> SlotFrames;
			uint64_t UsedRender = 0;
		};

		struct Pending
		{
			Instance* Target = nullptr;
			const GpuMesh* Mesh = nullptr;
			std::vector<float> Weights; // empty for a cache
			Ref<VertexCache> Cache;
			VertexCacheSample Sample;
			std::array<std::optional<uint32_t>, 2> SlotFrames; // once recorded
		};

		// The instance with streams for `mesh`.
		[[nodiscard]] Result<Instance*> Prepare(const MorphInstance& instance, const GpuMesh& mesh);
		[[nodiscard]] Result<void> CreateFrames(Instance& instance, const GpuMesh& mesh, const Ref<VertexCache>& cache);
		[[nodiscard]] Result<void> RecordCache(nvrhi::ICommandList& commandList, Pending& pending);
		void RecordMorph(nvrhi::ICommandList& commandList, const Pending& pending) const;
		[[nodiscard]] Result<void> Create(Instance& instance, const GpuMesh& mesh);

		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_Layout;
		nvrhi::ComputePipelineHandle m_Pipeline; // made when the first mesh is morphed
		nvrhi::BindingLayoutHandle m_CacheLayout;
		nvrhi::ComputePipelineHandle m_CachePipeline; // made when the first cache is played
		VertexCacheFrame m_Decoded;                   // storage for the frame being uploaded
		std::vector<uint32_t> m_Words;
		std::map<MorphInstance, Instance> m_Instances;
		std::vector<Pending> m_Pending;
		uint64_t m_Render = 0;
	};
}
