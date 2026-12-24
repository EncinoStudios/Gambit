#include "gbpch.h"

#include "Gambit/Animation/Internal/IKPass.h"

#include "Gambit/Animation/AnimationControl.h"
#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Animation/IK.h"
#include "Gambit/Core/DependencyOrder.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/DMath.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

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
			return std::isfinite(determinant) && determinant != 0.0f && IsFinite(glm::vec3(matrix[3]));
		}

		// The pose of an animator as it is now, IK included, with the matrices of its joints in the animator's space.
		// These are computed when they are asked for: a limb needs a few joints, not the skeleton.
		class LivePose
		{
		public:
			LivePose(Entity owner, Ref<Skeleton> skin)
				: m_Skin(std::move(skin)), m_Model(m_Skin->GetJointCount()), m_Known(m_Skin->GetJointCount(), 0)
			{
				PoseComponent* component = owner.TryGetComponent<PoseComponent>();
				const size_t count = m_Skin->GetJointCount();
				if (component != nullptr && component->Skeleton == m_Skin->GetHandle()
				    && component->Translations.size() == count && component->Rotations.size() == count
				    && component->Scales.size() == count)
				{
					m_Component = component;
				}
			}

			[[nodiscard]] const Skeleton& GetSkin() const { return *m_Skin; }

			// The joint relative to its parent; the rest pose while the animator has none.
			[[nodiscard]] JointPose GetLocal(uint32_t joint) const
			{
				return m_Component != nullptr ? JointPose{ m_Component->Translations[joint],
					                                       m_Component->Rotations[joint], m_Component->Scales[joint] }
											  : m_Skin->GetRestPose()[joint];
			}

			[[nodiscard]] const glm::mat4& GetModel(uint32_t joint)
			{
				if (m_Known[joint] == 0)
				{
					const int32_t parent = m_Skin->GetJoints()[joint].Parent;
					const glm::mat4 local = GetLocal(joint).GetMatrix();
					m_Model[joint] = parent >= 0 ? GetModel(static_cast<uint32_t>(parent)) * local : local;
					m_Known[joint] = 1;
				}
				return m_Model[joint];
			}

			// Turns joints that lie one below the other, from the topmost on.
			void SetRotations(std::span<const uint32_t> joints, std::span<const JointPose> locals)
			{
				if (m_Component == nullptr)
				{
					return;
				}
				for (size_t index = 0; index < joints.size(); ++index)
				{
					m_Component->Rotations[joints[index]] = locals[index].Rotation;
				}
				Forget(joints.front());
			}

			// Moves and turns one joint.
			void SetLocal(uint32_t joint, const JointPose& local)
			{
				if (m_Component != nullptr)
				{
					m_Component->Translations[joint] = local.Translation;
					m_Component->Rotations[joint] = local.Rotation;
					Forget(joint);
				}
			}

		private:
			// The matrices of the joint and of all below it are no longer right.
			void Forget(uint32_t first)
			{
				m_Known[first] = 0;
				// Children come after their parents.
				for (size_t joint = first + size_t{ 1 }; joint < m_Known.size(); ++joint)
				{
					const int32_t parent = m_Skin->GetJoints()[joint].Parent;
					if (parent >= 0 && m_Known[static_cast<size_t>(parent)] == 0)
					{
						m_Known[joint] = 0;
					}
				}
			}

			Ref<Skeleton> m_Skin;
			PoseComponent* m_Component = nullptr;
			std::vector<glm::mat4> m_Model;
			std::vector<uint8_t> m_Known; // whether the entry of m_Model is up to date
		};

		// One step from an entity towards the root of the world: to its parent, or to the animator it hangs on.
		struct Step
		{
			Entity Node;
			const BoneAttachmentComponent* Hanging = nullptr;
			LivePose* Pose = nullptr; // of the animator it hangs on, and the joint there
			uint32_t Joint = 0;
			UUID Animator;
		};

		// An animator with IK components.
		struct Character
		{
			Entity Owner;
			UUID Id;
			LivePose* Pose = nullptr;
			// Of its limbs with FromPose: where the pose has their End.
			std::vector<glm::mat4> Kept;
		};

		// A path of joints of one skeleton, ready for a solver.
		struct Path
		{
			std::vector<uint32_t> Joints; // from the topmost down
			IKChain Chain;
			IKChain Rest;
		};

		// The place of the character being solved.
		struct Place
		{
			glm::mat4 World{ 1.0f };
			std::optional<glm::mat4> IntoModel; // from the world into the animator's space; nothing if it has no size
		};

		class Pass
		{
		public:
			Pass(World& world, AnimationWorld& animation)
				: m_World(world), m_Animation(animation)
			{}

			void Run(bool offsets)
			{
				Collect<LookAtComponent>();
				Collect<ChainIKComponent>();
				Collect<TwoBoneIKComponent>();
				std::ranges::sort(m_Characters, {}, &Character::Id);
				const auto [first, last] = std::ranges::unique(m_Characters, {}, &Character::Id);
				m_Characters.erase(first, last);
				for (Character& character : m_Characters)
				{
					KeepPlaces(character);
				}
				if (offsets)
				{
					OffsetJoints();
				}
				std::vector<std::vector<uint32_t>> needs;
				for (const Character& character : m_Characters)
				{
					needs.push_back(FindNeeds(character));
				}
				for (const uint32_t next : OrderByNeeds(needs))
				{
					Solve(m_Characters[next]);
				}
			}

		private:
			template<typename Component>
			void Collect()
			{
				for (const entt::entity handle : m_World.View<Component>())
				{
					const Entity entity(handle, &m_World);
					const UUID id = entity.GetUUID();
					if (LivePose* pose = PoseOf(entity, id))
					{
						m_Characters.push_back({ entity, id, pose, {} });
					}
					else
					{
						Report(entity, "it has IK but no Animator with a skeleton that loads");
					}
				}
			}

			// The pose of an animator; null when it has no skeleton that loads.
			[[nodiscard]] LivePose* PoseOf(Entity animator, UUID id)
			{
				const auto [found, added] = m_Poses.try_emplace(id);
				if (added)
				{
					if (const Result<Ref<Skeleton>> skeleton = FindSkeleton(m_World, animator))
					{
						found->second.emplace(animator, *skeleton);
					}
				}
				return found->second ? &*found->second : nullptr;
			}

			void Report(Entity entity, std::string_view problem)
			{
				m_Animation.Report(
					std::format("entity '{}' ({}): {}", entity.GetName(), entity.GetUUID().ToString(), problem));
			}

			// ---- Before IK (D-146) ----

			// Remembers what limbs with FromPose hold on to.
			static void KeepPlaces(Character& character)
			{
				const auto* component = character.Owner.TryGetComponent<TwoBoneIKComponent>();
				if (component == nullptr || std::ranges::none_of(component->Limbs, &IKLimb::FromPose))
				{
					return;
				}
				character.Kept.resize(component->Limbs.size(), glm::mat4(1.0f));
				for (size_t index = 0; index < component->Limbs.size(); ++index)
				{
					const IKLimb& limb = component->Limbs[index];
					const std::optional<uint32_t> end =
						limb.FromPose ? character.Pose->GetSkin().FindJoint(limb.End) : std::nullopt;
					if (end)
					{
						character.Kept[index] = character.Pose->GetModel(*end);
					}
				}
			}

			// Applies the overrides that are offsets, of every animator.
			void OffsetJoints()
			{
				for (const entt::entity handle : m_World.View<AnimatorComponent>())
				{
					const Entity entity(handle, &m_World);
					const UUID id = entity.GetUUID();
					for (const JointOverride& change : m_Animation.GetState(id).Overrides)
					{
						LivePose* pose = change.Offset ? PoseOf(entity, id) : nullptr;
						if (pose == nullptr || change.Joint >= pose->GetSkin().GetJointCount())
						{
							continue;
						}
						const int32_t parent = pose->GetSkin().GetJoints()[change.Joint].Parent;
						JointPose local = pose->GetLocal(change.Joint);
						ApplyOffset(
							parent >= 0 ? pose->GetModel(static_cast<uint32_t>(parent)) : glm::mat4(1.0f), local,
							change);
						pose->SetLocal(change.Joint, local);
					}
				}
			}

			// ---- Where things are in this tick ----

			// The step from an entity to the joint it hangs on; without a pose when it hangs on none that is there (the
			// BoneAttachmentSystem reports that).
			[[nodiscard]] Step StepFrom(Entity entity)
			{
				Step step;
				step.Node = entity;
				const BoneAttachmentComponent* component = entity.TryGetComponent<BoneAttachmentComponent>();
				if (component == nullptr || !m_World.IsActive(entity))
				{
					return step;
				}
				const Entity animator = m_World.TryGetEntity(component->Animator);
				LivePose* pose = animator ? PoseOf(animator, component->Animator) : nullptr;
				const std::optional<uint32_t> joint =
					pose != nullptr ? pose->GetSkin().FindJoint(component->Joint) : std::nullopt;
				if (joint)
				{
					step.Hanging = component;
					step.Pose = pose;
					step.Joint = *joint;
					step.Animator = component->Animator;
				}
				return step;
			}

			// The steps from an entity to the root of the world; they are valid until the next call.
			[[nodiscard]] std::span<const Step> WalkUp(Entity entity)
			{
				m_Steps.clear();
				const auto visited = [&](Entity other) {
					return std::ranges::any_of(m_Steps, [&](const Step& step) { return step.Node == other; });
				};
				bool jumped = false; // parents alone never lead in a circle
				for (Entity current = entity; current && !(jumped && visited(current));)
				{
					Step step = StepFrom(current);
					Entity above;
					if (step.Pose != nullptr)
					{
						above = m_World.TryGetEntity(step.Animator);
						jumped = true;
					}
					// An animator that hangs on its own prop goes by its parent instead.
					if (step.Pose == nullptr || above == current || visited(above))
					{
						step.Pose = nullptr;
						above = m_World.GetParent(current);
					}
					m_Steps.push_back(step);
					current = above;
				}
				return m_Steps;
			}

			// The local-to-world matrix of this tick: from the Transforms as they are now, and where an entity hangs on
			// a joint, from the pose as it is now (WorldTransforms are the last tick's until the Transform phase).
			[[nodiscard]] glm::mat4 WorldOf(Entity entity)
			{
				const std::span<const Step> steps = WalkUp(entity);
				glm::mat4 matrix(1.0f);
				for (auto step = steps.rbegin(); step != steps.rend(); ++step)
				{
					if (step->Pose != nullptr)
					{
						const BoneAttachmentComponent& offset = *step->Hanging;
						matrix = matrix
							* (step->Pose->GetModel(step->Joint)
						       * ComposeTransform(offset.Translation, offset.Rotation, offset.Scale));
					}
					else if (const TransformComponent* transform = step->Node.TryGetComponent<TransformComponent>())
					{
						matrix = matrix * transform->GetMatrix();
					}
				}
				return matrix;
			}

			// ---- Order ----

			// The numbers of the other characters that the place and the targets of this one depend on.
			[[nodiscard]] std::vector<uint32_t> FindNeeds(const Character& character)
			{
				std::vector<uint32_t> needs;
				const auto add = [&](Entity from) {
					for (const Step& step : WalkUp(from))
					{
						if (step.Pose == nullptr || step.Animator == character.Id)
						{
							continue;
						}
						const auto other = std::ranges::lower_bound(m_Characters, step.Animator, {}, &Character::Id);
						if (other != m_Characters.end() && other->Id == step.Animator)
						{
							needs.push_back(static_cast<uint32_t>(other - m_Characters.begin()));
						}
					}
				};
				const auto target = [&](const IKTarget& goal) {
					if (goal.Entity.IsValid())
					{
						if (const Entity entity = m_World.TryGetEntity(goal.Entity))
						{
							add(entity);
						}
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
				return needs;
			}

			// ---- Solving ----

			void Solve(const Character& character)
			{
				const Entity owner = character.Owner;
				m_Place.reset();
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
					for (size_t index = 0; index < limbs->Limbs.size(); ++index)
					{
						Bend(character, limbs->Limbs[index], index);
					}
				}
			}

			// The number of a joint; a name that is none is reported.
			[[nodiscard]] std::optional<uint32_t>
			RequireJoint(const Character& character, std::string_view component, const std::string& name)
			{
				const std::optional<uint32_t> joint = character.Pose->GetSkin().FindJoint(name);
				if (!joint)
				{
					Report(character.Owner, std::format("its {} finds no joint '{}'", component, name));
				}
				return joint;
			}

			// Whether a target has a place and a rotation to give; numbers that are none are reported.
			[[nodiscard]] bool
			RequireFinite(const Character& character, std::string_view component, const IKTarget& target)
			{
				const bool finite = IsFinite(target);
				if (!finite)
				{
					Report(character.Owner, std::format("its {} has a target that is not finite", component));
				}
				return finite;
			}

			// The rotation of a target; one of no length is none.
			[[nodiscard]] static glm::quat TurnOf(const IKTarget& target)
			{
				return glm::dot(target.Rotation, target.Rotation) > 1e-12f ? DMath::Normalize(target.Rotation)
																		   : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			}

			// Where the target is in the world in this tick; nothing when it has none to give.
			[[nodiscard]] std::optional<glm::mat4>
			Evaluate(const Character& character, std::string_view component, const IKTarget& target)
			{
				if (!RequireFinite(character, component, target))
				{
					return std::nullopt;
				}
				const glm::mat4 local = ComposeTransform(target.Position, TurnOf(target), glm::vec3(1.0f));
				if (!target.Entity.IsValid())
				{
					return local;
				}
				const Entity entity = m_World.TryGetEntity(target.Entity);
				if (!entity)
				{
					// One that was there and went away is what play does (as with the joints of physics, D-113).
					if (!m_Animation.TargetSeen(character.Id, target.Entity))
					{
						Report(
							character.Owner,
							std::format(
								"its {} has a target entity {} that is not there", component,
								target.Entity.ToString()));
					}
					return std::nullopt;
				}
				m_Animation.SeeTarget(character.Id, target.Entity);
				if (!m_World.IsActive(entity))
				{
					return std::nullopt;
				}
				const glm::mat4 place = WorldOf(entity) * local;
				if (!IsFinite(glm::vec3(place[3])))
				{
					Report(character.Owner, std::format("its {} has a target that is not finite", component));
					return std::nullopt;
				}
				return place;
			}

			// Finds the joints from `from` down to `to` for m_Path; false when `from` is not above `to`.
			[[nodiscard]] bool FindPath(const Character& character, uint32_t from, uint32_t to)
			{
				const std::vector<SkeletonJoint>& joints = character.Pose->GetSkin().GetJoints();
				m_Path.Joints.clear();
				int32_t joint = static_cast<int32_t>(to);
				for (; joint >= 0 && static_cast<uint32_t>(joint) != from; joint = joints[joint].Parent)
				{
					m_Path.Joints.push_back(static_cast<uint32_t>(joint));
				}
				m_Path.Joints.push_back(from);
				std::ranges::reverse(m_Path.Joints);
				return joint >= 0;
			}

			// The place of a joint in m_Path.
			[[nodiscard]] std::optional<size_t> FindInPath(uint32_t joint) const
			{
				const auto found = std::ranges::find(m_Path.Joints, joint);
				return found != m_Path.Joints.end() ? std::optional(static_cast<size_t>(found - m_Path.Joints.begin()))
													: std::nullopt;
			}

			// Reads what the solvers need of the joints found by FindPath.
			void ReadPath(const Character& character)
			{
				LivePose& pose = *character.Pose;
				const Skeleton& skeleton = pose.GetSkin();
				const int32_t parent = skeleton.GetJoints()[m_Path.Joints.front()].Parent;
				m_Path.Chain.Base = parent >= 0 ? pose.GetModel(static_cast<uint32_t>(parent)) : glm::mat4(1.0f);
				m_Path.Rest.Base = m_Path.Chain.Base;
				m_Path.Chain.Joints.clear();
				m_Path.Rest.Joints.clear();
				for (const uint32_t joint : m_Path.Joints)
				{
					m_Path.Chain.Joints.push_back(pose.GetLocal(joint));
					m_Path.Rest.Joints.push_back(skeleton.GetRestPose()[joint]);
				}
				m_Original = m_Path.Chain.Joints;
			}

			void WritePath(const Character& character)
			{
				character.Pose->SetRotations(m_Path.Joints, m_Path.Chain.Joints);
			}

			// Where the character is; its own IK does not move it.
			[[nodiscard]] const Place& PlaceOf(const Character& character)
			{
				if (!m_Place)
				{
					m_Place.emplace().World = WorldOf(character.Owner);
					if (IsInvertible(m_Place->World))
					{
						m_Place->IntoModel = glm::inverse(m_Place->World);
					}
				}
				return *m_Place;
			}

			void Aim(const Character& character, const LookAtAim& aim)
			{
				if (aim.Joints.empty())
				{
					return; // not filled in yet
				}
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
				const bool inLine = FindPath(character, shares.begin()->first, tip)
					&& std::ranges::all_of(
										shares, [&](const auto& share) { return FindInPath(share.first).has_value(); });
				if (!inLine)
				{
					Report(
						character.Owner,
						std::format(
							"its LookAt has joints that are not above its joint '{}'",
							character.Pose->GetSkin().GetJoints()[tip].Name));
					return;
				}
				const std::optional<glm::mat4> target = Evaluate(character, "LookAt", aim.Target);
				const float weight = std::clamp(aim.Weight, 0.0f, 1.0f);
				if (!target || weight <= 0.0f || !PlaceOf(character).IntoModel)
				{
					return;
				}
				LookAtGoal goal;
				goal.Target = glm::vec3(*PlaceOf(character).IntoModel * (*target)[3]);
				goal.Forward = aim.Forward;
				goal.Up = aim.Up;
				goal.MaxAngle = aim.MaxAngle * Radians;
				for (const uint32_t joint : m_Path.Joints)
				{
					const auto share = shares.find(joint);
					goal.Shares.push_back(share != shares.end() ? share->second : 0.0f);
				}
				ReadPath(character);
				if (SolveLookAt(m_Path.Chain, goal))
				{
					BlendRotations(m_Path.Chain.Joints, m_Original, weight);
					WritePath(character);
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
				if (*root == *tip || !FindPath(character, *root, *tip))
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
					const std::optional<size_t> found = FindInPath(*joint);
					if (!found || *joint == *tip)
					{
						Report(
							character.Owner,
							std::format("its ChainIK limits '{}', which the chain does not turn", limit.Joint));
						return;
					}
					finite = finite && std::isfinite(limit.ConeAngle) && IsFinite(limit.HingeAxis)
						&& std::isfinite(limit.MinAngle) && std::isfinite(limit.MaxAngle);
					IKJointLimit& added = goal.Limits.emplace_back();
					added.Joint = *found;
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
				const float weight = std::clamp(chain.Weight, 0.0f, 1.0f);
				if (!target || weight <= 0.0f || !PlaceOf(character).IntoModel)
				{
					return;
				}
				goal.Target = glm::vec3(*PlaceOf(character).IntoModel * (*target)[3]);
				ReadPath(character);
				if (SolveChainIK(m_Path.Chain, m_Path.Rest, goal))
				{
					BlendRotations(m_Path.Chain.Joints, m_Original, weight);
					WritePath(character);
				}
				else
				{
					Report(
						character.Owner,
						std::format("its ChainIK from '{}' to '{}' has no length", chain.Root, chain.Tip));
				}
			}

			void Bend(const Character& character, const IKLimb& limb, size_t index)
			{
				if (limb.End.empty() && !limb.Target.Entity.IsValid())
				{
					return; // not filled in yet
				}
				const std::vector<SkeletonJoint>& joints = character.Pose->GetSkin().GetJoints();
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
				const std::optional<size_t> middle = FindPath(character, *root, *end) ? FindInPath(*mid) : std::nullopt;
				if (!middle || *mid == *root || *mid == *end)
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
				if (limb.FromPose && limb.Target.Entity.IsValid())
				{
					Report(character.Owner, "its TwoBoneIK has a limb with FromPose and a target entity: either or");
					return;
				}
				std::optional<glm::mat4> target;
				if (!limb.FromPose)
				{
					target = Evaluate(character, "TwoBoneIK", limb.Target);
				}
				else if (RequireFinite(character, "TwoBoneIK", limb.Target))
				{
					target = PlaceOf(character).World * character.Kept[index];
				}
				const std::optional<glm::mat4> pole =
					limb.UsePole ? Evaluate(character, "TwoBoneIK", limb.Pole) : std::nullopt;
				const float weight = std::clamp(limb.Weight, 0.0f, 1.0f);
				if (!target || weight <= 0.0f || !PlaceOf(character).IntoModel)
				{
					return;
				}
				const Place& place = PlaceOf(character);
				TwoBoneGoal goal;
				goal.Mid = *middle;
				goal.Target = limb.FromPose
					? glm::vec3(character.Kept[index][3]) + glm::mat3(*place.IntoModel) * limb.Target.Position
					: glm::vec3(*place.IntoModel * (*target)[3]);
				goal.Softness = limb.Softness;
				if (pole)
				{
					goal.Pole = glm::vec3(*place.IntoModel * (*pole)[3]);
				}
				// A limb that holds on to a place it has not been moved from stays as it is, bit for bit.
				const bool still = limb.FromPose && limb.Target.Position == glm::vec3(0.0f) && !pole
					&& limb.Softness <= 0.0f && character.Pose->GetModel(*end) == character.Kept[index];
				ReadPath(character);
				IKChain& chain = m_Path.Chain;
				if (!still)
				{
					if (!SolveTwoBoneIK(chain, m_Path.Rest, goal))
					{
						Report(
							character.Owner,
							std::format("its TwoBoneIK has a bone of no length above '{}'", joints[*end].Name));
						return;
					}
					BlendRotations(chain.Joints, m_Original, weight);
				}
				const glm::quat turn = limb.FromPose ? TurnOf(limb.Target) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
				const float turned = weight * std::clamp(limb.RotationWeight, 0.0f, 1.0f);
				const bool turns = turned > 0.0f && !(still && turn == glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
				glm::vec3 translation(0.0f);
				glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
				glm::vec3 scale(1.0f);
				if (turns && DecomposeTransform(*target, translation, rotation, scale))
				{
					const size_t last = chain.Joints.size() - 1;
					const glm::quat kept = chain.Joints[last].Rotation;
					rotation = limb.FromPose ? DMath::Normalize(turn * rotation) : rotation;
					SetJointWorldRotation(chain, last, glm::mat3(place.World), rotation);
					glm::quat& wanted = chain.Joints[last].Rotation;
					if (turned < 1.0f)
					{
						wanted = DMath::Slerp(kept, wanted, turned);
					}
				}
				WritePath(character);
			}

			World& m_World;
			AnimationWorld& m_Animation;
			std::map<UUID, std::optional<LivePose>> m_Poses; // of the animators looked at so far
			std::vector<Character> m_Characters;             // by UUID
			std::optional<Place> m_Place;                    // of the character being solved, once it is needed
			// Used again and again to save allocations.
			std::vector<Step> m_Steps;
			Path m_Path;
			std::vector<JointPose> m_Original; // of m_Path, before solving
		};
	}

	void CorrectPoses(World& world, AnimationWorld& animation, bool offsets)
	{
		Pass(world, animation).Run(offsets);
	}
}
