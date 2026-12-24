#include "gbpch.h"

#include "Gambit/Animation/AnimationWorld.h"

#include <algorithm>

namespace Gambit
{
	namespace
	{
		constexpr size_t MaxProblems = 100;
	}

	Scope<IWorldResource> AnimationWorld::Clone() const
	{
		return CreateScope<AnimationWorld>(*this);
	}

	void AnimationWorld::Reset()
	{
		m_Animators.clear();
		m_Problems.clear();
		m_Reported.clear();
		m_Bindings.clear();
		m_SeenTargets.clear();
		AnimatedTick = 0;
		Previewing = false;
		Initialized = false;
	}

	void AnimationWorld::Report(std::string problem)
	{
		if (m_Problems.size() < MaxProblems && m_Reported.insert(problem).second)
		{
			GB_CORE_WARN("animation: {}", problem);
			m_Problems.push_back(std::move(problem));
		}
	}

	void AnimationWorld::Keep(std::span<const UUID> animators)
	{
		std::erase_if(m_Animators, [animators](const auto& entry) {
			return !std::ranges::binary_search(animators, entry.first);
		});
	}

	void AnimationWorld::DropOverrides()
	{
		for (auto& [animator, state] : m_Animators)
		{
			state.Overrides.clear();
		}
	}

	const std::vector<JointBinding>&
	AnimationWorld::GetJointBindings(const Ref<AnimationClip>& clip, const Ref<Skeleton>& skeleton)
	{
		BoundJoints& bound = m_Bindings[{ clip->GetHandle(), skeleton->GetHandle() }];
		if (bound.Clip.lock() != clip || bound.Rig.lock() != skeleton)
		{
			bound = { clip, skeleton, BindJoints(*clip, *skeleton, skeleton->GetHandle()) };
		}
		return bound.Bindings;
	}
}
