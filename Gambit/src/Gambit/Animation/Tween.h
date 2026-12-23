#pragma once

#include "Gambit/Animation/Components/AnimationComponents.h"
#include "Gambit/Core/Result.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/System.h"
#include "Gambit/Reflection/FieldInfo.h"

#include <string_view>
#include <vector>

namespace Gambit
{
	class ComponentInfo;
	class TypeRegistry;

	// Where a tween's field path leads (TweenTrack::Field).
	struct TweenTarget
	{
		const ComponentInfo* Component = nullptr;
		const FieldInfo* Field = nullptr; // of the component
		FieldType Type = FieldType::None; // of the tweened value
		uint32_t Width = 0;               // numbers in From and To
	};

	// Checks that `path` names a value of the entity's components that can be tweened: a number, a vector, a color or a
	// rotation that tools may write. The error says what is wrong.
	[[nodiscard]] Result<TweenTarget> FindTweenTarget(Entity entity, std::string_view path);
	// The value at `path` as numbers.
	[[nodiscard]] Result<std::vector<double>> ReadTweenValue(Entity entity, std::string_view path);

	// Adds a track to the entity's Tween, replacing one of the same field. Fails for a path FindTweenTarget refuses,
	// values of the wrong size or not finite, negative times, and a repeating tween without a duration.
	[[nodiscard]] Result<void> AddTween(Entity entity, TweenTrack track);

	// Moves every tween a tick further (D-119).
	class TweenSystem final : public ISystem
	{
	public:
		[[nodiscard]] std::string_view GetName() const override { return "TweenSystem"; }
		[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::PrePhysics; }
		// Before what else runs there: what it moves is in place for them.
		[[nodiscard]] int32_t GetOrder() const override { return -1000; }

		void OnUpdate(World& world, TimeStep timeStep) override;
	};
}
