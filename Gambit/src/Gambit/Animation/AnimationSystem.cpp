#include "gbpch.h"

#include "Gambit/Animation/AnimationSystem.h"

#include "Gambit/Animation/AnimationControl.h"
#include "Gambit/Animation/AnimationEvents.h"
#include "Gambit/Animation/AnimationTime.h"
#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Animation/Internal/RootMotion.h"
#include "Gambit/Animation/Tween.h"
#include "Gambit/Asset/AssetManager.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/DMath.h"
#include "Gambit/Renderer/Components/RenderComponents.h"
#include "Gambit/Renderer/MeshSource.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace Gambit
{
	namespace
	{
		// A crossfade's time is a sum of float steps: a hair short of its duration is its end.
		constexpr float FadeTolerance = 1e-5f;
		const glm::quat Identity{ 1.0f, 0.0f, 0.0f, 0.0f };

		// One animator while its layers are applied: the joints of its skeleton, then the entities its clips move.
		struct Rig
		{
			Entity Owner;
			Ref<Skeleton> Skin;
			std::vector<UUID> Nodes;
			std::map<std::vector<std::string>, std::optional<uint32_t>> NodePaths; // -> index into Nodes
			std::vector<JointPose> Rest;                                           // joints, then nodes
			std::vector<JointPose> Pose;
			std::vector<bool> NodeMoved;

			[[nodiscard]] size_t GetJointCount() const { return Skin != nullptr ? Skin->GetJointCount() : 0; }
			// The animator in problem reports.
			[[nodiscard]] std::string GetLabel() const
			{
				return std::format("entity '{}' ({})", Owner.GetName(), Owner.GetUUID().ToString());
			}
		};

		// A clip bound to a rig.
		struct BoundClip
		{
			Ref<AnimationClip> Clip;
			std::vector<JointBinding> Bindings;
		};

		// The clips a layer needs in one tick.
		struct LayerClips
		{
			BoundClip Source;
			BoundClip Target;      // of the crossfade
			BoundClip Interrupted; // the target of the crossfade that a new one replaces
		};

		// Whether the layer's crossfade is another one than in the last tick, while that one was still running: the new
		// one starts from the pose visible then (D-118).
		bool ReplacesFade(const LayerRecord& record, const AnimationLayer& layer)
		{
			return record.Clip == layer.Clip && record.FadeDuration > 0.0f && layer.Fade.Duration > 0.0f
				&& (layer.Fade.TargetClip != record.FadeClip || layer.Fade.Elapsed < record.FadeElapsed);
		}

		class AnimationSystem final : public ISystem
		{
		public:
			[[nodiscard]] std::string_view GetName() const override { return "AnimationSystem"; }
			[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::Animation; }
			[[nodiscard]] bool RunsInEditMode() const override { return true; }

			// Animators have their pose from the start: the rest pose, or what their layers say at their times.
			void OnCreate(World& world) override
			{
				AnimationWorld& animation = *AnimationWorld::Find(world);
				if (!animation.Initialized)
				{
					Update(world, 0.0, false);
					animation.Initialized = true;
				}
			}

			void OnUpdate(World& world, TimeStep timeStep) override
			{
				AnimationWorld& animation = *AnimationWorld::Find(world);
				// In edit mode the tick stands still: poses are previewed, nothing advances (D-024).
				const bool advance = world.GetTick() != animation.AnimatedTick;
				Update(world, static_cast<double>(timeStep.GetSeconds()), advance);
				animation.AnimatedTick = world.GetTick();
			}

		private:
			void Update(World& world, double deltaTime, bool advance)
			{
				AnimationWorld& animation = *AnimationWorld::Find(world);
				entt::registry& registry = world.GetRegistry();
				std::vector<std::pair<UUID, entt::entity>> animators;
				for (const entt::entity handle : world.View<AnimatorComponent>())
				{
					animators.emplace_back(registry.get<IDComponent>(handle).ID, handle);
				}
				std::ranges::sort(animators, {}, &std::pair<UUID, entt::entity>::first);

				std::vector<entt::entity> stale;
				for (const entt::entity handle : registry.view<PoseComponent>(entt::exclude<AnimatorComponent>))
				{
					stale.push_back(handle);
				}
				for (const entt::entity handle : stale)
				{
					registry.remove<PoseComponent>(handle);
				}

				for (const auto& [id, handle] : animators)
				{
					Animate(world, animation, Entity(handle, &world), deltaTime, advance);
				}
				// Inactive animators keep their state; only those that are gone lose it.
				std::vector<UUID> ids;
				for (const entt::entity handle : registry.view<AnimatorComponent>())
				{
					ids.push_back(registry.get<IDComponent>(handle).ID);
				}
				std::ranges::sort(ids);
				animation.Keep(ids);
				CheckSkins(world, animation);
			}

			void Animate(World& world, AnimationWorld& animation, Entity entity, double deltaTime, bool advance)
			{
				AnimatorComponent& component = entity.GetComponent<AnimatorComponent>();
				AnimatorState& state = animation.GetState(entity.GetUUID());
				AssetManager* assets = animation.GetAssets();
				Rig rig;
				rig.Owner = entity;
				if (component.Skeleton.IsValid())
				{
					rig.Skin = assets != nullptr ? assets->GetAsset<Skeleton>(component.Skeleton) : nullptr;
					if (rig.Skin == nullptr)
					{
						animation.Report(
							std::format("{}: the skeleton of its Animator cannot be loaded", rig.GetLabel()));
					}
				}
				rig.Rest = rig.Skin != nullptr ? rig.Skin->GetRestPose() : std::vector<JointPose>();
				if (state.Skeleton != component.Skeleton)
				{
					state.Skeleton = component.Skeleton;
					state.Layers.clear();
					state.Nodes.clear();
				}
				for (const auto& [node, base] : state.Nodes)
				{
					rig.Nodes.push_back(node);
					rig.Rest.push_back(base);
				}
				if (advance)
				{
					state.Layers.resize(component.Layers.size());
				}

				// The clips of every layer first: what they move besides joints decides the size of the pose.
				std::vector<LayerClips> clips;
				const auto load = [&](UUID handle) {
					BoundClip bound;
					if (handle.IsValid())
					{
						bound.Clip = assets != nullptr ? assets->GetAsset<AnimationClip>(handle) : nullptr;
						if (bound.Clip == nullptr)
						{
							animation.Report(
								std::format("{}: the clip {} cannot be loaded", rig.GetLabel(), handle.ToString()));
						}
						else
						{
							Bind(world, animation, state, rig, bound);
						}
					}
					return bound;
				};
				for (size_t index = 0; index < component.Layers.size(); ++index)
				{
					const AnimationLayer& layer = component.Layers[index];
					LayerClips& bound = clips.emplace_back();
					bound.Source = load(layer.Clip);
					bound.Target = load(layer.Fade.Duration > 0.0f ? layer.Fade.TargetClip : UUID());
					if (advance && ReplacesFade(state.Layers[index], layer))
					{
						bound.Interrupted = load(state.Layers[index].FadeClip);
					}
				}
				rig.Pose = rig.Rest;
				rig.NodeMoved.assign(rig.Nodes.size(), false);

				const std::optional<Internal::RootMotion> rootMotion = MakeRootMotion(animation, component, rig);
				Internal::RootStep step;
				for (size_t index = 0; index < component.Layers.size(); ++index)
				{
					ApplyLayerOf(
						world, animation, component.Layers[index], rig, clips[index],
						advance ? &state.Layers[index] : nullptr, deltaTime, rootMotion ? &*rootMotion : nullptr, step);
				}

				if (rig.Skin != nullptr)
				{
					std::vector<JointPose> joints(
						rig.Pose.begin(), rig.Pose.begin() + static_cast<std::ptrdiff_t>(rig.GetJointCount()));
					if (advance)
					{
						for (const JointOverride& change : state.Overrides)
						{
							ApplyOverride(*rig.Skin, joints, change);
						}
						state.Overrides.clear();
					}
					PoseComponent& pose = world.GetRegistry().get_or_emplace<PoseComponent>(entity.GetHandle());
					WritePose(pose, component.Skeleton, joints);
					pose.RootMotionTranslation = advance ? step.Translation : glm::vec3(0.0f);
					pose.RootMotionRotation = advance ? step.Rotation : Identity;
				}
				else
				{
					world.GetRegistry().remove<PoseComponent>(entity.GetHandle());
				}

				// The authored scene is not changed while editing.
				if (!advance)
				{
					return;
				}
				for (size_t node = 0; node < rig.Nodes.size(); ++node)
				{
					if (const Entity target = world.TryGetEntity(rig.Nodes[node]); target && rig.NodeMoved[node])
					{
						const JointPose& value = rig.Pose[rig.GetJointCount() + node];
						world.GetRegistry().emplace_or_replace<TransformComponent>(
							target.GetHandle(), value.Translation, value.Rotation, value.Scale);
					}
				}
				if (component.RootMotion == RootMotionMode::ApplyToTransform && rootMotion)
				{
					if (TransformComponent* transform = entity.TryGetComponent<TransformComponent>())
					{
						transform->Translation += transform->Rotation * (transform->Scale * step.Translation);
						transform->Rotation = DMath::Normalize(transform->Rotation * step.Rotation);
					}
				}
			}

			// Binds the joint tracks of the clip and the node tracks below the animator's entity, adding the entities
			// found to the rig.
			void Bind(World& world, AnimationWorld& animation, AnimatorState& state, Rig& rig, BoundClip& bound)
			{
				const AnimationClip& clip = *bound.Clip;
				for (const std::string& problem : clip.GetProblems())
				{
					animation.Report(std::format("{}: {}", rig.GetLabel(), problem));
				}
				if (rig.Skin != nullptr)
				{
					bound.Bindings = BindJoints(clip, *rig.Skin, rig.Skin->GetHandle());
				}
				for (size_t index = 0; index < clip.GetTracks().size(); ++index)
				{
					const AnimationTrack& track = clip.GetTracks()[index];
					if (track.IsJoint() || !(track.Translation || track.Rotation || track.Scale))
					{
						continue;
					}
					const auto [found, added] = rig.NodePaths.try_emplace(track.Path);
					if (added)
					{
						Entity target = rig.Owner;
						for (const std::string& name : track.Path)
						{
							Entity next;
							for (const Entity child : world.GetChildren(target))
							{
								if (child.GetName() == name)
								{
									next = child;
									break;
								}
							}
							target = next;
							if (!target)
							{
								break;
							}
						}
						const TransformComponent* transform =
							target ? target.TryGetComponent<TransformComponent>() : nullptr;
						if (transform != nullptr)
						{
							const auto known = std::ranges::find(rig.Nodes, target.GetUUID());
							found->second = static_cast<uint32_t>(known - rig.Nodes.begin());
							if (known == rig.Nodes.end())
							{
								const JointPose base{ transform->Translation, transform->Rotation, transform->Scale };
								state.Nodes.emplace_back(target.GetUUID(), base);
								rig.Nodes.push_back(target.GetUUID());
								rig.Rest.push_back(base);
							}
						}
					}
					if (found->second)
					{
						bound.Bindings.push_back({ static_cast<uint32_t>(index),
						                           static_cast<uint32_t>(rig.GetJointCount()) + *found->second });
					}
				}
				if (bound.Bindings.empty() && !clip.GetTracks().empty())
				{
					animation.Report(std::format(
						"{}: the clip '{}' moves nothing here (no joint or entity of its names)", rig.GetLabel(),
						clip.GetName()));
				}
			}

			static std::optional<Internal::RootMotion>
			MakeRootMotion(AnimationWorld& animation, const AnimatorComponent& component, const Rig& rig)
			{
				if (component.RootMotion == RootMotionMode::Ignore || rig.Skin == nullptr)
				{
					return std::nullopt;
				}
				uint32_t joint = rig.Skin->GetRootMotionJoint();
				if (!component.RootMotionJoint.empty())
				{
					const std::optional<uint32_t> named = rig.Skin->FindJoint(component.RootMotionJoint);
					if (!named)
					{
						animation.Report(std::format(
							"{}: the skeleton has no root motion joint '{}'", rig.GetLabel(),
							component.RootMotionJoint));
						return std::nullopt;
					}
					joint = *named;
				}
				std::optional<Internal::RootMotion> motion = Internal::RootMotion::Make(*rig.Skin, joint);
				if (!motion)
				{
					animation.Report(std::format(
						"{}: root motion needs parents of the root motion joint that have a size", rig.GetLabel()));
				}
				return motion;
			}

			static void ApplyLayerOf(
				World& world, AnimationWorld& animation, AnimationLayer& layer, Rig& rig, const LayerClips& clips,
				LayerRecord* record, double deltaTime, const Internal::RootMotion* rootMotion, Internal::RootStep& step)
			{
				const bool additive = layer.BlendMode == AnimationBlendMode::Additive;
				const bool fading = layer.Fade.Duration > 0.0f;
				std::vector<float> mask;
				if (rig.Skin != nullptr)
				{
					std::vector<std::string> unknown;
					mask = ComputeMaskWeights(*rig.Skin, layer.Mask, unknown);
					for (const std::string& joint : unknown)
					{
						animation.Report(std::format(
							"{}: the mask of layer '{}' names no joint '{}'", rig.GetLabel(), layer.Name, joint));
					}
					if (!mask.empty())
					{
						mask.resize(rig.Pose.size(), 1.0f);
					}
				}
				const float weight = layer.Weight > 0.0f ? std::min(layer.Weight, 1.0f) : 0.0f;

				const auto sample = [&](const BoundClip& bound, double time) {
					PoseSample result;
					result.Reset(rig.Pose.size());
					if (bound.Clip != nullptr)
					{
						SampleClip(*bound.Clip, bound.Bindings, time, result);
						if (rootMotion != nullptr && !additive)
						{
							rootMotion->Remove(result);
						}
						if (additive)
						{
							PoseSample reference;
							reference.Reset(rig.Pose.size());
							SampleClip(*bound.Clip, bound.Bindings, 0.0, reference);
							MakeAdditive(result, reference, rig.Rest);
						}
					}
					return result;
				};

				Internal::RootStep layerStep;
				if (record != nullptr)
				{
					Advance(
						world, animation, layer, rig, clips, *record, deltaTime, weight, sample,
						additive ? nullptr : rootMotion, layerStep);
				}

				// What the layer shows now.
				const bool stillFading = layer.Fade.Duration > 0.0f;
				// A crossfade that just ended left its target as the layer's clip.
				const BoundClip& from = fading && !stillFading ? clips.Target : clips.Source;
				PoseSample visible = record != nullptr && record->Frozen ? *record->Frozen : sample(from, layer.Time);
				if (stillFading)
				{
					Crossfade(visible, sample(clips.Target, layer.Fade.Time), layer.Fade.Elapsed / layer.Fade.Duration);
				}
				ApplyLayer(rig.Pose, visible, layer.BlendMode, weight, mask);

				for (size_t node = 0; node < rig.Nodes.size(); ++node)
				{
					const JointCoverage& coverage = visible.Coverage[rig.GetJointCount() + node];
					if (weight > 0.0f && coverage.Translation + coverage.Rotation + coverage.Scale > 0.0f)
					{
						rig.NodeMoved[node] = true;
					}
				}
				if (rootMotion != nullptr && !additive)
				{
					const uint32_t joint = rootMotion->GetJoint();
					const float amount = weight * (mask.empty() ? 1.0f : mask[joint]);
					Internal::Blend(step, layerStep, amount * visible.Coverage[joint].Translation);
				}
			}

			// One tick of a layer's clip and crossfade: times move, events are collected, root motion is measured.
			template<typename Sample>
			static void Advance(
				World& world, AnimationWorld& animation, AnimationLayer& layer, const Rig& rig, const LayerClips& clips,
				LayerRecord& record, double deltaTime, float weight, const Sample& sample,
				const Internal::RootMotion* rootMotion, Internal::RootStep& step)
			{
				const bool fading = layer.Fade.Duration > 0.0f;
				const bool replaced = ReplacesFade(record, layer);
				if (record.Clip != layer.Clip)
				{
					record = LayerRecord();
					record.Clip = layer.Clip;
				}
				if (record.Frozen && record.Frozen->Values.size() < rig.Pose.size())
				{
					// Entities a clip moves joined the pose since: the frozen pose says nothing about them.
					record.Frozen->Values.resize(rig.Pose.size());
					record.Frozen->Coverage.resize(rig.Pose.size());
				}
				if (replaced)
				{
					PoseSample visible = record.Frozen ? *record.Frozen : sample(clips.Source, record.Time);
					Crossfade(
						visible, sample(clips.Interrupted, record.FadeTime), record.FadeElapsed / record.FadeDuration);
					record.Frozen = std::move(visible);
					record.FadeStarted = false;
				}
				if (!fading)
				{
					record.Frozen.reset();
					record.FadeStarted = false;
				}

				if (layer.Playing)
				{
					const float fraction =
						fading ? std::clamp(layer.Fade.Elapsed / layer.Fade.Duration, 0.0f, 1.0f) : 0.0f;
					Internal::RootStep sourceStep;
					Internal::RootStep targetStep;
					// The clip of a crossfade that started from a frozen pose is not seen any more.
					const bool hidden = record.Frozen.has_value();
					MoveClip(
						world, animation, layer, rig, clips.Source, layer.Clip, layer.Time, deltaTime * layer.Speed,
						layer.Loop, !record.Started, hidden ? 0.0f : weight * (1.0f - fraction), rootMotion,
						sourceStep);
					record.Started = true;
					if (fading)
					{
						MoveClip(
							world, animation, layer, rig, clips.Target, layer.Fade.TargetClip, layer.Fade.Time,
							deltaTime * layer.Fade.Speed, layer.Fade.Loop, !record.FadeStarted, weight * fraction,
							rootMotion, targetStep);
						record.FadeStarted = true;
						layer.Fade.Elapsed += static_cast<float>(deltaTime);
						step = hidden ? Internal::RootStep() : sourceStep;
						Internal::Blend(
							step, targetStep, std::clamp(layer.Fade.Elapsed / layer.Fade.Duration, 0.0f, 1.0f));
						if (layer.Fade.Elapsed >= layer.Fade.Duration - FadeTolerance)
						{
							layer.Clip = layer.Fade.TargetClip;
							layer.Time = layer.Fade.Time;
							layer.Speed = layer.Fade.Speed;
							layer.Loop = layer.Fade.Loop;
							layer.Fade = AnimationFade();
							record.Frozen.reset();
							record.Clip = layer.Clip;
							record.Started = true;
							record.FadeStarted = false;
						}
					}
					else
					{
						step = sourceStep;
					}
				}
				record.Time = layer.Time;
				record.FadeClip = layer.Fade.TargetClip;
				record.FadeTime = layer.Fade.Time;
				record.FadeElapsed = layer.Fade.Elapsed;
				record.FadeDuration = layer.Fade.Duration;
			}

			static void MoveClip(
				World& world, AnimationWorld& animation, const AnimationLayer& layer, const Rig& rig,
				const BoundClip& bound, UUID clip, double& time, double delta, bool loop, bool includeStart,
				float weight, const Internal::RootMotion* rootMotion, Internal::RootStep& step)
			{
				if (bound.Clip == nullptr)
				{
					return;
				}
				std::vector<const AnimationMarker*> passed;
				const ClipAdvance advanced = AdvanceClipTime(
					bound.Clip->GetDuration(), bound.Clip->GetEvents(), time, delta, loop, includeStart, passed);
				time = advanced.Time;
				if (advanced.Overflow)
				{
					animation.Report(std::format(
						"{}: the clip '{}' passes more than {} events in a tick; the rest is dropped", rig.GetLabel(),
						bound.Clip->GetName(), MaxEventsPerAdvance));
				}
				if (weight > 0.0f)
				{
					for (const AnimationMarker* marker : passed)
					{
						world.Events<AnimationEvent>().Emit(
							{ rig.Owner.GetUUID(), layer.Name, clip, marker->Name, marker->Time, weight });
					}
				}
				if (rootMotion != nullptr)
				{
					step = rootMotion->Measure(*bound.Clip, bound.Bindings, advanced);
				}
			}

			// A skinned mesh must be of the skeleton that animates it.
			static void CheckSkins(World& world, AnimationWorld& animation)
			{
				AssetManager* assets = animation.GetAssets();
				if (assets == nullptr)
				{
					return;
				}
				entt::registry& registry = world.GetRegistry();
				for (const entt::entity handle : world.View<SkinnedMeshComponent, MeshRendererComponent>())
				{
					const Entity entity(handle, &world);
					const Entity animator = world.TryGetEntity(registry.get<SkinnedMeshComponent>(handle).Animator);
					const AssetHandle mesh = registry.get<MeshRendererComponent>(handle).Mesh;
					const Ref<MeshSource> source = mesh.IsValid() ? assets->GetAsset<MeshSource>(mesh) : nullptr;
					const AnimatorComponent* component =
						animator ? animator.TryGetComponent<AnimatorComponent>() : nullptr;
					std::string_view problem;
					if (component == nullptr)
					{
						problem = "its SkinnedMesh names no entity with an Animator";
					}
					else if (source != nullptr && !source->GetData().Skin)
					{
						problem = "its SkinnedMesh draws a mesh without a skin";
					}
					else if (source != nullptr && source->GetData().Skin->Skeleton != component->Skeleton)
					{
						problem = "its mesh is skinned to another skeleton than the animator's";
					}
					if (!problem.empty())
					{
						animation.Report(std::format(
							"entity '{}' ({}): {}", entity.GetName(), entity.GetUUID().ToString(), problem));
					}
				}
			}
		};

		// Puts entities at their joints, right before the transforms are computed (D-117).
		class BoneAttachmentSystem final : public ISystem
		{
		public:
			[[nodiscard]] std::string_view GetName() const override { return "BoneAttachmentSystem"; }
			[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::Transform; }
			[[nodiscard]] int32_t GetOrder() const override { return -1000; }
			[[nodiscard]] bool RunsInEditMode() const override { return true; }

			void OnUpdate(World& world, TimeStep timeStep) override
			{
				static_cast<void>(timeStep);
				AnimationWorld& animation = *AnimationWorld::Find(world);
				entt::registry& registry = world.GetRegistry();
				// Parents before children, so that an attachment below another one sees where that is now.
				std::vector<std::tuple<size_t, UUID, entt::entity>> attached;
				for (const entt::entity handle : world.View<BoneAttachmentComponent>())
				{
					size_t depth = 0;
					for (Entity parent = world.GetParent(Entity(handle, &world)); parent;
					     parent = world.GetParent(parent))
					{
						++depth;
					}
					attached.emplace_back(depth, registry.get<IDComponent>(handle).ID, handle);
				}
				std::ranges::sort(attached);

				std::map<UUID, std::vector<glm::mat4>> poses; // model matrices per animator
				for (const auto& [depth, id, handle] : attached)
				{
					const Entity entity(handle, &world);
					const BoneAttachmentComponent& attachment = registry.get<BoneAttachmentComponent>(handle);
					if (attachment.Joint.empty() && !attachment.Animator.IsValid())
					{
						continue; // not filled in yet
					}
					const std::string label = std::format("entity '{}' ({})", entity.GetName(), id.ToString());
					const Entity animator = world.TryGetEntity(attachment.Animator);
					const Result<Ref<Skeleton>> skeleton = FindSkeleton(world, animator);
					const std::optional<uint32_t> joint =
						skeleton ? (*skeleton)->FindJoint(attachment.Joint) : std::nullopt;
					if (!joint)
					{
						animation.Report(std::format(
							"{}: its BoneAttachment finds no joint '{}' of an animator", label, attachment.Joint));
						continue;
					}
					auto found = poses.find(attachment.Animator);
					if (found == poses.end())
					{
						const PoseComponent* component = animator.TryGetComponent<PoseComponent>();
						std::vector<JointPose> pose = component != nullptr
							? ReadPose(*component, (*skeleton)->GetJointCount())
							: std::vector<JointPose>();
						if (pose.empty())
						{
							pose = (*skeleton)->GetRestPose();
						}
						std::vector<glm::mat4> model(pose.size());
						ComputeModelMatrices(**skeleton, pose, model);
						found = poses.emplace(attachment.Animator, std::move(model)).first;
					}
					glm::mat4 local = found->second[*joint]
						* ComposeTransform(attachment.Translation, attachment.Rotation, attachment.Scale);
					if (const Entity parent = world.GetParent(entity); parent != animator)
					{
						local = world.ComputeWorldTransform(animator) * local;
						if (parent)
						{
							local = glm::inverse(world.ComputeWorldTransform(parent)) * local;
						}
					}
					TransformComponent transform;
					// Shear is lost; a joint or parent without extent leaves the entity where it is.
					if (DecomposeTransform(local, transform.Translation, transform.Rotation, transform.Scale))
					{
						registry.emplace_or_replace<TransformComponent>(handle, transform);
					}
				}
			}
		};
	}

	Result<void> AttachAnimation(World& world, const AnimationSetup& setup)
	{
		if (AnimationWorld::Find(world) == nullptr)
		{
			world.SetResource(CreateScope<AnimationWorld>(setup.Assets));
		}
		if (Result<void> added = world.GetScheduler().AddSystem(CreateScope<TweenSystem>()); !added)
		{
			return added;
		}
		if (Result<void> added = world.GetScheduler().AddSystem(CreateScope<AnimationSystem>()); !added)
		{
			return added;
		}
		return world.GetScheduler().AddSystem(CreateScope<BoneAttachmentSystem>());
	}
}
