#pragma once

#include "Gambit/Asset/Asset.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Math/Bounds.h"
#include "Gambit/Math/Math.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Gambit
{
	// A range of a mesh drawn with one material: indices [BaseIndex, BaseIndex + IndexCount) of the mesh's index
	// list, which refer to vertices [BaseVertex, BaseVertex + VertexCount) (indices are absolute, not relative to
	// BaseVertex).
	struct Submesh
	{
		std::string Name;
		uint32_t BaseIndex = 0;
		uint32_t IndexCount = 0;
		uint32_t BaseVertex = 0;
		uint32_t VertexCount = 0;
		uint32_t MaterialSlot = 0; // index into MeshData::Materials
		AABB Bounds;               // of the submesh's vertices (MeshUtils::ComputeBounds)
	};

	// What binds a mesh to a skeleton (D-116). MeshData::Joints are indices of the skeleton's joints.
	struct MeshSkin
	{
		AssetHandle Skeleton;
		// Mesh space to joint space, per joint of the skeleton (the identity for joints the skin does not use).
		std::vector<glm::mat4> InverseBind;
		// Per joint, the box in mesh space of the vertices the joint moves (empty for joints that move none): the
		// bounds of a posed mesh are the union of these boxes under the pose (D-120). Computed by MeshSource.
		std::vector<AABB> JointBounds;
	};

	// A morph target (D-140), stored sparsely: the vertices it moves, ascending, and what it adds to each at weight 1.
	struct MorphTarget
	{
		std::string Name; // unique in its mesh, not empty
		std::vector<uint32_t> Vertices;
		std::vector<glm::vec3> Positions; // one per entry of Vertices
		std::vector<glm::vec3> Normals;   // empty (the target keeps the mesh's), or one per entry
		std::vector<glm::vec3> Tangents;  // empty, or one per entry
		AABB Bounds;                      // of the position deltas and no movement; computed by MeshSource
	};

	// The CPU data of a triangle mesh, for the code that builds meshes (importers, MeshFactory, tools). Every vertex
	// stream other than Positions is either empty or has one entry per position. Triangles are counter-clockwise when
	// seen from the side their normals point to (glTF's convention; the renderer flips its front-face setting to match
	// NVRHI's clockwise default). Tangents are xyz plus the bitangent sign in w (MikkTSpace: bitangent = sign *
	// cross(normal, tangent)).
	struct MeshData
	{
		std::vector<glm::vec3> Positions;
		std::vector<glm::vec3> Normals;
		std::vector<glm::vec4> Tangents;
		std::vector<glm::vec2> UV0;
		std::vector<glm::vec2> UV1;
		std::vector<glm::vec4> Colors;    // linear RGBA, multiplied with the base color
		std::vector<glm::u16vec4> Joints; // skinning (T14): four joint indices per vertex
		std::vector<glm::vec4> Weights;   // and their weights
		std::vector<uint32_t> Indices;    // three per triangle
		std::vector<Submesh> Submeshes;
		std::vector<AssetHandle> Materials; // the default material of each slot (null: the default material)
		AABB Bounds;
		BoundingSphere Sphere;
		std::optional<MeshSkin> Skin; // skinned meshes: then Joints and Weights are present
		std::vector<MorphTarget> Morphs;
		std::vector<float> MorphWeights; // the default weight of every morph target
		// The vertex of the mesh's source that each vertex came from: of a glTF mesh the vertices of the POSITION
		// accessors of its primitives, one after the other. A vertex cache has one entry per source vertex (D-141).
		// Empty when every vertex is its own source; else one per vertex, below SourceVertexCount.
		std::vector<uint32_t> SourceVertices;
		uint32_t SourceVertexCount = 0; // with SourceVertices only

		[[nodiscard]] size_t GetSourceVertexCount() const noexcept
		{
			return SourceVertices.empty() ? Positions.size() : SourceVertexCount;
		}
		[[nodiscard]] uint32_t GetSourceVertex(size_t vertex) const noexcept
		{
			return SourceVertices.empty() ? static_cast<uint32_t>(vertex) : SourceVertices[vertex];
		}

		[[nodiscard]] size_t GetVertexCount() const noexcept { return Positions.size(); }
		// Checks the invariants above: stream sizes, index count a multiple of three, indices inside their submesh's
		// vertex range, submesh ranges inside the lists, material slots that exist, finite positions, morph targets of
		// vertices that exist. The error says what is wrong.
		[[nodiscard]] Result<void> Validate() const;
	};

	// A mesh asset (D-014): validated MeshData with its bounds. The renderer uploads it as a GPU Mesh
	// (RenderResources). Meshes are sub-assets of models (D-038) or built-in (MeshFactory, D-039).
	class MeshSource final : public Asset
	{
	public:
		static constexpr AssetType StaticType = AssetType::Mesh;

		// `data` must pass MeshData::Validate (verified); its bounds are computed from the positions.
		explicit MeshSource(MeshData data);

		[[nodiscard]] AssetType GetType() const noexcept override { return StaticType; }
		// The default materials of the slots and the skeleton of a skinned mesh.
		[[nodiscard]] std::vector<AssetHandle> GetDependencies() const override;

		[[nodiscard]] const MeshData& GetData() const noexcept { return m_Data; }
		[[nodiscard]] const std::vector<Submesh>& GetSubmeshes() const noexcept { return m_Data.Submeshes; }
		[[nodiscard]] const std::vector<AssetHandle>& GetMaterials() const noexcept { return m_Data.Materials; }
		[[nodiscard]] const std::vector<MorphTarget>& GetMorphs() const noexcept { return m_Data.Morphs; }
		// The index of the morph target of a name.
		[[nodiscard]] std::optional<uint32_t> FindMorph(std::string_view name) const;
		[[nodiscard]] const AABB& GetBounds() const noexcept { return m_Data.Bounds; }
		[[nodiscard]] const BoundingSphere& GetBoundingSphere() const noexcept { return m_Data.Sphere; }
		[[nodiscard]] size_t GetVertexCount() const noexcept { return m_Data.Positions.size(); }
		[[nodiscard]] size_t GetIndexCount() const noexcept { return m_Data.Indices.size(); }

	private:
		MeshData m_Data;
	};
}
