#include "Gambit/Animation/ClothBaker.h"
#include "gbpch.h"

#include "Gambit/Math/DMath.h"
#include "Gambit/Math/Random.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <queue>

namespace Gambit
{
	namespace
	{
		constexpr uint32_t StrainIterations = 8;
		// A blended frame gets its size back in passes that spread it over the cloth, each going a share of the way,
		// and then in some that make single edges as long as they should be, each with a share of the bends.
		constexpr uint32_t SpreadIterations = 40;
		constexpr float SpreadShare = 0.8f;
		constexpr uint32_t RestoreIterations = 8;
		constexpr float RestoredBend = 0.5f;
		// A collider that moves further than this in one step has jumped (as one whose keys do not close a loop):
		// friction does not drag the cloth after it.
		constexpr float LargestCarry = 0.1f;
		// Normals of the mesh closer than this (the cosine of one degree) are one surface at a shared position.
		constexpr float SameSurface = 0.99985f;
		// Two edges of a particle whose directions have a cosine below this go on in a straight line.
		constexpr float Straight = -0.9f;
		// The share of the wind along the cloth that takes it with it, besides what blows against it.
		constexpr float Skin = 0.15f;
		// More surfaces at one position, or edges at one particle, than a mesh has that is meant as cloth: beyond these
		// (which keep the work in proportion to the mesh) normals are not shared and straight lines not looked for.
		constexpr size_t MaxSurfaces = 32;
		constexpr size_t MaxStraight = 32;

		struct Constraint
		{
			uint32_t A = 0;
			uint32_t B = 0;
			float Rest = 0.0f;
		};

		struct Pose
		{
			glm::vec3 Position{ 0.0f };
			glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		};

		// The cloth as particles: the vertices of the mesh welded by position.
		struct Cloth
		{
			std::vector<glm::vec3> Rest;
			std::vector<float> InverseMass; // 1 or, of a pinned particle, 0
			std::vector<std::array<uint32_t, 3>> Triangles;
			std::vector<Constraint> Stretch; // edges, and the other diagonal of every quad
			std::vector<Constraint> Bend;    // across every other shared edge, and along every straight pair of edges
			std::vector<Constraint> Tethers; // from a pinned particle (A) to one that is not (B), along the surface
			// The edges that lead away from the pins (A is the nearer end), from the nearest on.
			std::vector<Constraint> Outward;

			std::vector<uint32_t> SourceParticle; // per source vertex
			std::vector<uint32_t> SourceGroup;    // per source vertex: whose normal it shares
			std::vector<std::array<uint32_t, 3>> SourceTriangles;
		};

		bool Less(const glm::vec3& a, const glm::vec3& b)
		{
			return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z;
		}

		bool IsPinned(const MeshData& mesh, size_t vertex, const ClothSettings& settings)
		{
			const glm::vec3& position = mesh.Positions[vertex];
			if (settings.PinAbove && position.y >= *settings.PinAbove)
			{
				return true;
			}
			for (const ClothPinBox& box : settings.PinBoxes)
			{
				if (glm::all(glm::greaterThanEqual(position, box.Min))
				    && glm::all(glm::lessThanEqual(position, box.Max)))
				{
					return true;
				}
			}
			if (settings.PinColor && !mesh.Colors.empty())
			{
				const glm::vec3 difference = glm::abs(glm::vec3(mesh.Colors[vertex]) - settings.PinColor->Color);
				return std::max({ difference.x, difference.y, difference.z }) <= settings.PinColor->Tolerance;
			}
			return false;
		}

		// The surface resists bending along its straight lines: the ends of two edges that go on from each other are
		// held apart.
		void AddStraightBends(Cloth& cloth)
		{
			std::vector<std::vector<uint32_t>> neighbours(cloth.Rest.size());
			for (const Constraint& edge : cloth.Stretch)
			{
				neighbours[edge.A].push_back(edge.B);
				neighbours[edge.B].push_back(edge.A);
			}
			for (uint32_t particle = 0; particle < cloth.Rest.size(); ++particle)
			{
				const std::vector<uint32_t>& around = neighbours[particle];
				const auto direction = [&](uint32_t other) {
					return glm::normalize(cloth.Rest[other] - cloth.Rest[particle]);
				};
				for (size_t first = 0; around.size() <= MaxStraight && first < around.size(); ++first)
				{
					// The one other edge that goes on most nearly straight, so that a particle with many edges does
					// not get a constraint for every pair.
					float straightest = Straight;
					size_t best = 0;
					for (size_t second = 0; second < around.size(); ++second)
					{
						const float cosine = glm::dot(direction(around[first]), direction(around[second]));
						if (cosine < straightest)
						{
							straightest = cosine;
							best = second;
						}
					}
					if (straightest < Straight && (best > first))
					{
						const uint32_t a = around[first];
						const uint32_t b = around[best];
						cloth.Bend.push_back({ a, b, glm::distance(cloth.Rest[a], cloth.Rest[b]) });
					}
				}
			}
		}

		void AddTethers(Cloth& cloth)
		{
			// Dijkstra from all pinned particles at once.
			std::vector<std::vector<std::pair<uint32_t, float>>> neighbours(cloth.Rest.size());
			for (const Constraint& edge : cloth.Stretch)
			{
				neighbours[edge.A].emplace_back(edge.B, edge.Rest);
				neighbours[edge.B].emplace_back(edge.A, edge.Rest);
			}
			using Entry = std::pair<float, uint32_t>;
			std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
			std::vector<float> distance(cloth.Rest.size(), std::numeric_limits<float>::max());
			std::vector<uint32_t> pin(cloth.Rest.size(), 0);
			for (uint32_t particle = 0; particle < cloth.Rest.size(); ++particle)
			{
				if (cloth.InverseMass[particle] == 0.0f)
				{
					distance[particle] = 0.0f;
					pin[particle] = particle;
					queue.emplace(0.0f, particle);
				}
			}
			while (!queue.empty())
			{
				const auto [length, particle] = queue.top();
				queue.pop();
				if (length > distance[particle])
				{
					continue;
				}
				for (const auto& [other, step] : neighbours[particle])
				{
					if (length + step < distance[other])
					{
						distance[other] = length + step;
						pin[other] = pin[particle];
						queue.emplace(distance[other], other);
					}
				}
			}
			for (Constraint edge : cloth.Stretch)
			{
				if (distance[edge.A] > distance[edge.B])
				{
					std::swap(edge.A, edge.B);
				}
				if (distance[edge.A] < distance[edge.B] && distance[edge.B] != std::numeric_limits<float>::max())
				{
					cloth.Outward.push_back(edge);
				}
			}
			std::ranges::stable_sort(
				cloth.Outward, {}, [&distance](const Constraint& edge) { return distance[edge.B]; });
			for (uint32_t particle = 0; particle < cloth.Rest.size(); ++particle)
			{
				if (cloth.InverseMass[particle] != 0.0f && distance[particle] != std::numeric_limits<float>::max())
				{
					cloth.Tethers.push_back({ pin[particle], particle, distance[particle] });
				}
			}
		}

		Cloth BuildCloth(const MeshData& mesh, const ClothSettings& settings)
		{
			Cloth cloth;
			const size_t sources = mesh.GetSourceVertexCount();
			std::vector<size_t> vertexOfSource(sources, mesh.Positions.size());
			for (size_t vertex = mesh.Positions.size(); vertex-- > 0;)
			{
				vertexOfSource[mesh.GetSourceVertex(vertex)] = vertex;
			}

			// Weld: source vertices at one position are one particle.
			std::vector<uint32_t> order;
			for (uint32_t source = 0; source < sources; ++source)
			{
				if (vertexOfSource[source] < mesh.Positions.size())
				{
					order.push_back(source);
				}
			}
			const auto position = [&](uint32_t source) { return mesh.Positions[vertexOfSource[source]]; };
			std::ranges::stable_sort(order, [&](uint32_t a, uint32_t b) { return Less(position(a), position(b)); });
			cloth.SourceParticle.assign(sources, 0); // a source vertex that the mesh does not use follows the first
			cloth.SourceGroup.resize(sources);
			std::iota(cloth.SourceGroup.begin(), cloth.SourceGroup.end(), 0u);
			for (size_t first = 0; first < order.size();)
			{
				size_t end = first + 1;
				while (end < order.size() && position(order[end]) == position(order[first]))
				{
					++end;
				}
				const auto particle = static_cast<uint32_t>(cloth.Rest.size());
				cloth.Rest.push_back(position(order[first]));
				cloth.InverseMass.push_back(1.0f);
				std::vector<uint32_t> surfaces; // the first source vertex of each surface at this position
				for (size_t entry = first; entry < end; ++entry)
				{
					const uint32_t source = order[entry];
					cloth.SourceParticle[source] = particle;
					if (mesh.Normals.empty())
					{
						continue;
					}
					const auto same = std::ranges::find_if(surfaces, [&](uint32_t other) {
						return glm::dot(mesh.Normals[vertexOfSource[source]], mesh.Normals[vertexOfSource[other]])
							>= SameSurface;
					});
					if (same != surfaces.end())
					{
						cloth.SourceGroup[source] = *same;
					}
					else if (surfaces.size() < MaxSurfaces)
					{
						surfaces.push_back(source);
					}
				}
				first = end;
			}
			for (size_t vertex = 0; vertex < mesh.Positions.size(); ++vertex)
			{
				if (IsPinned(mesh, vertex, settings))
				{
					cloth.InverseMass[cloth.SourceParticle[mesh.GetSourceVertex(vertex)]] = 0.0f;
				}
			}

			// Triangles and the edges between particles, each with the vertex across it.
			struct Edge
			{
				uint32_t A = 0;
				uint32_t B = 0;
				uint32_t Across = 0;
				bool Longest = false; // of its triangle
			};
			std::vector<Edge> edges;
			for (size_t first = 0; first + 2 < mesh.Indices.size(); first += 3)
			{
				std::array<uint32_t, 3> source{};
				std::array<uint32_t, 3> corner{};
				for (size_t i = 0; i < 3; ++i)
				{
					source[i] = mesh.GetSourceVertex(mesh.Indices[first + i]);
					corner[i] = cloth.SourceParticle[source[i]];
				}
				if (corner[0] == corner[1] || corner[1] == corner[2] || corner[2] == corner[0])
				{
					continue;
				}
				cloth.SourceTriangles.push_back(source);
				cloth.Triangles.push_back(corner);
				std::array<float, 3> length{};
				for (size_t i = 0; i < 3; ++i)
				{
					length[i] = glm::distance(cloth.Rest[corner[i]], cloth.Rest[corner[(i + 1) % 3]]);
				}
				for (size_t i = 0; i < 3; ++i)
				{
					const uint32_t a = corner[i];
					const uint32_t b = corner[(i + 1) % 3];
					const bool longest =
						length[i] > 1.05f * length[(i + 1) % 3] && length[i] > 1.05f * length[(i + 2) % 3];
					edges.push_back({ std::min(a, b), std::max(a, b), corner[(i + 2) % 3], longest });
				}
			}
			std::ranges::stable_sort(
				edges, [](const Edge& a, const Edge& b) { return a.A != b.A ? a.A < b.A : a.B < b.B; });
			const auto constraint = [&cloth](uint32_t a, uint32_t b) {
				return Constraint{ a, b, glm::distance(cloth.Rest[a], cloth.Rest[b]) };
			};
			for (size_t first = 0; first < edges.size();)
			{
				size_t end = first + 1;
				while (end < edges.size() && edges[end].A == edges[first].A && edges[end].B == edges[first].B)
				{
					++end;
				}
				cloth.Stretch.push_back(constraint(edges[first].A, edges[first].B));
				if (end - first == 2 && edges[first].Across != edges[first + 1].Across)
				{
					// An edge that is the longest of both its triangles is the diagonal of a quad: the other diagonal
					// is held as firmly, so that the cloth has no grain along the way the quads were cut.
					const bool diagonal = edges[first].Longest && edges[first + 1].Longest;
					(diagonal ? cloth.Stretch : cloth.Bend)
						.push_back(constraint(edges[first].Across, edges[first + 1].Across));
				}
				first = end;
			}
			AddStraightBends(cloth);
			AddTethers(cloth);
			return cloth;
		}

		Pose PoseAt(const ClothCollider& collider, float time)
		{
			if (collider.Keys.empty())
			{
				return { collider.Position, collider.Rotation };
			}
			const auto next = std::ranges::upper_bound(collider.Keys, time, {}, &ClothColliderKey::Time);
			if (next == collider.Keys.begin())
			{
				return { next->Position, next->Rotation };
			}
			const ClothColliderKey& before = *(next - 1);
			if (next == collider.Keys.end())
			{
				return { before.Position, before.Rotation };
			}
			const float t = (time - before.Time) / (next->Time - before.Time);
			return { glm::mix(before.Position, next->Position, t), DMath::Slerp(before.Rotation, next->Rotation, t) };
		}

		// How far `point`, in the space of the collider, is outside its surface, and the way out.
		std::pair<float, glm::vec3> Distance(const ClothCollider& collider, const glm::vec3& point)
		{
			const glm::vec3 up(0.0f, 1.0f, 0.0f);
			switch (collider.Shape)
			{
				case ClothColliderShape::Plane:
					return { point.y, up };
				case ClothColliderShape::Sphere:
				case ClothColliderShape::Capsule:
				{
					const float half = collider.Shape == ClothColliderShape::Capsule ? 0.5f * collider.Height : 0.0f;
					const glm::vec3 away = point - glm::vec3(0.0f, std::clamp(point.y, -half, half), 0.0f);
					const float length = glm::length(away);
					return { length - collider.Radius, length > 1e-9f ? away / length : up };
				}
				case ClothColliderShape::Box:
				{
					const glm::vec3 inside = glm::clamp(point, -collider.HalfExtents, collider.HalfExtents);
					if (inside != point)
					{
						const glm::vec3 away = point - inside;
						const float length = glm::length(away);
						return { length, away / length };
					}
					const glm::vec3 depth = collider.HalfExtents - glm::abs(point);
					const int axis = depth.x <= depth.y && depth.x <= depth.z ? 0 : depth.y <= depth.z ? 1 : 2;
					glm::vec3 normal(0.0f);
					normal[axis] = point[axis] < 0.0f ? -1.0f : 1.0f;
					return { -depth[axis], normal };
				}
			}
			return { std::numeric_limits<float>::max(), up };
		}

		// Smooth noise over time that repeats after `Period` seconds: three values in [-1, 1].
		class Gusts
		{
		public:
			Gusts(uint64_t seed, float period)
				: m_Period(period)
			{
				Random random(seed, 0x636c6f7468); // "cloth"
				const std::array<float, 2> spacing = { 0.45f, 0.17f };
				for (size_t octave = 0; octave < 2; ++octave)
				{
					m_Values[octave].resize(std::max<size_t>(2, static_cast<size_t>(period / spacing[octave] + 0.5f)));
					for (glm::vec3& value : m_Values[octave])
					{
						for (int i = 0; i < 3; ++i)
						{
							value[i] = random.RangeFloat(-1.0f, 1.0f);
						}
					}
				}
			}

			[[nodiscard]] glm::vec3 At(float time) const
			{
				return 0.65f * Sample(m_Values[0], time) + 0.35f * Sample(m_Values[1], time);
			}

		private:
			[[nodiscard]] glm::vec3 Sample(const std::vector<glm::vec3>& values, float time) const
			{
				float at = time / m_Period;
				at = (at - std::floor(at)) * static_cast<float>(values.size());
				const float base = std::floor(at);
				const float t = at - base;
				const size_t index = static_cast<size_t>(base) % values.size();
				return glm::mix(values[index], values[(index + 1) % values.size()], t * t * (3.0f - 2.0f * t));
			}

			float m_Period;
			std::array<std::vector<glm::vec3>, 2> m_Values;
		};

		class Simulator
		{
		public:
			Simulator(const Cloth& cloth, const ClothSettings& settings)
				: m_Cloth(cloth),
				  m_Settings(settings),
				  m_Duration(static_cast<float>(settings.Frames) / settings.FrameRate),
				  m_Step(1.0f / (settings.FrameRate * static_cast<float>(settings.Substeps))),
				  m_BendShare(
					  1.0f - DMath::Pow(1.0f - settings.BendStiffness, 1.0f / static_cast<float>(settings.Substeps))),
				  m_Gusts(settings.Seed, settings.Loop ? m_Duration : 7.0f),
				  m_Position(cloth.Rest),
				  m_Velocity(cloth.Rest.size(), glm::vec3(0.0f)),
				  m_Previous(cloth.Rest.size()),
				  m_Push(cloth.Rest.size()),
				  m_Area(cloth.Rest.size())
			{}

			[[nodiscard]] const std::vector<glm::vec3>& GetPositions() const { return m_Position; }

			// Simulates the frame that ends at `time`.
			void Advance(float time)
			{
				for (uint32_t step = 0; step < m_Settings.Substeps; ++step)
				{
					const float left = static_cast<float>(m_Settings.Substeps - 1 - step);
					Step(time - left * m_Step);
				}
			}

			// The pose `share` of the way from one pose of the cloth to another at `time`, written to `to`. Between two
			// points that move on their own the cloth would shrink where the poses differ; so its edges keep the
			// directions they have there and get the lengths that are as far between those of the two poses (D-153).
			// At either end that changes nothing.
			void Blend(std::span<const glm::vec3> from, std::span<glm::vec3> to, float share, float time)
			{
				const auto length = [&](const Constraint& c) {
					return glm::mix(glm::distance(from[c.A], from[c.B]), glm::distance(to[c.A], to[c.B]), share);
				};
				std::vector<Constraint> stretch = m_Cloth.Stretch;
				std::vector<Constraint> bend = m_Cloth.Bend;
				for (std::vector<Constraint>* constraints : { &stretch, &bend })
				{
					for (Constraint& c : *constraints)
					{
						c.Rest = length(c);
					}
				}
				for (size_t particle = 0; particle < m_Position.size(); ++particle)
				{
					m_Position[particle] = m_Cloth.InverseMass[particle] == 0.0f
						? to[particle]
						: glm::mix(from[particle], to[particle], share);
				}

				// Making one edge after the other longer would crumple the cloth, which has no room for that before its
				// far end has moved. So first all of it moves to where the edges as vectors fit best.
				SpreadOut(stretch, length);
				for (uint32_t iteration = 0; iteration < RestoreIterations; ++iteration)
				{
					const bool backwards = (iteration & 1u) != 0;
					Visit(bend, backwards, [this](const Constraint& c) { Keep(c, RestoredBend); });
					Visit(stretch, backwards, [this](const Constraint& c) { Keep(c, 1.0f); });
					PushOut(time);
				}
				// What the bends pulled longer than the simulation lets an edge become.
				const float limit = 1.0f + m_Settings.MaxStretch;
				for (size_t index = 0; index < stretch.size(); ++index)
				{
					stretch[index].Rest = std::max(stretch[index].Rest, m_Cloth.Stretch[index].Rest * limit);
				}
				for (uint32_t iteration = 0; iteration < StrainIterations; ++iteration)
				{
					Visit(stretch, (iteration & 1u) != 0, [this](const Constraint& c) { Shorten(c); });
				}
				PushOut(time);
				std::ranges::copy(m_Position, to.begin());
			}

		private:
			[[nodiscard]] float ColliderTime(float time) const
			{
				return m_Settings.Loop ? time - std::floor(time / m_Duration) * m_Duration : time;
			}

			// The air pushes on every triangle along its normal by how fast it moves through it, and drags a little
			// along it.
			void Blow(float time)
			{
				std::ranges::fill(m_Push, glm::vec3(0.0f));
				std::ranges::fill(m_Area, 0.0f);
				const float speed = glm::length(m_Settings.Wind);
				const glm::vec3 along = speed > 1e-6f ? m_Settings.Wind / speed : glm::vec3(1.0f, 0.0f, 0.0f);
				const glm::vec3 up =
					std::abs(along.y) < 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
				const glm::vec3 side = glm::normalize(glm::cross(along, up));
				const glm::vec3 lift = glm::cross(side, along);
				for (const std::array<uint32_t, 3>& triangle : m_Cloth.Triangles)
				{
					const glm::vec3& a = m_Position[triangle[0]];
					const glm::vec3& b = m_Position[triangle[1]];
					const glm::vec3& c = m_Position[triangle[2]];
					const glm::vec3 cross = glm::cross(b - a, c - a);
					const float area = glm::length(cross);
					if (area <= 1e-12f)
					{
						continue;
					}
					const glm::vec3 normal = cross / area;
					glm::vec3 air = m_Settings.Wind;
					if (speed > 1e-6f && m_Settings.Gust > 0.0f)
					{
						// A gust travels with the wind.
						const float travel = glm::dot((a + b + c) / 3.0f, along) / std::max(speed, 1.0f);
						const glm::vec3 noise = m_Gusts.At(time - travel);
						air += m_Settings.Gust * speed * (along * noise.x + 0.6f * (side * noise.y + lift * noise.z));
					}
					const glm::vec3 relative =
						air - (m_Velocity[triangle[0]] + m_Velocity[triangle[1]] + m_Velocity[triangle[2]]) / 3.0f;
					const float through = glm::dot(relative, normal);
					const glm::vec3 push = area * (normal * through + Skin * (relative - normal * through));
					for (const uint32_t particle : triangle)
					{
						m_Push[particle] += push;
						m_Area[particle] += area;
					}
				}
			}

			void Keep(const Constraint& constraint, float share)
			{
				const float a = m_Cloth.InverseMass[constraint.A];
				const float b = m_Cloth.InverseMass[constraint.B];
				const glm::vec3 between = m_Position[constraint.B] - m_Position[constraint.A];
				const float length = glm::length(between);
				if (a + b == 0.0f || length <= 1e-9f)
				{
					return;
				}
				const glm::vec3 correction = between * (share * (length - constraint.Rest) / (length * (a + b)));
				m_Position[constraint.A] += correction * a;
				m_Position[constraint.B] -= correction * b;
			}

			// Brings the ends of a constraint that is too long together.
			void Shorten(const Constraint& constraint)
			{
				if (glm::distance(m_Position[constraint.A], m_Position[constraint.B]) > constraint.Rest)
				{
					Keep(constraint, 1.0f);
				}
			}

			// Moves the particles so that the edges come as close as they can, all at once, to the directions they have
			// now with the lengths of `stretch`; `length` gives that of an edge.
			template<typename Function>
			void SpreadOut(const std::vector<Constraint>& stretch, const Function& length)
			{
				const auto lengthened = [this](const Constraint& c, float target) {
					const glm::vec3 between = m_Position[c.B] - m_Position[c.A];
					const float now = glm::length(between);
					return now > 1e-9f ? between * (target / now) : between;
				};
				std::vector<glm::vec3> edges;
				edges.reserve(stretch.size());
				for (const Constraint& c : stretch)
				{
					edges.push_back(lengthened(c, c.Rest));
				}
				std::vector<glm::vec3> outward;
				outward.reserve(m_Cloth.Outward.size());
				for (const Constraint& c : m_Cloth.Outward)
				{
					outward.push_back(lengthened(c, length(c)));
				}

				// From the pins outwards in one go: each particle to the middle of where the edges from its nearer
				// neighbours, which have their places by then, lead.
				std::vector<float> count(m_Position.size(), 0.0f);
				for (size_t index = 0; index < outward.size(); ++index)
				{
					const auto [a, b, rest] = m_Cloth.Outward[index];
					if (m_Cloth.InverseMass[b] != 0.0f)
					{
						count[b] += 1.0f;
						m_Position[b] += (m_Position[a] + outward[index] - m_Position[b]) / count[b];
					}
				}
				// Then all edges count.
				std::vector<glm::vec3> sum(m_Position.size());
				for (uint32_t iteration = 0; iteration < SpreadIterations; ++iteration)
				{
					std::ranges::fill(sum, glm::vec3(0.0f));
					std::ranges::fill(count, 0.0f);
					for (size_t index = 0; index < stretch.size(); ++index)
					{
						const auto [a, b, rest] = stretch[index];
						sum[a] += m_Position[b] - edges[index];
						sum[b] += m_Position[a] + edges[index];
						count[a] += 1.0f;
						count[b] += 1.0f;
					}
					for (size_t particle = 0; particle < m_Position.size(); ++particle)
					{
						if (m_Cloth.InverseMass[particle] != 0.0f && count[particle] > 0.0f)
						{
							m_Position[particle] =
								glm::mix(m_Position[particle], sum[particle] / count[particle], SpreadShare);
						}
					}
				}
			}

			// Order matters to constraints solved one after the other; alternating it keeps a preference for one
			// direction from building up.
			template<typename Function>
			static void Visit(const std::vector<Constraint>& constraints, bool backwards, const Function& function)
			{
				for (size_t index = 0; index < constraints.size(); ++index)
				{
					function(constraints[backwards ? constraints.size() - 1 - index : index]);
				}
			}

			void Step(float time)
			{
				const bool backwards = (m_Steps++ & 1u) != 0;
				Blow(time);
				const float keep = std::max(0.0f, 1.0f - m_Settings.Damping * m_Step);
				const float drag = std::min(1.0f, m_Settings.Drag * m_Step);
				for (size_t particle = 0; particle < m_Position.size(); ++particle)
				{
					m_Previous[particle] = m_Position[particle];
					if (m_Cloth.InverseMass[particle] == 0.0f)
					{
						continue;
					}
					glm::vec3 velocity = m_Velocity[particle] + m_Settings.Gravity * m_Step;
					if (m_Area[particle] > 0.0f)
					{
						velocity += m_Push[particle] * (drag / m_Area[particle]);
					}
					m_Position[particle] += velocity * keep * m_Step;
				}

				Visit(m_Cloth.Bend, backwards, [this](const Constraint& c) { Keep(c, m_BendShare); });
				Visit(m_Cloth.Stretch, backwards, [this](const Constraint& c) { Keep(c, m_Settings.Stiffness); });
				const float limit = 1.0f + m_Settings.MaxStretch;
				for (uint32_t iteration = 0; iteration < StrainIterations; ++iteration)
				{
					Visit(m_Cloth.Stretch, (iteration & 1u) != 0, [this, limit](const Constraint& c) {
						Shorten({ c.A, c.B, c.Rest * limit });
					});
				}
				// What is still too long is taken up away from the pins: one pass from them outwards carries a
				// correction through the whole cloth, which the passes above do only an edge at a time.
				for (const Constraint& edge : m_Cloth.Outward)
				{
					const glm::vec3 away = m_Position[edge.B] - m_Position[edge.A];
					const float length = glm::length(away);
					if (length > edge.Rest * limit && m_Cloth.InverseMass[edge.B] != 0.0f)
					{
						m_Position[edge.B] = m_Position[edge.A] + away * (edge.Rest * limit / length);
					}
				}
				for (const Constraint& tether : m_Cloth.Tethers)
				{
					const glm::vec3 away = m_Position[tether.B] - m_Position[tether.A];
					const float length = glm::length(away);
					if (length > tether.Rest * limit)
					{
						m_Position[tether.B] = m_Position[tether.A] + away * (tether.Rest * limit / length);
					}
				}
				Collide(time);

				for (size_t particle = 0; particle < m_Position.size(); ++particle)
				{
					m_Velocity[particle] = (m_Position[particle] - m_Previous[particle]) / m_Step;
				}
			}

			// Pushes the cloth out of the colliders as they are at `time`, without friction.
			void PushOut(float time)
			{
				for (const ClothCollider& collider : m_Settings.Colliders)
				{
					const Pose pose = PoseAt(collider, ColliderTime(time));
					const glm::quat inverse = glm::conjugate(pose.Rotation);
					for (size_t particle = 0; particle < m_Position.size(); ++particle)
					{
						if (m_Cloth.InverseMass[particle] == 0.0f)
						{
							continue;
						}
						const auto [distance, normal] =
							Distance(collider, inverse * (m_Position[particle] - pose.Position));
						if (distance < m_Settings.Thickness)
						{
							m_Position[particle] += pose.Rotation * normal * (m_Settings.Thickness - distance);
						}
					}
				}
			}

			void Collide(float time)
			{
				for (const ClothCollider& collider : m_Settings.Colliders)
				{
					const Pose pose = PoseAt(collider, ColliderTime(time));
					const Pose before = PoseAt(collider, ColliderTime(time - m_Step));
					const glm::quat inverse = glm::conjugate(pose.Rotation);
					for (size_t particle = 0; particle < m_Position.size(); ++particle)
					{
						if (m_Cloth.InverseMass[particle] == 0.0f)
						{
							continue;
						}
						glm::vec3& position = m_Position[particle];
						const glm::vec3 local = inverse * (position - pose.Position);
						const auto [distance, normal] = Distance(collider, local);
						if (distance >= m_Settings.Thickness)
						{
							continue;
						}
						const glm::vec3 outwards = pose.Rotation * normal;
						position += outwards * (m_Settings.Thickness - distance);
						// Friction takes away a share of the movement along the surface, as the surface sees it.
						const glm::vec3 carried = position - (before.Position + before.Rotation * local);
						glm::vec3 slide = position - m_Previous[particle] - carried;
						slide -= outwards * glm::dot(slide, outwards);
						if (glm::dot(carried, carried) <= LargestCarry * LargestCarry)
						{
							position -= slide * m_Settings.Friction;
						}
					}
				}
			}

			const Cloth& m_Cloth;
			const ClothSettings& m_Settings;
			float m_Duration;
			float m_Step;
			float m_BendShare;
			Gusts m_Gusts;
			std::vector<glm::vec3> m_Position;
			std::vector<glm::vec3> m_Velocity;
			std::vector<glm::vec3> m_Previous;
			std::vector<glm::vec3> m_Push; // of the air on each particle, times area
			std::vector<float> m_Area;
			uint32_t m_Steps = 0;
		};

		// The positions and normals of one frame, per source vertex.
		void AppendFrame(
			ClothBake& bake, const Cloth& cloth, const MeshData& mesh, std::span<const size_t> vertexOfSource,
			std::span<const glm::vec3> particles)
		{
			std::vector<glm::vec3> normals(bake.VertexCount, glm::vec3(0.0f));
			for (size_t index = 0; index < cloth.Triangles.size(); ++index)
			{
				const std::array<uint32_t, 3>& triangle = cloth.Triangles[index];
				for (size_t i = 0; i < 3; ++i)
				{
					// Each corner's share is weighted as Max's vertex normals are (by one over the squared lengths of
					// its two edges), which does not let the way quads are cut show in the shading.
					const glm::vec3 first = particles[triangle[(i + 1) % 3]] - particles[triangle[i]];
					const glm::vec3 second = particles[triangle[(i + 2) % 3]] - particles[triangle[i]];
					const float lengths = glm::dot(first, first) * glm::dot(second, second);
					if (lengths > 1e-18f)
					{
						normals[cloth.SourceGroup[cloth.SourceTriangles[index][i]]] +=
							glm::cross(first, second) / lengths;
					}
				}
			}
			for (uint32_t source = 0; source < bake.VertexCount; ++source)
			{
				bake.Positions.push_back(particles[cloth.SourceParticle[source]]);
				const glm::vec3& sum = normals[cloth.SourceGroup[source]];
				const float length = glm::length(sum);
				const size_t vertex = vertexOfSource[source];
				bake.Normals.push_back(
					length > 1e-9f                     ? sum / length
						: vertex < mesh.Normals.size() ? mesh.Normals[vertex]
													   : glm::vec3(0.0f, 0.0f, 1.0f));
			}
			for (const Constraint& edge : cloth.Stretch)
			{
				if (edge.Rest > 0.0f)
				{
					bake.LargestStretch = std::max(
						bake.LargestStretch, glm::distance(particles[edge.A], particles[edge.B]) / edge.Rest - 1.0f);
				}
			}
		}
	}

	Result<void> ValidateClothSettings(const ClothSettings& settings)
	{
		const auto within = [](float value, float minimum, float maximum) {
			return value >= minimum && value <= maximum; // false for NaN
		};
		const auto finite = [](const glm::vec3& value) {
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		};
		const auto turns = [within](const glm::quat& value) { return within(glm::length(value), 0.999f, 1.001f); };
		if (settings.Frames < 2 || settings.Frames > MaxClothFrames)
		{
			return Error(std::format("frames is from 2 to {}", MaxClothFrames));
		}
		if (!within(settings.FrameRate, 1.0f, 240.0f))
		{
			return Error("frameRate is from 1 to 240");
		}
		if (settings.Substeps < 1 || settings.Substeps > MaxClothSubsteps)
		{
			return Error(std::format("substeps is from 1 to {}", MaxClothSubsteps));
		}
		const std::array<std::tuple<std::string_view, float, float, float>, 10> numbers = { {
			{ "stiffness", settings.Stiffness, 0.0f, 1.0f },
			{ "bendStiffness", settings.BendStiffness, 0.0f, 1.0f },
			{ "maxStretch", settings.MaxStretch, 0.0f, 10.0f },
			{ "damping", settings.Damping, 0.0f, 100.0f },
			{ "gust", settings.Gust, 0.0f, 1.0f },
			{ "drag", settings.Drag, 0.0f, 100.0f },
			{ "thickness", settings.Thickness, 0.0f, 100.0f },
			{ "friction", settings.Friction, 0.0f, 1.0f },
			{ "warmup", settings.Warmup, 0.0f, MaxClothWarmup },
			{ "pinColor tolerance", settings.PinColor ? settings.PinColor->Tolerance : 0.0f, 0.0f, 1.0f },
		} };
		for (const auto& [name, value, minimum, maximum] : numbers)
		{
			if (!within(value, minimum, maximum))
			{
				return Error(std::format("{} is from {} to {}", name, minimum, maximum));
			}
		}
		if (!finite(settings.Gravity) || !finite(settings.Wind))
		{
			return Error("gravity and wind are finite");
		}
		if (settings.PinAbove && !std::isfinite(*settings.PinAbove))
		{
			return Error("pinAbove is finite");
		}
		if (settings.BlendFrames && *settings.BlendFrames > settings.Frames)
		{
			return Error("blendFrames is at most frames");
		}
		for (const ClothCollider& collider : settings.Colliders)
		{
			if (!finite(collider.Position) || !finite(collider.HalfExtents) || !std::isfinite(collider.Radius)
			    || !std::isfinite(collider.Height))
			{
				return Error("the values of a collider are finite");
			}
			if (collider.Radius <= 0.0f || collider.Height < 0.0f
			    || glm::any(glm::lessThanEqual(collider.HalfExtents, glm::vec3(0.0f))))
			{
				return Error("a collider has a radius and half extents above 0 and a height of 0 or more");
			}
			if (!turns(collider.Rotation) || !std::ranges::all_of(collider.Keys, turns, &ClothColliderKey::Rotation))
			{
				return Error("the rotations of a collider and its keys are unit quaternions");
			}
			for (size_t index = 0; index < collider.Keys.size(); ++index)
			{
				const ClothColliderKey& key = collider.Keys[index];
				if (!std::isfinite(key.Time) || !finite(key.Position)
				    || (index > 0 && !(key.Time > collider.Keys[index - 1].Time)))
				{
					return Error("the keys of a collider have finite positions and ascending times");
				}
			}
		}
		return {};
	}

	Result<std::optional<ClothBake>>
	BakeCloth(const MeshData& mesh, const ClothSettings& settings, const ClothProgress& progress)
	{
		if (Result<void> valid = ValidateClothSettings(settings); !valid)
		{
			return valid.GetError();
		}
		if (Result<void> valid = mesh.Validate(); !valid)
		{
			return valid.GetError();
		}
		if (mesh.Skin || !mesh.Morphs.empty())
		{
			return Error("cloth is baked from a mesh without a skin and without morph targets");
		}
		const size_t sources = mesh.GetSourceVertexCount();
		const uint32_t blend =
			settings.Loop ? std::min(settings.BlendFrames.value_or(settings.Frames / 4), settings.Frames) : 0;
		if (sources == 0 || uint64_t{ sources } * (settings.Frames + blend) > MaxClothSamples)
		{
			return Error(std::format(
				"{} vertices over {} frames are more than a bake holds ({} vertex frames)", sources,
				settings.Frames + blend, MaxClothSamples));
		}
		const auto warmup = static_cast<uint32_t>(settings.Warmup * settings.FrameRate + 0.5f);
		const uint32_t simulated = settings.Frames + blend;
		if (uint64_t{ sources } * (warmup + simulated) * settings.Substeps > MaxClothSteps)
		{
			return Error(std::format(
				"{} vertices over {} frames of {} substeps, warmup included, are more than a bake simulates ({} vertex "
				"steps)",
				sources, warmup + simulated, settings.Substeps, MaxClothSteps));
		}
		if (settings.PinColor && mesh.Colors.empty())
		{
			return Error("pinColor: the mesh has no vertex colours");
		}
		const Cloth cloth = BuildCloth(mesh, settings);
		if (cloth.Triangles.empty())
		{
			return Error("the mesh has no triangle with three different corners");
		}

		Simulator simulator(cloth, settings);
		const uint32_t total = warmup + simulated + blend;
		const size_t particles = cloth.Rest.size();
		std::vector<glm::vec3> frames;
		frames.reserve(particles * simulated);
		const auto goesOn = [&](uint32_t done) {
			return !progress || progress(static_cast<float>(done) / static_cast<float>(total));
		};
		for (uint32_t index = 0; index < warmup + simulated; ++index)
		{
			if (!goesOn(index))
			{
				return std::optional<ClothBake>();
			}
			const float time = (static_cast<float>(index) - static_cast<float>(warmup)) / settings.FrameRate;
			simulator.Advance(time);
			if (index >= warmup)
			{
				frames.insert(frames.end(), simulator.GetPositions().begin(), simulator.GetPositions().end());
			}
		}

		// A loop: its first frames fade from what followed its last one into what was simulated there, so that the way
		// from the last frame to the first is one the simulation took.
		for (uint32_t index = 0; index < blend; ++index)
		{
			if (!goesOn(warmup + simulated + index))
			{
				return std::optional<ClothBake>();
			}
			const float t = static_cast<float>(index) / static_cast<float>(blend);
			const std::span<const glm::vec3> after =
				std::span(frames).subspan((size_t{ settings.Frames } + index) * particles, particles);
			simulator.Blend(
				after, std::span(frames).subspan(index * particles, particles), t * t * (3.0f - 2.0f * t),
				static_cast<float>(index) / settings.FrameRate);
		}

		std::vector<size_t> vertexOfSource(sources, mesh.Positions.size());
		for (size_t vertex = mesh.Positions.size(); vertex-- > 0;)
		{
			vertexOfSource[mesh.GetSourceVertex(vertex)] = vertex;
		}
		ClothBake bake;
		bake.VertexCount = static_cast<uint32_t>(sources);
		bake.ParticleCount = static_cast<uint32_t>(particles);
		bake.PinnedCount = static_cast<uint32_t>(std::ranges::count(cloth.InverseMass, 0.0f));
		bake.Positions.reserve(sources * settings.Frames);
		bake.Normals.reserve(sources * settings.Frames);
		for (uint32_t index = 0; index < settings.Frames; ++index)
		{
			AppendFrame(bake, cloth, mesh, vertexOfSource, std::span(frames).subspan(index * particles, particles));
		}
		if (!goesOn(total))
		{
			return std::optional<ClothBake>();
		}
		return std::optional<ClothBake>(std::move(bake));
	}
}
