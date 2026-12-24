#include "gbpch.h"

#include "Gambit/Renderer/Systems/RenderExtractionSystem.h"

#include "Gambit/Animation/AnimationControl.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Renderer/EnvironmentMap.h"

#include <atomic>

namespace Gambit
{
	namespace
	{
		template<typename Item>
		void SortByEntity(std::vector<Item>& items)
		{
			std::ranges::sort(items, [](const Item& a, const Item& b) { return a.Entity < b.Entity; });
		}

		// The scene's environment: the component of the active entity with the smallest UUID, else the project's
		// default. A component that names none gets the default or, without one, the built-in sky.
		RenderEnvironment ExtractEnvironment(World& world, const RenderingSettings& rendering)
		{
			const EnvironmentComponent* chosen = nullptr;
			UUID chosenEntity;
			for (auto [handle, id, environment] : world.View<IDComponent, EnvironmentComponent>().each())
			{
				if (chosen == nullptr || id.ID < chosenEntity)
				{
					chosen = &environment;
					chosenEntity = id.ID;
				}
			}
			RenderEnvironment result;
			result.Map = rendering.Environment;
			if (chosen != nullptr)
			{
				if (chosen->Environment.IsValid())
				{
					result.Map = chosen->Environment;
				}
				else if (!result.Map.IsValid())
				{
					result.Map = EnvironmentMap::SkyHandle;
				}
				result.Intensity = chosen->Intensity;
				result.Rotation = chosen->Rotation;
				result.SkyboxVisible = chosen->SkyboxVisible;
				result.SkyboxBlur = chosen->SkyboxBlur;
			}
			return result;
		}

		// The scene's shadows and occlusion: the component of the active entity with the smallest UUID, else the
		// project's defaults.
		void ExtractRenderSettings(World& world, const RenderingSettings& rendering, RenderScene& scene)
		{
			const RenderSettingsComponent* chosen = nullptr;
			UUID chosenEntity;
			for (auto [handle, id, settings] : world.View<IDComponent, RenderSettingsComponent>().each())
			{
				if (chosen == nullptr || id.ID < chosenEntity)
				{
					chosen = &settings;
					chosenEntity = id.ID;
				}
			}
			scene.Shadows = chosen != nullptr ? chosen->Shadows : rendering.Shadows;
			scene.AmbientOcclusion = chosen != nullptr ? chosen->AmbientOcclusion : rendering.AmbientOcclusion;
			scene.AntiAliasing = chosen != nullptr ? chosen->AntiAliasing : rendering.AntiAliasing;
			scene.DebugView = chosen != nullptr ? chosen->DebugView : RenderDebugView::None;
		}

		// The post-processing for cameras without their own: that of the active entity without a camera that has the
		// smallest UUID.
		std::optional<PostProcessComponent> ExtractGlobalPost(World& world)
		{
			std::optional<PostProcessComponent> chosen;
			UUID chosenEntity;
			for (auto [handle, id, post] : world.View<IDComponent, PostProcessComponent>().each())
			{
				if ((!chosen || id.ID < chosenEntity) && !world.TryGetEntity(id.ID).HasComponent<CameraComponent>())
				{
					chosen = post;
					chosenEntity = id.ID;
				}
			}
			return chosen;
		}

		// Unique across extraction systems, so a renderer that moves to another world notices. Presentation state.
		uint64_t NextHistoryEpoch() noexcept
		{
			static std::atomic<uint64_t> s_Epoch = 0;
			return ++s_Epoch;
		}
	}

	RenderExtractionSystem::RenderExtractionSystem()
		: m_HistoryEpoch(NextHistoryEpoch())
	{}

	void RenderExtractionSystem::OnUpdate(World& world, TimeStep timeStep)
	{
		// A snapped entity takes its subtree with it: their world transforms jumped together.
		for (const UUID id : m_Snaps)
		{
			const Entity root = world.TryGetEntity(id);
			if (!root)
			{
				continue;
			}
			std::vector<Entity> pending = { root };
			while (!pending.empty())
			{
				const Entity entity = pending.back();
				pending.pop_back();
				const std::vector<Entity> children = world.GetChildren(entity);
				pending.insert(pending.end(), children.begin(), children.end());
				m_PreviousTransforms.erase(entity.GetUUID());
				m_PreviousPoses.erase(entity.GetUUID());
				m_PreviousWeights.erase(entity.GetUUID());
				m_PreviousCaches.erase(entity.GetUUID());
				if (entity.HasComponent<CameraComponent>())
				{
					m_CameraEpochs[entity.GetUUID()] = NextHistoryEpoch();
				}
			}
		}
		m_Snaps.clear();

		std::unordered_map<UUID, glm::mat4> current;
		// An entity seen for the first time has no previous transform: it does not move during its first tick.
		const auto makeTransform = [&](UUID entity, const glm::mat4& matrix) {
			current.emplace(entity, matrix);
			const auto previous = m_PreviousTransforms.find(entity);
			return RenderTransform{ previous != m_PreviousTransforms.end() ? previous->second : matrix, matrix };
		};

		m_Scene.Clear();
		m_Scene.Tick = world.GetTick();
		m_Scene.Time = world.GetTime();
		m_Scene.PreviousTime = m_PreviousTime.value_or(m_Scene.Time);
		m_Scene.Environment = ExtractEnvironment(world, m_Rendering);
		ExtractRenderSettings(world, m_Rendering, m_Scene);
		m_Scene.HistoryEpoch = m_HistoryEpoch;
		m_Scene.Rendering = m_Rendering;

		m_Scene.Post = ExtractGlobalPost(world);
		std::unordered_map<UUID, uint64_t> cameraEpochs; // of the cameras that still exist
		for (auto [handle, id, transform, camera] :
		     world.View<IDComponent, WorldTransformComponent, CameraComponent>().each())
		{
			const Entity entity = world.TryGetEntity(id.ID);
			const std::optional<PostProcessComponent> post = entity.HasComponent<PostProcessComponent>()
				? std::optional(entity.GetComponent<PostProcessComponent>())
				: m_Scene.Post;
			const auto epoch = m_CameraEpochs.find(id.ID);
			if (epoch != m_CameraEpochs.end())
			{
				cameraEpochs.insert(*epoch);
			}
			m_Scene.Cameras.push_back({ id.ID, makeTransform(id.ID, transform.Matrix), camera,
			                            m_Rendering.ExposureEV100, post,
			                            epoch != m_CameraEpochs.end() ? epoch->second : 0 });
		}
		m_CameraEpochs = std::move(cameraEpochs);
		// The poses that skinned meshes need, one per animator.
		std::unordered_map<UUID, int32_t> poses; // lookups only
		std::unordered_map<UUID, SkeletonPose> currentPoses;
		const auto extractPose = [&](UUID animatorId) -> int32_t {
			if (const auto found = poses.find(animatorId); found != poses.end())
			{
				return found->second;
			}
			const Entity animator = world.TryGetEntity(animatorId);
			const AnimatorComponent* component = animator ? animator.TryGetComponent<AnimatorComponent>() : nullptr;
			const WorldTransformComponent* transform =
				animator ? animator.TryGetComponent<WorldTransformComponent>() : nullptr;
			if (component == nullptr || transform == nullptr)
			{
				return -1;
			}
			RenderPose pose;
			pose.Animator = animatorId;
			pose.Skeleton = component->Skeleton;
			pose.Transform = makeTransform(animatorId, transform->Matrix);
			if (const PoseComponent* state = animator.TryGetComponent<PoseComponent>();
			    state != nullptr && state->Skeleton == component->Skeleton)
			{
				pose.Current = ReadPose(*state, state->Translations.size());
			}
			const auto previous = m_PreviousPoses.find(animatorId);
			// The joints of another skeleton are not where these were a tick ago.
			const bool continues = previous != m_PreviousPoses.end() && previous->second.Skeleton == pose.Skeleton
				&& previous->second.Joints.size() == pose.Current.size();
			pose.Previous = continues ? previous->second.Joints : pose.Current;
			currentPoses.emplace(animatorId, SkeletonPose{ pose.Skeleton, pose.Current });
			const auto index = static_cast<int32_t>(m_Scene.Poses.size());
			m_Scene.Poses.push_back(std::move(pose));
			poses.emplace(animatorId, index);
			return index;
		};
		std::unordered_map<UUID, MeshWeights> currentWeights;
		std::unordered_map<UUID, CacheTime> currentCaches;
		for (auto [handle, id, transform, renderer] :
		     world.View<IDComponent, WorldTransformComponent, MeshRendererComponent>().each())
		{
			if (!renderer.Visible || !renderer.Mesh.IsValid())
			{
				continue;
			}
			RenderDrawItem item;
			// Whether the entity was drawn at the latest extraction, asked before this one notes its transform.
			const bool drawn = m_PreviousTransforms.contains(id.ID);
			item.Entity = id.ID;
			item.Transform = makeTransform(id.ID, transform.Matrix);
			item.Mesh = renderer.Mesh;
			item.SubmeshIndex = renderer.SubmeshIndex;
			item.MaterialOverrides = renderer.MaterialOverrides;
			item.CastShadows = renderer.CastShadows;
			item.ReceiveShadows = renderer.ReceiveShadows;
			if (const auto* skinned = world.GetRegistry().try_get<SkinnedMeshComponent>(handle))
			{
				item.Pose = extractPose(skinned->Animator);
			}
			if (const auto* morph = world.GetRegistry().try_get<MorphWeightsComponent>(handle))
			{
				item.MorphCurrent = morph->Weights;
			}
			// An entity seen for the first time, or with another mesh, has the weights of now; one that was drawn
			// without the component had the mesh's default ones.
			const auto previous = m_PreviousWeights.find(id.ID);
			if (previous != m_PreviousWeights.end())
			{
				item.MorphPrevious = previous->second.Mesh == item.Mesh ? previous->second.Weights : item.MorphCurrent;
			}
			else if (!drawn)
			{
				item.MorphPrevious = item.MorphCurrent;
			}
			if (!item.MorphCurrent.empty())
			{
				currentWeights.emplace(id.ID, MeshWeights{ item.Mesh, item.MorphCurrent });
			}
			if (const auto* playback = world.GetRegistry().try_get<VertexCacheComponent>(handle);
			    playback != nullptr && playback->Cache.IsValid())
			{
				RenderVertexCache cache{ playback->Cache, playback->Time, playback->Time, playback->Loop };
				const auto before = m_PreviousCaches.find(id.ID);
				if (before != m_PreviousCaches.end() && before->second.Cache == cache.Cache)
				{
					cache.PreviousTime = before->second.Time;
				}
				currentCaches.emplace(id.ID, CacheTime{ cache.Cache, cache.Time });
				item.Cache = cache;
			}
			m_Scene.DrawItems.push_back(std::move(item));
		}
		for (auto [handle, id, transform, light] :
		     world.View<IDComponent, WorldTransformComponent, DirectionalLightComponent>().each())
		{
			m_Scene.DirectionalLights.push_back({ id.ID, makeTransform(id.ID, transform.Matrix), light });
		}
		for (auto [handle, id, transform, light] :
		     world.View<IDComponent, WorldTransformComponent, PointLightComponent>().each())
		{
			m_Scene.PointLights.push_back({ id.ID, makeTransform(id.ID, transform.Matrix), light });
		}
		for (auto [handle, id, transform, light] :
		     world.View<IDComponent, WorldTransformComponent, SpotLightComponent>().each())
		{
			m_Scene.SpotLights.push_back({ id.ID, makeTransform(id.ID, transform.Matrix), light });
		}
		// The renderer's order does not depend on the storage order of the components.
		SortByEntity(m_Scene.Cameras);
		SortByEntity(m_Scene.DrawItems);
		SortByEntity(m_Scene.DirectionalLights);
		SortByEntity(m_Scene.PointLights);
		SortByEntity(m_Scene.SpotLights);

		m_Scene.DebugLines = m_DebugDraw.GetLines();
		m_DebugDraw.Advance(timeStep.GetSeconds());
		m_PreviousTransforms = std::move(current);
		m_PreviousPoses = std::move(currentPoses);
		m_PreviousWeights = std::move(currentWeights);
		m_PreviousCaches = std::move(currentCaches);
		m_PreviousTime = m_Scene.Time;
	}

	void RenderExtractionSystem::ResetHistory()
	{
		m_PreviousTransforms.clear();
		m_PreviousPoses.clear();
		m_PreviousWeights.clear();
		m_PreviousCaches.clear();
		m_PreviousTime.reset();
		m_Snaps.clear();
		m_HistoryEpoch = NextHistoryEpoch();
	}

	RenderExtractionSystem* RenderExtractionSystem::Find(World& world)
	{
		return dynamic_cast<RenderExtractionSystem*>(world.GetScheduler().FindSystem(Name));
	}
}
