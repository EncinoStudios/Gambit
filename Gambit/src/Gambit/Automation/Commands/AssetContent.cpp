#include "gbpch.h"

#include "Gambit/Automation/Commands/AssetContent.h"

#include "Gambit/Animation/AnimationClip.h"
#include "Gambit/Animation/Skeleton.h"
#include "Gambit/Audio/AudioClip.h"
#include "Gambit/Renderer/MeshSource.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Renderer/ModelUtils.h"
#include "Gambit/Renderer/VertexCache.h"
#include "Gambit/Serialization/FieldSerializer.h"

namespace Gambit::CommandSupport
{
	namespace
	{
		// Numbers as scene files write them: 0.1, not 0.10000000149011612.
		template<typename T>
		Json NumberJson(FieldType type, const T& value)
		{
			FieldInfo field;
			field.Type = type;
			Result<Json> json = FieldValueToJson(field, FieldValue(value));
			return json ? std::move(*json) : Json();
		}

		Json SecondsJson(double seconds)
		{
			return NumberJson(FieldType::Float, static_cast<float>(seconds));
		}

		Json BoundsJson(const AABB& bounds)
		{
			if (bounds.IsEmpty())
			{
				return {};
			}
			Json json = Json::object();
			json["min"] = NumberJson(FieldType::Vec3, bounds.Min);
			json["max"] = NumberJson(FieldType::Vec3, bounds.Max);
			return json;
		}

		Json DescribeMesh(const MeshSource& mesh)
		{
			const MeshData& data = mesh.GetData();
			Json json = Json::object();
			json["vertices"] = data.GetVertexCount();
			json["triangles"] = data.Indices.size() / 3;
			json["submeshes"] = data.Submeshes.size();
			// The vertices a vertex cache of this mesh has (D-141).
			json["cacheVertices"] = data.GetSourceVertexCount();
			json["bounds"] = BoundsJson(data.Bounds);
			json["skeleton"] = data.Skin ? Json(data.Skin->Skeleton.ToString()) : Json();
			// Animation.SetMorphWeight and MorphWeights.Weights take these by name or number.
			Json targets = Json::array();
			for (size_t index = 0; index < data.Morphs.size(); ++index)
			{
				Json entry = Json::object();
				entry["name"] = data.Morphs[index].Name;
				entry["defaultWeight"] = data.MorphWeights[index];
				entry["vertices"] = data.Morphs[index].Vertices.size();
				targets.push_back(std::move(entry));
			}
			json["morphTargets"] = std::move(targets);
			return json;
		}

		Json DescribeSkeleton(const Skeleton& skeleton)
		{
			Json joints = Json::array();
			for (const SkeletonJoint& joint : skeleton.GetJoints())
			{
				Json entry = Json::object();
				entry["name"] = joint.Name;
				entry["parent"] =
					joint.Parent < 0 ? Json() : Json(skeleton.GetJoints()[static_cast<size_t>(joint.Parent)].Name);
				joints.push_back(std::move(entry));
			}
			Json json = Json::object();
			json["joints"] = std::move(joints);
			json["rootMotionJoint"] = skeleton.GetJoints()[skeleton.GetRootMotionJoint()].Name;
			return json;
		}

		Json DescribeClip(const AnimationClip& clip)
		{
			Json events = Json::array();
			for (const AnimationMarker& marker : clip.GetEvents())
			{
				Json entry = Json::object();
				entry["name"] = marker.Name;
				entry["time"] = SecondsJson(marker.Time);
				events.push_back(std::move(entry));
			}
			Json json = Json::object();
			json["name"] = clip.GetName();
			json["duration"] = SecondsJson(clip.GetDuration());
			json["tracks"] = clip.GetTracks().size();
			json["events"] = std::move(events);
			json["problems"] = clip.GetProblems();
			return json;
		}

		Json DescribeVertexCache(const VertexCache& cache)
		{
			Json json = Json::object();
			json["vertices"] = cache.GetVertexCount();
			json["frames"] = cache.GetFrameCount();
			json["frameRate"] = NumberJson(FieldType::Float, cache.GetFrameRate());
			json["duration"] = SecondsJson(cache.GetDuration(true));
			json["bounds"] = BoundsJson(cache.GetBounds());
			return json;
		}

		// One entry for each sub-asset of a type: its handle, its key in the file and what `describe` says.
		template<typename T, typename Describe>
		Json DescribeSubAssets(AssetManager& assets, const Model& model, Describe describe)
		{
			Json list = Json::array();
			for (const AssetHandle handle : model.GetSubAssetHandles(T::StaticType))
			{
				const Ref<T> part = assets.GetAsset<T>(handle);
				if (part == nullptr)
				{
					continue; // a model is loaded with all of its parts
				}
				Json entry = Json::object();
				entry["handle"] = handle.ToString();
				const AssetRecord* record = assets.Find(handle);
				entry["key"] = record != nullptr ? record->SubAssetKey : std::string();
				entry.update(describe(*part));
				list.push_back(std::move(entry));
			}
			return list;
		}

		// The nodes that became colliders, lights and cameras, as the import settings asked (D-142).
		void DescribeExtras(const Model& model, Json& json)
		{
			Json colliders = Json::array();
			Json lights = Json::array();
			Json cameras = Json::array();
			for (const ModelNode& node : model.GetNodes())
			{
				const auto add = [&node](Json& list, std::string_view kind) {
					Json entry = Json::object();
					entry["node"] = node.Name;
					entry["type"] = std::string(kind);
					list.push_back(std::move(entry));
				};
				if (node.MeshCollider)
				{
					add(colliders, "Mesh");
				}
				if (node.HullCollider)
				{
					add(colliders, "ConvexHull");
				}
				if (node.BoxCollider)
				{
					add(colliders, "Box");
				}
				if (node.SphereCollider)
				{
					add(colliders, "Sphere");
				}
				if (node.CapsuleCollider)
				{
					add(colliders, "Capsule");
				}
				if (node.DirectionalLight)
				{
					add(lights, "Directional");
				}
				if (node.PointLight)
				{
					add(lights, "Point");
				}
				if (node.SpotLight)
				{
					add(lights, "Spot");
				}
				if (node.Camera)
				{
					add(cameras,
					    node.Camera->Projection == ProjectionType::Perspective ? "Perspective" : "Orthographic");
				}
			}
			json["colliders"] = std::move(colliders);
			json["lights"] = std::move(lights);
			json["cameras"] = std::move(cameras);
		}

		Json DescribeModel(AssetManager& assets, const Model& model)
		{
			// Animation.Play names the entity with the Animator, so say which node that is.
			Json animators = Json::array();
			for (const ModelAnimator& animator : model.GetAnimators())
			{
				Json clips = Json::array();
				for (const AssetHandle handle : animator.Clips)
				{
					const Ref<AnimationClip> clip = assets.GetAsset<AnimationClip>(handle);
					clips.push_back(clip != nullptr ? clip->GetName() : handle.ToString());
				}
				Json entry = Json::object();
				entry["node"] =
					animator.Node < 0 ? Json() : Json(model.GetNodes()[static_cast<size_t>(animator.Node)].Name);
				entry["skeleton"] = animator.Skeleton.IsValid() ? Json(animator.Skeleton.ToString()) : Json();
				entry["clips"] = std::move(clips);
				animators.push_back(std::move(entry));
			}
			Json json = Json::object();
			json["nodes"] = model.GetNodes().size();
			json["bounds"] = BoundsJson(ModelUtils::ComputeBounds(assets, model));
			json["meshes"] = DescribeSubAssets<MeshSource>(assets, model, DescribeMesh);
			json["skeletons"] = DescribeSubAssets<Skeleton>(assets, model, DescribeSkeleton);
			json["clips"] = DescribeSubAssets<AnimationClip>(assets, model, DescribeClip);
			json["animators"] = std::move(animators);
			DescribeExtras(model, json);
			return json;
		}
	}

	namespace
	{
		Json DescribeAudio(const AudioClip& clip)
		{
			const AudioData& data = *clip.GetData();
			Json json = Json::object();
			json["format"] = std::string(ToString(data.Info.Format));
			json["sampleRate"] = data.Info.SampleRate;
			json["channels"] = data.Info.Channels;
			json["frames"] = data.Info.FrameCount;
			json["duration"] = data.GetDuration();
			json["loopStart"] = data.LoopStart;
			json["loopEnd"] = data.LoopEnd;
			json["gain"] = NumberJson(FieldType::Float, data.Gain);
			json["streamed"] = data.IsStreamed();
			return json;
		}
	}

	Json DescribeAssetContent(AssetManager& assets, const Asset& asset)
	{
		switch (asset.GetType())
		{
			case AssetType::VertexCache:
				return DescribeVertexCache(static_cast<const VertexCache&>(asset));
			case AssetType::Model:
				return DescribeModel(assets, static_cast<const Model&>(asset));
			case AssetType::Mesh:
				return DescribeMesh(static_cast<const MeshSource&>(asset));
			case AssetType::Audio:
				return DescribeAudio(static_cast<const AudioClip&>(asset));
			case AssetType::Skeleton:
				return DescribeSkeleton(static_cast<const Skeleton&>(asset));
			case AssetType::AnimationClip:
				return DescribeClip(static_cast<const AnimationClip&>(asset));
			default:
				return {};
		}
	}
}
