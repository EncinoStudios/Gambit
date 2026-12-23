#include "gbpch.h"

#include "Gambit/Animation/Easing.h"

#include "Gambit/Math/DMath.h"

#include <array>
#include <numbers>

namespace Gambit
{
	namespace
	{
		constexpr std::array<std::string_view, 22> Names = { "Linear",    "QuadIn",     "QuadOut",      "QuadInOut",
			                                                 "CubicIn",   "CubicOut",   "CubicInOut",   "SineIn",
			                                                 "SineOut",   "SineInOut",  "ExpoIn",       "ExpoOut",
			                                                 "ExpoInOut", "BackIn",     "BackOut",      "BackInOut",
			                                                 "ElasticIn", "ElasticOut", "ElasticInOut", "BounceIn",
			                                                 "BounceOut", "BounceInOut" };

		constexpr auto Easings = [] {
			std::array<TweenEasing, Names.size()> easings{};
			for (size_t index = 0; index < easings.size(); ++index)
			{
				easings[index] = static_cast<TweenEasing>(index);
			}
			return easings;
		}();

		constexpr double Pi = std::numbers::pi;

		double BounceOut(double t)
		{
			constexpr double N = 7.5625;
			constexpr double D = 2.75;
			if (t < 1.0 / D)
			{
				return N * t * t;
			}
			if (t < 2.0 / D)
			{
				t -= 1.5 / D;
				return N * t * t + 0.75;
			}
			if (t < 2.5 / D)
			{
				t -= 2.25 / D;
				return N * t * t + 0.9375;
			}
			t -= 2.625 / D;
			return N * t * t + 0.984375;
		}
	}

	std::span<const TweenEasing> GetTweenEasings() noexcept
	{
		return Easings;
	}

	std::string_view ToString(TweenEasing easing) noexcept
	{
		const auto index = static_cast<size_t>(easing);
		return index < Names.size() ? Names[index] : std::string_view("Unknown");
	}

	std::optional<TweenEasing> ParseTweenEasing(std::string_view name) noexcept
	{
		for (size_t index = 0; index < Names.size(); ++index)
		{
			if (Names[index] == name)
			{
				return static_cast<TweenEasing>(index);
			}
		}
		return std::nullopt;
	}

	double Ease(TweenEasing easing, double t) noexcept
	{
		if (!(t > 0.0))
		{
			return 0.0;
		}
		if (t >= 1.0)
		{
			return 1.0;
		}
		constexpr double Back = 1.70158;
		constexpr double BackBoth = Back * 1.525;
		constexpr double Elastic = 2.0 * Pi / 3.0;
		constexpr double ElasticBoth = 2.0 * Pi / 4.5;
		const double u = 1.0 - t;
		const double twice = 2.0 * t;
		const bool first = t < 0.5;
		switch (easing)
		{
			case TweenEasing::Linear:
				break;
			case TweenEasing::QuadIn:
				return t * t;
			case TweenEasing::QuadOut:
				return 1.0 - u * u;
			case TweenEasing::QuadInOut:
				return first ? 2.0 * t * t : 1.0 - 2.0 * u * u;
			case TweenEasing::CubicIn:
				return t * t * t;
			case TweenEasing::CubicOut:
				return 1.0 - u * u * u;
			case TweenEasing::CubicInOut:
				return first ? 4.0 * t * t * t : 1.0 - 4.0 * u * u * u;
			case TweenEasing::SineIn:
				return 1.0 - DMath::Cos(t * Pi / 2.0);
			case TweenEasing::SineOut:
				return DMath::Sin(t * Pi / 2.0);
			case TweenEasing::SineInOut:
				return (1.0 - DMath::Cos(t * Pi)) / 2.0;
			case TweenEasing::ExpoIn:
				return DMath::Pow(2.0, 10.0 * t - 10.0);
			case TweenEasing::ExpoOut:
				return 1.0 - DMath::Pow(2.0, -10.0 * t);
			case TweenEasing::ExpoInOut:
				return first ? DMath::Pow(2.0, 20.0 * t - 10.0) / 2.0 : (2.0 - DMath::Pow(2.0, 10.0 - 20.0 * t)) / 2.0;
			case TweenEasing::BackIn:
				return (Back + 1.0) * t * t * t - Back * t * t;
			case TweenEasing::BackOut:
				return 1.0 - (Back + 1.0) * u * u * u + Back * u * u;
			case TweenEasing::BackInOut:
			{
				const double v = twice - 2.0;
				return first ? twice * twice * ((BackBoth + 1.0) * twice - BackBoth) / 2.0
							 : (v * v * ((BackBoth + 1.0) * v + BackBoth) + 2.0) / 2.0;
			}
			case TweenEasing::ElasticIn:
				return -DMath::Pow(2.0, 10.0 * t - 10.0) * DMath::Sin((10.0 * t - 10.75) * Elastic);
			case TweenEasing::ElasticOut:
				return DMath::Pow(2.0, -10.0 * t) * DMath::Sin((10.0 * t - 0.75) * Elastic) + 1.0;
			case TweenEasing::ElasticInOut:
			{
				const double wave = DMath::Sin((20.0 * t - 11.125) * ElasticBoth);
				return first ? -DMath::Pow(2.0, 20.0 * t - 10.0) * wave / 2.0
							 : DMath::Pow(2.0, 10.0 - 20.0 * t) * wave / 2.0 + 1.0;
			}
			case TweenEasing::BounceIn:
				return 1.0 - BounceOut(u);
			case TweenEasing::BounceOut:
				return BounceOut(t);
			case TweenEasing::BounceInOut:
				return first ? (1.0 - BounceOut(1.0 - twice)) / 2.0 : (1.0 + BounceOut(twice - 1.0)) / 2.0;
		}
		return t;
	}
}
