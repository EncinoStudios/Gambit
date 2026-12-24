#include "gbpch.h"

#include "Gambit/Animation/AnimationSystem.h"

#include "Gambit/Animation/AnimationControl.h"
#include "Gambit/Animation/AnimationEvents.h"
#include "Gambit/Animation/AnimationTime.h"
#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Animation/Internal/BoneAttachmentSystem.h"
#include "Gambit/Animation/Internal/IKPass.h"
#include "Gambit/Animation/Internal/RootMotion.h"
#include "Gambit/Animation/Tween.h"
#include "Gambit/Asset/AssetManager.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/DMath.h"
#include "Gambit/Renderer/Components/RenderComponents.h"
#include "Gambit/Renderer/MeshSource.h"
#include "Gambit/Renderer/MeshUtils.h"
#include "Gambit/Renderer/VertexCache.h"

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
			std::vector<AnimatedNode> Nodes;
			// (skinned mesh, path) of a node track -> index into Nodes
			std::map<std::pair<bool, std::vector<std::string>>, std::optional<uint32_t>> NodePaths;
			std::vector<JointPose> Rest; // joints, then nodes
			std::vector<JointPose> Pose;
			std::vector<JointCoverage> NodeCoverage;     // what the layers of this tick say about each node
			std::vector<std::vector<float>> RestWeights; // morph weights, per entry of Rest
			std::vector<std::vector<float>> Weights;     // per entry of Pose
			std::vector<float> WeightCoverage;           // per node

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
				animation.Previewing = !advance;
				Update(world, static_cast<double>(timeStep.GetSeconds()), advance);
				animation.AnimatedTick = world.GetTick();
			}

		private:
			// Moves the time of every vertex cache that plays and reports the ones that cannot (D-141).
			void PlayCaches(World& world, AnimationWorld& animation, double deltaTime, bool advance)
			{
				AssetManager* assets = animation.GetAssets();
				for (const entt::entity handle : world.View<VertexCacheComponent>())
				{
					const Entity entity(handle, &world);
					auto& component = world.GetRegistry().get<VertexCacheComponent>(handle);
					if (!component.Cache.IsValid())
					{
						continue;
					}
					const auto label = [&entity] {
						return std::format("entity '{}' ({})", entity.GetName(), entity.GetUUID().ToString());
					};
					const Ref<VertexCache> cache =
						assets != nullptr && assets->GetType(component.Cache) == AssetType::VertexCache
						? assets->GetAsset<VertexCache>(component.Cache)
						: nullptr;
					if (cache == nullptr)
					{
						animation.Report(std::format(
							"{}: the vertex cache {} cannot be loaded", label(), component.Cache.ToString()));
						continue;
					}
					CheckCachedMesh(world, animation, entity, *cache);
					if (advance && component.Playing)
					{
						std::vector<const AnimationMarker*> passed; // a cache has none
						component.Time =
							AdvanceClipTime(
								cache->GetDuration(component.Loop), {}, component.Time,
								deltaTime * static_cast<double>(component.Speed), component.Loop, false, passed)
								.Time;
					}
				}
			}

			static void
			CheckCachedMesh(World& world, AnimationWorld& animation, Entity entity, const VertexCache& cache)
			{
				const auto* renderer = world.GetRegistry().try_get<MeshRendererComponent>(entity.GetHandle());
				AssetManager& assets = *animation.GetAssets();
				if (renderer == nullptr || !renderer->Mesh.IsValid())
				{
					return; // nothing is drawn yet
				}
				const auto report = [&](std::string_view what) {
					animation.Report(
						std::format("entity '{}' ({}): {}", entity.GetName(), entity.GetUUID().ToString(), what));
				};
				if (assets.GetType(renderer->Mesh) == AssetType::Model)
				{
					report("a model that is drawn whole takes no vertex cache; put it on an entity with one mesh");
					return;
				}
				const Ref<MeshSource> mesh = FindMesh(world, animation, entity.GetUUID());
				if (mesh == nullptr)
				{
					return;
				}
				if (mesh->GetData().GetSourceVertexCount() != cache.GetVertexCount())
				{
					report(std::format(
						"the vertex cache has {} vertices and the mesh {}", cache.GetVertexCount(),
						mesh->GetData().GetSourceVertexCount()));
				}
				else if (!mesh->GetMorphs().empty())
				{
					report("a mesh is deformed by a vertex cache or by morph targets, not both; the cache is used");
				}
			}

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

				PlayCaches(world, animation, deltaTime, advance);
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
				// Offsets of joints and IK follow on the poses of all animators: a target may hang on another character
				// (D-139, D-146).
				Internal::CorrectPoses(world, animation, advance);
				if (advance)
				{
					animation.DropOverrides();
				}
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
				rig.Nodes = state.Nodes;
				rig.RestWeights.resize(rig.Rest.size());
				for (AnimatedNode& node : rig.Nodes)
				{
					TakeFreeChannels(node, FindTransform(world, node.Entity));
					if (!node.HoldsWeights && !node.BaseWeights.empty())
					{
						node.BaseWeights = ReadWeights(world, animation, node.Entity);
						node.MeshTargets = node.BaseWeights.size();
					}
					else if (node.HoldsWeights)
					{
						AddNewTargets(world, animation, node);
					}
					rig.Rest.push_back(node.Base);
					rig.RestWeights.push_back(node.BaseWeights);
				}
				if (advance)
				{
					state.Layers.resize(component.Layers.size());
					if (state.Skeleton != component.Skeleton || state.JointCount != rig.GetJointCount())
					{
						// A frozen pose of other joints says nothing about these.
						state.Skeleton = component.Skeleton;
						state.JointCount = rig.GetJointCount();
						for (LayerRecord& record : state.Layers)
						{
							record.Frozen.reset();
						}
					}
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
							Bind(world, animation, rig, bound);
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
				rig.Weights = rig.RestWeights;
				rig.NodeCoverage.assign(rig.Nodes.size(), JointCoverage());
				rig.WeightCoverage.assign(rig.Nodes.size(), 0.0f);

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
							if (!change.Offset)
							{
								ApplyOverride(*rig.Skin, joints, change);
							}
						}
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
				MoveNodes(world, rig);
				state.Nodes = std::move(rig.Nodes);
				// A frozen pose knows the entities by their place, so the list only shrinks without one.
				if (std::ranges::none_of(
						state.Layers, [](const LayerRecord& record) { return record.Frozen.has_value(); }))
				{
					std::erase_if(state.Nodes, [&world](const AnimatedNode& node) {
						return !node.IsHeld() || !world.TryGetEntity(node.Entity);
					});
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

			static TransformComponent* FindTransform(World& world, UUID id)
			{
				const Entity entity = world.TryGetEntity(id);
				return entity ? world.GetRegistry().try_get<TransformComponent>(entity.GetHandle()) : nullptr;
			}

			// What no clip holds is where gameplay has put it.
			static void TakeFreeChannels(AnimatedNode& node, const TransformComponent* transform)
			{
				if (transform == nullptr)
				{
					return;
				}
				if (!node.HoldsTranslation)
				{
					node.Base.Translation = transform->Translation;
				}
				if (!node.HoldsRotation)
				{
					node.Base.Rotation = transform->Rotation;
				}
				if (!node.HoldsScale)
				{
					node.Base.Scale = transform->Scale;
				}
			}

			// A reloaded mesh may have targets that the entity had no weight for when a clip took its weights: they go
			// back to the mesh's own, not to nothing.
			static void AddNewTargets(World& world, AnimationWorld& animation, AnimatedNode& node)
			{
				const Ref<MeshSource> mesh = FindMesh(world, animation, node.Entity);
				if (mesh == nullptr || mesh->GetData().MorphWeights.size() <= node.MeshTargets)
				{
					return;
				}
				const std::vector<float>& defaults = mesh->GetData().MorphWeights;
				node.BaseWeights.resize(std::max(node.BaseWeights.size(), defaults.size()), 0.0f);
				std::copy(
					defaults.begin() + static_cast<std::ptrdiff_t>(node.MeshTargets), defaults.end(),
					node.BaseWeights.begin() + static_cast<std::ptrdiff_t>(node.MeshTargets));
				node.MeshTargets = defaults.size();
			}

			static Ref<MeshSource> FindMesh(World& world, AnimationWorld& animation, UUID id)
			{
				const Entity entity = world.TryGetEntity(id);
				const auto* renderer =
					entity ? world.GetRegistry().try_get<MeshRendererComponent>(entity.GetHandle()) : nullptr;
				AssetManager* assets = animation.GetAssets();
				return assets != nullptr && renderer != nullptr && renderer->Mesh.IsValid()
						&& assets->GetType(renderer->Mesh) == AssetType::Mesh
					? assets->GetAsset<MeshSource>(renderer->Mesh)
					: nullptr;
			}

			// The morph weights of an entity as they are drawn: those of its MorphWeights, the mesh's default ones
			// beyond them.
			static std::vector<float> ReadWeights(World& world, AnimationWorld& animation, UUID id)
			{
				const Entity entity = world.TryGetEntity(id);
				if (!entity)
				{
					return {};
				}
				const auto* component = world.GetRegistry().try_get<MorphWeightsComponent>(entity.GetHandle());
				const Ref<MeshSource> mesh = FindMesh(world, animation, id);
				const std::span<const float> set =
					component != nullptr ? std::span<const float>(component->Weights) : std::span<const float>();
				return mesh != nullptr ? MeshUtils::ResolveMorphWeights(mesh->GetData().MorphWeights, set)
									   : std::vector<float>(set.begin(), set.end());
			}

			// Writes the channels that clips cover, and gives back those they covered until the last tick.
			static void MoveNodes(World& world, Rig& rig)
			{
				for (size_t index = 0; index < rig.Nodes.size(); ++index)
				{
					AnimatedNode& node = rig.Nodes[index];
					const JointPose& pose = rig.Pose[rig.GetJointCount() + index];
					const JointCoverage& coverage = rig.NodeCoverage[index];
					TransformComponent* transform = FindTransform(world, node.Entity);
					const auto move = [&](float covered, bool& holds, const auto& value, const auto& base,
					                      auto TransformComponent::*channel) {
						if (transform != nullptr && (covered > 0.0f || holds))
						{
							transform->*channel = covered > 0.0f ? value : base;
						}
						holds = covered > 0.0f;
					};
					move(
						coverage.Translation, node.HoldsTranslation, pose.Translation, node.Base.Translation,
						&TransformComponent::Translation);
					move(
						coverage.Rotation, node.HoldsRotation, pose.Rotation, node.Base.Rotation,
						&TransformComponent::Rotation);
					move(coverage.Scale, node.HoldsScale, pose.Scale, node.Base.Scale, &TransformComponent::Scale);

					const bool covered = rig.WeightCoverage[index] > 0.0f;
					if (const Entity entity = world.TryGetEntity(node.Entity); entity && (covered || node.HoldsWeights))
					{
						world.GetRegistry().get_or_emplace<MorphWeightsComponent>(entity.GetHandle()).Weights =
							covered ? rig.Weights[rig.GetJointCount() + index] : node.BaseWeights;
					}
					node.HoldsWeights = covered;
				}
			}

			// Binds the joint tracks of the clip and the node tracks below the animator's entity, adding the entities
			// found to the rig.
			static void Bind(World& world, AnimationWorld& animation, Rig& rig, BoundClip& bound)
			{
				const AnimationClip& clip = *bound.Clip;
				for (const std::string& problem : clip.GetProblems())
				{
					animation.Report(std::format("{}: {}", rig.GetLabel(), problem));
				}
				if (rig.Skin != nullptr)
				{
					bound.Bindings = animation.GetJointBindings(bound.Clip, rig.Skin);
				}
				for (size_t index = 0; index < clip.GetTracks().size(); ++index)
				{
					const AnimationTrack& track = clip.GetTracks()[index];
					if (track.IsJoint() || !(track.Translation || track.Rotation || track.Scale || track.Weights))
					{
						continue;
					}
					const std::optional<uint32_t> found = FindNode(world, rig, track);
					if (!found)
					{
						continue;
					}
					if (track.Weights)
					{
						// Only what draws a mesh, or has weights of its own, can be morphed.
						const Entity target = world.TryGetEntity(rig.Nodes[*found].Entity);
						if (!target.HasComponent<MeshRendererComponent>()
						    && !target.HasComponent<MorphWeightsComponent>())
						{
							continue;
						}
						std::vector<float>& base = rig.Nodes[*found].BaseWeights;
						if (base.empty())
						{
							base = ReadWeights(world, animation, target.GetUUID());
							rig.Nodes[*found].MeshTargets = base.size();
							base.resize(std::max<size_t>(base.size(), track.Weights->Width), 0.0f);
							rig.RestWeights[rig.GetJointCount() + *found] = base;
						}
					}
					bound.Bindings.push_back(
						{ static_cast<uint32_t>(index), static_cast<uint32_t>(rig.GetJointCount()) + *found });
				}
				if (bound.Bindings.empty() && !clip.GetTracks().empty())
				{
					animation.Report(std::format(
						"{}: the clip '{}' moves nothing here (no joint or entity of its names)", rig.GetLabel(),
						clip.GetName()));
				}
			}

			// The index in rig.Nodes of the entity that a node track moves, adding it when it is new: the one at the
			// track's path below the animator's entity, or for a skinned mesh the one of that name that it skins.
			static std::optional<uint32_t> FindNode(World& world, Rig& rig, const AnimationTrack& track)
			{
				const auto [found, added] = rig.NodePaths.try_emplace({ track.SkinnedMesh, track.Path });
				if (!added)
				{
					return found->second;
				}
				Entity target;
				if (track.SkinnedMesh)
				{
					// Of several the one with the smallest UUID: the same one in every run (D-011).
					for (const entt::entity handle : world.View<SkinnedMeshComponent>())
					{
						const Entity entity(handle, &world);
						if (entity.GetComponent<SkinnedMeshComponent>().Animator == rig.Owner.GetUUID()
						    && entity.GetName() == track.Path.back()
						    && (!target || entity.GetUUID() < target.GetUUID()))
						{
							target = entity;
						}
					}
				}
				else
				{
					target = rig.Owner;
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
				}
				if (const TransformComponent* transform =
				        target ? target.TryGetComponent<TransformComponent>() : nullptr)
				{
					const auto known = std::ranges::find(rig.Nodes, target.GetUUID(), &AnimatedNode::Entity);
					found->second = static_cast<uint32_t>(known - rig.Nodes.begin());
					if (known == rig.Nodes.end())
					{
						AnimatedNode& node = rig.Nodes.emplace_back();
						node.Entity = target.GetUUID();
						TakeFreeChannels(node, transform);
						rig.Rest.push_back(node.Base);
						rig.RestWeights.emplace_back();
					}
				}
				return found->second;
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
							MakeAdditiveMorphs(result, reference, rig.RestWeights);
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

				if (weight <= 0.0f)
				{
					return; // time went on; nothing of it shows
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
				ApplyMorphLayer(rig.Weights, visible, layer.BlendMode, weight, mask);

				for (size_t node = 0; node < rig.Nodes.size(); ++node)
				{
					const JointCoverage& coverage = visible.Coverage[rig.GetJointCount() + node];
					JointCoverage& covered = rig.NodeCoverage[node];
					covered.Translation = std::max(covered.Translation, weight * coverage.Translation);
					covered.Rotation = std::max(covered.Rotation, weight * coverage.Rotation);
					covered.Scale = std::max(covered.Scale, weight * coverage.Scale);
					rig.WeightCoverage[node] = std::max(
						rig.WeightCoverage[node], weight * visible.Morphs[rig.GetJointCount() + node].Coverage);
				}
				if (rootMotion != nullptr && !additive)
				{
					const uint32_t joint = rootMotion->GetJoint();
					const float amount = weight * (mask.empty() ? 1.0f : mask[joint]);
					const JointCoverage& coverage = visible.Coverage[joint];
					Internal::Blend(step, layerStep, amount * coverage.Translation, amount * coverage.Rotation);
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
					record.Frozen->Morphs.resize(rig.Pose.size());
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
					// How far the crossfade is in the middle of the tick: an event at the very start of the target, or
					// in the last tick of the source, is one of a clip that shows.
					const float middle = layer.Fade.Elapsed + 0.5f * static_cast<float>(deltaTime);
					const float fraction = fading ? std::clamp(middle / layer.Fade.Duration, 0.0f, 1.0f) : 0.0f;
					Internal::RootMovement source;
					Internal::RootMovement target;
					// The clip of a crossfade that started from a frozen pose is not seen any more.
					const bool hidden = record.Frozen.has_value();
					MoveClip(
						world, animation, layer, rig, clips.Source, layer.Clip, layer.Time, deltaTime * layer.Speed,
						layer.Loop, !record.Started, hidden ? 0.0f : weight * (1.0f - fraction), rootMotion, source);
					record.Started = true;
					if (fading)
					{
						MoveClip(
							world, animation, layer, rig, clips.Target, layer.Fade.TargetClip, layer.Fade.Time,
							deltaTime * layer.Fade.Speed, layer.Fade.Loop, !record.FadeStarted, weight * fraction,
							rootMotion, target);
						record.FadeStarted = true;
						layer.Fade.Elapsed += static_cast<float>(deltaTime);
						if (hidden && rootMotion != nullptr)
						{
							// A frozen pose stands still.
							const JointCoverage& frozen = record.Frozen->Coverage[rootMotion->GetJoint()];
							source = { Internal::RootStep(), frozen.Translation, frozen.Rotation };
						}
						step = Internal::Crossfade(source, target, layer.Fade.Elapsed / layer.Fade.Duration);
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
						step = source.Step;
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
				float weight, const Internal::RootMotion* rootMotion, Internal::RootMovement& movement)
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
					movement = rootMotion->Measure(*bound.Clip, bound.Bindings, advanced);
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
		if (Result<void> added = world.GetScheduler().AddSystem(CreateScope<Internal::BoneAttachmentSystem>()); !added)
		{
			return added;
		}
		return world.GetScheduler().AddSystem(CreateScope<Internal::BoneAttachmentPreviewSystem>());
	}
}
