#pragma once

#include "Gambit/ECS/System.h"

namespace Gambit::Internal
{
	// Puts entities at their joints, right before the transforms are computed (D-117).
	class BoneAttachmentSystem final : public ISystem
	{
	public:
		[[nodiscard]] std::string_view GetName() const override { return "BoneAttachmentSystem"; }
		[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::Transform; }
		[[nodiscard]] int32_t GetOrder() const override { return -1000; }

		void OnUpdate(World& world, TimeStep timeStep) override;
	};

	// The same in edit mode, where the authored Transform must stay as it is: after the transforms are computed, only
	// the world transforms of the entities at joints and of what is below them are moved.
	class BoneAttachmentPreviewSystem final : public ISystem
	{
	public:
		[[nodiscard]] std::string_view GetName() const override { return "BoneAttachmentPreviewSystem"; }
		[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::Transform; }
		[[nodiscard]] int32_t GetOrder() const override { return 1000; }
		[[nodiscard]] bool RunsInEditMode() const override { return true; }

		void OnUpdate(World& world, TimeStep timeStep) override;
	};
}
