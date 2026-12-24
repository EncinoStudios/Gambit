#include "gbpch.h"

#include "Gambit/Renderer/RendererTypes.h"

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Renderer/Components/RenderComponents.h"
#include "Gambit/Renderer/EnvironmentMap.h"
#include "Gambit/Renderer/GltfImporter.h"
#include "Gambit/Renderer/Material.h"
#include "Gambit/Renderer/MeshFactory.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Renderer/Texture.h"
#include "Gambit/Renderer/VertexCache.h"

namespace Gambit
{
	void RegisterRendererTypes(TypeRegistry& registry)
	{
		RegisterTextureTypes(registry);
		RegisterMaterialTypes(registry);
		RegisterEnvironmentTypes(registry);
		RegisterModelTypes(registry);
		RegisterRenderComponents(registry);
	}

	void RegisterRendererAssets(AssetManager& manager)
	{
		manager.RegisterImporter(CreateScope<TextureImporter>());
		manager.RegisterImporter(CreateScope<MaterialImporter>());
		manager.RegisterImporter(CreateScope<GltfImporter>());
		manager.RegisterImporter(CreateScope<VertexCacheImporter>());
		MeshFactory::RegisterBuiltinAssets(manager);
		RegisterDefaultTextures(manager);
		RegisterDefaultMaterial(manager);
		RegisterEnvironmentAssets(manager);
	}
}
