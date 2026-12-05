#pragma once

// Ways to steer a fall so that it meets an edge and goes on (an edgebug), pawsockshook's own. A way is a direction and for how many
// ticks a key is pressed into it (the server rounds the input to whole keys: a part of a key does nothing; a part of a tick is the
// tick's key turned off the direction). Between a way that lands on something and one that falls past it there is one that lands
// within its last units and slides off in the same tick: that is the edgebug, found by halving the way between the two.
// SOLACE_PORT.md section 13.

#include "air_model.h"

namespace EdgeRoute
{
	struct Way
	{
		float X = 0.f, Y = 0.f;       // unit, flat
		float Amount = 0.f;           // ticks of it, 0: nothing pressed
		float Turn = 0.f;             // degrees a tick (your own strafe)
		bool Duck = false;
		bool Best = false;            // not pressed straight into it: every tick into what gives the most speed that way
		float Bend = 0.f;             // interium's magic angle: degrees off X / Y at the window's end, shaped by the curve
		int BendTicks = 0;            // the window
		int BendDone = 0;             // ticks of it already gone
		uint8_t Method = 0;           // 0 plain / steered, 1 magic strafe (your strafe bent), 2 rage strafe
	};

	// interium's magic formula: 0 linear, 1 ease out, 2 ease in, 3 ease in out, 4 hyperbolic; p in 0..1
	float Curve(int kind, float p);

	enum class End : uint8_t
	{
		Falls,   // nothing met within the ticks
		Lands,
		Edge,    // the fall stopped and goes on in the air
		Other    // stuck, or slowed down by a wall or a slope
	};

	struct Outcome
	{
		End What = End::Falls;
		int Tick = 0;                 // the tick it happens in, 1 = the next
		float LandZ = 0.f;
		float VelocityBefore = 0.f;
		Vector3D Origin;              // after the first tick (what the next command has to find)
		Vector3D Velocity;
		AirModel::Player Player;      // at the end
	};

	struct Search
	{
		AirModel::Rules Air;
		AirModel::Player Start;
		int Ticks = 64;
		float MinFall = 100.f;        // a fall worth stopping
		double UntilMs = 0.0;         // the clock's value to stop at
		int Ways = 0;                 // tried
		bool OutOfTime = false;
	};

	double Clock();

	// the whole way
	Outcome Run(Search& search, const Way& way);

	struct Found
	{
		Way Path;
		Outcome End;
	};

	// The ways around the ones given (the first that is an edge as it is, else the steered ones nearest to them). `first`: the
	// direction to begin with, another one every command when there is not the time for all. `steer` false: the given ways only
	// (no key you did not press). Up to `want` edges go into `found`. False: none.
	bool Find(Search& search, const Way* plain, int count, int first, bool steer, int want, std::vector<Found>& found);

	// interium's methods: `base` bent from -`most` to +`most` degrees (`samples` of them, then halved between two that end
	// differently), at most `maxWays` runs. Up to `want` edges go into `found`.
	bool Sweep(Search& search, const Way& base, float most, int samples, int maxWays, int want, std::vector<Found>& found);

	// a tick of it is done
	Way After(const Way& way);

	// near a way that was one (the player ended a hair elsewhere): the amounts and directions around it (`steer` false: only
	// the way itself again)
	bool Mend(Search& search, const Way& was, bool steer, Way& way, Outcome& outcome);

	// the direction a tick of a way presses into (false: nothing)
	bool Push(const AirModel::Rules& world, const AirModel::Player& player, const Way& way, int tick, float& x, float& y);
}
