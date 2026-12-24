#include "gbpch.h"

#include "Gambit/Renderer/Passes/MorphPass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"

namespace Gambit
{
	namespace
	{
		constexpr uint32_t GroupSize = 64;
		constexpr uint32_t MaxGroups = 65535; // what every Vulkan device can dispatch at once

		// Dispatches the shader over `count` elements from `first`, as often as it takes.
		void Dispatch(nvrhi::ICommandList& commandList, Gpu::MorphConstants constants, uint32_t first, uint32_t count)
		{
			while (count > 0)
			{
				constants.First = first;
				constants.Count = std::min(count, MaxGroups * GroupSize);
				commandList.setPushConstants(&constants, sizeof(constants));
				commandList.dispatch((constants.Count + GroupSize - 1) / GroupSize);
				first += constants.Count;
				count -= constants.Count;
			}
		}
	}

	MorphPass::MorphPass(GraphicsDevice& device)
		: m_Device(device)
	{
		Result<nvrhi::BindingLayoutHandle> layout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Compute, 0,
				{ nvrhi::BindingLayoutItem::StructuredBuffer_SRV(0), nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1),
		          nvrhi::BindingLayoutItem::StructuredBuffer_UAV(2), nvrhi::BindingLayoutItem::StructuredBuffer_UAV(3),
		          nvrhi::BindingLayoutItem::PushConstants(4, sizeof(Gpu::MorphConstants)) }));
		GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
		m_Layout = *layout;
		Result<nvrhi::BindingLayoutHandle> cacheLayout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Compute, 0,
				{ nvrhi::BindingLayoutItem::StructuredBuffer_SRV(0), nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1),
		          nvrhi::BindingLayoutItem::StructuredBuffer_UAV(2), nvrhi::BindingLayoutItem::StructuredBuffer_UAV(3),
		          nvrhi::BindingLayoutItem::PushConstants(4, sizeof(Gpu::VertexCacheConstants)) }));
		GB_CORE_VERIFY(cacheLayout.HasValue(), "{}", cacheLayout.GetError().Message);
		m_CacheLayout = *cacheLayout;
	}

	void MorphPass::BeginRender()
	{
		++m_Render;
		m_Pending.clear();
		std::erase_if(m_Instances, [this](const auto& entry) {
			return m_Render - entry.second.UsedRender > IdleRendersBeforeRelease;
		});
	}

	Result<void> MorphPass::Create(Instance& instance, const GpuMesh& mesh)
	{
		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		const auto makeStream = [&](const nvrhi::BufferHandle& like, const char* name) {
			return device.createBuffer(nvrhi::BufferDesc()
			                               .setByteSize(like->getDesc().byteSize)
			                               .setStructStride(sizeof(float))
			                               .setCanHaveUAVs(true)
			                               .setIsVertexBuffer(true)
			                               .setInitialState(nvrhi::ResourceStates::VertexBuffer)
			                               .setKeepInitialState(true)
			                               .setDebugName(name));
		};
		Instance created;
		created.Source = mesh.Positions;
		created.Positions = makeStream(mesh.Positions, "Morphed positions");
		created.Attributes = makeStream(mesh.Attributes, "Morphed attributes");
		if (!created.Positions || !created.Attributes)
		{
			return Error("NVRHI could not create the streams of a deformed mesh (see the log)");
		}
		instance = std::move(created);
		return {};
	}

	Result<MorphPass::Instance*> MorphPass::Prepare(const MorphInstance& instance, const GpuMesh& mesh)
	{
		Instance& entry = m_Instances[instance];
		if (entry.Source != mesh.Positions)
		{
			if (Result<void> created = Create(entry, mesh); !created)
			{
				m_Instances.erase(instance);
				return created.GetError();
			}
		}
		entry.UsedRender = m_Render;
		return &entry;
	}

	Result<MorphStreams>
	MorphPass::Add(const MorphInstance& instance, const GpuMesh& mesh, std::span<const float> weights)
	{
		GB_CORE_ASSERT(
			mesh.MorphDeltas != nullptr && weights.size() == mesh.Morphs.size(), "one weight per morph target");
		const Result<Instance*> prepared = Prepare(instance, mesh);
		if (!prepared)
		{
			return prepared.GetError();
		}
		Instance& entry = **prepared;
		if (!entry.Bindings)
		{
			Result<nvrhi::BindingSetHandle> bindings = CreateBindingSet(
				m_Device, m_Layout,
				{ nvrhi::BindingSetItem::StructuredBuffer_SRV(0, mesh.MorphDeltas),
			      nvrhi::BindingSetItem::StructuredBuffer_SRV(1, mesh.Attributes),
			      nvrhi::BindingSetItem::StructuredBuffer_UAV(2, entry.Positions),
			      nvrhi::BindingSetItem::StructuredBuffer_UAV(3, entry.Attributes),
			      nvrhi::BindingSetItem::PushConstants(4, sizeof(Gpu::MorphConstants)) });
			if (!bindings)
			{
				return bindings.GetError();
			}
			entry.Bindings = *bindings;
		}
		if (entry.Cache != nullptr || !std::ranges::equal(entry.Weights, weights))
		{
			m_Pending.push_back({ &entry, &mesh, std::vector<float>(weights.begin(), weights.end()), nullptr, {}, {} });
		}
		return MorphStreams{ entry.Positions, entry.Attributes };
	}

	Result<void> MorphPass::CreateFrames(Instance& instance, const GpuMesh& mesh, const Ref<VertexCache>& cache)
	{
		const size_t bytes = size_t{ 2 } * 3 * sizeof(uint32_t) * mesh.VertexCount;
		instance.Frames =
			m_Device.GetNvrhiDevice()->createBuffer(nvrhi::BufferDesc()
		                                                .setByteSize(bytes)
		                                                .setStructStride(sizeof(uint32_t))
		                                                .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                                .setKeepInitialState(true)
		                                                .setDebugName("Vertex cache frames"));
		if (!instance.Frames)
		{
			return Error("NVRHI could not create the frames of a vertex cache (see the log)");
		}
		Result<nvrhi::BindingSetHandle> bindings = CreateBindingSet(
			m_Device, m_CacheLayout,
			{ nvrhi::BindingSetItem::StructuredBuffer_SRV(0, instance.Frames),
		      nvrhi::BindingSetItem::StructuredBuffer_SRV(1, mesh.Attributes),
		      nvrhi::BindingSetItem::StructuredBuffer_UAV(2, instance.Positions),
		      nvrhi::BindingSetItem::StructuredBuffer_UAV(3, instance.Attributes),
		      nvrhi::BindingSetItem::PushConstants(4, sizeof(Gpu::VertexCacheConstants)) });
		if (!bindings)
		{
			return bindings.GetError();
		}
		instance.CacheBindings = *bindings;
		instance.FramesOf = cache;
		instance.SlotFrames = {};
		return {};
	}

	Result<MorphStreams> MorphPass::AddCache(
		const MorphInstance& instance, const GpuMesh& mesh, const Ref<VertexCache>& cache,
		const VertexCacheSample& sample)
	{
		GB_CORE_ASSERT(
			cache != nullptr && cache->GetVertexCount() == mesh.SourceVertexCount,
			"a vertex cache has one entry per source vertex of its mesh");
		const Result<Instance*> prepared = Prepare(instance, mesh);
		if (!prepared)
		{
			return prepared.GetError();
		}
		Instance& entry = **prepared;
		if (entry.FramesOf != cache)
		{
			if (Result<void> created = CreateFrames(entry, mesh, cache); !created)
			{
				return created.GetError();
			}
		}
		if (entry.Cache != cache || entry.Sample.From != sample.From || entry.Sample.To != sample.To
		    || entry.Sample.Blend != sample.Blend)
		{
			m_Pending.push_back({ &entry, &mesh, {}, cache, sample, {} });
		}
		return MorphStreams{ entry.Positions, entry.Attributes };
	}

	Result<void> MorphPass::Record(nvrhi::ICommandList& commandList)
	{
		const auto makePipeline = [this](
									  nvrhi::ComputePipelineHandle& pipeline, std::string_view shader,
									  const nvrhi::BindingLayoutHandle& layout) -> Result<void> {
			if (pipeline)
			{
				return {};
			}
			const std::array layouts = { layout };
			Result<nvrhi::ComputePipelineHandle> created = CreateComputePipeline(m_Device, shader, layouts);
			if (!created)
			{
				return created.GetError();
			}
			pipeline = *created;
			return {};
		};
		for (Pending& pending : m_Pending)
		{
			if (pending.Cache != nullptr)
			{
				if (Result<void> made = makePipeline(m_CachePipeline, "VertexCache.comp", m_CacheLayout); !made)
				{
					return made;
				}
				if (Result<void> recorded = RecordCache(commandList, pending); !recorded)
				{
					return recorded;
				}
				continue;
			}
			if (Result<void> made = makePipeline(m_Pipeline, "Morph.comp", m_Layout); !made)
			{
				return made;
			}
			RecordMorph(commandList, pending);
		}
		return {};
	}

	Result<void> MorphPass::RecordCache(nvrhi::ICommandList& commandList, Pending& pending)
	{
		const GpuMesh& mesh = *pending.Mesh;
		Instance& instance = *pending.Target;
		const VertexCache& cache = *pending.Cache;
		const std::array<uint32_t, 2> frames = { pending.Sample.From, pending.Sample.To };

		// A frame that a slot holds stays where it is; playing on, only the new one is uploaded.
		std::array<std::optional<uint32_t>, 2> slots = instance.SlotFrames;
		std::array<uint32_t, 2> slotOf{};
		for (size_t index = 0; index < 2; ++index)
		{
			const auto found = std::ranges::find(slots, std::optional(frames[index]));
			if (found != slots.end())
			{
				slotOf[index] = static_cast<uint32_t>(found - slots.begin());
				continue;
			}
			// The slot that the other frame does not need.
			const uint32_t slot = slots[0] == frames[1 - index] ? 1 : 0;
			cache.DecodeFrame(frames[index], m_Decoded);
			m_Words.resize(size_t{ mesh.VertexCount } * 3);
			for (size_t vertex = 0; vertex < mesh.VertexCount; ++vertex)
			{
				const size_t source = mesh.SourceVertices.empty() ? vertex : mesh.SourceVertices[vertex];
				m_Words[vertex * 3] = m_Decoded.Positions[source * 3]
					| (static_cast<uint32_t>(m_Decoded.Positions[source * 3 + 1]) << 16);
				m_Words[vertex * 3 + 1] = m_Decoded.Positions[source * 3 + 2];
				m_Words[vertex * 3 + 2] = static_cast<uint16_t>(m_Decoded.Normals[source * 2])
					| (static_cast<uint32_t>(static_cast<uint16_t>(m_Decoded.Normals[source * 2 + 1])) << 16);
			}
			commandList.writeBuffer(
				instance.Frames, m_Words.data(), m_Words.size() * sizeof(uint32_t),
				uint64_t{ slot } * m_Words.size() * sizeof(uint32_t));
			// Until the list is submitted the slot holds nothing that can be relied on.
			instance.SlotFrames[slot].reset();
			slots[slot] = frames[index];
			slotOf[index] = slot;
		}
		pending.SlotFrames = slots;

		// The positions are written whole; the other attributes keep their texture coordinates and colors.
		commandList.copyBuffer(instance.Attributes, 0, mesh.Attributes, 0, mesh.Attributes->getDesc().byteSize);
		const AABB& from = cache.GetFrameBounds(frames[0]);
		const AABB& to = cache.GetFrameBounds(frames[1]);
		Gpu::VertexCacheConstants constants;
		constants.FromMin = glm::vec4(from.Min, pending.Sample.Blend);
		constants.FromExtent = glm::vec4(from.Max - from.Min, 0.0f);
		constants.ToMin = glm::vec4(to.Min, 0.0f);
		constants.ToExtent = glm::vec4(to.Max - to.Min, 0.0f);
		constants.FromVertex = slotOf[0] * mesh.VertexCount;
		constants.ToVertex = slotOf[1] * mesh.VertexCount;
		commandList.setComputeState(
			nvrhi::ComputeState().setPipeline(m_CachePipeline).addBindingSet(instance.CacheBindings));
		for (uint32_t first = 0; first < mesh.VertexCount; first += MaxGroups * GroupSize)
		{
			constants.First = first;
			constants.Count = std::min(mesh.VertexCount - first, MaxGroups * GroupSize);
			commandList.setPushConstants(&constants, sizeof(constants));
			commandList.dispatch((constants.Count + GroupSize - 1) / GroupSize);
		}
		return {};
	}

	void MorphPass::RecordMorph(nvrhi::ICommandList& commandList, const Pending& pending) const
	{
		const GpuMesh& mesh = *pending.Mesh;
		const Instance& instance = *pending.Target;
		commandList.copyBuffer(instance.Positions, 0, mesh.Positions, 0, mesh.Positions->getDesc().byteSize);
		commandList.copyBuffer(instance.Attributes, 0, mesh.Attributes, 0, mesh.Attributes->getDesc().byteSize);
		const nvrhi::ComputeState state =
			nvrhi::ComputeState().setPipeline(m_Pipeline).addBindingSet(instance.Bindings);
		bool normals = false;
		for (size_t index = 0; index < mesh.Morphs.size(); ++index)
		{
			const GpuMorphTarget& target = mesh.Morphs[index];
			if (pending.Weights[index] == 0.0f || target.DeltaCount == 0)
			{
				continue;
			}
			// Setting the state again puts a barrier between the targets, which may move the same vertices.
			commandList.setComputeState(state);
			Dispatch(commandList, { 0, 0, 0, pending.Weights[index] }, target.FirstDelta, target.DeltaCount);
			normals = normals || target.MovesNormals;
		}
		if (normals)
		{
			commandList.setComputeState(state);
			Dispatch(commandList, { 1, 0, 0, 0.0f }, 0, mesh.VertexCount);
		}
	}

	uint32_t MorphPass::Commit()
	{
		for (Pending& pending : m_Pending)
		{
			Instance& instance = *pending.Target;
			instance.Weights = std::move(pending.Weights);
			instance.Cache = std::move(pending.Cache);
			instance.Sample = pending.Sample;
			if (instance.Cache != nullptr)
			{
				instance.SlotFrames = pending.SlotFrames;
			}
		}
		const auto deformed = static_cast<uint32_t>(m_Pending.size());
		m_Pending.clear();
		return deformed;
	}
}
