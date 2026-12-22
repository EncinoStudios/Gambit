#pragma once

#include "Gambit/ECS/System.h"
#include "Gambit/Renderer/DebugDraw.h"
#include "Gambit/Renderer/RenderScene.h"

#include <optional>
#include <unordered_map>
#include <vector>

namespace Gambit
{
	// Copies what the renderer needs from the world into a RenderScene (D-032), in the PreRender phase of every tick,
	// edit mode included: cameras, lights and mesh renderers of active entities with a WorldTransform (so add the
	// TransformSystem too), each with its world transform of the previous and of the current tick, plus the debug
	// lines. Reads the world only; the debug draw list it owns is presentation state, not simulation state.
	class RenderExtractionSystem final : public ISystem
	{
	public:
		static constexpr std::string_view Name = "RenderExtractionSystem";

		[[nodiscard]] std::string_view GetName() const override { return Name; }
		[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::PreRender; }
		[[nodiscard]] bool RunsInEditMode() const override { return true; }

		RenderExtractionSystem();

		void OnUpdate(World& world, TimeStep timeStep) override;

		// The scene as of the latest tick.
		[[nodiscard]] const RenderScene& GetRenderScene() const noexcept { return m_Scene; }

		// Copied into every extracted scene.
		void SetEnvironment(const RenderEnvironment& environment) { m_Environment = environment; }
		[[nodiscard]] const RenderEnvironment& GetEnvironment() const noexcept { return m_Environment; }

		// The project's rendering settings: the defaults of every view (the exposure, D-046).
		void SetRenderingSettings(const RenderingSettings& settings) { m_Rendering = settings; }

		// Where systems and scripts of this world draw debug lines (DebugDrawList documents their lifetime).
		[[nodiscard]] DebugDrawList& GetDebugDraw() noexcept { return m_DebugDraw; }

		// Forgets the previous transforms and time and starts a new history epoch: the next extraction starts without
		// motion, as if every entity were seen for the first time (after loading a scene, or when the world jumped
		// back in time), and renderers drop what they accumulated over earlier frames.
		void ResetHistory();
		// Asks the next extraction to show one entity and its descendants where they are, without moving them there
		// over a tick (after a teleport or a respawn).
		void Snap(UUID entity) { m_Snaps.push_back(entity); }

		// The extraction system of `world`, null when it has none.
		[[nodiscard]] static RenderExtractionSystem* Find(World& world);

	private:
		RenderScene m_Scene;
		RenderEnvironment m_Environment;
		DebugDrawList m_DebugDraw;
		// The world matrix each extracted entity had at the latest extraction (lookups only, never iterated).
		std::unordered_map<UUID, glm::mat4> m_PreviousTransforms;
		std::optional<double> m_PreviousTime; // the world's time at the latest extraction
		std::vector<UUID> m_Snaps;            // Snap requests for the next extraction
		RenderingSettings m_Rendering;
		uint64_t m_HistoryEpoch = 0;
	};
}
