// SPDX-License-Identifier: GPL-3.0-or-later
// BotW-BetterVR on PS5: the pure parts of the reprojection diagnostics (runtime.cpp's submit and
// xrLocateViews): the render time a frame goes to Hmd2 with, the min/avg/max of the latch-to-display lateness the short
// state line prints, the landing-minus-render gap and head-pose probe lines, and the compose-to-display line.
#ifndef PS5_BETTERVR_FRAME_TIME_H
#define PS5_BETTERVR_FRAME_TIME_H

#include <cmath>
#include <cstdint>
#include <cstdio>

namespace ps5ft
{
	constexpr uint64_t kSlotUs = 16667;       // one 60 Hz display slot

	// 0 for a frame that landed on the slot its views were for (under half a slot late), 1 for one slot, 2 for more
	inline int GapSlots(int64_t gapUs)
	{
		return gapUs < (int64_t)(kSlotUs / 2) ? 0 : gapUs < (int64_t)(kSlotUs * 3 / 2) ? 1 : 2;
	}

	// The landing-minus-render gaps since the last Take, by slots and their average
	struct GapStats
	{
		uint32_t slots[3] = {0, 0, 0};
		double sumMs = 0;
		uint32_t count = 0;

		void Add(int64_t gapUs)
		{
			slots[GapSlots(gapUs)]++;
			sumMs += (double)gapUs / 1000.0;
			count++;
		}
		double AvgMs() const { return count ? sumMs / count : 0.0; }
		void Reset() { *this = GapStats{}; }
	};

	// b minus a in degrees, turned into -180..180
	inline double AngleDiffDegrees(double a, double b)
	{
		double d = std::fmod(b - a, 360.0);
		if (d > 180.0)
			d -= 360.0;
		else if (d < -180.0)
			d += 360.0;
		return d;
	}

	// A head pose (hmd2's quat: x x y z w) as yaw and pitch degrees: yaw about +y, positive turning left
	// (atan2(-forward.x, -forward.z), the hands' log line's), pitch positive looking up.
	inline void YawPitchDegrees(const float q[4], float& yaw, float& pitch)
	{
		const float x = q[0], y = q[1], z = q[2], w = q[3];
		const float fx = -2.0f * (x * z + w * y), fy = -2.0f * (y * z - w * x), fz = -(1.0f - 2.0f * (x * x + y * y));
		const float deg = 180.0f / 3.14159265f;
		yaw = std::atan2(-fx, -fz) * deg;
		pitch = std::asin(std::fmax(-1.0f, std::fmin(1.0f, fy))) * deg;
	}

	// The probe line: the tracker's head at the open slot's display time T and at T + one slot, as yaw/pitch degrees from its
	// head at the console clock's now (the tracker honours the time it is asked for when these grow with the horizon), and
	// the gap distribution. aheadMs is T minus now.
	inline int FormatProbe(char* out, size_t size, bool tracked, double aheadMs, const double slotDiff[2], const double nextDiff[2], const GapStats& gap)
	{
		char poses[128];
		if (tracked)
			std::snprintf(poses, sizeof(poses), "T (%+.1f ms) %+.2f/%+.2f, T+16.7 %+.2f/%+.2f", aheadMs, slotDiff[0], slotDiff[1], nextDiff[0], nextDiff[1]);
		else
			std::snprintf(poses, sizeof(poses), "no tracked pose");
		return std::snprintf(out, size, "Head probe: yaw/pitch deg from now to %s; landing minus render gap slots 0/1/more %u/%u/%u, avg %.1f ms (%u frames)", poses,
			(unsigned)gap.slots[0], (unsigned)gap.slots[1], (unsigned)gap.slots[2], gap.AvgMs(), (unsigned)gap.count);
	}

	// The render time a frame is submitted with, kept inside what the display can still use: no earlier than one display
	// period plus the largest latch-to-display lateness measured so far (ms) before the landing slot. An older time (a kept
	// pair, a still head's match) would ask Hmd2 to re-aim from a moment far in the past. 0 (not known) stays 0.
	inline uint64_t ClampRenderTimeUs(uint64_t renderTimeUs, uint64_t landingTimeUs, uint64_t periodUs, double maxLatchToDisplayMs, bool* clamped)
	{
		*clamped = false;
		if (renderTimeUs == 0 || landingTimeUs == 0)
			return renderTimeUs;
		const double window = (double)periodUs + (maxLatchToDisplayMs > 0.0 ? maxLatchToDisplayMs * 1000.0 : 0.0);
		const uint64_t windowUs = window >= (double)landingTimeUs ? landingTimeUs : (uint64_t)window;
		const uint64_t earliest = landingTimeUs - windowUs;
		if (renderTimeUs >= earliest)
			return renderTimeUs;
		*clamped = true;
		return earliest;
	}

	// The same eye render: x and z within a hundredth of a millimetre and the orientation within about 0.08 degrees (y is left
	// out because BetterVR lifts the views it renders from to a seated eye height, runtime.cpp's xrEndFrame). q is x, y, z, w.
	inline bool SameEyePose(float ax, float az, const float aq[4], float bx, float bz, const float bq[4])
	{
		if (std::fabs(ax - bx) >= 1e-5f || std::fabs(az - bz) >= 1e-5f)
			return false;
		const float dot = aq[0] * bq[0] + aq[1] * bq[1] + aq[2] * bq[2] + aq[3] * bq[3];
		return std::fabs(dot) > 1.0f - 1e-6f;
	}

	// The index of the newest entry of a ring (`next` is the slot written next) that `match` accepts, or -1. Newest first, so
	// a head that stood still and filled the ring with one pose still finds the entry it was located with last.
	template <class Entry, class Match>
	inline int NewestMatch(const Entry* ring, int size, int next, Match match)
	{
		for (int i = 1; i <= size; i++)
		{
			const int index = ((next - i) % size + size) % size;
			if (match(ring[index]))
				return index;
		}
		return -1;
	}

	// min/avg/max of a lateness in milliseconds over the frames since the last Take
	struct Lateness
	{
		double min = 0, max = 0, sum = 0;
		uint32_t count = 0;

		void Add(double ms)
		{
			if (count == 0 || ms < min)
				min = ms;
			if (count == 0 || ms > max)
				max = ms;
			sum += ms;
			count++;
		}
		double Avg() const { return count ? sum / count : 0.0; }
		void Reset() { *this = Lateness{}; }
	};

	// The latch-to-display lateness (ms) of a frame: its display time minus the wall time its views were located at, both
	// on the console clock in us. Negative when the time is before the latch.
	inline double LatenessMs(uint64_t displayTimeUs, uint64_t latchAtUs)
	{
		return ((double)displayTimeUs - (double)latchAtUs) / 1000.0;
	}

	// "render 12.3/15.0/20.1, landing 12.3/20.0/30.1 (590 frames)", or "no frame with a latch time" when there is none
	inline int FormatLateness(char* out, size_t size, const Lateness& render, const Lateness& landing)
	{
		if (render.count == 0 || landing.count == 0)
			return std::snprintf(out, size, "no frame with a latch time");
		return std::snprintf(out, size, "render %.1f/%.1f/%.1f, landing %.1f/%.1f/%.1f (%u frames)", render.min, render.Avg(), render.max,
			landing.min, landing.Avg(), landing.max, (unsigned)render.count);
	}
	// "compose to display ms min/avg/max 12.3/15.0/20.1 (590 frames)", or "no frame" when there is none: when the compose of
	// a frame was submitted against the display time of the slot it landed in, for the frames since the last Take
	inline int FormatComposeToDisplay(char* out, size_t size, const Lateness& lateness)
	{
		if (lateness.count == 0)
			return std::snprintf(out, size, "Compose to display ms min/avg/max: no frame");
		return std::snprintf(out, size, "Compose to display ms min/avg/max: %.1f/%.1f/%.1f (%u frames)", lateness.min, lateness.Avg(), lateness.max,
			(unsigned)lateness.count);
	}
}

#endif
