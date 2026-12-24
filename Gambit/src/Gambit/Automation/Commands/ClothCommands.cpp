#include "Gambit/Automation/BuiltinCommands.h"
#include "Gambit/Automation/Commands/CommandSupport.h"
#include "gbpch.h"

#include "Gambit/Animation/ClothBaker.h"
#include "Gambit/Automation/CommandRegistry.h"
#include "Gambit/Automation/EditorContext.h"
#include "Gambit/Renderer/VertexCache.h"

#include <array>

namespace Gambit
{
	namespace Commands
	{
		namespace
		{
			using namespace CommandSupport;

			Error Invalid(std::string message)
			{
				return MakeCommandError(CommandErrorCode::InvalidArguments, std::move(message));
			}

			template<size_t Count>
			Result<std::array<float, Count>> Numbers(const Json& value, std::string_view name)
			{
				std::array<float, Count> numbers{};
				if (!value.is_array() || value.size() != Count
				    || !std::ranges::all_of(value, [](const Json& number) { return number.is_number(); }))
				{
					return Invalid(std::format("{} is an array of {} numbers", name, Count));
				}
				for (size_t index = 0; index < Count; ++index)
				{
					numbers[index] = value[index].get<float>();
				}
				return numbers;
			}

			Result<void> ReadVector(const Json& object, const char* name, std::string_view where, glm::vec3& out)
			{
				if (!object.contains(name))
				{
					return {};
				}
				const auto numbers = Numbers<3>(object.at(name), std::format("{}{}", where, name));
				if (!numbers)
				{
					return numbers.GetError();
				}
				out = glm::vec3((*numbers)[0], (*numbers)[1], (*numbers)[2]);
				return {};
			}

			Result<void> ReadNumber(const Json& object, const char* name, std::string_view where, float& out)
			{
				if (!object.contains(name))
				{
					return {};
				}
				if (!object.at(name).is_number())
				{
					return Invalid(std::format("{}{} is a number", where, name));
				}
				out = object.at(name).get<float>();
				return {};
			}

			// As scene files store rotations: the quaternion [x, y, z, w], here of any length above 0.
			Result<void> ReadRotation(const Json& object, std::string_view where, glm::quat& out)
			{
				if (!object.contains("rotation"))
				{
					return {};
				}
				const auto numbers = Numbers<4>(object.at("rotation"), std::format("{}rotation", where));
				if (!numbers)
				{
					return numbers.GetError();
				}
				const glm::quat rotation((*numbers)[3], (*numbers)[0], (*numbers)[1], (*numbers)[2]);
				const float length = glm::length(rotation);
				if (!(length > 1e-6f) || !std::isfinite(length))
				{
					return Invalid(std::format("{}rotation is a quaternion [x, y, z, w] that is not 0", where));
				}
				out = rotation / length;
				return {};
			}

			Result<void>
			CheckMembers(const Json& object, std::string_view where, std::initializer_list<std::string_view> allowed)
			{
				if (!object.is_object())
				{
					return Invalid(std::format("{} is an object", where));
				}
				for (const auto& [key, value] : object.items())
				{
					if (std::ranges::find(allowed, key) == allowed.end())
					{
						return Invalid(std::format("{} has no '{}'", where, key));
					}
				}
				return {};
			}

			Result<ClothCollider> ReadCollider(const Json& json, size_t index)
			{
				const std::string where = std::format("colliders[{}].", index);
				const std::string_view name = std::string_view(where).substr(0, where.size() - 1);
				if (Result<void> members = CheckMembers(
						json, name, { "shape", "position", "rotation", "radius", "height", "halfExtents", "keys" });
				    !members)
				{
					return members.GetError();
				}
				constexpr std::array<std::string_view, 4> Shapes = { "plane", "sphere", "capsule", "box" };
				const Json shape = json.value("shape", Json());
				const auto found = shape.is_string()
					? std::ranges::find(Shapes, std::string_view(shape.get_ref<const std::string&>()))
					: Shapes.end();
				if (found == Shapes.end())
				{
					return Invalid(std::format("{}shape is plane, sphere, capsule or box", where));
				}
				ClothCollider collider;
				collider.Shape = static_cast<ClothColliderShape>(found - Shapes.begin());
				for (const Result<void>& read :
				     { ReadVector(json, "position", where, collider.Position),
				       ReadRotation(json, where, collider.Rotation), ReadNumber(json, "radius", where, collider.Radius),
				       ReadNumber(json, "height", where, collider.Height),
				       ReadVector(json, "halfExtents", where, collider.HalfExtents) })
				{
					if (!read)
					{
						return read.GetError();
					}
				}
				const Json keys = json.value("keys", Json::array());
				if (!keys.is_array())
				{
					return Invalid(std::format("{}keys is an array", where));
				}
				for (size_t entry = 0; entry < keys.size(); ++entry)
				{
					const std::string at = std::format("{}keys[{}].", where, entry);
					const Json& item = keys[entry];
					if (Result<void> members = CheckMembers(
							item, std::string_view(at).substr(0, at.size() - 1), { "time", "position", "rotation" });
					    !members)
					{
						return members.GetError();
					}
					// What a key does not say stays as the collider has it.
					ClothColliderKey key{ 0.0f, collider.Position, collider.Rotation };
					for (const Result<void>& read :
					     { ReadNumber(item, "time", at, key.Time), ReadVector(item, "position", at, key.Position),
					       ReadRotation(item, at, key.Rotation) })
					{
						if (!read)
						{
							return read.GetError();
						}
					}
					collider.Keys.push_back(key);
				}
				return collider;
			}

			Result<ClothSettings> ReadSettings(const Json& arguments)
			{
				ClothSettings settings;
				const auto count = [&arguments](const char* name, uint32_t fallback) {
					return static_cast<uint32_t>(GetInteger(arguments, name, fallback));
				};
				settings.Frames = count("frames", settings.Frames);
				settings.Substeps = count("substeps", settings.Substeps);
				settings.Seed = static_cast<uint64_t>(GetInteger(arguments, "seed", 0));
				settings.Loop = GetBool(arguments, "loop", settings.Loop);
				if (Has(arguments, "blendFrames"))
				{
					settings.BlendFrames = count("blendFrames", 0);
				}
				const std::array<std::pair<const char*, float*>, 10> numbers = { {
					{ "frameRate", &settings.FrameRate },
					{ "stiffness", &settings.Stiffness },
					{ "bendStiffness", &settings.BendStiffness },
					{ "maxStretch", &settings.MaxStretch },
					{ "damping", &settings.Damping },
					{ "gust", &settings.Gust },
					{ "drag", &settings.Drag },
					{ "thickness", &settings.Thickness },
					{ "friction", &settings.Friction },
					{ "warmup", &settings.Warmup },
				} };
				for (const auto& [name, value] : numbers)
				{
					if (Result<void> read = ReadNumber(arguments, name, "", *value); !read)
					{
						return read.GetError();
					}
				}
				for (const Result<void>& read : { ReadVector(arguments, "gravity", "", settings.Gravity),
				                                  ReadVector(arguments, "wind", "", settings.Wind) })
				{
					if (!read)
					{
						return read.GetError();
					}
				}
				if (Has(arguments, "pinAbove"))
				{
					settings.PinAbove = 0.0f;
					if (Result<void> read = ReadNumber(arguments, "pinAbove", "", *settings.PinAbove); !read)
					{
						return read.GetError();
					}
				}
				const Json boxes = arguments.value("pinBoxes", Json::array());
				for (size_t index = 0; index < boxes.size(); ++index)
				{
					const std::string where = std::format("pinBoxes[{}]", index);
					const Json& item = boxes[index];
					if (Result<void> members = CheckMembers(item, where, { "min", "max" }); !members)
					{
						return members.GetError();
					}
					if (!item.contains("min") || !item.contains("max"))
					{
						return Invalid(std::format("{} has min and max", where));
					}
					ClothPinBox box;
					for (const Result<void>& read : { ReadVector(item, "min", where + ".", box.Min),
					                                  ReadVector(item, "max", where + ".", box.Max) })
					{
						if (!read)
						{
							return read.GetError();
						}
					}
					settings.PinBoxes.push_back(box);
				}
				if (Has(arguments, "pinColor"))
				{
					const Json& item = arguments.at("pinColor");
					if (Result<void> members = CheckMembers(item, "pinColor", { "color", "tolerance" }); !members)
					{
						return members.GetError();
					}
					ClothPinColor color;
					for (const Result<void>& read : { ReadVector(item, "color", "pinColor.", color.Color),
					                                  ReadNumber(item, "tolerance", "pinColor.", color.Tolerance) })
					{
						if (!read)
						{
							return read.GetError();
						}
					}
					settings.PinColor = color;
				}
				const Json colliders = arguments.value("colliders", Json::array());
				for (size_t index = 0; index < colliders.size(); ++index)
				{
					Result<ClothCollider> collider = ReadCollider(colliders[index], index);
					if (!collider)
					{
						return collider.GetError();
					}
					settings.Colliders.push_back(std::move(*collider));
				}
				if (Result<void> valid = ValidateClothSettings(settings); !valid)
				{
					return Invalid(valid.GetError().Message);
				}
				return settings;
			}

			// The mesh asset that the argument names: a mesh, or the only mesh (or the one called meshName) of a model.
			Result<AssetHandle> FindClothMesh(EditorContext& context, const Json& arguments)
			{
				const std::string text = GetString(arguments, "mesh");
				const std::string name = GetString(arguments, "meshName");
				const Result<const AssetRecord*> found = FindAsset(context, text);
				if (!found)
				{
					return found.GetError();
				}
				const AssetRecord record = **found;
				if (record.Type == AssetType::Mesh && name.empty())
				{
					return record.Handle;
				}
				if (record.Type != AssetType::Model)
				{
					return Invalid(std::format(
						"'{}' is a {}: mesh names a mesh, or a model (with meshName when it has several)", text,
						ToString(record.Type)));
				}
				AssetManager& assets = context.GetProject()->GetAssets();
				if (Result<Ref<Asset>> model = assets.LoadAsset(record.Handle); !model)
				{
					return AddSource(text, model.GetError());
				}
				std::vector<std::string> names;
				AssetHandle mesh;
				for (const AssetRecord& sub : assets.GetRegistry().ListSubAssets(record.Handle))
				{
					if (sub.Type == AssetType::Mesh)
					{
						names.push_back(sub.SubAssetKey.substr(sub.SubAssetKey.find('/') + 1));
						if (name.empty() || names.back() == name)
						{
							mesh = sub.Handle;
						}
					}
				}
				if (!mesh.IsValid() || (name.empty() && names.size() > 1))
				{
					return Invalid(
						std::format("'{}': name one of its meshes with meshName ({})", text, JoinNames(names)));
				}
				return mesh;
			}

			CommandResult ClothBakeCommand(EditorContext& context, const Json& arguments)
			{
				const Result<ClothSettings> settings = ReadSettings(arguments);
				if (!settings)
				{
					return Fail(settings.GetError());
				}
				Result<std::string> path = context.ResolveAssetPath(GetString(arguments, "path"), ".gvcache");
				if (!path)
				{
					return Fail(path.GetError());
				}
				VFS& vfs = context.GetProject()->GetVFS();
				if (vfs.Exists(*path) && !GetBool(arguments, "overwrite", false))
				{
					return Fail(
						CommandErrorCode::AlreadyExists,
						std::format("'{}' exists already: pass overwrite to replace it", *path));
				}
				const Result<AssetHandle> mesh = FindClothMesh(context, arguments);
				if (!mesh)
				{
					return Fail(mesh.GetError());
				}
				AssetManager& assets = context.GetProject()->GetAssets();
				const Ref<MeshSource> source = assets.GetAsset<MeshSource>(*mesh);
				if (source == nullptr)
				{
					return Fail(CommandErrorCode::Failed, "cannot load the mesh (see the log)");
				}

				const Result<std::optional<ClothBake>> baked =
					BakeCloth(source->GetData(), *settings, [&context](float fraction) {
						return context.ReportProgress(fraction, "Baking cloth");
					});
				if (!baked)
				{
					return Fail(baked.GetError());
				}
				if (!*baked)
				{
					return Fail(CommandErrorCode::Failed, "the bake was cancelled; nothing was written");
				}
				const ClothBake& bake = **baked;
				const Result<std::vector<std::byte>> file =
					EncodeVertexCache(bake.VertexCount, settings->FrameRate, bake.Positions, bake.Normals);
				if (!file)
				{
					return Fail(AddSource(*path, file.GetError()));
				}
				if (Result<void> written = vfs.Write(*path, BufferView(file->data(), file->size())); !written)
				{
					return Fail(AddSource(*path, written.GetError()));
				}
				const Result<AssetHandle> handle = assets.RegisterFile(*path);
				if (!handle)
				{
					return Fail(AddSource(*path, handle.GetError()));
				}
				assets.UnloadAsset(*handle); // a replaced file must be read again

				Json data = Json::object();
				data["handle"] = handle->ToString();
				data["path"] = *path;
				data["size"] = file->size();
				data["vertices"] = bake.VertexCount;
				data["particles"] = bake.ParticleCount;
				data["pinned"] = bake.PinnedCount;
				data["frames"] = settings->Frames;
				data["frameRate"] = settings->FrameRate;
				data["duration"] = GetVertexCacheDuration(settings->Frames, settings->FrameRate, settings->Loop);
				data["largestStretch"] = bake.LargestStretch;
				CommandResult result = CommandResult::Success(
					std::move(data),
					std::format("Baked {} frames of {} vertices into '{}'", settings->Frames, bake.VertexCount, *path));
				if (bake.PinnedCount == 0 && (settings->PinAbove || !settings->PinBoxes.empty() || settings->PinColor))
				{
					result.Warnings.push_back("no vertex is where the pins are: they are in the space of the mesh "
					                          "(asset.info has its bounds)");
				}
				else if (bake.PinnedCount == 0 && settings->Colliders.empty())
				{
					result.Warnings.push_back("nothing is pinned and there is no collider: the cloth only falls");
				}
				if (bake.LargestStretch > settings->MaxStretch + 0.05f)
				{
					result.Warnings.push_back(std::format(
						"the cloth stretches by {:.0f} percent somewhere: more substeps help, and pins or colliders "
						"may pull it apart",
						100.0f * bake.LargestStretch));
				}
				return result;
			}
		}

		void RegisterClothCommands(CommandRegistry& registry)
		{
			RegisterOrDie(
				registry,
				CommandInfo{
					.Name = "cloth.bake",
					.Summary = "Simulate a mesh as cloth and write it as a vertex cache",
					.Description =
						"Vertices at one position move as one; edges keep their length; pinned vertices stay where the "
						"mesh has them. Everything is in the space of the mesh, in metres and seconds. The same "
						"arguments give the same file on every machine. The cloth does not collide with itself. Play "
						"the result with a VertexCache component on the same mesh.",
					.Arguments = {
						StringArg("mesh", "A mesh or model: project path or handle (0x...)").Require(),
						StringArg("path", "The .gvcache file to write").Require(),
						StringArg("meshName", "Which mesh of a model with several"),
						BooleanArg("overwrite", "Replace the file"),
						IntegerArg("frames", "Frames written (default 60)").WithRange(2, MaxClothFrames),
						NumberArg("frameRate", "Frames per second (default 30)").WithRange(1, 240),
						IntegerArg("substeps", "Simulation steps per frame (default 20)")
							.WithRange(1, MaxClothSubsteps),
						NumberArg("stiffness", "How well edges keep their length (default 1)").WithRange(0, 1),
						NumberArg("bendStiffness", "How much the cloth resists bending (default 0.2)").WithRange(0, 1),
						NumberArg("maxStretch", "The share an edge may get longer (default 0.05)").WithRange(0, 10),
						NumberArg("damping", "Loss of velocity per second (default 0.5)").WithRange(0, 100),
						ArrayArg("gravity", ArgumentType::Number, "[x, y, z] (default [0, -9.81, 0])"),
						ArrayArg("wind", ArgumentType::Number, "The velocity of the air [x, y, z] (default still)"),
						NumberArg("gust", "How much the wind varies (default 0)").WithRange(0, 1),
						NumberArg("drag", "How fast the air takes the cloth along (default 2)").WithRange(0, 100),
						IntegerArg("seed", "Of the gusts (default 0)").WithMinimum(0),
						NumberArg("thickness", "The distance kept from colliders (default 0.01)").WithRange(0, 100),
						NumberArg("friction", "Against colliders (default 0.3)").WithRange(0, 1),
						NumberArg("warmup", "Seconds simulated before the first frame (default 2)")
							.WithRange(0, MaxClothWarmup),
						BooleanArg("loop", "Make the last frame lead into the first (default true)"),
						IntegerArg("blendFrames", "Frames over which a loop closes (default: a quarter)")
							.WithRange(0, MaxClothFrames),
						NumberArg("pinAbove", "Pin the vertices at this height (y) or above"),
						ArrayArg("pinBoxes", ArgumentType::Object, "Pin the vertices inside: [{ min, max }]"),
						ObjectArg("pinColor", "Pin by vertex colour: { color: [r, g, b], tolerance }"),
						ArrayArg(
							"colliders", ArgumentType::Object,
							"[{ shape: plane|sphere|capsule|box, position, rotation [x, y, z, w], radius, height (of "
							"a capsule, between its caps), halfExtents, keys: [{ time, position, rotation }] }]"),
					},
					.ResultDescription = "{ handle, path, size, vertices, particles, pinned, frames, frameRate, "
										 "duration, largestStretch }",
					.Flags = CommandFlags::Mutating | CommandFlags::RequiresProject | CommandFlags::WritesFiles,
				},
				ClothBakeCommand);
		}
	}
}
