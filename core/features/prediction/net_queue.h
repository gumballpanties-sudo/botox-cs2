#pragma once

// pure parts of the high ping cmd queue (prediction.cpp); tools\net_queue_check.bat runs them offline
namespace net_queue
{
	struct Hold
	{
		bool Applied = false;
		float User = 0.f; // the queue length the user / cl_net_buffer_ticks set
		float Set = 0.f;  // what we last wrote
	};

	// the value to write while holding at least `ticks`: never below the user's own value, and a value the game wrote since our
	// last write (the user changed cl_net_buffer_ticks) becomes the user's value
	inline float Take(Hold& hold, float value, float ticks)
	{
		if (!hold.Applied || value != hold.Set)
			hold.User = value;
		hold.Applied = true;
		hold.Set = hold.User > ticks ? hold.User : ticks;
		return hold.Set;
	}

	// the value to write when letting go: the user's, unless the game wrote its own meanwhile
	inline float Release(Hold& hold, float value)
	{
		hold.Applied = false;
		return value == hold.Set ? hold.User : value;
	}

	// the first acked cmd not looked at yet: start after `executed` on the first look, a reconnect (numbers went back) or a stall
	// of more than 128 cmds
	inline int FirstUnchecked(int lastChecked, int executed)
	{
		return executed < lastChecked || executed - lastChecked > 128 ? executed + 1 : lastChecked + 1;
	}

	// automatic queue length (0..2 ticks, the server's cap): up at once, down one step per quiet window; a step down that
	// substitutes undo within the window doubles it (19:17-19:25 log: 2 -> 1 at ping 59 came back 3-34 s later, 3 times)
	struct Auto
	{
		int Level = 0;
		double LastRaise = -1e9;   // s
		double LastTrouble = -1e9; // s: last raise or substitute
		double LastDrop = -1e9;    // s
		double Quiet = 60.0;       // s
	};

	// round trip -> ticks: jitter grows with distance; 1 tick = 15.6 ms on top of the engine's 5 ms margin
	inline int PingTier(int ping)
	{
		return ping >= 80 ? 2 : ping >= 35 ? 1 : 0;
	}

	inline int Step(Auto& a, double now, int ping, bool substituted)
	{
		int want = PingTier(ping);
		if (substituted)
		{
			a.LastTrouble = now;
			// after a raise the client clock needs a few seconds to build the deeper queue: substitutes then are not new trouble
			if (now - a.LastRaise >= 5.0 && a.Level + 1 > want)
				want = a.Level + 1;
		}
		if (want > 2)
			want = 2;
		if (want > a.Level)
		{
			if (substituted && now - a.LastDrop < a.Quiet)
				a.Quiet = a.Quiet * 2.0 < 960.0 ? a.Quiet * 2.0 : 960.0;
			a.Level = want;
			a.LastRaise = a.LastTrouble = now;
		}
		else if (want < a.Level && now - a.LastTrouble >= a.Quiet)
		{
			--a.Level;
			a.LastTrouble = a.LastDrop = now;
		}
		return a.Level;
	}
}
