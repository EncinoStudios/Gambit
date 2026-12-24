#pragma once

#include "Gambit/Asset/Asset.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Core/UUID.h"
#include "Gambit/Renderer/RenderResources.h"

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

	// The compute pass that applies morph targets (D-140). Every instance has streams of its own, which every later
	// pass of a frame draws instead of the mesh's; they are written again only when the weights or the mesh changed, so
	// several views of one frame and weights that stand still cost one deformation. Per render call: BeginRender, Add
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
			std::vector<float> Weights; // what the streams hold; empty: nothing yet
			uint64_t UsedRender = 0;
		};

		struct Pending
		{
			Instance* Target = nullptr;
			const GpuMesh* Mesh = nullptr;
			std::vector<float> Weights;
		};

		[[nodiscard]] Result<void> Create(Instance& instance, const GpuMesh& mesh);

		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_Layout;
		nvrhi::ComputePipelineHandle m_Pipeline; // made when the first mesh is deformed
		std::map<MorphInstance, Instance> m_Instances;
		std::vector<Pending> m_Pending;
		uint64_t m_Render = 0;
	};
}
