// SPDX-License-Identifier: GPL-3.0-or-later
// BotW-BetterVR on PS5: the pure parts of the Reprojection (Debug) card's Frame Time and Pose Test rows
// (runtime.cpp's submit): which display time a frame goes to Hmd2 with, the yaw the Pose Test adds to the pose handed
// over, and the min/avg/max of the latch-to-display lateness the short state line prints.
#ifndef PS5_BETTERVR_FRAME_TIME_H
#define PS5_BETTERVR_FRAME_TIME_H

#include <cmath>
#include <cstdint>
#include <cstdio>

namespace ps5ft
{
	// The Pose Test row: how many degrees of yaw the pose handed to Hmd2 with the frame is turned by while it is on
	constexpr float kPoseTestYawDegrees = 10.0f;

	// The display time (us, the console clock) a frame is submitted with. Render is the time the frame's views were
	// located with, the one its pose was predicted for (hmd2.h: render from exactly these values and this display
	// time); Landing is the display time of the Hmd2 frame it lands on, which earlier builds submitted. 0 means the
	// render time is not known: the landing time is used. A result of 0 asks hmd2 for the landing time itself.
	inline uint64_t SubmitTimeUs(bool render, uint64_t renderTimeUs)
	{
		return render ? renderTimeUs : 0;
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

	// q (x, y, z, w) turned by `degrees` about +y, applied after q (the world's yaw): out = yaw * q, normalised
	inline void YawedQuat(const float q[4], float degrees, float out[4])
	{
		const float half = degrees * 3.14159265358979f / 360.0f;
		const float s = std::sin(half), c = std::cos(half);
		const float x = c * q[0] + s * q[2];
		const float y = c * q[1] + s * q[3];
		const float z = c * q[2] - s * q[0];
		const float w = c * q[3] - s * q[1];
		const float length = std::sqrt(x * x + y * y + z * z + w * w);
		const float scale = length > 0.0f ? 1.0f / length : 1.0f;
		out[0] = x * scale, out[1] = y * scale, out[2] = z * scale, out[3] = w * scale;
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
}

#endif
