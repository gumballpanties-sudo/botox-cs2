#pragma once

#include <algorithm>
#include <cmath>

// blockbot steering, no game types: tools\block_bot_check.bat runs it offline
namespace BlockMath
{
	struct V2
	{
		float x = 0.f, y = 0.f;
	};

	// two 32 wide hulls touch with the centres this far apart on an axis
	constexpr float HULLS = 32.f;
	constexpr float SPARE = 2.f;
	// csgo: 10/s pull toward the spot
	constexpr float PULL_GAIN = 10.f;

	// Velocity of another player from where it was drawn: cs2 sends the velocity of your own pawn only.
	class Track
	{
	public:
		void Reset() { count = 0; }

		void Add(double time, V2 at)
		{
			if (count)
			{
				const Sample& last = samples[count - 1];
				const double dt = time - last.Time;
				if (dt < 0.004)
					return;
				// a gap or a teleport
				if (dt > 0.25 || std::hypot(at.x - last.At.x, at.y - last.At.y) > 64.f + 3500.f * dt)
					Reset();
			}
			if (count == SIZE)
			{
				std::copy(samples + 1, samples + SIZE, samples);
				count--;
			}
			samples[count++] = { time, at };
		}

		// average over the last `window` s
		bool Velocity(double window, V2& out) const
		{
			if (count < 2)
				return false;
			const Sample& now = samples[count - 1];
			int from = count - 2;
			while (from > 0 && now.Time - samples[from].Time < window)
				from--;
			const double dt = now.Time - samples[from].Time;
			if (dt < 0.025)
				return false;
			out = { static_cast<float>((now.At.x - samples[from].At.x) / dt), static_cast<float>((now.At.y - samples[from].At.y) / dt) };
			return true;
		}

	private:
		struct Sample
		{
			double Time = 0.;
			V2 At;
		};
		static constexpr int SIZE = 48;
		Sample samples[SIZE];
		int count = 0;
	};

	// does the way from -> to run through the hull at `box`
	inline bool Crosses(V2 from, V2 to, V2 box)
	{
		float enter = 0.f, leave = 1.f;
		const float start[2] = { from.x - box.x, from.y - box.y };
		const float way[2] = { to.x - from.x, to.y - from.y };
		constexpr float half = HULLS - 0.5f;
		for (int i = 0; i < 2; i++)
		{
			if (std::fabs(way[i]) < 0.001f)
			{
				if (std::fabs(start[i]) >= half)
					return false;
				continue;
			}
			const float a = (-half - start[i]) / way[i], b = (half - start[i]) / way[i];
			enter = (std::max)(enter, (std::min)(a, b));
			leave = (std::min)(leave, (std::max)(a, b));
		}
		return enter < leave;
	}

	// the last ~4 cmds = its speed now; longer = where it is going through its sidesteps
	constexpr double SPEED_WINDOW = 0.055, HEADING_WINDOW = 0.6;

	struct Goal
	{
		V2 At, Speed; // the spot and how fast it moves
	};

	// Where to stand: right in front of where the target is heading (standing still: its side facing you). Behind it: past its
	// side first, straight on only runs into its back. In its way: hold the ground, at its own speed you only run ahead of it.
	inline Goal Block(V2 me, V2 target, V2 velocity, V2 heading)
	{
		// turned round: the old way is over
		if (heading.x * velocity.x + heading.y * velocity.y < 0.f)
			heading = velocity;
		const float speed = std::hypot(heading.x, heading.y);
		const V2 rel{ me.x - target.x, me.y - target.y };
		V2 dir = speed > 20.f ? heading : rel;
		const float len = std::hypot(dir.x, dir.y);
		dir = len > 0.001f ? V2{ dir.x / len, dir.y / len } : V2{ 1.f, 0.f };

		const float ax = std::fabs(dir.x), ay = std::fabs(dir.y);
		const float ahead = HULLS / (std::max)(ax, ay) + SPARE;
		const V2 front{ target.x + dir.x * ahead, target.y + dir.y * ahead };
		if (Crosses(me, front, target))
		{
			// ponytail: the side you are on, walls not looked at; trace both sides if it picks the wall side
			const float side = (HULLS * (ax + ay) + SPARE) * (rel.y * dir.x - rel.x * dir.y < 0.f ? -1.f : 1.f);
			return { { front.x - dir.y * side, front.y + dir.x * side }, velocity };
		}

		const float along = rel.x * dir.x + rel.y * dir.y;
		const V2 way{ target.x + dir.x * (along + HULLS), target.y + dir.y * (along + HULLS) };
		if (along <= 0.f || !Crosses(target, way, me))
			return { front, velocity };

		// toward it and sideways with it, never back off
		const float into = velocity.x * dir.x + velocity.y * dir.y;
		const float back = (std::max)(ahead - along, 0.f);
		return { { front.x - dir.x * back, front.y - dir.y * back }, { velocity.x - dir.x * into, velocity.y - dir.y * into } };
	}

	// forward / left of the cmd. csgo: wish = 2 * want - own velocity. Cut by length: cut per axis it points elsewhere
	inline V2 Move(V2 me, V2 own, Goal goal, float yaw, float maxSpeed)
	{
		const float wishX = (goal.Speed.x + (goal.At.x - me.x) * PULL_GAIN) * 2.f - own.x;
		const float wishY = (goal.Speed.y + (goal.At.y - me.y) * PULL_GAIN) * 2.f - own.y;
		const float scale = 1.f / (std::max)({ maxSpeed, std::hypot(wishX, wishY), 1.f });
		return { (std::cos(yaw) * wishX + std::sin(yaw) * wishY) * scale, (-std::sin(yaw) * wishX + std::cos(yaw) * wishY) * scale };
	}
}
