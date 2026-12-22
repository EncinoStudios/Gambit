#include "gbpch.h"

#include "Gambit/Project/SceneTemplate.h"

#include "Gambit/ECS/Components/CoreComponents.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Renderer/Components/RenderComponents.h"

namespace Gambit
{
	namespace
	{
		// The rotation that points an entity's -Z axis (where cameras look and lights shine) along `direction`.
		glm::quat LookAlong(const glm::vec3& direction)
		{
			return glm::quatLookAtRH(glm::normalize(direction), glm::vec3(0.0f, 1.0f, 0.0f));
		}

		Entity Add(World& world, std::string_view name, const glm::vec3& translation, const glm::quat& rotation)
		{
			Entity entity = world.CreateEntityWithUUID(UUID::Generate(), name);
			TransformComponent& transform = entity.AddComponent<TransformComponent>();
			transform.Translation = translation;
			transform.Rotation = rotation;
			return entity;
		}
	}

	void ApplySceneTemplate(World& world, SceneTemplate kind)
	{
		if (kind == SceneTemplate::Empty)
		{
			return;
		}
		constexpr glm::vec3 Eye(0.0f, 2.0f, 6.0f);
		constexpr glm::vec3 LookedAt(0.0f, 0.5f, 0.0f);
		Add(world, "Main Camera", Eye, LookAlong(LookedAt - Eye)).AddComponent<CameraComponent>();
		// From behind the camera's left shoulder: what faces the camera is lit and still has a shaded side.
		Add(world, "Sun", glm::vec3(0.0f, 3.0f, 0.0f), LookAlong(glm::vec3(0.5f, -1.0f, -0.6f)))
			.AddComponent<DirectionalLightComponent>();
		// Without an asset: the project's environment, else the built-in sky (D-048).
		world.CreateEntityWithUUID(UUID::Generate(), "Sky").AddComponent<EnvironmentComponent>();
	}
}
