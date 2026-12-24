#include "gbpch.h"

#include "Gambit/Renderer/GltfImporter.h"

#include "Gambit/Core/FileSystem.h"
#include "Gambit/Renderer/Components/RenderComponents.h"
#include "Gambit/Renderer/Internal/GltfBudget.h"
#include "Gambit/Renderer/Internal/GltfColliders.h"
#include "Gambit/Renderer/Internal/GltfRig.h"
#include "Gambit/Renderer/Material.h"
#include "Gambit/Renderer/MeshUtils.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Renderer/Texture.h"

#include <cgltf.h>

#include <cstdlib>
#include <limits>
#include <numeric>
#include <set>

namespace Gambit
{
	namespace
	{
		// Extensions a file may require: those the importer understands.
		constexpr std::array<std::string_view, 4> SupportedRequiredExtensions = {
			"KHR_mesh_quantization", "KHR_texture_transform", "KHR_materials_emissive_strength", "KHR_lights_punctual"
		};

		std::string_view Describe(cgltf_result result)
		{
			switch (result)
			{
				case cgltf_result_success:
					return "success";
				case cgltf_result_data_too_short:
					return "the data is too short";
				case cgltf_result_unknown_format:
					return "unknown format (or an unsupported URI)";
				case cgltf_result_invalid_json:
					return "invalid JSON";
				case cgltf_result_invalid_gltf:
					return "invalid glTF";
				case cgltf_result_invalid_options:
					return "invalid options";
				case cgltf_result_file_not_found:
					return "a file was not found";
				case cgltf_result_io_error:
					return "an I/O error";
				case cgltf_result_out_of_memory:
					return "out of memory";
				case cgltf_result_legacy_gltf:
					return "glTF 1.0 is not supported";
				case cgltf_result_max_enum:
					break;
			}
			return "unknown error";
		}

		// cgltf's file callbacks, reading through the VFS.
		struct FileReader
		{
			const VFS& Vfs;
			std::string Failure; // why the last read failed
			std::set<std::string> Files{};
			size_t RepeatedBytes = 0;
		};

		// Buffers that name one file again and again make copies of it.
		constexpr size_t MaxRepeatedBytes = size_t{ 256 } << 20;

		cgltf_result ReadFile(
			const cgltf_memory_options*, const cgltf_file_options* options, const char* path, cgltf_size* size,
			void** data)
		{
			FileReader& reader = *static_cast<FileReader*>(options->user_data);
			const Result<std::string> normalized = FileSystem::NormalizePath(path);
			if (!normalized || normalized->empty() || FileSystem::IsAbsolutePath(*normalized))
			{
				reader.Failure = std::format("'{}' is not a path inside the project", path);
				return cgltf_result_file_not_found;
			}
			Result<Buffer> bytes = reader.Vfs.ReadBinary(*normalized);
			if (!bytes)
			{
				reader.Failure = bytes.GetError().Message;
				return cgltf_result_file_not_found;
			}
			if (*size != 0 && bytes->Size() < *size)
			{
				reader.Failure =
					std::format("'{}' has {} bytes, the glTF file expects {}", *normalized, bytes->Size(), *size);
				return cgltf_result_data_too_short;
			}
			if (!reader.Files.insert(*normalized).second)
			{
				reader.RepeatedBytes += bytes->Size();
				if (reader.RepeatedBytes > MaxRepeatedBytes)
				{
					reader.Failure = std::format("'{}' is the file of too many buffers", *normalized);
					return cgltf_result_out_of_memory;
				}
			}
			void* copy = std::malloc(std::max<size_t>(bytes->Size(), 1));
			if (copy == nullptr)
			{
				return cgltf_result_out_of_memory;
			}
			std::memcpy(copy, bytes->Data(), bytes->Size());
			*size = bytes->Size();
			*data = copy;
			return cgltf_result_success;
		}

		void ReleaseFile(const cgltf_memory_options*, const cgltf_file_options*, void* data)
		{
			std::free(data);
		}

		struct DataDeleter
		{
			void operator()(cgltf_data* data) const noexcept { cgltf_free(data); }
		};
		using DataPointer = std::unique_ptr<cgltf_data, DataDeleter>;

		std::string_view NameOf(const char* name)
		{
			return name != nullptr ? std::string_view(name) : std::string_view();
		}

		// "<prefix>/<name>" for names that are present and unique, "<prefix>/#<index>" for the others.
		std::vector<std::string> MakeKeys(std::string_view prefix, const std::vector<std::string>& names)
		{
			std::map<std::string_view, size_t> counts;
			for (const std::string& name : names)
			{
				++counts[name];
			}
			std::vector<std::string> keys;
			keys.reserve(names.size());
			for (size_t index = 0; index < names.size(); ++index)
			{
				const std::string& name = names[index];
				keys.push_back(
					!name.empty() && counts[name] == 1 ? std::format("{}/{}", prefix, name)
													   : std::format("{}/#{}", prefix, index));
			}
			return keys;
		}

		// RFC 4648 base64 (the payload of a data URI); nullopt for malformed text.
		std::optional<std::vector<std::byte>> DecodeBase64(std::string_view text)
		{
			const auto value = [](char character) -> int {
				if (character >= 'A' && character <= 'Z')
				{
					return character - 'A';
				}
				if (character >= 'a' && character <= 'z')
				{
					return character - 'a' + 26;
				}
				if (character >= '0' && character <= '9')
				{
					return character - '0' + 52;
				}
				if (character == '+')
				{
					return 62;
				}
				if (character == '/')
				{
					return 63;
				}
				return -1;
			};
			while (!text.empty() && text.back() == '=')
			{
				text.remove_suffix(1);
			}
			std::vector<std::byte> bytes;
			bytes.reserve(text.size() * 3 / 4);
			uint32_t buffer = 0;
			int bits = 0;
			for (const char character : text)
			{
				const int digit = value(character);
				if (digit < 0)
				{
					return std::nullopt;
				}
				buffer = (buffer << 6) | static_cast<uint32_t>(digit);
				bits += 6;
				if (bits >= 8)
				{
					bits -= 8;
					bytes.push_back(static_cast<std::byte>((buffer >> bits) & 0xFF));
				}
			}
			return bytes;
		}

		// cgltf_validate computes with the counts and offsets of the file unchecked (huge ones overflow, and it then
		// reads far outside the buffers) and reads sparse indices before it has looked at their buffer views; its
		// search for cycles takes time that grows with the depth of the hierarchy. This has to be right before it is
		// called.
		Result<void> CheckSizes(const cgltf_data& data)
		{
			constexpr cgltf_size MaxBytes = cgltf_size{ 1 } << 40;
			constexpr cgltf_size MaxCount = std::numeric_limits<uint32_t>::max();
			constexpr cgltf_size MaxStride = 1 << 16;
			for (const cgltf_buffer_view& view : std::span(data.buffer_views, data.buffer_views_count))
			{
				if (view.offset > MaxBytes || view.size > MaxBytes
				    || (view.buffer != nullptr && view.offset + view.size > view.buffer->size))
				{
					return Error("a buffer view reaches beyond its buffer");
				}
			}
			for (const cgltf_accessor& accessor : std::span(data.accessors, data.accessors_count))
			{
				const cgltf_accessor_sparse& sparse = accessor.sparse;
				if (accessor.count > MaxCount || accessor.offset > MaxBytes || accessor.stride > MaxStride
				    || (accessor.is_sparse
				        && (sparse.count > accessor.count || sparse.indices_byte_offset > MaxBytes
				            || sparse.values_byte_offset > MaxBytes)))
				{
					return Error("an accessor has an impossible count, offset or stride");
				}
			}
			constexpr size_t MaxDepth = 2048;
			for (const cgltf_node& node : std::span(data.nodes, data.nodes_count))
			{
				size_t depth = 0;
				for (const cgltf_node* above = node.parent; above != nullptr; above = above->parent)
				{
					if (++depth > MaxDepth)
					{
						return Error::Format("the nodes are nested more than {} deep, or in a circle", MaxDepth);
					}
				}
			}
			return {};
		}

		struct TextureUse
		{
			bool Srgb = false;
			bool Linear = false;
		};

		// One import: the parsed document and everything made from it so far.
		class GltfImport
		{
		public:
			GltfImport(const AssetLoadContext& context, cgltf_data& data, const ModelImportSettings& settings)
				: m_Context(context), m_Data(data), m_Settings(settings), m_Budget(data)
			{}

			[[nodiscard]] Result<Ref<Asset>> Run()
			{
				ReportIgnoredFeatures();
				CollectTextureUses();
				m_TextureKeys = MakeKeys("Texture", CollectTextureNames());
				ImportMaterials();
				Internal::GltfRig rig(m_Context, m_Data, m_Budget, ImportNodes());
				if (Result<void> built = rig.Build(); !built)
				{
					return built.GetError();
				}
				Result<std::vector<AssetHandle>> meshOfNode = ImportMeshes(rig);
				if (!meshOfNode)
				{
					return meshOfNode.GetError();
				}
				Result<Internal::RigLayout> layout = rig.BuildLayout(*meshOfNode);
				if (!layout)
				{
					return layout.GetError();
				}
				if (m_Settings.ImportColliders)
				{
					MakeColliders(layout->Nodes);
				}
				std::vector<SubAssetRef> subAssets;
				for (const std::vector<SubAssetRef>* list :
				     { &m_Textures, &m_Materials, &m_Meshes, &layout->Skeletons, &layout->Clips })
				{
					subAssets.insert(subAssets.end(), list->begin(), list->end());
				}
				if (m_OtherTargetAttributes)
				{
					Warn("morph targets move positions, normals and tangents only; their other attributes are ignored");
				}
				if (m_ExtraInfluences)
				{
					Warn("only the four largest joint influences of a vertex are imported");
				}
				return Ref<Asset>(
					CreateRef<Model>(std::move(layout->Nodes), std::move(subAssets), std::move(layout->Animators)));
			}

		private:
			void Warn(std::string message) { m_Context.Report.Warn("", std::move(message)); }

			// Nodes named as colliders collide with their mesh instead of drawing it (D-142).
			void MakeColliders(std::vector<ModelNode>& nodes)
			{
				for (ModelNode& node : nodes)
				{
					const std::optional<Internal::ColliderSuffix> suffix = Internal::FindColliderSuffix(node.Name);
					if (!suffix)
					{
						continue;
					}
					if (!node.Mesh.IsValid())
					{
						Warn(std::format("node '{}' is named as a collider but has no mesh", node.Name));
						continue;
					}
					if (node.Skin >= 0)
					{
						Warn(std::format(
							"node '{}' is skinned, which a collider cannot follow; it is drawn", node.Name));
						continue;
					}
					const auto mesh = std::ranges::find(m_Meshes, node.Mesh, &SubAssetRef::Handle);
					GB_CORE_VERIFY(mesh != m_Meshes.end(), "a node draws a mesh that was not imported");
					Internal::MakeCollider(
						node, *suffix, static_cast<const MeshSource&>(*mesh->Object).GetData(), m_Context.Report);
				}
			}

			void ReportIgnoredFeatures()
			{
				if (std::ranges::any_of(std::span(m_Data.nodes, m_Data.nodes_count), [](const cgltf_node& node) {
						return node.has_mesh_gpu_instancing != 0;
					}))
				{
					Warn("EXT_mesh_gpu_instancing is not supported: each node draws its mesh once");
				}
			}

			// ---- Textures ----

			void CollectTextureUses()
			{
				m_TextureUses.assign(m_Data.textures_count, TextureUse{});
				const auto use = [&](const cgltf_texture_view& view, bool srgb) {
					if (view.texture == nullptr)
					{
						return;
					}
					TextureUse& entry = m_TextureUses[cgltf_texture_index(&m_Data, view.texture)];
					(srgb ? entry.Srgb : entry.Linear) = true;
				};
				for (size_t index = 0; index < m_Data.materials_count; ++index)
				{
					const cgltf_material& material = m_Data.materials[index];
					use(material.pbr_metallic_roughness.base_color_texture, true);
					use(material.pbr_metallic_roughness.metallic_roughness_texture, false);
					use(material.normal_texture, false);
					use(material.occlusion_texture, false);
					use(material.emissive_texture, true);
				}
			}

			std::vector<std::string> CollectTextureNames() const
			{
				std::vector<std::string> names;
				for (size_t index = 0; index < m_Data.textures_count; ++index)
				{
					const cgltf_texture& texture = m_Data.textures[index];
					std::string_view name = NameOf(texture.name);
					if (name.empty() && texture.image != nullptr)
					{
						name = NameOf(texture.image->name);
						const std::string_view uri = NameOf(texture.image->uri);
						if (name.empty() && !uri.empty() && !uri.starts_with("data:"))
						{
							const size_t slash = uri.find_last_of('/');
							name = uri.substr(slash == std::string_view::npos ? 0 : slash + 1);
						}
					}
					names.emplace_back(name);
				}
				return names;
			}

			// The bytes of a glTF image: a buffer view (GLB), a data URI or a file next to the glTF file.
			Result<std::vector<std::byte>> ReadImageBytes(const cgltf_image& image) const
			{
				if (image.buffer_view != nullptr)
				{
					const uint8_t* bytes = cgltf_buffer_view_data(image.buffer_view);
					if (bytes == nullptr)
					{
						return Error("its buffer view has no data");
					}
					const auto* begin = reinterpret_cast<const std::byte*>(bytes);
					return std::vector<std::byte>(begin, begin + image.buffer_view->size);
				}
				const std::string_view uri = NameOf(image.uri);
				if (uri.empty())
				{
					return Error("it has neither a URI nor a buffer view");
				}
				if (uri.starts_with("data:"))
				{
					const size_t comma = uri.find(',');
					if (comma == std::string_view::npos || !uri.substr(0, comma).ends_with(";base64"))
					{
						return Error("its data URI is not base64");
					}
					std::optional<std::vector<std::byte>> bytes = DecodeBase64(uri.substr(comma + 1));
					if (!bytes.has_value())
					{
						return Error("its data URI is not valid base64");
					}
					return std::move(*bytes);
				}
				if (uri.find("://") != std::string_view::npos)
				{
					return Error::Format("'{}' is not a relative file URI", uri);
				}
				std::string decoded(uri);
				decoded.resize(cgltf_decode_uri(decoded.data()));
				const std::string_view file = m_Context.Record.Path;
				const size_t slash = file.find_last_of('/');
				const std::string combined =
					slash == std::string_view::npos ? decoded : std::format("{}/{}", file.substr(0, slash), decoded);
				const Result<std::string> normalized = FileSystem::NormalizePath(combined);
				if (!normalized || normalized->empty() || FileSystem::IsAbsolutePath(*normalized))
				{
					return Error::Format("'{}' is not a path inside the project", uri);
				}
				Result<Buffer> bytes = m_Context.Vfs.ReadBinary(*normalized);
				if (!bytes)
				{
					return bytes.GetError();
				}
				const auto* begin = static_cast<const std::byte*>(bytes->Data());
				return std::vector<std::byte>(begin, begin + bytes->Size());
			}

			// The decoded image of a glTF image, decoded once; null when it cannot be decoded (warned once).
			const Image* GetImage(const cgltf_image& image)
			{
				const size_t index = cgltf_image_index(&m_Data, &image);
				const auto cached = m_Images.find(index);
				if (cached != m_Images.end())
				{
					return cached->second.has_value() ? &*cached->second : nullptr;
				}
				std::optional<Image>& slot = m_Images[index];
				Result<std::vector<std::byte>> bytes = ReadImageBytes(image);
				if (!bytes)
				{
					Warn(std::format("image {} cannot be read: {}", index, bytes.GetError().Message));
					return nullptr;
				}
				Result<Image> decoded = DecodeTextureImage(BufferView(bytes->data(), bytes->size()));
				if (!decoded)
				{
					Warn(std::format("image {} cannot be decoded: {}", index, decoded.GetError().Message));
					return nullptr;
				}
				slot = std::move(*decoded);
				return &*slot;
			}

			// The handle of the texture sub-asset for a texture used in the given color space; null when the texture
			// has no usable image.
			AssetHandle GetTexture(const cgltf_texture& texture, bool srgb)
			{
				const size_t index = cgltf_texture_index(&m_Data, &texture);
				const auto key = std::make_pair(index, srgb);
				if (const auto found = m_TextureHandles.find(key); found != m_TextureHandles.end())
				{
					return found->second;
				}
				AssetHandle& handle = m_TextureHandles[key];
				if (texture.image == nullptr)
				{
					Warn(std::format(
						"texture {} has no PNG or JPEG image (KTX2 and WebP are not supported); it is ignored", index));
					return handle;
				}
				const Image* image = GetImage(*texture.image);
				if (image == nullptr)
				{
					return handle;
				}
				// Every texture holds a copy of its image.
				if (!m_UsedImages.insert(image).second && !m_Budget.Spend(1, image->GetPixels().size()))
				{
					Warn(std::format("texture {} is ignored: too many textures share its large image", index));
					return handle;
				}
				TextureImportSettings settings;
				settings.Srgb = srgb;
				if (const cgltf_sampler* sampler = texture.sampler; sampler != nullptr)
				{
					settings.Filter = sampler->mag_filter == cgltf_filter_type_nearest ? TextureFilter::Nearest
																					   : TextureFilter::Linear;
					settings.GenerateMips = sampler->min_filter != cgltf_filter_type_nearest
						&& sampler->min_filter != cgltf_filter_type_linear;
					settings.WrapU = ToWrap(sampler->wrap_s);
					settings.WrapV = ToWrap(sampler->wrap_t);
				}
				// A texture used both ways: the sRGB one keeps the plain key.
				const TextureUse& use = m_TextureUses[index];
				const std::string subKey =
					!srgb && use.Srgb ? std::format("{} (Linear)", m_TextureKeys[index]) : m_TextureKeys[index];
				handle = m_Context.SubAssets.Acquire(subKey, AssetType::Texture);
				m_Textures.push_back({ handle, CreateRef<Texture2D>(*image, settings) });
				return handle;
			}

			static TextureWrap ToWrap(cgltf_wrap_mode mode)
			{
				switch (mode)
				{
					case cgltf_wrap_mode_clamp_to_edge:
						return TextureWrap::ClampToEdge;
					case cgltf_wrap_mode_mirrored_repeat:
						return TextureWrap::MirroredRepeat;
					case cgltf_wrap_mode_repeat:
						break;
				}
				return TextureWrap::Repeat;
			}

			// ---- Materials ----

			void ImportMaterials()
			{
				std::vector<std::string> names;
				for (size_t index = 0; index < m_Data.materials_count; ++index)
				{
					names.emplace_back(NameOf(m_Data.materials[index].name));
				}
				const std::vector<std::string> keys = MakeKeys("Material", names);
				m_MaterialHandles.resize(m_Data.materials_count);
				for (size_t index = 0; index < m_Data.materials_count; ++index)
				{
					MaterialData data = ConvertMaterial(m_Data.materials[index], index);
					const AssetHandle handle = m_Context.SubAssets.Acquire(keys[index], AssetType::Material);
					m_MaterialHandles[index] = handle;
					m_Materials.push_back({ handle, CreateRef<Material>(std::move(data)) });
				}
			}

			MaterialData ConvertMaterial(const cgltf_material& material, size_t index)
			{
				MaterialData data;
				// glTF's defaults apply when pbrMetallicRoughness is absent too (cgltf only sets them when present).
				data.BaseColor = glm::vec4(1.0f);
				data.Metallic = 1.0f;
				data.Roughness = 1.0f;
				if (material.has_pbr_metallic_roughness)
				{
					const cgltf_pbr_metallic_roughness& pbr = material.pbr_metallic_roughness;
					data.BaseColor = glm::make_vec4(pbr.base_color_factor);
					data.Metallic = pbr.metallic_factor;
					data.Roughness = pbr.roughness_factor;
					data.BaseColorTexture = UseTexture(pbr.base_color_texture, true, index);
					data.MetallicRoughnessTexture = UseTexture(pbr.metallic_roughness_texture, false, index);
				}
				else if (material.has_pbr_specular_glossiness)
				{
					Warn(std::format(
						"material {} uses KHR_materials_pbrSpecularGlossiness, which is not supported; it is imported "
						"with metallic-roughness defaults",
						index));
				}
				data.NormalTexture = UseTexture(material.normal_texture, false, index);
				data.NormalScale = material.normal_texture.texture != nullptr ? material.normal_texture.scale : 1.0f;
				data.OcclusionTexture = UseTexture(material.occlusion_texture, false, index);
				data.OcclusionStrength =
					material.occlusion_texture.texture != nullptr ? material.occlusion_texture.scale : 1.0f;
				data.EmissiveColor = glm::make_vec3(material.emissive_factor);
				data.EmissiveTexture = UseTexture(material.emissive_texture, true, index);
				data.EmissiveStrength =
					material.has_emissive_strength ? material.emissive_strength.emissive_strength : 1.0f;
				switch (material.alpha_mode)
				{
					case cgltf_alpha_mode_opaque:
						data.Alpha = AlphaMode::Opaque;
						break;
					case cgltf_alpha_mode_mask:
						data.Alpha = AlphaMode::Mask;
						break;
					case cgltf_alpha_mode_blend:
						data.Alpha = AlphaMode::Blend;
						break;
					case cgltf_alpha_mode_max_enum:
						break;
				}
				data.AlphaCutoff = material.alpha_cutoff;
				data.DoubleSided = material.double_sided != 0;
				ApplyTextureTransform(material, data, index);
				return data;
			}

			AssetHandle UseTexture(const cgltf_texture_view& view, bool srgb, size_t materialIndex)
			{
				if (view.texture == nullptr)
				{
					return {};
				}
				const int texcoord =
					view.has_transform && view.transform.has_texcoord ? view.transform.texcoord : view.texcoord;
				if (texcoord != 0)
				{
					Warn(std::format(
						"material {} samples a texture with TEXCOORD_{}; every texture uses TEXCOORD_0", materialIndex,
						texcoord));
				}
				return GetTexture(*view.texture, srgb);
			}

			// KHR_texture_transform: the material has one UV transform; it is taken from the first textured slot
			// that has one, and the other textured slots should agree with it.
			void ApplyTextureTransform(const cgltf_material& material, MaterialData& data, size_t index)
			{
				const std::array<const cgltf_texture_view*, 5> views = {
					&material.pbr_metallic_roughness.base_color_texture,
					&material.pbr_metallic_roughness.metallic_roughness_texture, &material.normal_texture,
					&material.occlusion_texture, &material.emissive_texture
				};
				const cgltf_texture_transform* chosen = nullptr;
				for (const cgltf_texture_view* view : views)
				{
					if (view->texture != nullptr && view->has_transform)
					{
						chosen = &view->transform;
						break;
					}
				}
				if (chosen == nullptr)
				{
					return;
				}
				const cgltf_texture_transform identity{ { 0.0f, 0.0f }, 0.0f, { 1.0f, 1.0f }, 0, 0 };
				const bool differs = std::ranges::any_of(views, [&](const cgltf_texture_view* view) {
					if (view->texture == nullptr)
					{
						return false;
					}
					const cgltf_texture_transform& transform = view->has_transform ? view->transform : identity;
					return transform.offset[0] != chosen->offset[0] || transform.offset[1] != chosen->offset[1]
						|| transform.scale[0] != chosen->scale[0] || transform.scale[1] != chosen->scale[1]
						|| transform.rotation != chosen->rotation;
				});
				data.UVTiling = glm::make_vec2(chosen->scale);
				data.UVOffset = glm::make_vec2(chosen->offset);
				if (chosen->rotation != 0.0f)
				{
					Warn(std::format("material {}: the rotation of KHR_texture_transform is ignored", index));
				}
				if (differs)
				{
					Warn(std::format(
						"material {} has different texture transforms per texture; all use the first one", index));
				}
			}

			// ---- Meshes ----

			// Every mesh of the file, one sub-asset per skin it is drawn with (D-116; one without a skin for meshes
			// that no skin uses), and the mesh each scene node draws.
			Result<std::vector<AssetHandle>> ImportMeshes(const Internal::GltfRig& rig)
			{
				std::vector<std::string> names;
				for (size_t index = 0; index < m_Data.meshes_count; ++index)
				{
					names.emplace_back(NameOf(m_Data.meshes[index].name));
				}
				const std::vector<std::string> keys = MakeKeys("Mesh", names);
				const std::vector<Internal::SceneNode>& scene = rig.GetScene();
				std::vector<AssetHandle> meshOfNode(scene.size());
				std::vector<std::vector<uint32_t>> nodesOfMesh(m_Data.meshes_count);
				for (uint32_t node = 0; node < scene.size(); ++node)
				{
					if (scene[node].Gltf->mesh != nullptr)
					{
						nodesOfMesh[cgltf_mesh_index(&m_Data, scene[node].Gltf->mesh)].push_back(node);
					}
				}
				for (size_t index = 0; index < m_Data.meshes_count; ++index)
				{
					Result<std::optional<MeshData>> mesh = ConvertMesh(m_Data.meshes[index], index);
					if (!mesh)
					{
						return Error::Format("mesh {}: {}", index, mesh.GetError().Message);
					}
					if (!mesh->has_value())
					{
						continue;
					}
					std::vector<const cgltf_skin*> skins; // distinct, in node order
					std::map<const cgltf_skin*, size_t> variantOfSkin;
					for (const uint32_t node : nodesOfMesh[index])
					{
						const cgltf_skin* skin = scene[node].Gltf->skin;
						if (rig.FindSkin(skin) != nullptr && variantOfSkin.try_emplace(skin, skins.size()).second)
						{
							skins.push_back(skin);
						}
					}
					if (!skins.empty() && (*mesh)->Joints.empty())
					{
						Warn(std::format("mesh {} has a skin but no joints and weights; it is not skinned", index));
						skins.clear();
						variantOfSkin.clear();
					}
					std::vector<AssetHandle> variants;
					for (size_t variant = 0; variant < std::max<size_t>(skins.size(), 1); ++variant)
					{
						const size_t copied = variant == 0 ? 0 : (*mesh)->GetVertexCount();
						if (Result<void> spent = m_Budget.Spend(copied, VertexSize(**mesh)); !spent)
						{
							return spent.GetError();
						}
						if (Result<void> spent = m_Budget.Spend(variant == 0 ? 0 : CountDeltas(**mesh), MorphDeltaSize);
						    !spent)
						{
							return spent.GetError();
						}
						MeshData data = **mesh;
						std::string key = keys[index];
						if (!skins.empty())
						{
							if (Result<void> bound = BindSkin(data, *rig.FindSkin(skins[variant]), index); !bound)
							{
								return Error::Format("mesh {}: {}", index, bound.GetError().Message);
							}
							if (variant > 0)
							{
								key = std::format("{} (Skin {})", key, cgltf_skin_index(&m_Data, skins[variant]));
							}
						}
						if (Result<void> valid = data.Validate(); !valid)
						{
							return Error::Format("mesh {}: {}", index, valid.GetError().Message);
						}
						const AssetHandle handle = m_Context.SubAssets.Acquire(key, AssetType::Mesh);
						variants.push_back(handle);
						m_Meshes.push_back({ handle, CreateRef<MeshSource>(std::move(data)) });
					}
					for (const uint32_t node : nodesOfMesh[index])
					{
						// Without a skin of its own a node draws the mesh rigidly: any variant will do.
						const auto found = variantOfSkin.find(scene[node].Gltf->skin);
						meshOfNode[node] = variants[found != variantOfSkin.end() ? found->second : 0];
					}
				}
				return meshOfNode;
			}

			// Turns the glTF skin joint indices of `mesh` into those of the skeleton.
			Result<void> BindSkin(MeshData& mesh, const Internal::SkinBinding& skin, size_t meshIndex)
			{
				bool unweighted = false;
				for (size_t vertex = 0; vertex < mesh.Joints.size(); ++vertex)
				{
					glm::u16vec4& joints = mesh.Joints[vertex];
					glm::vec4& weights = mesh.Weights[vertex];
					if (weights == glm::vec4(0.0f))
					{
						unweighted = true;
						joints = glm::u16vec4(0);
						weights.x = 1.0f;
					}
					for (int i = 0; i < 4; ++i)
					{
						if (weights[i] == 0.0f)
						{
							joints[i] = 0;
						}
						if (joints[i] >= skin.Joints.size())
						{
							return Error::Format(
								"a vertex refers to joint {} of a skin with {}", joints[i], skin.Joints.size());
						}
						joints[i] = skin.Joints[joints[i]];
					}
				}
				if (unweighted)
				{
					Warn(std::format(
						"mesh {} has vertices without skin weights; they follow the first joint of the skin",
						meshIndex));
				}
				mesh.Skin = MeshSkin{ skin.Skeleton, skin.InverseBind, {} };
				return {};
			}

			// The mesh, or nullopt when it has no triangles (warned).
			Result<std::optional<MeshData>> ConvertMesh(const cgltf_mesh& gltfMesh, size_t meshIndex)
			{
				MeshData mesh;
				std::map<const cgltf_material*, uint32_t> slots;
				for (size_t index = 0; index < gltfMesh.primitives_count; ++index)
				{
					const cgltf_primitive& primitive = gltfMesh.primitives[index];
					Result<std::optional<MeshData>> converted = ConvertPrimitive(primitive);
					if (!converted)
					{
						return Error::Format("primitive {}: {}", index, converted.GetError().Message);
					}
					if (!converted->has_value())
					{
						Warn(std::format(
							"mesh {} primitive {}: only triangles are imported (points and lines are skipped)",
							meshIndex, index));
						continue;
					}
					const auto [slot, added] =
						slots.try_emplace(primitive.material, static_cast<uint32_t>(mesh.Materials.size()));
					if (added)
					{
						mesh.Materials.push_back(
							primitive.material != nullptr
								? m_MaterialHandles[cgltf_material_index(&m_Data, primitive.material)]
								: AssetHandle());
					}
					Append(mesh, **converted, slot->second, std::format("Primitive {}", index));
				}
				if (mesh.Submeshes.empty())
				{
					Warn(std::format("mesh {} has no triangles; it is not imported", meshIndex));
					return std::optional<MeshData>();
				}
				NameMorphs(mesh, gltfMesh);
				return std::optional<MeshData>(std::move(mesh));
			}

			// Appends one primitive (a single submesh) to the mesh; streams that only one of them has are filled with
			// neutral values for the other.
			static void Append(MeshData& mesh, MeshData& primitive, uint32_t materialSlot, std::string name)
			{
				const size_t vertexBase = mesh.Positions.size();
				const size_t vertexCount = primitive.Positions.size();
				AppendMorphs(mesh, primitive, static_cast<uint32_t>(vertexBase));
				AppendSourceVertices(mesh, primitive);
				const auto merge = [&](auto& to, auto& from, const auto& neutral) {
					if (to.empty() && from.empty())
					{
						return;
					}
					to.resize(vertexBase, neutral);
					if (from.empty())
					{
						to.resize(vertexBase + vertexCount, neutral);
					}
					else
					{
						to.insert(to.end(), from.begin(), from.end());
					}
				};
				mesh.Positions.insert(mesh.Positions.end(), primitive.Positions.begin(), primitive.Positions.end());
				merge(mesh.Normals, primitive.Normals, glm::vec3(0.0f, 1.0f, 0.0f));
				merge(mesh.Tangents, primitive.Tangents, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
				merge(mesh.UV0, primitive.UV0, glm::vec2(0.0f));
				merge(mesh.UV1, primitive.UV1, glm::vec2(0.0f));
				merge(mesh.Colors, primitive.Colors, glm::vec4(1.0f));
				merge(mesh.Joints, primitive.Joints, glm::u16vec4(0));
				merge(mesh.Weights, primitive.Weights, glm::vec4(0.0f));
				Submesh submesh;
				submesh.Name = std::move(name);
				submesh.BaseIndex = static_cast<uint32_t>(mesh.Indices.size());
				submesh.IndexCount = static_cast<uint32_t>(primitive.Indices.size());
				submesh.BaseVertex = static_cast<uint32_t>(vertexBase);
				submesh.VertexCount = static_cast<uint32_t>(vertexCount);
				submesh.MaterialSlot = materialSlot;
				for (const uint32_t index : primitive.Indices)
				{
					mesh.Indices.push_back(static_cast<uint32_t>(vertexBase) + index);
				}
				mesh.Submeshes.push_back(std::move(submesh));
			}

			// Called before the primitive's vertices are appended: its sources follow those of the mesh so far.
			static void AppendSourceVertices(MeshData& mesh, const MeshData& primitive)
			{
				const size_t offset = mesh.GetSourceVertexCount();
				if (mesh.SourceVertices.empty() && primitive.SourceVertices.empty())
				{
					return;
				}
				if (mesh.SourceVertices.empty())
				{
					mesh.SourceVertices.resize(mesh.Positions.size());
					std::iota(mesh.SourceVertices.begin(), mesh.SourceVertices.end(), 0u);
				}
				for (size_t vertex = 0; vertex < primitive.Positions.size(); ++vertex)
				{
					mesh.SourceVertices.push_back(static_cast<uint32_t>(offset + primitive.GetSourceVertex(vertex)));
				}
				mesh.SourceVertexCount = static_cast<uint32_t>(offset + primitive.GetSourceVertexCount());
			}

			template<typename T, size_t Components>
			Result<std::vector<T>> ReadFloats(const cgltf_accessor& accessor, size_t vertexCount, std::string_view what)
			{
				const size_t components = cgltf_num_components(accessor.type);
				if (components != Components)
				{
					return Error::Format("{} has {} components, {} expected", what, components, Components);
				}
				if (accessor.count != vertexCount)
				{
					return Error::Format("{} has {} elements for {} vertices", what, accessor.count, vertexCount);
				}
				if (Result<void> spent = m_Budget.Spend(vertexCount, sizeof(T)); !spent)
				{
					return spent.GetError();
				}
				std::vector<T> values(vertexCount);
				if (vertexCount != 0
				    && cgltf_accessor_unpack_floats(&accessor, glm::value_ptr(values[0]), vertexCount * Components)
				        != vertexCount * Components)
				{
					return Error::Format("{} cannot be read", what);
				}
				return values;
			}

			// The primitive as a mesh of one submesh with normals and tangents; nullopt for points and lines.
			Result<std::optional<MeshData>> ConvertPrimitive(const cgltf_primitive& primitive)
			{
				if (primitive.type != cgltf_primitive_type_triangles
				    && primitive.type != cgltf_primitive_type_triangle_strip
				    && primitive.type != cgltf_primitive_type_triangle_fan)
				{
					return std::optional<MeshData>();
				}
				const cgltf_accessor* positions = nullptr;
				for (size_t index = 0; index < primitive.attributes_count; ++index)
				{
					if (primitive.attributes[index].type == cgltf_attribute_type_position)
					{
						positions = primitive.attributes[index].data;
					}
				}
				if (positions == nullptr)
				{
					return Error("it has no POSITION attribute");
				}
				const size_t vertexCount = positions->count;
				if (vertexCount == 0 || vertexCount > std::numeric_limits<uint32_t>::max())
				{
					return Error::Format("it has {} vertices", vertexCount);
				}

				MeshData mesh;
				std::map<cgltf_int, std::vector<glm::u16vec4>> jointSets;
				std::map<cgltf_int, std::vector<glm::vec4>> weightSets;
				for (size_t index = 0; index < primitive.attributes_count; ++index)
				{
					const cgltf_attribute& attribute = primitive.attributes[index];
					const cgltf_accessor& accessor = *attribute.data;
					const std::string what = std::format("attribute {}", NameOf(attribute.name));
					Result<void> read;
					switch (attribute.type)
					{
						case cgltf_attribute_type_position:
							read = Assign(mesh.Positions, ReadFloats<glm::vec3, 3>(accessor, vertexCount, what));
							break;
						case cgltf_attribute_type_normal:
							read = Assign(mesh.Normals, ReadFloats<glm::vec3, 3>(accessor, vertexCount, what));
							break;
						case cgltf_attribute_type_tangent:
							read = Assign(mesh.Tangents, ReadFloats<glm::vec4, 4>(accessor, vertexCount, what));
							break;
						case cgltf_attribute_type_texcoord:
							if (attribute.index == 0)
							{
								read = Assign(mesh.UV0, ReadFloats<glm::vec2, 2>(accessor, vertexCount, what));
							}
							else if (attribute.index == 1)
							{
								read = Assign(mesh.UV1, ReadFloats<glm::vec2, 2>(accessor, vertexCount, what));
							}
							break;
						case cgltf_attribute_type_color:
							if (attribute.index == 0)
							{
								read = ReadColors(accessor, vertexCount, what, mesh.Colors);
							}
							break;
						case cgltf_attribute_type_joints:
							read = ReadJoints(accessor, vertexCount, what, jointSets[attribute.index]);
							break;
						case cgltf_attribute_type_weights:
							read = Assign(
								weightSets[attribute.index], ReadFloats<glm::vec4, 4>(accessor, vertexCount, what));
							break;
						case cgltf_attribute_type_invalid:
						case cgltf_attribute_type_custom:
						case cgltf_attribute_type_max_enum:
							break;
					}
					if (!read)
					{
						return read.GetError();
					}
				}
				if (Result<void> gathered = GatherInfluences(mesh, vertexCount, jointSets, weightSets); !gathered)
				{
					return gathered.GetError();
				}

				// Three indices per index of a strip or fan; without normals every corner becomes a vertex of its own.
				const size_t corners = (primitive.indices != nullptr ? primitive.indices->count : vertexCount)
					* (primitive.type == cgltf_primitive_type_triangles ? 1 : 3);
				const size_t cornerSize = sizeof(uint32_t)
					+ (mesh.Normals.empty() || mesh.Tangents.empty() ? VertexSize(mesh) + sizeof(uint32_t) : 0);
				if (Result<void> spent = m_Budget.Spend(corners, cornerSize); !spent)
				{
					return spent.GetError();
				}
				std::vector<uint32_t> indices;
				if (primitive.indices != nullptr)
				{
					indices.resize(primitive.indices->count);
					if (!indices.empty()
					    && cgltf_accessor_unpack_indices(
							   primitive.indices, indices.data(), sizeof(uint32_t), indices.size())
					        != indices.size())
					{
						return Error("its indices cannot be read");
					}
					if (std::ranges::any_of(indices, [&](uint32_t index) { return index >= vertexCount; }))
					{
						return Error("an index refers to a vertex that does not exist");
					}
				}
				else
				{
					indices.resize(vertexCount);
					std::iota(indices.begin(), indices.end(), 0u);
				}
				if (primitive.type == cgltf_primitive_type_triangle_strip)
				{
					indices = MeshUtils::TriangleStripToList(indices);
				}
				else if (primitive.type == cgltf_primitive_type_triangle_fan)
				{
					indices = MeshUtils::TriangleFanToList(indices);
				}
				else
				{
					indices.resize(indices.size() - indices.size() % 3);
				}
				if (indices.empty())
				{
					return std::optional<MeshData>();
				}
				mesh.Indices = std::move(indices);
				if (Result<void> targets = ReadMorphs(primitive, vertexCount, mesh); !targets)
				{
					return targets.GetError();
				}
				if (mesh.Normals.empty() || mesh.Tangents.empty())
				{
					// The vertices of their own that the corners get below are moved like the ones they come from.
					if (Result<void> spent = m_Budget.Spend(CountDeltasOfCorners(mesh), MorphDeltaSize); !spent)
					{
						return spent.GetError();
					}
				}
				Submesh submesh;
				submesh.IndexCount = static_cast<uint32_t>(mesh.Indices.size());
				submesh.VertexCount = static_cast<uint32_t>(vertexCount);
				mesh.Submeshes = { submesh };
				mesh.Materials = { AssetHandle() };

				if (mesh.Normals.empty())
				{
					// glTF 2.0, 3.7.2.1: without normals, flat normals are computed and the file's tangents ignored
					// (they do not belong to the new normals); MikkTSpace makes new ones below.
					mesh.Tangents.clear();
					MeshUtils::GenerateFlatNormals(mesh);
				}
				if (mesh.Tangents.empty())
				{
					if (Result<void> tangents = MeshUtils::GenerateTangents(mesh); !tangents)
					{
						return tangents.GetError();
					}
				}
				return std::optional<MeshData>(std::move(mesh));
			}

			// ---- Morph targets ----

			// The bytes of one stored delta: the vertex and its movement of position, normal and tangent.
			static constexpr size_t MorphDeltaSize = sizeof(uint32_t) + 3 * sizeof(glm::vec3);

			// The deltas of one attribute that are not zero, by ascending vertex.
			using Deltas = std::vector<std::pair<uint32_t, glm::vec3>>;

			static size_t CountDeltas(const MeshData& mesh)
			{
				size_t count = 0;
				for (const MorphTarget& target : mesh.Morphs)
				{
					count += target.Vertices.size();
				}
				return count;
			}

			// How many deltas there are when every corner of every triangle has a vertex of its own.
			static size_t CountDeltasOfCorners(const MeshData& mesh)
			{
				if (mesh.Morphs.empty())
				{
					return 0;
				}
				std::vector<size_t> deltas(mesh.Positions.size(), 0);
				for (const MorphTarget& target : mesh.Morphs)
				{
					for (const uint32_t vertex : target.Vertices)
					{
						++deltas[vertex];
					}
				}
				size_t count = 0;
				for (const uint32_t vertex : mesh.Indices)
				{
					count += deltas[vertex];
				}
				return count;
			}

			// An accessor without a base buffer view holds zeros except where its sparse part says otherwise; only
			// that part is read then, so that the cost of a target is that of what it moves.
			Result<Deltas> ReadDeltas(const cgltf_accessor& accessor, size_t vertexCount, std::string_view what)
			{
				if (cgltf_num_components(accessor.type) != 3 || accessor.count != vertexCount)
				{
					return Error::Format("{} must be a VEC3 per vertex", what);
				}
				std::vector<uint32_t> vertices;
				std::vector<glm::vec3> values;
				if (accessor.buffer_view != nullptr)
				{
					Result<std::vector<glm::vec3>> dense = ReadFloats<glm::vec3, 3>(accessor, vertexCount, what);
					if (!dense)
					{
						return dense.GetError();
					}
					values = std::move(*dense);
					vertices.resize(vertexCount);
					std::iota(vertices.begin(), vertices.end(), 0u);
				}
				else if (accessor.is_sparse)
				{
					const cgltf_accessor_sparse& sparse = accessor.sparse;
					if (Result<void> spent = m_Budget.Spend(sparse.count, sizeof(uint32_t) + sizeof(glm::vec3)); !spent)
					{
						return spent.GetError();
					}
					cgltf_accessor indices{};
					indices.component_type = sparse.indices_component_type;
					indices.type = cgltf_type_scalar;
					indices.count = sparse.count;
					indices.offset = sparse.indices_byte_offset;
					indices.stride = cgltf_component_size(sparse.indices_component_type);
					indices.buffer_view = sparse.indices_buffer_view;
					cgltf_accessor moved = accessor;
					moved.is_sparse = false;
					moved.count = sparse.count;
					moved.offset = sparse.values_byte_offset;
					moved.stride = cgltf_calc_size(accessor.type, accessor.component_type);
					moved.buffer_view = sparse.values_buffer_view;
					vertices.resize(sparse.count);
					values.resize(sparse.count);
					if (sparse.count != 0
					    && (cgltf_accessor_unpack_indices(&indices, vertices.data(), sizeof(uint32_t), sparse.count)
					            != sparse.count
					        || cgltf_accessor_unpack_floats(&moved, glm::value_ptr(values[0]), sparse.count * 3)
					            != sparse.count * 3))
					{
						return Error::Format("{} cannot be read", what);
					}
				}
				// Sparse indices should ascend; a file whose indices do not means the last value of a vertex.
				std::vector<size_t> order(vertices.size());
				std::iota(order.begin(), order.end(), size_t{ 0 });
				if (!std::ranges::is_sorted(vertices))
				{
					std::ranges::stable_sort(order, {}, [&](size_t entry) { return vertices[entry]; });
				}
				Deltas deltas;
				for (const size_t entry : order)
				{
					const glm::vec3& value = values[entry];
					if (vertices[entry] >= vertexCount || !std::isfinite(value.x) || !std::isfinite(value.y)
					    || !std::isfinite(value.z))
					{
						return Error::Format(
							"{} has a vertex that does not exist or a number that is not finite", what);
					}
					if (!deltas.empty() && deltas.back().first == vertices[entry])
					{
						deltas.pop_back();
					}
					if (value != glm::vec3(0.0f))
					{
						deltas.emplace_back(vertices[entry], value);
					}
				}
				return deltas;
			}

			// The morph targets of a primitive, for the vertices of `mesh`, which are still those of the file.
			Result<void> ReadMorphs(const cgltf_primitive& primitive, size_t vertexCount, MeshData& mesh)
			{
				for (size_t index = 0; index < primitive.targets_count; ++index)
				{
					const cgltf_morph_target& source = primitive.targets[index];
					Deltas positions;
					Deltas normals;
					Deltas tangents;
					for (const cgltf_attribute& attribute : std::span(source.attributes, source.attributes_count))
					{
						Deltas* target = nullptr;
						switch (attribute.type)
						{
							case cgltf_attribute_type_position:
								target = &positions;
								break;
							// Without normals the mesh gets flat ones, and without tangents new ones: the file's deltas
							// do not belong to those.
							case cgltf_attribute_type_normal:
								if (mesh.Normals.empty())
								{
									continue;
								}
								target = &normals;
								break;
							case cgltf_attribute_type_tangent:
								if (mesh.Normals.empty() || mesh.Tangents.empty())
								{
									continue;
								}
								target = &tangents;
								break;
							default:
								m_OtherTargetAttributes = true;
								continue;
						}
						const std::string what = std::format("morph target {} {}", index, NameOf(attribute.name));
						Result<Deltas> read = ReadDeltas(*attribute.data, vertexCount, what);
						if (!read)
						{
							return read.GetError();
						}
						*target = std::move(*read);
					}

					std::vector<uint32_t> vertices;
					for (const Deltas* deltas : { &positions, &normals, &tangents })
					{
						for (const auto& [vertex, delta] : *deltas)
						{
							vertices.push_back(vertex);
						}
					}
					std::ranges::sort(vertices);
					vertices.erase(std::ranges::unique(vertices).begin(), vertices.end());
					if (Result<void> spent = m_Budget.Spend(vertices.size(), MorphDeltaSize); !spent)
					{
						return spent;
					}
					// The deltas of one attribute for the vertices of the target: zero where it says nothing.
					const auto spread = [&vertices](const Deltas& deltas) {
						std::vector<glm::vec3> values(vertices.size(), glm::vec3(0.0f));
						size_t entry = 0;
						for (const auto& [vertex, delta] : deltas)
						{
							while (vertices[entry] < vertex)
							{
								++entry;
							}
							values[entry] = delta;
						}
						return values;
					};
					MorphTarget& target = mesh.Morphs.emplace_back();
					target.Positions = spread(positions);
					if (!normals.empty())
					{
						target.Normals = spread(normals);
					}
					if (!tangents.empty())
					{
						target.Tangents = spread(tangents);
					}
					target.Vertices = std::move(vertices);
				}
				mesh.MorphWeights.assign(mesh.Morphs.size(), 0.0f);
				return {};
			}

			// Adds the targets of `primitive`, whose first vertex becomes `vertexBase` of `mesh`, to those of `mesh`.
			static void AppendMorphs(MeshData& mesh, const MeshData& primitive, uint32_t vertexBase)
			{
				mesh.Morphs.resize(std::max(mesh.Morphs.size(), primitive.Morphs.size()));
				mesh.MorphWeights.resize(mesh.Morphs.size(), 0.0f);
				for (size_t index = 0; index < primitive.Morphs.size(); ++index)
				{
					const MorphTarget& from = primitive.Morphs[index];
					MorphTarget& to = mesh.Morphs[index];
					// A primitive without normal deltas among others that have them: zeros keep one per vertex.
					const auto append = [&](std::vector<glm::vec3>& values, const std::vector<glm::vec3>& added) {
						if (values.empty() && added.empty())
						{
							return;
						}
						values.resize(to.Vertices.size(), glm::vec3(0.0f));
						values.insert(values.end(), added.begin(), added.end());
						values.resize(to.Vertices.size() + from.Vertices.size(), glm::vec3(0.0f));
					};
					append(to.Normals, from.Normals);
					append(to.Tangents, from.Tangents);
					to.Positions.insert(to.Positions.end(), from.Positions.begin(), from.Positions.end());
					for (const uint32_t vertex : from.Vertices)
					{
						to.Vertices.push_back(vertexBase + vertex);
					}
				}
			}

			// The names of `extras.targetNames`, made unique and never empty, and the default weights of the mesh.
			static void NameMorphs(MeshData& mesh, const cgltf_mesh& gltfMesh)
			{
				std::set<std::string> taken;
				for (size_t index = 0; index < mesh.Morphs.size(); ++index)
				{
					const std::string_view name =
						index < gltfMesh.target_names_count ? NameOf(gltfMesh.target_names[index]) : std::string_view();
					mesh.Morphs[index].Name = Internal::UniqueName(taken, name, "Target", index);
					if (index < gltfMesh.weights_count && std::isfinite(gltfMesh.weights[index]))
					{
						mesh.MorphWeights[index] = gltfMesh.weights[index];
					}
				}
			}

			// The four largest influences of each vertex from all JOINTS_n / WEIGHTS_n sets (a joint named twice counts
			// once, with the sum), normalized (D-116). A vertex without any keeps zero weights (BindSkin).
			Result<void> GatherInfluences(
				MeshData& mesh, size_t vertexCount, const std::map<cgltf_int, std::vector<glm::u16vec4>>& jointSets,
				const std::map<cgltf_int, std::vector<glm::vec4>>& weightSets)
			{
				std::vector<cgltf_int> sets;
				for (const auto& [set, joints] : jointSets)
				{
					if (weightSets.contains(set))
					{
						sets.push_back(set);
					}
				}
				if (sets.size() != jointSets.size() || sets.size() != weightSets.size())
				{
					Warn("a primitive has joints without weights (or the reverse); they are ignored");
				}
				if (sets.empty())
				{
					return {};
				}
				mesh.Joints.assign(vertexCount, glm::u16vec4(0));
				mesh.Weights.assign(vertexCount, glm::vec4(0.0f));
				std::vector<std::pair<uint16_t, float>> influences;
				for (size_t vertex = 0; vertex < vertexCount; ++vertex)
				{
					influences.clear();
					for (const cgltf_int set : sets)
					{
						for (int i = 0; i < 4; ++i)
						{
							const float weight = weightSets.at(set)[vertex][i];
							if (!(weight >= 0.0f) || !std::isfinite(weight))
							{
								return Error("a skin weight is negative or not finite");
							}
							if (weight == 0.0f)
							{
								continue;
							}
							const uint16_t joint = jointSets.at(set)[vertex][i];
							const auto same = std::ranges::find(influences, joint, &std::pair<uint16_t, float>::first);
							if (same != influences.end())
							{
								same->second += weight;
							}
							else
							{
								influences.emplace_back(joint, weight);
							}
						}
					}
					std::ranges::stable_sort(influences, [](const auto& a, const auto& b) {
						return a.second != b.second ? a.second > b.second : a.first < b.first;
					});
					if (influences.size() > 4)
					{
						m_ExtraInfluences = true;
						influences.resize(4);
					}
					float sum = 0.0f;
					for (const auto& [joint, weight] : influences)
					{
						sum += weight;
					}
					for (size_t i = 0; i < influences.size(); ++i)
					{
						mesh.Joints[vertex][static_cast<int>(i)] = influences[i].first;
						mesh.Weights[vertex][static_cast<int>(i)] = influences[i].second / sum;
					}
				}
				return {};
			}

			// The bytes of one vertex of the mesh, with a normal and a tangent.
			static size_t VertexSize(const MeshData& mesh)
			{
				return sizeof(glm::vec3) * 2 + sizeof(glm::vec4) + (mesh.UV0.empty() ? 0 : sizeof(glm::vec2))
					+ (mesh.UV1.empty() ? 0 : sizeof(glm::vec2)) + (mesh.Colors.empty() ? 0 : sizeof(glm::vec4))
					+ (mesh.Joints.empty() ? 0 : sizeof(glm::u16vec4) + sizeof(glm::vec4));
			}

			template<typename T>
			static Result<void> Assign(std::vector<T>& target, Result<std::vector<T>> values)
			{
				if (!values)
				{
					return values.GetError();
				}
				target = std::move(*values);
				return {};
			}

			Result<void> ReadColors(
				const cgltf_accessor& accessor, size_t vertexCount, std::string_view what,
				std::vector<glm::vec4>& colors)
			{
				if (accessor.type == cgltf_type_vec4)
				{
					return Assign(colors, ReadFloats<glm::vec4, 4>(accessor, vertexCount, what));
				}
				Result<std::vector<glm::vec3>> rgb = ReadFloats<glm::vec3, 3>(accessor, vertexCount, what);
				if (!rgb)
				{
					return rgb.GetError();
				}
				if (Result<void> spent = m_Budget.Spend(vertexCount, sizeof(glm::vec4)); !spent)
				{
					return spent;
				}
				colors.resize(vertexCount);
				for (size_t index = 0; index < vertexCount; ++index)
				{
					colors[index] = glm::vec4((*rgb)[index], 1.0f);
				}
				return {};
			}

			Result<void> ReadJoints(
				const cgltf_accessor& accessor, size_t vertexCount, std::string_view what,
				std::vector<glm::u16vec4>& joints)
			{
				if (accessor.type != cgltf_type_vec4 || accessor.count != vertexCount)
				{
					return Error::Format("{} must be a VEC4 per vertex", what);
				}
				if (Result<void> spent = m_Budget.Spend(vertexCount, sizeof(glm::u16vec4)); !spent)
				{
					return spent;
				}
				joints.resize(vertexCount);
				for (size_t index = 0; index < vertexCount; ++index)
				{
					cgltf_uint values[4] = {};
					if (!cgltf_accessor_read_uint(&accessor, index, values, 4))
					{
						return Error::Format("{} cannot be read", what);
					}
					for (int component = 0; component < 4; ++component)
					{
						if (values[component] > std::numeric_limits<uint16_t>::max())
						{
							return Error::Format("{} has a joint index above 65535", what);
						}
						joints[index][component] = static_cast<uint16_t>(values[component]);
					}
				}
				return {};
			}

			// ---- Nodes ----

			std::vector<Internal::SceneNode> ImportNodes()
			{
				std::vector<const cgltf_node*> roots;
				const cgltf_scene* scene =
					m_Data.scene != nullptr ? m_Data.scene : (m_Data.scenes_count != 0 ? &m_Data.scenes[0] : nullptr);
				if (scene != nullptr)
				{
					std::set<const cgltf_node*> listed;
					for (cgltf_node* root : std::span(scene->nodes, scene->nodes_count))
					{
						if (listed.insert(root).second)
						{
							roots.push_back(root);
						}
					}
					if (roots.size() != scene->nodes_count)
					{
						Warn("the scene lists a node more than once; it is imported once");
					}
				}
				else
				{
					for (size_t index = 0; index < m_Data.nodes_count; ++index)
					{
						if (m_Data.nodes[index].parent == nullptr)
						{
							roots.push_back(&m_Data.nodes[index]);
						}
					}
				}

				std::vector<Internal::SceneNode> nodes;
				// Depth first, children in order: hierarchy pre-order.
				std::vector<std::pair<const cgltf_node*, int32_t>> pending;
				for (auto root = roots.rbegin(); root != roots.rend(); ++root)
				{
					pending.emplace_back(*root, -1);
				}
				while (!pending.empty())
				{
					const auto [gltfNode, parent] = pending.back();
					pending.pop_back();
					const auto index = static_cast<int32_t>(nodes.size());
					nodes.push_back({ gltfNode, ConvertNode(*gltfNode) });
					nodes.back().Node.Parent = parent;
					for (size_t child = gltfNode->children_count; child-- > 0;)
					{
						pending.emplace_back(gltfNode->children[child], index);
					}
				}
				return nodes;
			}

			ModelNode ConvertNode(const cgltf_node& gltfNode)
			{
				ModelNode node;
				const size_t index = static_cast<size_t>(&gltfNode - m_Data.nodes);
				node.Name = gltfNode.name != nullptr && gltfNode.name[0] != '\0' ? std::string(gltfNode.name)
																				 : std::format("Node #{}", index);
				if (gltfNode.has_matrix)
				{
					if (!DecomposeTransform(
							glm::make_mat4(gltfNode.matrix), node.Translation, node.Rotation, node.Scale))
					{
						node.Translation = glm::vec3(gltfNode.matrix[12], gltfNode.matrix[13], gltfNode.matrix[14]);
						Warn(std::format(
							"node {} has a matrix that is not translation, rotation and scale; only its translation is "
							"kept",
							index));
					}
				}
				else
				{
					node.Translation = glm::make_vec3(gltfNode.translation);
					// glTF stores quaternions as x, y, z, w.
					node.Rotation = glm::normalize(glm::quat(
						gltfNode.rotation[3], gltfNode.rotation[0], gltfNode.rotation[1], gltfNode.rotation[2]));
					node.Scale = glm::make_vec3(gltfNode.scale);
				}
				if (gltfNode.mesh != nullptr && gltfNode.mesh->primitives_count != 0)
				{
					node.MorphWeights = StartWeights(gltfNode, index);
				}
				if (gltfNode.camera != nullptr && m_Settings.ImportCameras)
				{
					node.Camera = ConvertCamera(*gltfNode.camera, node.Name);
				}
				if (gltfNode.light != nullptr && m_Settings.ImportLights)
				{
					ConvertLight(*gltfNode.light, node);
				}
				return node;
			}

			// The node's weights, or else those of its mesh, one per morph target.
			std::vector<float> StartWeights(const cgltf_node& node, size_t index)
			{
				const cgltf_mesh& mesh = *node.mesh;
				std::vector<float> weights(mesh.primitives[0].targets_count, 0.0f);
				const std::span<const float> from = node.weights_count != 0
					? std::span<const float>(node.weights, node.weights_count)
					: std::span<const float>(mesh.weights, mesh.weights_count);
				std::copy_n(from.begin(), std::min(from.size(), weights.size()), weights.begin());
				if (!std::ranges::all_of(weights, [](float weight) { return std::isfinite(weight); }))
				{
					Warn(std::format("node {} has a morph weight that is not finite; its weights are zero", index));
					weights.assign(weights.size(), 0.0f);
				}
				return weights;
			}

			// The camera of a node; none, with a warning, when its numbers describe no view.
			std::optional<CameraComponent> ConvertCamera(const cgltf_camera& gltfCamera, const std::string& node)
			{
				CameraComponent camera;
				camera.Primary = false;
				if (gltfCamera.type == cgltf_camera_type_orthographic)
				{
					const cgltf_camera_orthographic& orthographic = gltfCamera.data.orthographic;
					camera.Projection = ProjectionType::Orthographic;
					camera.OrthoSize = 2.0f * orthographic.ymag;
					camera.Near = orthographic.znear;
					camera.Far = orthographic.zfar;
				}
				else
				{
					const cgltf_camera_perspective& perspective = gltfCamera.data.perspective;
					camera.Projection = ProjectionType::Perspective;
					camera.VerticalFOV = glm::degrees(perspective.yfov);
					camera.Near = perspective.znear;
					if (perspective.has_zfar)
					{
						camera.Far = perspective.zfar;
					}
				}
				const bool view = camera.Projection == ProjectionType::Orthographic
					? std::isfinite(camera.OrthoSize) && camera.OrthoSize > 0.0f
					: camera.VerticalFOV > 0.0f && camera.VerticalFOV < 180.0f && camera.Near > 0.0f;
				if (!(view && std::isfinite(camera.Near) && std::isfinite(camera.Far) && camera.Far > camera.Near))
				{
					Warn(std::format("the camera of node '{}' describes no view; it is not imported", node));
					return std::nullopt;
				}
				return camera;
			}

			// KHR_lights_punctual: lux for directional lights, candela for point and spot lights (whose lumens are
			// 4 pi times that), ranges in meters (undefined means unlimited), half cone angles in radians.
			void ConvertLight(const cgltf_light& light, ModelNode& node)
			{
				const glm::vec3 color = glm::make_vec3(light.color);
				const std::array<float, 7> numbers = { color.x,
					                                   color.y,
					                                   color.z,
					                                   light.intensity,
					                                   light.range,
					                                   light.spot_inner_cone_angle,
					                                   light.spot_outer_cone_angle };
				if (!std::ranges::all_of(numbers, [](float value) { return std::isfinite(value) && value >= 0.0f; }))
				{
					Warn(std::format(
						"the light of node '{}' has a number that is negative or not finite; it is not imported",
						node.Name));
					return;
				}
				switch (light.type)
				{
					case cgltf_light_type_directional:
						node.DirectionalLight = DirectionalLightComponent{ color, light.intensity, true };
						break;
					case cgltf_light_type_point:
						node.PointLight = PointLightComponent{ color, light.intensity * LumensPerCandela, light.range };
						break;
					case cgltf_light_type_spot:
						node.SpotLight = SpotLightComponent{ color, light.intensity * LumensPerCandela, light.range,
							                                 glm::degrees(light.spot_inner_cone_angle),
							                                 glm::degrees(light.spot_outer_cone_angle) };
						break;
					case cgltf_light_type_invalid:
					case cgltf_light_type_max_enum:
						break;
				}
			}

			const AssetLoadContext& m_Context;
			cgltf_data& m_Data;
			ModelImportSettings m_Settings;
			Internal::GltfBudget m_Budget;
			std::vector<TextureUse> m_TextureUses;
			std::vector<std::string> m_TextureKeys;
			std::map<size_t, std::optional<Image>> m_Images;
			std::set<const Image*> m_UsedImages;
			std::map<std::pair<size_t, bool>, AssetHandle> m_TextureHandles;
			std::vector<AssetHandle> m_MaterialHandles;
			std::vector<SubAssetRef> m_Textures;
			std::vector<SubAssetRef> m_Materials;
			std::vector<SubAssetRef> m_Meshes;
			bool m_ExtraInfluences = false;
			bool m_OtherTargetAttributes = false;
		};
	}

	Result<Ref<Asset>> GltfImporter::Load(const AssetLoadContext& context) const
	{
		const Result<ModelImportSettings> settings =
			ParseModelImportSettings(context.Types, context.Metadata.ImportSettings, context.Report);
		if (!settings)
		{
			return AddSource(AssetMetadata::GetMetaPath(context.Record.Path), settings.GetError());
		}
		Result<Buffer> bytes = context.Vfs.ReadBinary(context.Record.Path);
		if (!bytes)
		{
			return bytes.GetError();
		}
		FileReader reader{ context.Vfs, {} };
		cgltf_options options{};
		options.file.read = &ReadFile;
		options.file.release = &ReleaseFile;
		options.file.user_data = &reader;

		cgltf_data* parsed = nullptr;
		const cgltf_result parseResult = cgltf_parse(&options, bytes->Data(), bytes->Size(), &parsed);
		DataPointer data(parsed);
		if (parseResult != cgltf_result_success)
		{
			return Error::Format("not a valid glTF 2.0 file: {}", Describe(parseResult));
		}
		for (size_t index = 0; index < data->extensions_required_count; ++index)
		{
			const std::string_view extension = data->extensions_required[index];
			if (std::ranges::find(SupportedRequiredExtensions, extension) == SupportedRequiredExtensions.end())
			{
				return Error::Format(
					"the file requires the glTF extension {}, which Gambit does not support", extension);
			}
		}
		// The buffers are needed for validation (index bounds); external ones are read through the VFS.
		if (const cgltf_result loaded = cgltf_load_buffers(&options, data.get(), context.Record.Path.c_str());
		    loaded != cgltf_result_success)
		{
			return Error::Format(
				"cannot load the buffers: {}{}", Describe(loaded),
				reader.Failure.empty() ? "" : " (" + reader.Failure + ")");
		}
		if (Result<void> sizes = CheckSizes(*data); !sizes)
		{
			return Error::Format("the glTF data is inconsistent: {}", sizes.GetError().Message);
		}
		if (const cgltf_result valid = cgltf_validate(data.get()); valid != cgltf_result_success)
		{
			return Error::Format("the glTF data is inconsistent: {}", Describe(valid));
		}
		return GltfImport(context, *data, *settings).Run();
	}
}
