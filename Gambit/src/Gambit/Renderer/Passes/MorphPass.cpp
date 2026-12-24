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
			return Error("NVRHI could not create the streams of a morphed mesh (see the log)");
		}
		Result<nvrhi::BindingSetHandle> bindings = CreateBindingSet(
			m_Device, m_Layout,
			{ nvrhi::BindingSetItem::StructuredBuffer_SRV(0, mesh.MorphDeltas),
		      nvrhi::BindingSetItem::StructuredBuffer_SRV(1, mesh.Attributes),
		      nvrhi::BindingSetItem::StructuredBuffer_UAV(2, created.Positions),
		      nvrhi::BindingSetItem::StructuredBuffer_UAV(3, created.Attributes),
		      nvrhi::BindingSetItem::PushConstants(4, sizeof(Gpu::MorphConstants)) });
		if (!bindings)
		{
			return bindings.GetError();
		}
		created.Bindings = *bindings;
		instance = std::move(created);
		return {};
	}

	Result<MorphStreams>
	MorphPass::Add(const MorphInstance& instance, const GpuMesh& mesh, std::span<const float> weights)
	{
		GB_CORE_ASSERT(
			mesh.MorphDeltas != nullptr && weights.size() == mesh.Morphs.size(), "one weight per morph target");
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
		if (!std::ranges::equal(entry.Weights, weights))
		{
			m_Pending.push_back({ &entry, &mesh, std::vector<float>(weights.begin(), weights.end()) });
		}
		return MorphStreams{ entry.Positions, entry.Attributes };
	}

	Result<void> MorphPass::Record(nvrhi::ICommandList& commandList)
	{
		if (!m_Pending.empty() && !m_Pipeline)
		{
			const std::array layouts = { m_Layout };
			Result<nvrhi::ComputePipelineHandle> created = CreateComputePipeline(m_Device, "Morph.comp", layouts);
			if (!created)
			{
				return created.GetError();
			}
			m_Pipeline = *created;
		}
		for (const Pending& pending : m_Pending)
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
		return {};
	}

	uint32_t MorphPass::Commit()
	{
		for (Pending& pending : m_Pending)
		{
			pending.Target->Weights = std::move(pending.Weights);
		}
		const auto deformed = static_cast<uint32_t>(m_Pending.size());
		m_Pending.clear();
		return deformed;
	}
}
