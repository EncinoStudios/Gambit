#include "gbpch.h"

#include "Gambit/Animation/Internal/IKPass.h"

#include "Gambit/Animation/AnimationControl.h"
#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Animation/IK.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/DMath.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>

namespace Gambit::Internal
{
	namespace
	{
		constexpr float Radians = 0.0174532925199432957692f; // of one degree

		bool IsFinite(const glm::vec3& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		}

		bool IsFinite(const IKTarget& target)
		{
			const glm::quat& q = target.Rotation;
			return IsFinite(target.Position) && std::isfinite(q.w + q.x + q.y + q.z);
		}

		// Whether a matrix can be taken back.
		bool IsInvertible(const glm::mat4& matrix)
		{
			const float determinant = glm::determinant(glm::mat3(matrix));
			return std::isfinite(determinant) && determinant != 0.0f;
		}

		struct Attachment
		{
			Entity Animator;
			Ref<Skeleton> Skin;
			uint32_t Joint = 0;
			glm::mat4 Offset{ 1.0f };
		};

		// One step from an entity towards the root of the world: to its parent, or to the animator it hangs on.
		struct Step
		{
			Entity Node;
			std::optional<Attachment> Hanging;
		};

		// An animator with IK components.
		struct Character
		{
			Entity Owner;
			Ref<Skeleton> Skin;
			std::set<UUID> Needs; // other characters that are solved before it
		};

		// A path of joints of one skeleton, ready for a solver.
		struct Path
		{
			std::vector<uint32_t> Joints;
			IKChain Chain;
			IKChain Rest;
		};

		class Pass
		{
		public:
			Pass(World& world, AnimationWorld& animation)
				: m_World(world), m_Animation(animation)
			{}

			void Run()
			{
				std::map<UUID, Character> characters;
				Collect<LookAtComponent>(characters);
				Collect<ChainIKComponent>(characters);
				Collect<TwoBoneIKComponent>(characters);
				for (auto& [id, character] : characters)
				{
					FindNeeds(character, characters);
				}
				while (!characters.empty())
				{
					const UUID next = FindNext(characters);
					Solve(characters.at(next));
					characters.erase(next);
				}
			}

		private:
			template<typename Component>
			void Collect(std::map<UUID, Character>& characters)
			{
				for (const entt::entity handle : m_World.View<Component>())
				{
					const Entity entity(handle, &m_World);
					const Result<Ref<Skeleton>> skeleton = FindSkeleton(m_World, entity);
					if (!skeleton)
					{
						Report(entity, "it has IK but no Animator with a skeleton that loads");
						continue;
					}
					characters.try_emplace(entity.GetUUID(), Character{ entity, *skeleton, {} });
				}
			}

			void Report(Entity entity, std::string_view problem)
			{
				m_Animation.Report(
					std::format("entity '{}' ({}): {}", entity.GetName(), entity.GetUUID().ToString(), problem));
			}

			// ---- Where things are in this tick ----

			[[nodiscard]] std::optional<Attachment> FindAttachment(Entity entity)
			{
				const BoneAttachmentComponent* component = entity.TryGetComponent<BoneAttachmentComponent>();
				if (component == nullptr || !m_World.IsActive(entity))
				{
					return std::nullopt;
				}
				const Entity animator = m_World.TryGetEntity(component->Animator);
				if (!animator)
				{
					return std::nullopt;
				}
				const Result<Ref<Skeleton>> skeleton = FindSkeleton(m_World, animator);
				const std::optional<uint32_t> joint =
					skeleton ? (*skeleton)->FindJoint(component->Joint) : std::nullopt;
				if (!joint)
				{
					return std::nullopt; // the BoneAttachmentSystem reports it
				}
				return Attachment{ animator, *skeleton, *joint,
					               ComposeTransform(component->Translation, component->Rotation, component->Scale) };
			}

			[[nodiscard]] std::vector<Step> WalkUp(Entity entity)
			{
				std::vector<Step> steps;
				std::set<UUID> visited;
				for (Entity current = entity; current && visited.insert(current.GetUUID()).second;)
				{
					std::optional<Attachment> hanging = FindAttachment(current);
					// An animator that hangs on its own prop goes by its parent instead.
					if (hanging && visited.contains(hanging->Animator.GetUUID()))
					{
						hanging.reset();
					}
					const Entity above = hanging ? hanging->Animator : m_World.GetParent(current);
					steps.push_back({ current, std::move(hanging) });
					current = above;
				}
				return steps;
			}

			[[nodiscard]] std::vector<JointPose> PoseOf(Entity animator, const Skeleton& skeleton)
			{
				const PoseComponent* component = animator.TryGetComponent<PoseComponent>();
				std::vector<JointPose> pose = component != nullptr && component->Skeleton == skeleton.GetHandle()
					? ReadPose(*component, skeleton.GetJointCount())
					: std::vector<JointPose>();
				return pose.empty() ? skeleton.GetRestPose() : pose;
			}

			// The local-to-world matrix of this tick: from the Transforms as they are now, and where an entity hangs on
			// a joint, from the pose as it is now (WorldTransforms are the last tick's until the Transform phase).
			[[nodiscard]] glm::mat4 WorldOf(Entity entity)
			{
				const std::vector<Step> steps = WalkUp(entity);
				glm::mat4 matrix(1.0f);
				for (auto step = steps.rbegin(); step != steps.rend(); ++step)
				{
					if (step->Hanging)
					{
						const Skeleton& skeleton = *step->Hanging->Skin;
						const std::vector<JointPose> pose = PoseOf(step->Hanging->Animator, skeleton);
						std::vector<glm::mat4> model(pose.size());
						ComputeModelMatrices(skeleton, pose, model);
						matrix = matrix * (model[step->Hanging->Joint] * step->Hanging->Offset);
					}
					else if (const TransformComponent* transform = step->Node.TryGetComponent<TransformComponent>())
					{
						matrix = matrix * transform->GetMatrix();
					}
				}
				return matrix;
			}

			// ---- Order ----

			void FindNeeds(Character& character, const std::map<UUID, Character>& characters)
			{
				const UUID self = character.Owner.GetUUID();
				const auto add = [&](Entity from) {
					for (const Step& step : WalkUp(from))
					{
						if (step.Hanging)
						{
							const UUID other = step.Hanging->Animator.GetUUID();
							if (other != self && characters.contains(other))
							{
								character.Needs.insert(other);
							}
						}
					}
				};
				const auto target = [&](const IKTarget& goal) {
					if (const Entity entity = m_World.TryGetEntity(goal.Entity))
					{
						add(entity);
					}
				};
				add(character.Owner);
				if (const auto* aims = character.Owner.TryGetComponent<LookAtComponent>())
				{
					for (const LookAtAim& aim : aims->Aims)
					{
						target(aim.Target);
					}
				}
				if (const auto* chains = character.Owner.TryGetComponent<ChainIKComponent>())
				{
					for (const IKChainGoal& chain : chains->Chains)
					{
						target(chain.Target);
					}
				}
				if (const auto* limbs = character.Owner.TryGetComponent<TwoBoneIKComponent>())
				{
					for (const IKLimb& limb : limbs->Limbs)
					{
						target(limb.Target);
						if (limb.UsePole)
						{
							target(limb.Pole);
						}
					}
				}
			}

			// The first character, by UUID, that waits for none, or in a circle the first of the circle.
			[[nodiscard]] static UUID FindNext(const std::map<UUID, Character>& characters)
			{
				const auto waitsFor = [&](UUID start) {
					std::set<UUID> found;
					std::vector<UUID> pending{ start };
					while (!pending.empty())
					{
						const UUID next = pending.back();
						pending.pop_back();
						for (const UUID need : characters.at(next).Needs)
						{
							if (characters.contains(need) && found.insert(need).second)
							{
								pending.push_back(need);
							}
						}
					}
					return found;
				};
				for (const auto& [id, character] : characters)
				{
					const std::set<UUID> needs = waitsFor(id);
					if (std::ranges::all_of(
							needs, [&](UUID other) { return other == id || waitsFor(other).contains(id); }))
					{
						return id;
					}
				}
				return characters.begin()->first;
			}

			// ---- Solving ----

			void Solve(const Character& character)
			{
				Entity owner = character.Owner;
				if (const auto* aims = owner.TryGetComponent<LookAtComponent>())
				{
					for (const LookAtAim& aim : aims->Aims)
					{
						Aim(character, aim);
					}
				}
				if (const auto* chains = owner.TryGetComponent<ChainIKComponent>())
				{
					for (const IKChainGoal& chain : chains->Chains)
					{
						Reach(character, chain);
					}
				}
				if (const auto* limbs = owner.TryGetComponent<TwoBoneIKComponent>())
				{
					for (const IKLimb& limb : limbs->Limbs)
					{
						Bend(character, limb);
					}
				}
			}

			// The number of a joint; a name that is none is reported.
			[[nodiscard]] std::optional<uint32_t>
			RequireJoint(const Character& character, std::string_view component, const std::string& name)
			{
				const std::optional<uint32_t> joint = character.Skin->FindJoint(name);
				if (!joint)
				{
					Report(character.Owner, std::format("its {} finds no joint '{}'", component, name));
				}
				return joint;
			}

			// Where the target is in the world in this tick; nothing when it has none to give.
			[[nodiscard]] std::optional<glm::mat4>
			Evaluate(const Character& character, std::string_view component, const IKTarget& target)
			{
				if (!IsFinite(target))
				{
					Report(character.Owner, std::format("its {} has a target that is not finite", component));
					return std::nullopt;
				}
				const glm::quat turn = glm::dot(target.Rotation, target.Rotation) > 1e-12f
					? DMath::Normalize(target.Rotation)
					: glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
				const glm::mat4 local = ComposeTransform(target.Position, turn, glm::vec3(1.0f));
				if (!target.Entity.IsValid())
				{
					return local;
				}
				const Entity entity = m_World.TryGetEntity(target.Entity);
				const UUID self = character.Owner.GetUUID();
				if (!entity)
				{
					// One that was there and went away is what play does (as with the joints of physics, D-113).
					if (!m_Animation.TargetSeen(self, target.Entity))
					{
						Report(
							character.Owner,
							std::format(
								"its {} has a target entity {} that is not there", component,
								target.Entity.ToString()));
					}
					return std::nullopt;
				}
				m_Animation.SeeTarget(self, target.Entity);
				if (!m_World.IsActive(entity))
				{
					return std::nullopt;
				}
				return WorldOf(entity) * local;
			}

			// The path from the joint `from` down to the joint `to`; nothing when `from` is not above `to`.
			[[nodiscard]] std::optional<Path> MakePath(const Character& character, uint32_t from, uint32_t to)
			{
				const Skeleton& skeleton = *character.Skin;
				Path path;
				for (int32_t joint = static_cast<int32_t>(to);; joint = skeleton.GetJoints()[joint].Parent)
				{
					if (joint < 0)
					{
						return std::nullopt;
					}
					path.Joints.push_back(static_cast<uint32_t>(joint));
					if (static_cast<uint32_t>(joint) == from)
					{
						break;
					}
				}
				std::ranges::reverse(path.Joints);
				const std::vector<JointPose> pose = PoseOf(character.Owner, skeleton);
				std::vector<glm::mat4> model(pose.size());
				ComputeModelMatrices(skeleton, pose, model);
				if (const int32_t parent = skeleton.GetJoints()[from].Parent; parent >= 0)
				{
					path.Chain.Base = model[static_cast<size_t>(parent)];
					path.Rest.Base = path.Chain.Base;
				}
				for (const uint32_t joint : path.Joints)
				{
					path.Chain.Joints.push_back(pose[joint]);
					path.Rest.Joints.push_back(skeleton.GetRestPose()[joint]);
				}
				return path;
			}

			void Write(const Character& character, const Path& path)
			{
				Entity owner = character.Owner;
				PoseComponent* component = owner.TryGetComponent<PoseComponent>();
				if (component == nullptr || component->Rotations.size() != character.Skin->GetJointCount())
				{
					return;
				}
				for (size_t index = 0; index < path.Joints.size(); ++index)
				{
					component->Rotations[path.Joints[index]] = path.Chain.Joints[index].Rotation;
				}
			}

			// The matrix from the world into the space of the animator; nothing when the animator has no size.
			[[nodiscard]] std::optional<glm::mat4> IntoModel(const Character& character, glm::mat4& world)
			{
				world = WorldOf(character.Owner);
				if (!IsInvertible(world))
				{
					return std::nullopt; // drawn as nothing: there is nothing to reach
				}
				return glm::inverse(world);
			}

			void Aim(const Character& character, const LookAtAim& aim)
			{
				if (aim.Joints.empty())
				{
					return; // not filled in yet
				}
				const Skeleton& skeleton = *character.Skin;
				std::map<uint32_t, float> shares;
				bool finite = IsFinite(aim.Forward) && IsFinite(aim.Up) && std::isfinite(aim.MaxAngle)
					&& std::isfinite(aim.Weight);
				for (const LookAtJoint& entry : aim.Joints)
				{
					const std::optional<uint32_t> joint = RequireJoint(character, "LookAt", entry.Joint);
					if (!joint)
					{
						return;
					}
					finite = finite && std::isfinite(entry.Share);
					shares[*joint] += std::max(entry.Share, 0.0f);
				}
				if (!finite)
				{
					Report(character.Owner, "its LookAt has a value that is not a number");
					return;
				}
				// The furthest down looks: parents come before children. The others must be above it.
				const uint32_t tip = shares.rbegin()->first;
				std::optional<Path> path = MakePath(character, shares.begin()->first, tip);
				const bool inLine = path && std::ranges::all_of(shares, [&](const auto& share) {
										return std::ranges::find(path->Joints, share.first) != path->Joints.end();
									});
				if (!inLine)
				{
					Report(
						character.Owner,
						std::format(
							"its LookAt has joints that are not above its joint '{}'", skeleton.GetJoints()[tip].Name));
					return;
				}
				const std::optional<glm::mat4> target = Evaluate(character, "LookAt", aim.Target);
				glm::mat4 world(1.0f);
				const std::optional<glm::mat4> into = IntoModel(character, world);
				const float weight = std::clamp(aim.Weight, 0.0f, 1.0f);
				if (!target || !into || weight <= 0.0f)
				{
					return;
				}
				LookAtGoal goal;
				goal.Target = glm::vec3(*into * (*target)[3]);
				goal.Forward = aim.Forward;
				goal.Up = aim.Up;
				goal.MaxAngle = aim.MaxAngle * Radians;
				for (const uint32_t joint : path->Joints)
				{
					const auto share = shares.find(joint);
					goal.Shares.push_back(share != shares.end() ? share->second : 0.0f);
				}
				const std::vector<JointPose> original = path->Chain.Joints;
				if (SolveLookAt(path->Chain, goal))
				{
					BlendRotations(path->Chain.Joints, original, weight);
					Write(character, *path);
				}
				else
				{
					Report(character.Owner, "its LookAt has no share or no axis to turn by");
				}
			}

			void Reach(const Character& character, const IKChainGoal& chain)
			{
				if (chain.Root.empty() && chain.Tip.empty())
				{
					return; // not filled in yet
				}
				const std::optional<uint32_t> root = RequireJoint(character, "ChainIK", chain.Root);
				const std::optional<uint32_t> tip = RequireJoint(character, "ChainIK", chain.Tip);
				if (!root || !tip)
				{
					return;
				}
				std::optional<Path> path = *root != *tip ? MakePath(character, *root, *tip) : std::nullopt;
				if (!path)
				{
					Report(
						character.Owner,
						std::format("its ChainIK has a root '{}' that is not above '{}'", chain.Root, chain.Tip));
					return;
				}
				ChainGoal goal;
				goal.Iterations = std::clamp(chain.Iterations, 0, 100);
				goal.Tolerance = chain.Tolerance;
				bool finite = std::isfinite(chain.Tolerance) && std::isfinite(chain.Weight);
				for (const IKChainLimit& limit : chain.Limits)
				{
					const std::optional<uint32_t> joint = RequireJoint(character, "ChainIK", limit.Joint);
					if (!joint)
					{
						return;
					}
					const auto found = std::ranges::find(path->Joints, *joint);
					if (found == path->Joints.end() || *joint == *tip)
					{
						Report(
							character.Owner,
							std::format("its ChainIK limits '{}', which the chain does not turn", limit.Joint));
						return;
					}
					finite = finite && std::isfinite(limit.ConeAngle) && IsFinite(limit.HingeAxis)
						&& std::isfinite(limit.MinAngle) && std::isfinite(limit.MaxAngle);
					IKJointLimit& added = goal.Limits.emplace_back();
					added.Joint = static_cast<size_t>(found - path->Joints.begin());
					if (limit.HingeAxis != glm::vec3(0.0f))
					{
						added.HingeAxis = limit.HingeAxis;
						added.MinAngle = limit.MinAngle * Radians;
						added.MaxAngle = limit.MaxAngle * Radians;
					}
					else if (limit.ConeAngle < 180.0f)
					{
						added.Cone = limit.ConeAngle * Radians;
					}
				}
				if (!finite)
				{
					Report(character.Owner, "its ChainIK has a value that is not a number");
					return;
				}
				const std::optional<glm::mat4> target = Evaluate(character, "ChainIK", chain.Target);
				glm::mat4 world(1.0f);
				const std::optional<glm::mat4> into = IntoModel(character, world);
				const float weight = std::clamp(chain.Weight, 0.0f, 1.0f);
				if (!target || !into || weight <= 0.0f)
				{
					return;
				}
				goal.Target = glm::vec3(*into * (*target)[3]);
				const std::vector<JointPose> original = path->Chain.Joints;
				if (SolveChainIK(path->Chain, path->Rest, goal))
				{
					BlendRotations(path->Chain.Joints, original, weight);
					Write(character, *path);
				}
				else
				{
					Report(
						character.Owner,
						std::format("its ChainIK from '{}' to '{}' has no length", chain.Root, chain.Tip));
				}
			}

			void Bend(const Character& character, const IKLimb& limb)
			{
				if (limb.End.empty() && !limb.Target.Entity.IsValid())
				{
					return; // not filled in yet
				}
				const std::vector<SkeletonJoint>& joints = character.Skin->GetJoints();
				const std::optional<uint32_t> end = RequireJoint(character, "TwoBoneIK", limb.End);
				if (!end)
				{
					return;
				}
				// The joint named, or the parent of the one below.
				const auto resolve = [&](const std::string& name, uint32_t below) -> std::optional<uint32_t> {
					if (!name.empty())
					{
						return RequireJoint(character, "TwoBoneIK", name);
					}
					if (joints[below].Parent < 0)
					{
						Report(
							character.Owner,
							std::format("its TwoBoneIK needs two joints above '{}'", joints[*end].Name));
						return std::nullopt;
					}
					return static_cast<uint32_t>(joints[below].Parent);
				};
				const std::optional<uint32_t> mid = resolve(limb.Mid, *end);
				const std::optional<uint32_t> root = mid ? resolve(limb.Root, *mid) : std::nullopt;
				if (!mid || !root)
				{
					return;
				}
				std::optional<Path> path = MakePath(character, *root, *end);
				const auto middle = path ? std::ranges::find(path->Joints, *mid) : std::vector<uint32_t>::iterator();
				if (!path || middle == path->Joints.end() || *mid == *root || *mid == *end)
				{
					Report(
						character.Owner,
						std::format(
							"its TwoBoneIK needs '{}' above '{}' above '{}'", joints[*root].Name, joints[*mid].Name,
							joints[*end].Name));
					return;
				}
				if (!std::isfinite(limb.Softness) || !std::isfinite(limb.Weight) || !std::isfinite(limb.RotationWeight))
				{
					Report(character.Owner, "its TwoBoneIK has a value that is not a number");
					return;
				}
				const std::optional<glm::mat4> target = Evaluate(character, "TwoBoneIK", limb.Target);
				const std::optional<glm::mat4> pole =
					limb.UsePole ? Evaluate(character, "TwoBoneIK", limb.Pole) : std::nullopt;
				glm::mat4 world(1.0f);
				const std::optional<glm::mat4> into = IntoModel(character, world);
				const float weight = std::clamp(limb.Weight, 0.0f, 1.0f);
				if (!target || !into || weight <= 0.0f)
				{
					return;
				}
				TwoBoneGoal goal;
				goal.Mid = static_cast<size_t>(middle - path->Joints.begin());
				goal.Target = glm::vec3(*into * (*target)[3]);
				goal.Softness = limb.Softness;
				if (pole)
				{
					goal.Pole = glm::vec3(*into * (*pole)[3]);
				}
				const std::vector<JointPose> original = path->Chain.Joints;
				if (!SolveTwoBoneIK(path->Chain, path->Rest, goal))
				{
					Report(
						character.Owner,
						std::format("its TwoBoneIK has a bone of no length above '{}'", joints[*end].Name));
					return;
				}
				BlendRotations(path->Chain.Joints, original, weight);
				const float turned = weight * std::clamp(limb.RotationWeight, 0.0f, 1.0f);
				glm::vec3 translation(0.0f);
				glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
				glm::vec3 scale(1.0f);
				if (turned > 0.0f && DecomposeTransform(*target, translation, rotation, scale))
				{
					const size_t last = path->Joints.size() - 1;
					const glm::quat kept = path->Chain.Joints[last].Rotation;
					SetJointWorldRotation(path->Chain, last, glm::mat3(world), rotation);
					glm::quat& wanted = path->Chain.Joints[last].Rotation;
					if (turned < 1.0f)
					{
						wanted = DMath::Slerp(kept, wanted, turned);
					}
				}
				Write(character, *path);
			}

			World& m_World;
			AnimationWorld& m_Animation;
		};
	}

	void SolveIK(World& world, AnimationWorld& animation)
	{
		Pass(world, animation).Run();
	}
}
