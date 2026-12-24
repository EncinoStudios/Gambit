#include "gbpch.h"

#include "Gambit/Renderer/Internal/GltfRig.h"

#include "Gambit/Animation/AnimationClip.h"
#include "Gambit/Core/VFS.h"
#include "Gambit/Serialization/Json.h"

#include <numeric>
#include <set>

// The animations of a glTF document as clips: the second half of GltfRig.

namespace Gambit::Internal
{
	namespace
	{
		constexpr size_t MaxEventsPerClip = 1024;
		// Every clip tells what is wrong with the sidecar file, however much that is.
		constexpr size_t MaxSidecarProblems = 8;

		using Events = std::vector<AnimationMarker>;

		std::string_view NameOf(const char* name)
		{
			return name != nullptr ? std::string_view(name) : std::string_view();
		}

		std::optional<Interpolation> ToInterpolation(cgltf_interpolation_type type)
		{
			switch (type)
			{
				case cgltf_interpolation_type_linear:
					return Interpolation::Linear;
				case cgltf_interpolation_type_step:
					return Interpolation::Step;
				case cgltf_interpolation_type_cubic_spline:
					return Interpolation::CubicSpline;
				case cgltf_interpolation_type_max_enum:
					break;
			}
			return std::nullopt;
		}

		// {"Events": [{"Time": seconds, "Name": "..."}]} appended to `events`; the error says what is wrong.
		Result<void> ReadEvents(const Json& object, Events& events)
		{
			if (!object.is_object())
			{
				return Error("expected an object");
			}
			const auto found = object.find("Events");
			if (found == object.end())
			{
				return {};
			}
			if (!found->is_array() || found->size() > MaxEventsPerClip)
			{
				return Error::Format("\"Events\" must be an array of at most {} events", MaxEventsPerClip);
			}
			for (const Json& event : *found)
			{
				const bool shaped = event.is_object() && event.contains("Time") && event["Time"].is_number()
					&& event.contains("Name") && event["Name"].is_string();
				const double time = shaped ? event["Time"].get<double>() : -1.0;
				const std::string name = shaped ? event["Name"].get<std::string>() : std::string();
				if (!shaped || !std::isfinite(time) || time < 0.0 || name.empty())
				{
					return Error("every event needs a \"Time\" (seconds, not negative) and a \"Name\"");
				}
				events.push_back({ time, name });
			}
			return {};
		}

		// Makes key times strictly increasing (sorted; of equal times the last key counts). True when it had to.
		bool SortKeys(std::vector<float>& times, std::vector<float>& values)
		{
			bool ordered = true;
			for (size_t index = 1; index < times.size(); ++index)
			{
				ordered = ordered && times[index] > times[index - 1];
			}
			if (ordered)
			{
				return false;
			}
			const size_t perKey = values.size() / times.size();
			std::vector<size_t> order(times.size());
			std::iota(order.begin(), order.end(), size_t{ 0 });
			std::ranges::stable_sort(order, {}, [&](size_t key) { return times[key]; });
			std::vector<float> sortedTimes;
			std::vector<float> sortedValues;
			for (size_t index = 0; index < order.size(); ++index)
			{
				if (index + 1 < order.size() && times[order[index + 1]] == times[order[index]])
				{
					continue;
				}
				sortedTimes.push_back(times[order[index]]);
				const auto begin = values.begin() + static_cast<std::ptrdiff_t>(order[index] * perKey);
				sortedValues.insert(sortedValues.end(), begin, begin + static_cast<std::ptrdiff_t>(perKey));
			}
			times = std::move(sortedTimes);
			values = std::move(sortedValues);
			return true;
		}

		// Unit rotation keys; cubic splines additionally keep neighboring keys in one hemisphere (negating a key with
		// its tangents is the same curve of rotations, and glTF's cubic interpolation does not choose the arc). False
		// for a key of no length.
		bool PrepareRotations(AnimationCurve& curve)
		{
			const bool cubic = curve.Mode == Interpolation::CubicSpline;
			const size_t stride = cubic ? 12 : 4;
			const size_t offset = cubic ? 4 : 0;
			for (size_t key = 0; key < curve.Times.size(); ++key)
			{
				float* value = curve.Values.data() + key * stride + offset;
				const float length =
					std::sqrt(value[0] * value[0] + value[1] * value[1] + value[2] * value[2] + value[3] * value[3]);
				if (!(length > 1e-6f) || !std::isfinite(length))
				{
					return false;
				}
				if (!cubic)
				{
					std::for_each_n(value, 4, [length](float& number) { number /= length; });
					continue;
				}
				if (key > 0)
				{
					const float* previous = value - stride;
					const float dot = previous[0] * value[0] + previous[1] * value[1] + previous[2] * value[2]
						+ previous[3] * value[3];
					if (dot < 0.0f)
					{
						std::for_each_n(curve.Values.data() + key * stride, stride, [](float& n) { n = -n; });
					}
				}
			}
			return true;
		}
	}

	Result<int32_t> GltfRig::FindPath(int32_t output, std::vector<std::string>& path, bool& unique)
	{
		while (output >= 0 && !m_AnimatorOfOutput.contains(output))
		{
			const ModelNode& node = m_Outputs[static_cast<size_t>(output)].Node;
			if (Result<void> spent = m_Budget.Spend(1, sizeof(std::string) + node.Name.size()); !spent)
			{
				return spent.GetError();
			}
			path.push_back(node.Name);
			unique = unique && m_IsFirstOfName[static_cast<size_t>(output)];
			output = node.Parent;
		}
		std::ranges::reverse(path);
		return GetAnimator(output, AssetHandle());
	}

	Result<void> GltfRig::ImportClips(RigLayout& layout)
	{
		// The sidecar "<model>.ganim" adds events to clips by name.
		std::map<std::string, Events, std::less<>> sidecar;
		std::vector<std::string> sidecarProblems;
		const std::string_view path = m_Context.Record.Path;
		const std::string sidecarPath = std::string(path.substr(0, path.find_last_of('.'))) + ".ganim";
		if (m_Context.Vfs.Exists(sidecarPath))
		{
			const Result<std::string> text = m_Context.Vfs.ReadText(sidecarPath);
			const Result<Json> document = text ? ParseJson(*text, sidecarPath) : Result<Json>(text.GetError());
			if (!document || !document->is_object() || !document->contains("Clips")
			    || !(*document)["Clips"].is_object())
			{
				sidecarProblems.push_back(std::format(
					"'{}' is not read: {}", sidecarPath,
					document ? "it needs an object \"Clips\"" : document.GetError().Message));
			}
			else
			{
				for (const auto& [name, clip] : (*document)["Clips"].items())
				{
					if (const Result<void> read = ReadEvents(clip, sidecar[name]); !read)
					{
						sidecarProblems.push_back(
							std::format("'{}', clip '{}': {}", sidecarPath, name, read.GetError().Message));
						sidecar[name].clear();
					}
				}
			}
		}

		std::vector<std::string> names;
		std::set<std::string> taken;
		for (size_t index = 0; index < m_Data.animations_count; ++index)
		{
			names.push_back(UniqueName(taken, NameOf(m_Data.animations[index].name), "Clip", index));
		}
		for (const auto& [name, events] : sidecar)
		{
			if (!taken.contains(name))
			{
				sidecarProblems.push_back(std::format("'{}' names a clip '{}' that is not there", sidecarPath, name));
			}
		}
		for (const std::string& problem : sidecarProblems)
		{
			Warn(problem);
		}
		if (sidecarProblems.size() > MaxSidecarProblems)
		{
			const size_t more = sidecarProblems.size() - MaxSidecarProblems;
			sidecarProblems.resize(MaxSidecarProblems);
			sidecarProblems.push_back(std::format("'{}' has {} more problems (see the import log)", sidecarPath, more));
		}

		for (size_t clipIndex = 0; clipIndex < m_Data.animations_count; ++clipIndex)
		{
			const cgltf_animation& animation = m_Data.animations[clipIndex];
			const std::string& clipName = names[clipIndex];
			std::vector<std::string> problems = sidecarProblems;
			const auto problem = [&](std::string text) {
				std::string message = std::format("clip '{}': {}", clipName, text);
				Warn(message);
				problems.push_back(std::move(message));
			};

			std::vector<AnimationTrack> tracks;
			enum class TrackKind
			{
				Entity,
				Joint,
				SkinnedMesh
			};
			std::map<std::pair<uint32_t, TrackKind>, size_t> trackOfTarget; // (scene node, kind) -> tracks
			std::set<int32_t> animators;
			for (size_t channelIndex = 0; channelIndex < animation.channels_count; ++channelIndex)
			{
				const cgltf_animation_channel& channel = animation.channels[channelIndex];
				const auto found = m_SceneOfNode.find(channel.target_node);
				if (found == m_SceneOfNode.end() || channel.sampler == nullptr)
				{
					continue; // a channel of nothing in the scene (glTF allows targets that extensions define)
				}
				const uint32_t scene = found->second;
				const bool weights = channel.target_path == cgltf_animation_path_type_weights;
				const std::optional<Interpolation> mode = ToInterpolation(channel.sampler->interpolation);
				if (!mode || channel.target_path == cgltf_animation_path_type_invalid
				    || channel.target_path == cgltf_animation_path_type_max_enum)
				{
					problem(std::format("channel {} has an unknown path or interpolation", channelIndex));
					continue;
				}

				AnimationCurve curve;
				curve.Mode = *mode;
				Result<std::vector<float>> times = ReadAccessor(channel.sampler->input, 1, m_Budget);
				const size_t components = weights                               ? 1
					: channel.target_path == cgltf_animation_path_type_rotation ? 4
																				: 3;
				Result<std::vector<float>> values = ReadAccessor(channel.sampler->output, components, m_Budget);
				if (!times || !values)
				{
					return Error::Format(
						"animation {} channel {}: {}", clipIndex, channelIndex,
						(times ? values : times).GetError().Message);
				}
				curve.Times = std::move(*times);
				curve.Values = std::move(*values);
				const size_t perKey = curve.Mode == Interpolation::CubicSpline ? 3 : 1;
				const size_t width = curve.Times.empty()
					? 0
					: (weights ? curve.Values.size() / (curve.Times.size() * perKey) : components);
				if (width == 0 || curve.Values.size() != curve.Times.size() * perKey * width)
				{
					problem(std::format("channel {} has no keys or too few values", channelIndex));
					continue;
				}
				curve.Width = static_cast<uint32_t>(width);
				if (std::ranges::any_of(curve.Times, [](float time) { return time < 0.0f; }))
				{
					problem(std::format("channel {} has a key before time 0", channelIndex));
					continue;
				}
				if (SortKeys(curve.Times, curve.Values))
				{
					Warn(std::format(
						"clip '{}': the keys of channel {} were not in strictly increasing order", clipName,
						channelIndex));
				}
				if (channel.target_path == cgltf_animation_path_type_rotation && !PrepareRotations(curve))
				{
					problem(std::format("channel {} has a rotation of no length", channelIndex));
					continue;
				}

				// The target: a joint of a skeleton, or an entity below an animator.
				const JointOfNode joint = weights ? JointOfNode() : m_JointOfNode[scene];
				const SkinBinding* skin = weights ? FindSkin(m_Scene[scene].Gltf->skin) : nullptr;
				const TrackKind kind = joint.Group >= 0 ? TrackKind::Joint
					: skin != nullptr                   ? TrackKind::SkinnedMesh
														: TrackKind::Entity;
				const auto [slot, added] = trackOfTarget.try_emplace({ scene, kind }, tracks.size());
				if (added)
				{
					AnimationTrack track;
					// The animator of a skeleton, which its joints and skinned meshes belong to.
					const auto animatorOf = [this](int32_t index) {
						const Group& group = m_Groups[static_cast<size_t>(index)];
						const int32_t anchor =
							group.Anchor >= 0 ? m_OutputOfScene[static_cast<size_t>(group.Anchor)] : -1;
						return GetAnimator(anchor, group.Handle);
					};
					if (joint.Group >= 0)
					{
						const Group& group = m_Groups[static_cast<size_t>(joint.Group)];
						track.Joint = group.Asset->GetJoints()[joint.Joint].Name;
						track.Skeleton = group.Handle;
						animators.insert(animatorOf(joint.Group));
					}
					else if (skin != nullptr)
					{
						// The mesh need not be below its animator, so it is found through its SkinnedMesh.
						track.SkinnedMesh = true;
						track.Path = { m_Scene[scene].Node.Name };
						animators.insert(animatorOf(skin->Group));
					}
					else
					{
						if (m_OutputOfScene[scene] < 0)
						{
							trackOfTarget.erase(slot);
							problem(std::format("channel {} animates the weights of a joint", channelIndex));
							continue;
						}
						bool unique = true;
						const Result<int32_t> animator = FindPath(m_OutputOfScene[scene], track.Path, unique);
						if (!animator)
						{
							return animator.GetError();
						}
						if (!unique)
						{
							problem(std::format(
								"channel {}: two nodes beside each other on the way to '{}' have the same name; "
								"the clip moves the first",
								channelIndex, m_Scene[scene].Node.Name));
						}
						animators.insert(*animator);
					}
					tracks.push_back(std::move(track));
				}
				AnimationTrack& track = tracks[slot->second];
				std::optional<AnimationCurve>& target = weights                 ? track.Weights
					: channel.target_path == cgltf_animation_path_type_rotation ? track.Rotation
					: channel.target_path == cgltf_animation_path_type_scale    ? track.Scale
																				: track.Translation;
				if (target.has_value())
				{
					problem(std::format("channel {} animates what another channel animates", channelIndex));
					continue;
				}
				target = std::move(curve);
			}

			Events events;
			if (animation.extras.data != nullptr)
			{
				const Result<Json> extras = ParseJson(animation.extras.data, "extras");
				const Result<void> read = extras ? ReadEvents(*extras, events) : Result<void>(extras.GetError());
				if (!read)
				{
					problem(std::format("its events are not read: {}", read.GetError().Message));
				}
			}
			if (const auto found = sidecar.find(clipName); found != sidecar.end())
			{
				events.insert(events.end(), found->second.begin(), found->second.end());
			}

			const AssetHandle handle =
				m_Context.SubAssets.Acquire(std::format("AnimationClip/{}", clipName), AssetType::AnimationClip);
			const auto clip =
				CreateRef<AnimationClip>(clipName, std::move(tracks), std::move(events), std::move(problems));
			layout.Clips.push_back({ handle, clip });
			for (const int32_t animator : animators)
			{
				m_Animators[static_cast<size_t>(animator)].Clips.push_back(handle);
			}
		}
		return {};
	}
}
