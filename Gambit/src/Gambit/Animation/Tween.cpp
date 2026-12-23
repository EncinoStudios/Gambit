#include "gbpch.h"

#include "Gambit/Animation/Tween.h"

#include "Gambit/Animation/AnimationEvents.h"
#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Animation/Easing.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/DMath.h"
#include "Gambit/Reflection/TypeRegistry.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

namespace Gambit
{
	namespace
	{
		// Times are sums of float steps: a hair short of the end is the end.
		constexpr double TimeTolerance = 1e-5;

		std::vector<std::string_view> Split(std::string_view path)
		{
			std::vector<std::string_view> parts;
			for (size_t start = 0; start <= path.size();)
			{
				const size_t dot = std::min(path.find('.', start), path.size());
				parts.push_back(path.substr(start, dot - start));
				start = dot + 1;
			}
			return parts;
		}

		uint32_t WidthOf(FieldType type)
		{
			switch (type)
			{
				case FieldType::Int32:
				case FieldType::UInt32:
				case FieldType::Int64:
				case FieldType::UInt64:
				case FieldType::Float:
				case FieldType::Double:
					return 1;
				case FieldType::Vec2:
					return 2;
				case FieldType::Vec3:
				case FieldType::Color3:
					return 3;
				case FieldType::Vec4:
				case FieldType::Color4:
				case FieldType::Quat:
					return 4;
				default:
					return 0;
			}
		}

		std::optional<size_t> ParseIndex(std::string_view text)
		{
			size_t index = 0;
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), index);
			if (error != std::errc() || end != text.data() + text.size() || index == 0)
			{
				return std::nullopt;
			}
			return index - 1;
		}

		std::optional<int> ParseAxis(std::string_view text, uint32_t width)
		{
			if (text.size() != 1)
			{
				return std::nullopt;
			}
			for (uint32_t axis = 0; axis < width; ++axis)
			{
				if (text[0] == "xyzw"[axis] || text[0] == "rgba"[axis])
				{
					return static_cast<int>(axis);
				}
			}
			return std::nullopt;
		}

		// The numbers of a leaf value, and back.
		template<typename T>
		std::vector<double> ToNumbers(const T& value)
		{
			if constexpr (std::is_arithmetic_v<T>)
			{
				return { static_cast<double>(value) };
			}
			else if constexpr (std::is_same_v<T, glm::quat>)
			{
				return { value.x, value.y, value.z, value.w };
			}
			else
			{
				std::vector<double> numbers;
				for (int axis = 0; axis < value.length(); ++axis)
				{
					numbers.push_back(value[axis]);
				}
				return numbers;
			}
		}

		template<typename T>
		T ToInteger(double number)
		{
			const double rounded = std::round(number);
			if (!(rounded > static_cast<double>(std::numeric_limits<T>::min())))
			{
				return std::numeric_limits<T>::min();
			}
			return rounded >= static_cast<double>(std::numeric_limits<T>::max()) ? std::numeric_limits<T>::max()
																				 : static_cast<T>(rounded);
		}

		// Easings may overshoot beyond what a float can hold.
		float ToFloat(double number)
		{
			constexpr auto Max = static_cast<double>(std::numeric_limits<float>::max());
			return static_cast<float>(std::clamp(number, -Max, Max));
		}

		void FromNumbers(FieldValue& value, std::span<const double> numbers, std::optional<int> axis)
		{
			std::visit(
				[&](auto& stored) {
					using T = std::decay_t<decltype(stored)>;
					if constexpr (std::is_same_v<T, double>)
					{
						stored = numbers[0];
					}
					else if constexpr (std::is_same_v<T, float>)
					{
						stored = ToFloat(numbers[0]);
					}
					else if constexpr (
						std::is_same_v<T, int32_t> || std::is_same_v<T, uint32_t> || std::is_same_v<T, int64_t>
						|| std::is_same_v<T, uint64_t>)
					{
						stored = ToInteger<T>(numbers[0]);
					}
					else if constexpr (std::is_same_v<T, glm::quat>)
					{
						stored = glm::quat(
							static_cast<float>(numbers[3]), static_cast<float>(numbers[0]),
							static_cast<float>(numbers[1]), static_cast<float>(numbers[2]));
					}
					else if constexpr (
						std::is_same_v<T, glm::vec2> || std::is_same_v<T, glm::vec3> || std::is_same_v<T, glm::vec4>)
					{
						if (axis)
						{
							stored[*axis] = ToFloat(numbers[0]);
						}
						else
						{
							for (int i = 0; i < stored.length(); ++i)
							{
								stored[i] = ToFloat(numbers[static_cast<size_t>(i)]);
							}
						}
					}
				},
				value);
		}

		// A place inside a field's value.
		struct Leaf
		{
			FieldValue* Value = nullptr;
			FieldType Type = FieldType::None;
			std::optional<int> Axis;
			FieldValue Element; // a copy of an array element, written back by Store
			std::function<void()> Store;
		};

		// Walks `parts` (from the third on) into `value`, a value of `field`, and calls `visit` with the leaf. The
		// leaf's changes end up in `value`.
		Result<void> Walk(
			FieldValue& value, const FieldInfo& field, FieldType type, std::span<const std::string_view> parts,
			const std::function<void(FieldValue&, FieldType, std::optional<int>)>& visit)
		{
			if (type == FieldType::Array)
			{
				const std::optional<size_t> index = parts.empty() ? std::nullopt : ParseIndex(parts.front());
				if (!index)
				{
					return Error::Format("'{}' is an array: name an element by its number (from 1)", field.Name);
				}
				Result<void> result;
				std::visit(
					[&](auto& elements) {
						using T = std::decay_t<decltype(elements)>;
						if constexpr (Internal::IsStdVector<T>)
						{
							if (*index >= elements.size())
							{
								result = Error::Format(
									"'{}' has {} elements, not {}", field.Name, elements.size(), *index + 1);
								return;
							}
							FieldValue element = typename T::value_type(elements[*index]);
							result = Walk(element, field, field.ElementType, parts.subspan(1), visit);
							if (result)
							{
								elements[*index] = std::get<typename T::value_type>(element);
							}
						}
					},
					value);
				return result;
			}
			if (type == FieldType::Struct)
			{
				const StructInfo& info = *field.Attributes.Struct;
				const std::optional<size_t> index = parts.empty() ? std::nullopt : info.FindFieldIndex(parts.front());
				if (!index)
				{
					return Error::Format("'{}' is a {}: name one of its fields", field.Name, info.GetName());
				}
				const FieldInfo& member = info.GetFields()[*index];
				if (member.HasFlag(FieldFlags::ReadOnly))
				{
					return Error::Format("'{}' is read-only", member.Name);
				}
				return Walk(std::get<StructValue>(value).Values[*index], member, member.Type, parts.subspan(1), visit);
			}
			const uint32_t width = WidthOf(type);
			if (width == 0)
			{
				return Error::Format("'{}' is a {}, which cannot be tweened", field.Name, ToString(type));
			}
			std::optional<int> axis;
			if (!parts.empty())
			{
				const bool vector = width > 1 && type != FieldType::Quat;
				axis = vector && parts.size() == 1 ? ParseAxis(parts.front(), width) : std::nullopt;
				if (!axis)
				{
					return Error::Format("'{}' has no part '{}'", field.Name, parts.front());
				}
			}
			visit(value, type, axis);
			return {};
		}

		struct Resolved
		{
			TweenTarget Target;
			void* Object = nullptr;
			FieldValue Value; // of the whole field
		};

		// Resolves the path and calls `visit` on the leaf within the field's value.
		Result<Resolved> Resolve(
			Entity entity, std::string_view path,
			const std::function<void(FieldValue&, FieldType, std::optional<int>)>& visit)
		{
			const std::vector<std::string_view> parts = Split(path);
			if (!entity || parts.size() < 2)
			{
				return Error::Format("'{}' is not \"Component.Field\"", path);
			}
			Resolved resolved;
			const TypeRegistry& types = entity.GetWorld()->GetTypeRegistry();
			resolved.Target.Component = types.FindComponent(parts[0]);
			if (resolved.Target.Component == nullptr)
			{
				return Error::Format("there is no component '{}'", parts[0]);
			}
			resolved.Object = resolved.Target.Component->GetRaw(entity);
			if (resolved.Object == nullptr)
			{
				return Error::Format(
					"the entity has no component '{}' that can be written", resolved.Target.Component->GetName());
			}
			resolved.Target.Field = resolved.Target.Component->FindField(parts[1]);
			if (resolved.Target.Field == nullptr)
			{
				return Error::Format("'{}' has no field '{}'", parts[0], parts[1]);
			}
			if (resolved.Target.Field->HasFlag(FieldFlags::ReadOnly) || parts[0] == "Tween")
			{
				return Error::Format("'{}' cannot be written", path);
			}
			resolved.Value = resolved.Target.Field->GetValue(resolved.Object);
			Result<void> walked = Walk(
				resolved.Value, *resolved.Target.Field, resolved.Target.Field->Type, std::span(parts).subspan(2),
				[&](FieldValue& value, FieldType type, std::optional<int> axis) {
					resolved.Target.Type = type;
					resolved.Target.Width = axis ? 1 : WidthOf(type);
					visit(value, type, axis);
				});
			if (!walked)
			{
				return Error::Format("'{}': {}", path, walked.GetError().Message);
			}
			return resolved;
		}

		bool AllFinite(const std::vector<double>& numbers)
		{
			return std::ranges::all_of(numbers, [](double number) { return std::isfinite(number); });
		}

		// `t` of the way from one rotation to another along the shorter arc, also beyond the ends.
		std::vector<double> TurnBetween(const std::vector<double>& from, const std::vector<double>& to, double t)
		{
			const auto quat = [](const std::vector<double>& numbers) {
				// In double, where no square of a float is too small or too large.
				double squares = 0.0;
				for (const double number : numbers)
				{
					squares += number * number;
				}
				const double length = squares > 0.0 ? std::sqrt(squares) : 1.0;
				return DMath::Normalize(glm::quat(
					static_cast<float>(numbers[3] / length), static_cast<float>(numbers[0] / length),
					static_cast<float>(numbers[1] / length), static_cast<float>(numbers[2] / length)));
			};
			const glm::quat a = quat(from);
			glm::quat turn = glm::conjugate(a) * quat(to);
			if (turn.w < 0.0f)
			{
				turn = glm::quat(-turn.w, -turn.x, -turn.y, -turn.z);
			}
			const glm::vec3 axis(turn.x, turn.y, turn.z);
			const float sine = std::sqrt(glm::dot(axis, axis));
			glm::quat result = a;
			if (sine > 1e-7f)
			{
				const float angle = 2.0f * DMath::Atan2(sine, turn.w);
				result = DMath::Normalize(a * DMath::AngleAxis(angle * static_cast<float>(t), axis / sine));
			}
			return { result.x, result.y, result.z, result.w };
		}

		std::vector<double> Interpolate(const TweenTrack& track, FieldType type, double eased)
		{
			if (eased == 1.0)
			{
				return track.To;
			}
			if (eased == 0.0)
			{
				return track.From;
			}
			if (type == FieldType::Quat)
			{
				return TurnBetween(track.From, track.To, eased);
			}
			std::vector<double> value(track.To.size());
			for (size_t i = 0; i < value.size(); ++i)
			{
				value[i] = track.From[i] + (track.To[i] - track.From[i]) * eased;
			}
			return value;
		}

		Result<void> CheckTrack(const TweenTrack& track, const TweenTarget& target)
		{
			if (track.To.size() != target.Width || (!track.From.empty() && track.From.size() != target.Width))
			{
				return Error::Format("'{}' takes {} numbers", track.Field, target.Width);
			}
			if (!AllFinite(track.To) || !AllFinite(track.From))
			{
				return Error::Format("the values of the tween of '{}' must be finite", track.Field);
			}
			const bool isInteger = target.Type == FieldType::Int32 || target.Type == FieldType::UInt32
				|| target.Type == FieldType::Int64 || target.Type == FieldType::UInt64;
			const auto fits = [](double number) {
				return std::abs(number) <= static_cast<double>(std::numeric_limits<float>::max());
			};
			if (target.Type != FieldType::Double && !isInteger
			    && !(std::ranges::all_of(track.To, fits) && std::ranges::all_of(track.From, fits)))
			{
				return Error::Format("the values of the tween of '{}' are too large", track.Field);
			}
			if (!std::isfinite(track.Duration) || track.Duration < 0.0f || !std::isfinite(track.Delay)
			    || track.Delay < 0.0f || !std::isfinite(track.Elapsed) || track.Elapsed < 0.0)
			{
				return Error::Format("the times of the tween of '{}' must be finite and not negative", track.Field);
			}
			const auto isZero = [](const std::vector<double>& numbers) {
				return !numbers.empty() && std::ranges::all_of(numbers, [](double number) { return number == 0.0; });
			};
			if (target.Type == FieldType::Quat && (isZero(track.From) || isZero(track.To)))
			{
				return Error::Format("'{}' takes rotations, not zero quaternions", track.Field);
			}
			if (track.Duration == 0.0f && track.Mode != TweenMode::Once)
			{
				return Error::Format("a repeating tween of '{}' needs a duration", track.Field);
			}
			return {};
		}

		// Moves one track; true when it is done with.
		bool Advance(Entity entity, TweenTrack& track, double deltaTime, std::vector<std::string>& problems)
		{
			const auto ignore = [](FieldValue&, FieldType, std::optional<int>) {};
			const Result<Resolved> found = Resolve(entity, track.Field, ignore);
			Result<void> valid = found ? CheckTrack(track, found->Target) : Result<void>(found.GetError());
			if (!valid)
			{
				problems.push_back(valid.GetError().Message);
				return true;
			}
			track.Elapsed += deltaTime;
			const double running = track.Elapsed - static_cast<double>(track.Delay);
			if (running <= TimeTolerance && track.Delay > 0.0f)
			{
				return false;
			}
			const auto duration = static_cast<double>(track.Duration);
			double progress = 1.0;
			bool done = false;
			if (track.Mode == TweenMode::Once)
			{
				done = running >= duration - TimeTolerance;
				progress = done ? 1.0 : running / duration;
			}
			else
			{
				const double period = track.Mode == TweenMode::Loop ? duration : 2.0 * duration;
				// Clamped: of a time beyond what a double resolves nothing sensible is left.
				double phase = std::clamp(running - std::floor(running / period) * period, 0.0, period);
				if (period - phase < TimeTolerance)
				{
					phase = 0.0;
				}
				progress = phase / duration;
				if (progress > 1.0)
				{
					progress = 2.0 - progress;
				}
				// The time of a tween that repeats stays within a period.
				if (running >= period)
				{
					track.Elapsed = static_cast<double>(track.Delay) + phase;
				}
			}

			const bool capture = track.From.empty();
			const Result<Resolved> written =
				Resolve(entity, track.Field, [&](FieldValue& value, FieldType type, std::optional<int> axis) {
					if (capture)
					{
						std::visit(
							[&](const auto& stored) {
								using T = std::decay_t<decltype(stored)>;
								if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>)
								{
									track.From = ToNumbers(stored);
								}
								else if constexpr (
									std::is_same_v<T, glm::quat> || std::is_same_v<T, glm::vec2>
									|| std::is_same_v<T, glm::vec3> || std::is_same_v<T, glm::vec4>)
								{
									track.From = ToNumbers(stored);
									if (axis)
									{
										track.From = { track.From[static_cast<size_t>(*axis)] };
									}
								}
							},
							value);
					}
					FromNumbers(value, Interpolate(track, type, Ease(track.Easing, progress)), axis);
				});
			GB_CORE_VERIFY(written.HasValue(), "a tween target that resolved once resolves again");
			const bool set = written->Target.Field->SetValue(written->Object, written->Value);
			if (!set)
			{
				problems.push_back(std::format("'{}' does not take the tweened value", track.Field));
				return true;
			}
			return done;
		}
	}

	Result<TweenTarget> FindTweenTarget(Entity entity, std::string_view path)
	{
		Result<Resolved> resolved = Resolve(entity, path, [](FieldValue&, FieldType, std::optional<int>) {});
		if (!resolved)
		{
			return resolved.GetError();
		}
		return resolved->Target;
	}

	Result<std::vector<double>> ReadTweenValue(Entity entity, std::string_view path)
	{
		std::vector<double> numbers;
		const Result<Resolved> resolved =
			Resolve(entity, path, [&](FieldValue& value, FieldType, std::optional<int> axis) {
				std::visit(
					[&](const auto& stored) {
						using T = std::decay_t<decltype(stored)>;
						if constexpr (
							(std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) || std::is_same_v<T, glm::quat>
							|| std::is_same_v<T, glm::vec2> || std::is_same_v<T, glm::vec3>
							|| std::is_same_v<T, glm::vec4>)
						{
							numbers = ToNumbers(stored);
						}
					},
					value);
				if (axis)
				{
					numbers = { numbers[static_cast<size_t>(*axis)] };
				}
			});
		if (!resolved)
		{
			return resolved.GetError();
		}
		return numbers;
	}

	Result<void> AddTween(Entity entity, TweenTrack track)
	{
		const Result<TweenTarget> target = FindTweenTarget(entity, track.Field);
		if (!target)
		{
			return target.GetError();
		}
		if (Result<void> valid = CheckTrack(track, *target); !valid)
		{
			return valid;
		}
		// Rotations arrive as written, so they are written as rotations.
		if (target->Type == FieldType::Quat)
		{
			for (std::vector<double>* numbers : { &track.From, &track.To })
			{
				if (!numbers->empty())
				{
					*numbers = TurnBetween(*numbers, *numbers, 0.0);
				}
			}
		}
		TweenComponent& tween = entity.HasComponent<TweenComponent>() ? entity.GetComponent<TweenComponent>()
																	  : entity.AddComponent<TweenComponent>();
		std::erase_if(tween.Tracks, [&](const TweenTrack& other) { return other.Field == track.Field; });
		tween.Tracks.push_back(std::move(track));
		return {};
	}

	void TweenSystem::OnUpdate(World& world, TimeStep timeStep)
	{
		entt::registry& registry = world.GetRegistry();
		std::vector<std::pair<UUID, entt::entity>> tweening;
		for (const entt::entity handle : world.View<TweenComponent>())
		{
			tweening.emplace_back(registry.get<IDComponent>(handle).ID, handle);
		}
		std::ranges::sort(tweening, {}, &std::pair<UUID, entt::entity>::first);
		for (const auto& [id, handle] : tweening)
		{
			const Entity entity(handle, &world);
			// Taken out while they run: a tween may write any component of the entity.
			std::vector<TweenTrack> tracks = std::move(registry.get<TweenComponent>(handle).Tracks);
			std::vector<TweenTrack> remaining;
			for (TweenTrack& track : tracks)
			{
				std::vector<std::string> problems;
				const bool done = Advance(entity, track, static_cast<double>(timeStep.GetSeconds()), problems);
				for (const std::string& problem : problems)
				{
					if (AnimationWorld* animation = AnimationWorld::Find(world))
					{
						animation->Report(
							std::format("entity '{}' ({}): {}", entity.GetName(), id.ToString(), problem));
					}
				}
				if (!done)
				{
					remaining.push_back(std::move(track));
				}
				else if (problems.empty())
				{
					world.Events<TweenFinishedEvent>().Emit({ id, track.Field });
				}
			}
			registry.get<TweenComponent>(handle).Tracks = std::move(remaining);
		}
	}
}
