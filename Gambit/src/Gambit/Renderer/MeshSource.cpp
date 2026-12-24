#include "gbpch.h"

#include "Gambit/Renderer/MeshSource.h"

#include "Gambit/Renderer/MeshUtils.h"

#include <set>

namespace Gambit
{
	namespace
	{
		template<typename T>
		Result<void> CheckStream(const std::vector<T>& stream, size_t vertexCount, std::string_view name)
		{
			if (!stream.empty() && stream.size() != vertexCount)
			{
				return Error::Format(
					"the {} stream has {} entries for {} vertices (it must be empty or have one per vertex)", name,
					stream.size(), vertexCount);
			}
			return {};
		}
	}

	Result<void> MeshData::Validate() const
	{
		const size_t vertexCount = Positions.size();
		if (vertexCount == 0 || Indices.empty() || Submeshes.empty())
		{
			return Error("a mesh needs vertices, indices and at least one submesh");
		}
		if (vertexCount > std::numeric_limits<uint32_t>::max() || Indices.size() > std::numeric_limits<uint32_t>::max())
		{
			return Error("a mesh holds at most 2^32 - 1 vertices and indices");
		}
		for (const Result<void>& check :
		     { CheckStream(Normals, vertexCount, "normal"), CheckStream(Tangents, vertexCount, "tangent"),
		       CheckStream(UV0, vertexCount, "UV0"), CheckStream(UV1, vertexCount, "UV1"),
		       CheckStream(Colors, vertexCount, "color"), CheckStream(Joints, vertexCount, "joint"),
		       CheckStream(Weights, vertexCount, "weight") })
		{
			if (!check)
			{
				return check;
			}
		}
		if (Joints.empty() != Weights.empty())
		{
			return Error("joints and weights come together");
		}
		if (Skin.has_value())
		{
			if (Joints.empty() || Skin->InverseBind.empty())
			{
				return Error("a skinned mesh needs joints, weights and inverse bind matrices");
			}
			for (const glm::u16vec4& joints : Joints)
			{
				for (int i = 0; i < 4; ++i)
				{
					if (joints[i] >= Skin->InverseBind.size())
					{
						return Error::Format("a vertex refers to joint {} of {}", joints[i], Skin->InverseBind.size());
					}
				}
			}
			for (const glm::vec4& weights : Weights)
			{
				for (int i = 0; i < 4; ++i)
				{
					if (!(weights[i] >= 0.0f) || !std::isfinite(weights[i]))
					{
						return Error("a skin weight is negative or not finite");
					}
				}
			}
			for (const glm::mat4& matrix : Skin->InverseBind)
			{
				for (int column = 0; column < 4; ++column)
				{
					for (int row = 0; row < 4; ++row)
					{
						if (!std::isfinite(matrix[column][row]))
						{
							return Error("an inverse bind matrix is not finite");
						}
					}
				}
			}
		}
		if (!SourceVertices.empty()
		    && (SourceVertices.size() != vertexCount || std::ranges::any_of(SourceVertices, [this](uint32_t source) {
					return source >= SourceVertexCount;
				})))
		{
			return Error("the source vertices are not one per vertex below their count");
		}
		if (MorphWeights.size() != Morphs.size())
		{
			return Error::Format("{} morph targets have {} default weights", Morphs.size(), MorphWeights.size());
		}
		std::set<std::string_view> names;
		for (size_t index = 0; index < Morphs.size(); ++index)
		{
			const MorphTarget& target = Morphs[index];
			const size_t moved = target.Vertices.size();
			if (target.Name.empty() || !names.insert(target.Name).second)
			{
				return Error::Format("morph target {} has no name of its own", index);
			}
			if (!std::isfinite(MorphWeights[index]))
			{
				return Error::Format("the default weight of morph target {} is not finite", index);
			}
			if (target.Positions.size() != moved || (!target.Normals.empty() && target.Normals.size() != moved)
			    || (!target.Tangents.empty() && target.Tangents.size() != moved))
			{
				return Error::Format("morph target {} does not have one delta per vertex it moves", index);
			}
			for (size_t entry = 0; entry < moved; ++entry)
			{
				if (target.Vertices[entry] >= vertexCount
				    || (entry > 0 && target.Vertices[entry] <= target.Vertices[entry - 1]))
				{
					return Error::Format("the vertices of morph target {} are not ascending vertices", index);
				}
			}
			for (const std::vector<glm::vec3>* deltas : { &target.Positions, &target.Normals, &target.Tangents })
			{
				if (std::ranges::any_of(*deltas, [](const glm::vec3& delta) {
						return !std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z);
					}))
				{
					return Error::Format("a delta of morph target {} is not finite", index);
				}
			}
		}
		if (Indices.size() % 3 != 0)
		{
			return Error::Format("{} indices are not whole triangles", Indices.size());
		}
		for (const glm::vec3& position : Positions)
		{
			if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
			{
				return Error("a vertex position is not finite");
			}
		}
		for (size_t index = 0; index < Submeshes.size(); ++index)
		{
			const Submesh& submesh = Submeshes[index];
			const uint64_t indexEnd = uint64_t(submesh.BaseIndex) + submesh.IndexCount;
			const uint64_t vertexEnd = uint64_t(submesh.BaseVertex) + submesh.VertexCount;
			if (submesh.IndexCount == 0 || submesh.IndexCount % 3 != 0 || indexEnd > Indices.size())
			{
				return Error::Format("submesh {} has an invalid index range", index);
			}
			if (submesh.VertexCount == 0 || vertexEnd > vertexCount)
			{
				return Error::Format("submesh {} has an invalid vertex range", index);
			}
			if (submesh.MaterialSlot >= Materials.size())
			{
				return Error::Format(
					"submesh {} uses material slot {} of {}", index, submesh.MaterialSlot, Materials.size());
			}
			for (uint64_t i = submesh.BaseIndex; i < indexEnd; ++i)
			{
				const uint32_t vertex = Indices[i];
				if (vertex < submesh.BaseVertex || vertex >= vertexEnd)
				{
					return Error::Format(
						"index {} of submesh {} refers to vertex {}, outside its vertex range", i, index, vertex);
				}
			}
		}
		return {};
	}

	MeshSource::MeshSource(MeshData data)
		: m_Data(std::move(data))
	{
		const Result<void> valid = m_Data.Validate();
		GB_CORE_VERIFY(valid.HasValue(), "invalid mesh data: {}", valid.GetError().Message);
		// Computed here rather than trusted: empty bounds from a builder that forgot them would cull the mesh forever.
		MeshUtils::ComputeBounds(m_Data);
		for (MorphTarget& target : m_Data.Morphs)
		{
			target.Bounds = AABB{ glm::vec3(0.0f), glm::vec3(0.0f) };
			for (const glm::vec3& delta : target.Positions)
			{
				target.Bounds.Expand(delta);
			}
		}
		if (m_Data.Skin.has_value())
		{
			std::vector<AABB>& bounds = m_Data.Skin->JointBounds;
			bounds.assign(m_Data.Skin->InverseBind.size(), AABB{});
			for (size_t vertex = 0; vertex < m_Data.Positions.size(); ++vertex)
			{
				for (int i = 0; i < 4; ++i)
				{
					if (m_Data.Weights[vertex][i] > 0.0f)
					{
						bounds[m_Data.Joints[vertex][i]].Expand(m_Data.Positions[vertex]);
					}
				}
			}
		}
	}

	std::optional<uint32_t> MeshSource::FindMorph(std::string_view name) const
	{
		const auto found = std::ranges::find(m_Data.Morphs, name, &MorphTarget::Name);
		if (found == m_Data.Morphs.end())
		{
			return std::nullopt;
		}
		return static_cast<uint32_t>(found - m_Data.Morphs.begin());
	}

	std::vector<AssetHandle> MeshSource::GetDependencies() const
	{
		std::set<AssetHandle> handles;
		for (const AssetHandle handle : m_Data.Materials)
		{
			if (handle.IsValid())
			{
				handles.insert(handle);
			}
		}
		if (m_Data.Skin.has_value() && m_Data.Skin->Skeleton.IsValid())
		{
			handles.insert(m_Data.Skin->Skeleton);
		}
		return { handles.begin(), handles.end() };
	}
}
