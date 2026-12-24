#pragma once

#include "Gambit/Asset/AssetType.h"
#include "Gambit/Core/Base.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Math/Bounds.h"
#include "Gambit/Renderer/EnvironmentBaker.h"
#include "Gambit/Renderer/GpuTypes.h"
#include "Gambit/Renderer/Material.h"
#include "Gambit/Renderer/MeshSource.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Renderer/Texture.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Gambit
{
	class AssetManager;
	class GraphicsDevice;

	// A texture on the GPU with the sampler its import settings ask for. The texture rests in the shader-resource
	// state.
	struct GpuTexture
	{
		nvrhi::TextureHandle Texture;
		nvrhi::SamplerHandle Sampler;
		uint32_t Width = 0;
		uint32_t Height = 0;
		uint32_t MipLevels = 1;
	};

	// Where the deltas of a morph target are in GpuMesh::MorphDeltas, and the box of its position deltas.
	struct GpuMorphTarget
	{
		uint32_t FirstDelta = 0;
		uint32_t DeltaCount = 0;
		bool MovesNormals = false; // normals or tangents
		AABB Bounds;
	};

	// A mesh on the GPU: positions in one vertex buffer, the other attributes interleaved in a second
	// (Gpu::VertexAttributes, missing streams filled with neutral values), 32-bit indices. Skinned meshes have joints
	// and weights in a third (Gpu::SkinVertex) and keep what posing them needs. The first two streams of a mesh with
	// every mesh can also be read by compute shaders (MorphPass).
	struct GpuMesh
	{
		nvrhi::BufferHandle Positions;
		nvrhi::BufferHandle Attributes;
		nvrhi::BufferHandle Indices;
		nvrhi::BufferHandle SkinVertices; // null for meshes without a skin
		std::optional<MeshSkin> Skin;
		nvrhi::BufferHandle MorphDeltas; // Gpu::MorphDelta of all targets; null for meshes without targets
		std::vector<GpuMorphTarget> Morphs;
		std::vector<float> MorphWeights; // the default weight of every target
		std::vector<Submesh> Submeshes;
		std::vector<AssetHandle> Materials;
		AABB Bounds;
		// MeshData::SourceVertices and their count, for vertex caches (D-151).
		std::vector<uint32_t> SourceVertices;
		uint32_t SourceVertexCount = 0;
		uint32_t VertexCount = 0;
		uint32_t IndexCount = 0;
	};

	// A material on the GPU: its constant buffer and the binding set of descriptor set 1 (constants, five textures and
	// their samplers), rebuilt when the material's version or one of its textures changes.
	struct GpuMaterial
	{
		nvrhi::BufferHandle Constants;
		nvrhi::BindingSetHandle BindingSet;
		AlphaMode Alpha = AlphaMode::Opaque;
		bool DoubleSided = false;
	};

	// The GPU copies of the assets the renderer draws with (meshes, textures, materials, environments) and the models
	// it draws, created when first used and rebuilt when the AssetManager hands out another object for a handle (a
	// reload) or a material's version changes. Each copy holds its asset, so AssetManager::UnloadUnused keeps what is
	// drawn; copies that no Get call asked for during IdleFramesBeforeRelease frames are released (with the assets they
	// hold). Uploads, including the generation of mip chains on the GPU (render passes that box-filter each level from
	// the one above, correct for sRGB and non-power-of-two sizes), are submitted right away. Assets that fail to load
	// or to upload are reported once and replaced: textures by a default texture, materials by the default material,
	// meshes by nothing; a failed upload is tried again only for another object or version of the asset. Not thread
	// safe; every object it creates must be released before the device.
	class RenderResources
	{
	public:
		// Frames (BeginFrame calls) after which a copy nobody asked for is released.
		static constexpr uint64_t IdleFramesBeforeRelease = 120;

		RenderResources(GraphicsDevice& device, AssetManager& assets);
		~RenderResources();
		RenderResources(const RenderResources&) = delete;
		RenderResources& operator=(const RenderResources&) = delete;

		[[nodiscard]] GraphicsDevice& GetDevice() const noexcept { return m_Device; }
		[[nodiscard]] AssetManager& GetAssets() const noexcept { return m_Assets; }
		// The layout of descriptor set 1 (Gpu::MaterialSet) that every material binding set uses.
		[[nodiscard]] nvrhi::IBindingLayout* GetMaterialBindingLayout() const noexcept { return m_MaterialLayout; }

		// Starts a frame: cached objects are checked against their assets again (once per frame), and those unused
		// for IdleFramesBeforeRelease frames are released.
		void BeginFrame();

		// The GPU mesh of a Mesh asset; null when the handle names no loadable mesh (reported once).
		[[nodiscard]] const GpuMesh* GetMesh(AssetHandle handle);
		// A Model asset (its meshes are drawn with GetMesh); null when the handle names no loadable model (reported
		// once).
		[[nodiscard]] Ref<Model> GetModel(AssetHandle handle);
		// The GPU texture of a Texture asset; the default texture `fallback` for the null handle or a texture that
		// cannot be loaded (reported once).
		[[nodiscard]] const GpuTexture& GetTexture(AssetHandle handle, DefaultTexture fallback);
		// The GPU material of a Material asset; the default material for the null handle or a material that cannot
		// be loaded (reported once).
		[[nodiscard]] const GpuMaterial& GetMaterial(AssetHandle handle);

		// The baked cubemap and irradiance of an Environment asset (baked on first use); null when the handle names no
		// loadable environment (reported once).
		[[nodiscard]] const GpuEnvironment* GetEnvironment(AssetHandle handle);
		// The split-sum BRDF table every environment is shaded with (made on first use, one for all of the device).
		[[nodiscard]] nvrhi::ITexture* GetBrdfLut();
		// Bakes an environment that is not managed.
		[[nodiscard]] Result<GpuEnvironment>
		CreateEnvironment(const EnvironmentMap& environment, std::string_view debugName);

		// Uploads a texture asset that is not managed (tests, tools): the texture with its mip chain and sampler.
		[[nodiscard]] Result<GpuTexture> CreateTexture(const Texture2D& texture, std::string_view debugName);
		// Uploads mesh data that is not managed.
		[[nodiscard]] Result<GpuMesh> CreateMesh(const MeshData& mesh, std::string_view debugName);

		// Drops every cached object and the assets they hold (the GPU frees them once it no longer uses them).
		void Clear();

	private:
		// Whether the shader that applies the mesh's morph targets can see all of its buffers on this device; reports
		// it if not.
		[[nodiscard]] bool CanMorph(const MeshData& mesh, std::string_view debugName) const;

		// A GPU copy and the asset object it was made from. Object is null when making it failed: the failure was
		// reported and is not retried while Source stays the same.
		template<typename T>
		struct Entry
		{
			Ref<const Asset> Source;
			uint64_t CheckedFrame = 0; // the latest frame that asked for it
			Scope<T> Object;
		};

		struct MaterialEntry
		{
			Ref<const Asset> Source;
			uint64_t Version = 0;
			uint64_t CheckedFrame = 0;
			// The textures the binding set was made with (held, so that a replaced texture is always noticed).
			std::array<nvrhi::TextureHandle, Gpu::MaterialTextureCount> Textures{};
			Scope<GpuMaterial> Object;
		};

		struct ModelEntry
		{
			Ref<Model> Source;
			uint64_t CheckedFrame = 0;
		};

		template<typename T>
		[[nodiscard]] Ref<T> LoadTyped(AssetHandle handle);
		void ReportOnce(AssetHandle handle, std::string_view message);

		[[nodiscard]] nvrhi::ISampler* GetSampler(const TextureImportSettings& settings);
		[[nodiscard]] Result<void> GenerateMips(nvrhi::ICommandList& commandList, nvrhi::ITexture* texture);
		[[nodiscard]] Result<Scope<GpuMaterial>> CreateMaterial(
			const MaterialData& data, const std::array<const GpuTexture*, Gpu::MaterialTextureCount>& textures);
		[[nodiscard]] std::array<const GpuTexture*, Gpu::MaterialTextureCount>
		GetMaterialTextures(const MaterialData& data);
		// Records with `record` into the upload command list and executes it.
		[[nodiscard]] Result<void> Upload(const std::function<Result<void>(nvrhi::ICommandList&)>& record);

		GraphicsDevice& m_Device;
		AssetManager& m_Assets;
		uint64_t m_Frame = 1;
		nvrhi::CommandListHandle m_UploadCommandList;
		nvrhi::BindingLayoutHandle m_MaterialLayout;
		nvrhi::BindingLayoutHandle m_MipLayout;
		std::map<nvrhi::Format, nvrhi::GraphicsPipelineHandle> m_MipPipelines;
		std::map<std::tuple<TextureFilter, TextureWrap, TextureWrap, bool>, nvrhi::SamplerHandle> m_Samplers;
		std::unordered_map<AssetHandle, Entry<GpuMesh>> m_Meshes;              // lookups only
		std::unordered_map<AssetHandle, Entry<GpuTexture>> m_Textures;         // lookups only
		std::unordered_map<AssetHandle, MaterialEntry> m_Materials;            // lookups only
		std::unordered_map<AssetHandle, ModelEntry> m_Models;                  // lookups only
		std::unordered_map<AssetHandle, Entry<GpuEnvironment>> m_Environments; // lookups only
		Scope<EnvironmentBaker> m_Baker; // made when the first environment or the BRDF table is needed
		nvrhi::TextureHandle m_BrdfLut;
		std::unordered_set<AssetHandle> m_Reported; // lookups only
	};
}
