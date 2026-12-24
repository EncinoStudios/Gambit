#include "gbpch.h"

#include "Gambit/Animation/IK.h"

#include "Gambit/Math/DMath.h"

#include <algorithm>
#include <cmath>

// Everything is computed in double: a target within 1e-4 must be met also on long limbs far from the origin.

namespace Gambit
{
	namespace
	{
		constexpr double Tiny = 1e-12;
		constexpr double Pi = 3.14159265358979323846;
		// How much a second opinion counts where the first has next to nothing to say (a straight limb, a pole on the
		// line): it decides only there, and the result changes without a jump on the way.
		constexpr double FallbackShare = 1e-3;
		// The share of its full length from which a FABRIK chain starts out straightened.
		constexpr double StretchFrom = 0.9;

		bool IsFinite(const glm::dvec3& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		}

		// v scaled to unit length, or `fallback` when it has none.
		glm::dvec3 Unit(const glm::dvec3& v, const glm::dvec3& fallback = glm::dvec3(0.0))
		{
			const double length = glm::length(v);
			return length > Tiny && std::isfinite(length) ? v / length : fallback;
		}

		// A unit vector at right angles to the unit vector v, chosen from v alone.
		glm::dvec3 Perpendicular(const glm::dvec3& v)
		{
			const glm::dvec3 a = glm::abs(v);
			const glm::dvec3 axis = a.x <= a.y && a.x <= a.z ? glm::dvec3(1.0, 0.0, 0.0)
				: a.y <= a.z                                 ? glm::dvec3(0.0, 1.0, 0.0)
															 : glm::dvec3(0.0, 0.0, 1.0);
			return Unit(glm::cross(v, axis), glm::dvec3(1.0, 0.0, 0.0));
		}

		// The part of v at right angles to the unit vector n.
		glm::dvec3 Reject(const glm::dvec3& v, const glm::dvec3& n)
		{
			return v - n * glm::dot(v, n);
		}

		glm::dquat AxisAngle(const glm::dvec3& unitAxis, double angle)
		{
			const double s = DMath::Sin(angle * 0.5);
			return { DMath::Cos(angle * 0.5), unitAxis.x * s, unitAxis.y * s, unitAxis.z * s };
		}

		// The shortest rotation from the unit vector a to the unit vector b; opposite ones turn about `axis`.
		glm::dquat Arc(const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& axis)
		{
			const double cosine = glm::dot(a, b);
			if (cosine < -1.0 + 1e-10)
			{
				const glm::dvec3 about = Unit(Reject(axis, a), Perpendicular(a));
				return { 0.0, about.x, about.y, about.z };
			}
			const glm::dvec3 v = glm::cross(a, b);
			return glm::normalize(glm::dquat(1.0 + cosine, v.x, v.y, v.z));
		}

		// `fraction` of the rotation q, along its shorter way.
		glm::dquat Part(const glm::dquat& q, double fraction)
		{
			const double sign = q.w < 0.0 ? -1.0 : 1.0;
			const glm::dvec3 v = glm::dvec3(q.x, q.y, q.z) * sign;
			const double length = glm::length(v);
			if (length < Tiny)
			{
				return { 1.0, 0.0, 0.0, 0.0 };
			}
			const double angle = 2.0 * DMath::Atan2(length, q.w * sign);
			return AxisAngle(v / length, angle * fraction);
		}

		// The orthonormal basis of a (first axis) and b; false when they span no plane.
		bool Frame(const glm::dvec3& a, const glm::dvec3& b, glm::dmat3& frame)
		{
			const glm::dvec3 x = Unit(a);
			const glm::dvec3 y = Unit(Reject(b, x));
			if (glm::dot(x, x) == 0.0 || glm::dot(y, y) == 0.0)
			{
				return false;
			}
			frame = glm::dmat3(x, y, glm::cross(x, y));
			return true;
		}

		glm::dquat ToDouble(const glm::quat& q)
		{
			return glm::normalize(glm::dquat(q.w, q.x, q.y, q.z));
		}

		glm::quat ToFloat(const glm::dquat& q)
		{
			const glm::dquat n = glm::normalize(q);
			return { static_cast<float>(n.w), static_cast<float>(n.x), static_cast<float>(n.y),
				     static_cast<float>(n.z) };
		}

		glm::dmat4 Local(const JointPose& joint, const glm::dquat& rotation)
		{
			const glm::dmat3 axes = glm::mat3_cast(rotation);
			const glm::dvec3 scale(joint.Scale);
			return { glm::dvec4(axes[0] * scale.x, 0.0), glm::dvec4(axes[1] * scale.y, 0.0),
				     glm::dvec4(axes[2] * scale.z, 0.0), glm::dvec4(glm::dvec3(joint.Translation), 1.0) };
		}

		// A chain while it is solved: rotations in double, matrices kept up to date.
		class Solver
		{
		public:
			explicit Solver(const IKChain& chain)
				: m_Chain(chain), m_Base(chain.Base), m_Joints(chain.Joints.size())
			{
				for (size_t joint = 0; joint < m_Joints.size(); ++joint)
				{
					m_Joints[joint].Rotation = ToDouble(chain.Joints[joint].Rotation);
				}
				Update(0);
			}

			[[nodiscard]] size_t GetCount() const { return m_Joints.size(); }
			[[nodiscard]] const glm::dquat& GetRotation(size_t joint) const { return m_Joints[joint].Rotation; }
			[[nodiscard]] glm::dvec3 GetPosition(size_t joint) const { return glm::dvec3(m_Joints[joint].Matrix[3]); }
			// The linear part of the matrix of the joint.
			[[nodiscard]] glm::dmat3 GetAxes(size_t joint) const { return glm::dmat3(m_Joints[joint].Matrix); }
			[[nodiscard]] glm::dmat3 GetParentAxes(size_t joint) const
			{
				return glm::dmat3(joint == 0 ? m_Base : m_Joints[joint - 1].Matrix);
			}

			// The matrix that brings directions of the model into the parent space of the joint; false when the parent
			// has no size.
			[[nodiscard]] bool GetParentInverse(size_t joint, glm::dmat3& inverse) const
			{
				const glm::dmat3 axes = GetParentAxes(joint);
				const double determinant = glm::determinant(axes);
				if (!(std::abs(determinant) > 1e-18) || !std::isfinite(determinant))
				{
					return false;
				}
				inverse = glm::inverse(axes);
				return true;
			}

			// The normal of a plane of the model in the parent space of the joint, so that turning the joint about it
			// moves things in that plane also when the parent is scaled unevenly.
			[[nodiscard]] glm::dvec3 NormalToParent(size_t joint, const glm::dvec3& normal) const
			{
				const glm::dmat3 axes = GetParentAxes(joint);
				return Unit(glm::transpose(axes) * normal) * (glm::determinant(axes) < 0.0 ? -1.0 : 1.0);
			}

			void SetRotation(size_t joint, const glm::dquat& rotation)
			{
				m_Joints[joint].Rotation = glm::normalize(rotation);
				m_Joints[joint].Changed = true;
				Update(joint);
			}

			// Turns the joint so that the model direction `from` (of something below it) becomes parallel to `to`.
			void Aim(size_t joint, const glm::dvec3& from, const glm::dvec3& to, const glm::dvec3& axis)
			{
				glm::dmat3 inverse(1.0);
				if (!GetParentInverse(joint, inverse))
				{
					return;
				}
				const glm::dvec3 a = Unit(inverse * from);
				const glm::dvec3 b = Unit(inverse * to);
				if (glm::dot(a, a) == 0.0 || glm::dot(b, b) == 0.0)
				{
					return;
				}
				SetRotation(joint, Arc(a, b, NormalToParent(joint, axis)) * m_Joints[joint].Rotation);
			}

			// Turns the joint so that the model directions `first` and (as far as the parent's scale allows) `second`
			// become `toFirst` and `toSecond`.
			void Align(
				size_t joint, const glm::dvec3& first, const glm::dvec3& second, const glm::dvec3& toFirst,
				const glm::dvec3& toSecond)
			{
				glm::dmat3 inverse(1.0);
				glm::dmat3 from(1.0);
				glm::dmat3 to(1.0);
				if (GetParentInverse(joint, inverse) && Frame(inverse * first, inverse * second, from)
				    && Frame(inverse * toFirst, inverse * toSecond, to))
				{
					SetRotation(joint, glm::quat_cast(to * glm::transpose(from)) * m_Joints[joint].Rotation);
				}
			}

			// Writes the rotations that were changed.
			void Store(IKChain& chain) const
			{
				for (size_t joint = 0; joint < m_Joints.size(); ++joint)
				{
					if (m_Joints[joint].Changed)
					{
						chain.Joints[joint].Rotation = ToFloat(m_Joints[joint].Rotation);
					}
				}
			}

		private:
			void Update(size_t first)
			{
				for (size_t joint = first; joint < m_Joints.size(); ++joint)
				{
					m_Joints[joint].Matrix = (joint == 0 ? m_Base : m_Joints[joint - 1].Matrix)
						* Local(m_Chain.Joints[joint], m_Joints[joint].Rotation);
				}
			}

			struct Joint
			{
				glm::dquat Rotation{ 1.0, 0.0, 0.0, 0.0 };
				glm::dmat4 Matrix{ 1.0 };
				bool Changed = false;
			};

			const IKChain& m_Chain;
			glm::dmat4 m_Base;
			std::vector<Joint> m_Joints;
		};

		// The chain without what is above its first joint, and the matrix that brings a model point into that space.
		// Turning joints of the chain changes no length there, whatever the scales above it. False when the parent of
		// the first joint has no size.
		bool Detach(const IKChain& chain, IKChain& detached, glm::dmat4& inverse)
		{
			const glm::dmat4 base(chain.Base);
			const double determinant = glm::determinant(glm::dmat3(base));
			if (!(std::abs(determinant) > 1e-18) || !std::isfinite(determinant))
			{
				return false;
			}
			inverse = glm::inverse(base);
			detached.Base = glm::mat4(1.0f);
			detached.Joints = chain.Joints;
			return true;
		}

		// The direction that the lower bone of a limb takes, for the end to be at `distance` from the first joint:
		// how much of it goes along `bone`, the direction of the upper one, which is `upper` long, and how much along
		// `aside`, which is at right angles to that. `lower` is the length of the lower bone in the parent space of
		// the middle joint, where turning it keeps it; `inverse` leads there. A distance out of reach gives the
		// direction that comes closest.
		glm::dvec2 FindBend(
			const glm::dvec3& bone, const glm::dvec3& aside, const glm::dmat3& inverse, double upper, double lower,
			double distance)
		{
			const glm::dvec3 along = inverse * bone;
			const glm::dvec3 across = inverse * aside;
			const double size = glm::dot(along, along);
			// Scales that keep circles in this plane keep the length of the lower bone: a triangle of known sides.
			if (std::abs(glm::dot(across, across) - size) <= 1e-6 * size
			    && std::abs(glm::dot(along, across)) <= 1e-6 * size)
			{
				const double length = lower / std::sqrt(size);
				const double cosine = std::clamp(
					(distance * distance - upper * upper - length * length) / (2.0 * upper * length), -1.0, 1.0);
				return { cosine, std::sqrt(1.0 - cosine * cosine) };
			}

			// Others make the end run along an ellipse, which is the same after half a turn: it is furthest from the
			// first joint somewhere within a quarter turn of straight on, and nearest to it within one of folded back.
			// These two angles do not depend on the distance asked for, so the one found between them does not jump.
			const auto reached = [&](double angle) {
				const double cosine = DMath::Cos(angle);
				const double length = lower / glm::length(along * cosine + across * DMath::Sin(angle));
				return std::sqrt(std::max(0.0, upper * upper + length * length + 2.0 * upper * length * cosine));
			};
			// The angle in the half turn from `start` where the distance times `sign` is greatest: the best of a few,
			// then between its neighbours.
			const auto extreme = [&](double start, double sign) {
				constexpr int Steps = 32;
				const auto value = [&](double angle) { return sign * reached(angle); };
				double best = start;
				for (int step = 1; step <= Steps; ++step)
				{
					const double angle = start + step * Pi / Steps;
					best = value(angle) > value(best) ? angle : best;
				}
				double low = std::max(best - Pi / Steps, start);
				double high = std::min(best + Pi / Steps, start + Pi);
				for (int step = 0; step < 40; ++step)
				{
					const double third = (high - low) / 3.0;
					if (value(low + third) >= value(high - third))
					{
						high -= third;
					}
					else
					{
						low += third;
					}
				}
				return 0.5 * (low + high);
			};
			double far = extreme(-0.5 * Pi, 1.0);
			double near = extreme(0.5 * Pi, -1.0);
			for (int halving = 0; halving < 48; ++halving)
			{
				const double middle = 0.5 * (far + near);
				(reached(middle) >= distance ? far : near) = middle;
			}
			return { DMath::Cos(0.5 * (far + near)), DMath::Sin(0.5 * (far + near)) };
		}

		// The side the middle joint bends to in the rest pose, in the space of the first joint; zero when straight.
		glm::dvec3 RestBend(const IKChain& rest, size_t mid)
		{
			const Solver pose(rest);
			const glm::dvec3 root = pose.GetPosition(0);
			const glm::dvec3 bone = pose.GetPosition(mid) - root;
			const glm::dvec3 chord = Unit(pose.GetPosition(pose.GetCount() - 1) - root, Unit(bone));
			const glm::dvec3 bend = Reject(bone, chord);
			const double determinant = glm::determinant(pose.GetAxes(0));
			if (glm::length(bend) < 1e-6 * glm::length(bone) || !(std::abs(determinant) > 1e-18))
			{
				return glm::dvec3(0.0);
			}
			return Unit(glm::inverse(pose.GetAxes(0)) * bend);
		}

		// The angle about `axis` (unit) of the part of q that turns about it, in (-pi, pi].
		double TwistAngle(const glm::dquat& q, const glm::dvec3& axis)
		{
			const double sine = q.x * axis.x + q.y * axis.y + q.z * axis.z;
			const double sign = q.w < 0.0 ? -1.0 : 1.0;
			if (std::abs(sine) < Tiny && std::abs(q.w) < Tiny)
			{
				return 0.0;
			}
			return 2.0 * DMath::Atan2(sine * sign, q.w * sign);
		}

		// `angle` if it lies in the range, else the end of the range that is nearer on the circle.
		double ClampAngle(double angle, double min, double max)
		{
			if (angle >= min && angle <= max)
			{
				return angle;
			}
			const auto apart = [angle](double end) {
				const double difference = std::abs(DMath::Fmod(angle - end, 2.0 * Pi));
				return std::min(difference, 2.0 * Pi - difference);
			};
			return apart(min) <= apart(max) ? min : max;
		}

		// `direction` turned back until it is within `angle` of `center` (both unit).
		glm::dvec3 ClampToCone(const glm::dvec3& direction, const glm::dvec3& center, double angle)
		{
			const double cosine = std::clamp(glm::dot(direction, center), -1.0, 1.0);
			if (DMath::Acos(cosine) <= angle)
			{
				return direction;
			}
			const glm::dvec3 axis = Unit(glm::cross(center, direction), Perpendicular(center));
			return AxisAngle(axis, angle) * center;
		}

		// Where a look-at looks when its target is in `direction` and it may turn by `maximum` from `ahead` (all unit):
		// there, or as far towards it as it may. Behind, halfway from the limit to straight back, the turn begins to
		// go back, down to none at all: a target that passes behind would else throw it from one side to the other.
		glm::dvec3 ClampGaze(const glm::dvec3& direction, const glm::dvec3& ahead, double maximum)
		{
			const double angle = DMath::Acos(std::clamp(glm::dot(direction, ahead), -1.0, 1.0));
			if (angle <= maximum)
			{
				return direction;
			}
			const double left = std::min(2.0 * (Pi - angle) / (Pi - maximum), 1.0);
			return ClampToCone(direction, ahead, maximum * left * left * (3.0 - 2.0 * left));
		}

		// Turns joint `index` of a FABRIK chain so that the model vector `moving` (of something below it) points
		// along `wanted`, as far as its limit allows; a `moving` of length 0 only brings the joint within the limit.
		void AimLimited(
			Solver& solver, const IKChain& chain, const IKChain& rest, size_t index, const IKJointLimit* limit,
			const glm::dvec3& moving, const glm::dvec3& wanted)
		{
			if (limit == nullptr)
			{
				solver.Aim(index, moving, wanted, glm::dvec3(0.0));
				return;
			}
			glm::dmat3 inverse(1.0);
			if (!solver.GetParentInverse(index, inverse))
			{
				return;
			}
			const glm::dquat resting = ToDouble(rest.Joints[index].Rotation);
			const glm::dquat current = solver.GetRotation(index);
			const glm::dvec3 from = Unit(inverse * moving);
			const glm::dvec3 to = Unit(inverse * wanted);
			const bool aiming = glm::dot(from, from) > 0.0 && glm::dot(to, to) > 0.0;
			if (limit->HingeAxis)
			{
				const glm::dvec3 axis = Unit(glm::dvec3(*limit->HingeAxis));
				if (glm::dot(axis, axis) == 0.0)
				{
					return;
				}
				double angle = TwistAngle(glm::conjugate(resting) * current, axis);
				const glm::dvec3 flat = Reject(glm::conjugate(resting) * from, axis);
				const glm::dvec3 target = Reject(glm::conjugate(resting) * to, axis);
				// What lies along the axis says nothing about the angle: it stays.
				if (aiming && glm::length(flat) > 1e-6 && glm::length(target) > 1e-6)
				{
					angle += DMath::Atan2(glm::dot(glm::cross(flat, target), axis), glm::dot(flat, target));
					angle = DMath::Fmod(angle, 2.0 * Pi);
					angle -= angle > Pi ? 2.0 * Pi : angle < -Pi ? -2.0 * Pi : 0.0;
				}
				angle = ClampAngle(angle, limit->MinAngle, std::max(limit->MinAngle, limit->MaxAngle));
				solver.SetRotation(index, resting * AxisAngle(axis, angle));
				return;
			}
			glm::dquat rotation = aiming ? Arc(from, to, glm::dvec3(0.0)) * current : current;
			const glm::dvec3 bone =
				Unit(glm::dvec3(chain.Joints[index].Scale) * glm::dvec3(chain.Joints[index + 1].Translation));
			if (limit->Cone && glm::dot(bone, bone) > 0.0)
			{
				const glm::dvec3 direction = rotation * bone;
				const glm::dvec3 kept = ClampToCone(direction, resting * bone, std::max(0.0f, *limit->Cone));
				rotation = Arc(direction, kept, glm::dvec3(0.0)) * rotation;
			}
			solver.SetRotation(index, rotation);
		}
	}

	std::vector<glm::mat4> ComputeChainMatrices(const IKChain& chain)
	{
		std::vector<glm::mat4> matrices(chain.Joints.size());
		for (size_t joint = 0; joint < matrices.size(); ++joint)
		{
			matrices[joint] = (joint == 0 ? chain.Base : matrices[joint - 1]) * chain.Joints[joint].GetMatrix();
		}
		return matrices;
	}

	bool SolveTwoBoneIK(IKChain& chain, const IKChain& rest, const TwoBoneGoal& goal)
	{
		const size_t count = chain.Joints.size();
		const size_t mid = goal.Mid;
		const glm::dvec3 target(goal.Target);
		if (mid == 0 || mid + 1 >= count || rest.Joints.size() != count || !IsFinite(target))
		{
			return false;
		}
		IKChain limb;
		glm::dmat4 inverse(1.0);
		if (!Detach(chain, limb, inverse))
		{
			return false;
		}
		const glm::dvec3 goalPoint(inverse * glm::dvec4(target, 1.0));
		Solver solver(limb);
		const size_t end = count - 1;
		const glm::dvec3 a = solver.GetPosition(0);
		const glm::dvec3 b = solver.GetPosition(mid);
		const glm::dvec3 c = solver.GetPosition(end);
		const double upper = glm::length(b - a);
		const double lower = glm::length(c - b);
		const double full = upper + lower;
		if (!(upper > 1e-9 && lower > 1e-9) || !std::isfinite(full))
		{
			return false;
		}

		const glm::dvec3 toTarget = goalPoint - a;
		double distance = glm::length(toTarget);
		const glm::dvec3 bone = (b - a) / upper;
		const glm::dvec3 chord = Unit(c - a, bone);
		const glm::dvec3 reach = Unit(toTarget, chord);
		// A NaN is no softness.
		const double softness = goal.Softness > 0.0f ? std::min(static_cast<double>(goal.Softness), 1.0) * full : 0.0;
		if (softness > 0.0 && distance > full - softness)
		{
			distance = full - softness + softness * (1.0 - DMath::Exp(-(distance - (full - softness)) / softness));
		}

		// The side the middle joint bends to now.
		const glm::dvec3 rested = Unit(Reject(solver.GetAxes(0) * RestBend(rest, mid), chord));
		const glm::dvec3 side = Unit(Reject(b - a, chord) / upper + rested * FallbackShare, Perpendicular(chord));
		// And the side it shall bend to: the same, carried along to the new direction, or the pole's.
		glm::dvec3 wanted = Arc(chord, reach, glm::cross(chord, side)) * side;
		wanted = Unit(Reject(wanted, reach), Perpendicular(reach));
		if (goal.Pole && IsFinite(glm::dvec3(*goal.Pole)))
		{
			const glm::dvec3 pole = glm::dvec3(inverse * glm::dvec4(glm::dvec3(*goal.Pole), 1.0)) - a;
			const double length = glm::length(pole);
			if (length > Tiny)
			{
				wanted = Unit(Reject(pole, reach) / length + wanted * FallbackShare, wanted);
			}
		}

		// First the middle joint turns the lower bone, in the plane of the bend, until the end is at the distance ...
		glm::dmat3 above(1.0);
		if (!solver.GetParentInverse(mid, above))
		{
			return false;
		}
		const glm::dvec3 outwards = Unit(Reject(side, bone), Perpendicular(bone));
		const glm::dvec2 bend = FindBend(bone, -outwards, above, upper, glm::length(above * (c - b)), distance);
		const glm::dvec3 normal = glm::cross(outwards, bone);
		solver.Aim(mid, c - b, bone * bend.x - outwards * bend.y, normal);

		// ... then the first joint turns the bent limb, as a whole, to the target. The middle joint is on this side of
		// the chord also where the limb is straight or folded flat and shows none.
		const glm::dvec3 bentChord = Unit(solver.GetPosition(end) - a, bone);
		const glm::dvec3 bentSide = glm::cross(bentChord, normal);
		solver.Align(0, bentChord, bentSide, reach, wanted);
		solver.Store(chain);
		return true;
	}

	bool SolveChainIK(IKChain& chain, const IKChain& rest, const ChainGoal& goal)
	{
		const size_t count = chain.Joints.size();
		if (count < 2 || rest.Joints.size() != count || !IsFinite(glm::dvec3(goal.Target)))
		{
			return false;
		}
		IKChain detached;
		glm::dmat4 inverse(1.0);
		if (!Detach(chain, detached, inverse))
		{
			return false;
		}
		const glm::dmat3 above(chain.Base);
		Solver solver(detached);
		const size_t end = count - 1;
		std::vector<double> lengths(end);
		double total = 0.0;
		for (size_t index = 0; index < end; ++index)
		{
			lengths[index] = glm::length(solver.GetPosition(index + 1) - solver.GetPosition(index));
			total += lengths[index];
		}
		if (!(total > 1e-9) || !std::isfinite(total))
		{
			return false;
		}

		std::vector<const IKJointLimit*> limits(end, nullptr);
		for (const IKJointLimit& limit : goal.Limits)
		{
			if (limit.Joint < end)
			{
				limits[limit.Joint] = &limit;
			}
		}
		for (size_t index = 0; index < end; ++index)
		{
			if (limits[index] != nullptr)
			{
				AimLimited(solver, detached, rest, index, limits[index], glm::dvec3(0.0), glm::dvec3(0.0));
			}
		}

		const double tolerance = goal.Tolerance > 0.0f ? goal.Tolerance : 0.0;
		const int iterations = std::clamp(goal.Iterations, 0, 1000);
		const bool limited = !goal.Limits.empty();
		const glm::dvec3 root = solver.GetPosition(0);
		const glm::dvec3 target(inverse * glm::dvec4(glm::dvec3(goal.Target), 1.0));
		const double distance = glm::length(target - root);
		const glm::dvec3 line = Unit(target - root, glm::dvec3(0.0, 1.0, 0.0));
		// How far the last joint is from the target, in the model.
		const auto miss = [&] { return glm::length(above * (solver.GetPosition(end) - target)); };

		// Near its full length a free chain starts out the straighter the nearer it is: the passes below would come to
		// a straight chain only after very many rounds, and it would snap straight where the target goes out of reach.
		const double stretch = std::clamp((distance / total - StretchFrom) / (1.0 - StretchFrom), 0.0, 1.0);
		if (!limited && stretch > 0.0 && iterations > 0)
		{
			const double share = stretch * stretch * (3.0 - 2.0 * stretch);
			std::vector<glm::dvec3> bones(end);
			for (size_t index = 0; index < end; ++index)
			{
				bones[index] = Unit(solver.GetPosition(index + 1) - solver.GetPosition(index));
			}
			for (size_t index = 0; index < end; ++index)
			{
				solver.Aim(
					index, solver.GetPosition(index + 1) - solver.GetPosition(index),
					bones[index] * (1.0 - share) + line * share, glm::dvec3(0.0));
			}
			if (stretch == 1.0)
			{
				solver.Store(chain);
				return true;
			}
		}
		// A chain that lies on the line to a target it could fold towards would only ever slide along it: it is bent a
		// little first.
		bool onLine = distance < total - 1e-6 * total && miss() > tolerance;
		for (size_t index = 1; index <= end && onLine; ++index)
		{
			onLine = glm::length(Reject(solver.GetPosition(index) - root, line)) < 1e-4 * total;
		}
		for (size_t index = 1; index < end && onLine; ++index)
		{
			const glm::dvec3 bone = solver.GetPosition(index + 1) - solver.GetPosition(index);
			const IKJointLimit* limit = limits[index];
			const glm::dvec3 aside = Perpendicular(line);
			const glm::dvec3 bent = AxisAngle(Unit(glm::cross(line, aside)), 0.1) * bone;
			if (limit != nullptr && limit->HingeAxis)
			{
				const glm::dvec3 axis = Unit(glm::dvec3(*limit->HingeAxis));
				const double angle =
					TwistAngle(glm::conjugate(ToDouble(rest.Joints[index].Rotation)) * solver.GetRotation(index), axis);
				// Towards whichever end of the hinge has room.
				const double step = angle + 0.1 <= limit->MaxAngle ? 0.1 : -0.1;
				solver.SetRotation(index, solver.GetRotation(index) * AxisAngle(axis, step));
			}
			else
			{
				AimLimited(solver, detached, rest, index, limit, bone, bent);
			}
		}

		std::vector<glm::dvec3> wanted(count);
		for (int iteration = 0; iteration < iterations; ++iteration)
		{
			if (miss() <= tolerance)
			{
				break;
			}
			if (distance >= total)
			{
				// Out of reach: a straight line towards it.
				wanted[0] = root;
				for (size_t index = 0; index < end; ++index)
				{
					wanted[index + 1] = wanted[index] + line * lengths[index];
				}
			}
			else
			{
				// Backwards: the last joint on the target, every other one at its distance from the next.
				wanted[end] = target;
				for (size_t index = end; index-- > 0;)
				{
					const glm::dvec3 from = solver.GetPosition(index) - wanted[index + 1];
					wanted[index] = wanted[index + 1] + Unit(from, -line) * lengths[index];
				}
			}
			// Forwards: from the first joint, by turning the joints.
			for (size_t index = 0; index < end; ++index)
			{
				AimLimited(
					solver, detached, rest, index, limits[index],
					solver.GetPosition(index + 1) - solver.GetPosition(index),
					wanted[index + 1] - solver.GetPosition(index));
			}
			// Limits can hold the two passes above in place; turning joint by joint towards the target (CCD) gets
			// past that.
			for (size_t index = end; limited && index-- > 0;)
			{
				AimLimited(
					solver, detached, rest, index, limits[index], solver.GetPosition(end) - solver.GetPosition(index),
					target - solver.GetPosition(index));
			}
		}
		solver.Store(chain);
		return true;
	}

	bool SolveLookAt(IKChain& chain, const LookAtGoal& goal)
	{
		const size_t count = chain.Joints.size();
		const glm::dvec3 target(goal.Target);
		const glm::dvec3 forward = Unit(glm::dvec3(goal.Forward));
		const glm::dvec3 up = Unit(glm::dvec3(goal.Up));
		if (count == 0 || goal.Shares.size() != count || !IsFinite(target) || glm::dot(forward, forward) == 0.0
		    || glm::dot(up, up) == 0.0)
		{
			return false;
		}
		std::vector<double> shares;
		double remaining = 0.0;
		for (const float share : goal.Shares)
		{
			shares.push_back(share > 0.0f && std::isfinite(share) ? share : 0.0);
			remaining += shares.back();
		}
		if (!(remaining > 0.0))
		{
			return false;
		}

		Solver solver(chain);
		const size_t tip = count - 1;
		const glm::dvec3 looking = Unit(solver.GetAxes(tip) * forward);
		const glm::dvec3 upright = Unit(solver.GetAxes(tip) * up);
		const double maximum = std::clamp(static_cast<double>(goal.MaxAngle), 0.0, Pi); // 0 for a NaN, too
		if (glm::dot(looking, looking) == 0.0)
		{
			return false;
		}
		for (size_t joint = 0; joint < count; ++joint)
		{
			if (shares[joint] <= 0.0)
			{
				continue;
			}
			const bool last = shares[joint] >= remaining * (1.0 - 1e-9);
			const double fraction = last ? 1.0 : shares[joint] / remaining;
			remaining -= shares[joint];
			// The joint that completes the turn is not the one that looks: turning it moves the eye, so it aims again.
			const int passes = last && joint != tip ? 8 : 1;
			for (int pass = 0; pass < passes; ++pass)
			{
				const glm::dvec3 toTarget = target - solver.GetPosition(tip);
				if (!(glm::length(toTarget) > 1e-6))
				{
					break;
				}
				const glm::dvec3 direction = ClampGaze(Unit(toTarget), looking, maximum);
				const glm::dvec3 now = Unit(solver.GetAxes(tip) * forward);
				const glm::dvec3 nowUp = solver.GetAxes(tip) * up;
				// The shortest way there, which is no jump from its neighbours; the joint that completes the turn also
				// brings the up right.
				glm::dquat turn = Arc(now, direction, nowUp);
				if (last)
				{
					// The pose's up, or where looking straight along it, the up that the shortest turn would give.
					double along = glm::dot(upright, direction);
					for (int square = 0; square < 6; ++square)
					{
						along *= along;
					}
					const glm::dvec3 newUp = Reject(upright, direction)
						+ Reject(Arc(looking, direction, upright) * upright, direction) * (FallbackShare * along);
					glm::dmat3 from(1.0);
					glm::dmat3 to(1.0);
					if (Frame(now, nowUp, from) && Frame(direction, newUp, to))
					{
						turn = glm::quat_cast(to * glm::transpose(from));
					}
				}
				const glm::dquat part = Part(turn, fraction);
				const glm::dvec3 first = solver.GetAxes(joint) * forward;
				const glm::dvec3 second = solver.GetAxes(joint) * up;
				solver.Align(joint, first, second, part * first, part * second);
			}
			if (last)
			{
				break;
			}
		}
		solver.Store(chain);
		return true;
	}

	void SetJointWorldRotation(IKChain& chain, size_t joint, const glm::mat3& world, const glm::quat& rotation)
	{
		if (joint >= chain.Joints.size())
		{
			return;
		}
		Solver solver(chain);
		const glm::dmat3 parent = glm::dmat3(world) * solver.GetParentAxes(joint);
		const glm::dvec3 scale(chain.Joints[joint].Scale);
		const double determinant = glm::determinant(parent);
		if (!(std::abs(determinant) > 1e-18) || !std::isfinite(determinant) || scale.x == 0.0 || scale.y == 0.0
		    || scale.z == 0.0)
		{
			return;
		}
		// Decomposing puts a mirrored transform's sign on X; the rotation asked for is the one that decomposes so.
		const double mirror = determinant * scale.x * scale.y * scale.z < 0.0 ? -1.0 : 1.0;
		glm::dmat3 axes = glm::inverse(parent) * glm::mat3_cast(ToDouble(rotation));
		axes[0] *= mirror / scale.x;
		axes[1] /= scale.y;
		axes[2] /= scale.z;
		glm::dmat3 frame(1.0);
		if (Frame(axes[0], axes[1], frame))
		{
			solver.SetRotation(joint, glm::quat_cast(frame));
			solver.Store(chain);
		}
	}

	void BlendRotations(std::span<JointPose> solved, std::span<const JointPose> original, float weight)
	{
		if (weight >= 1.0f)
		{
			return;
		}
		for (size_t joint = 0; joint < solved.size() && joint < original.size(); ++joint)
		{
			const glm::quat& from = original[joint].Rotation;
			glm::quat& to = solved[joint].Rotation;
			if (!(weight > 0.0f))
			{
				to = from;
			}
			else if (to != from)
			{
				to = DMath::Slerp(from, to, weight);
			}
		}
	}
}
