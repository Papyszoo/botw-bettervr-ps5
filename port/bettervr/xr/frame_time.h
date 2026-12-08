// SPDX-License-Identifier: GPL-3.0-or-later
// BotW-BetterVR on PS5: the pure parts of the Reprojection (Debug) card's Frame Time and Head Pose rows
// (runtime.cpp's submit and xrLocateViews): which display time a frame goes to Hmd2 with, how far ahead of the open slot
// the Landing head pose looks, the min/avg/max of the latch-to-display lateness the short state line prints, and the
// landing-minus-render gap and head-pose probe lines, the compose-to-display line, the Late Warp row's rotation and its line, and the Hold Test's steps.
#ifndef PS5_BETTERVR_FRAME_TIME_H
#define PS5_BETTERVR_FRAME_TIME_H

#include <cmath>
#include <cstdint>
#include <cstdio>

namespace ps5ft
{
	// The Head Pose row (session only): which head pose xrLocateViews gives the game's eyes. Latch Slot is the pose predicted
	// for the display time of the open Hmd2 frame (every build so far); Landing looks a lead further ahead, the measured gap
	// between the slot a frame lands on and the slot its views were located for; Begin Pose is the pose Hmd2 itself
	// recorded when it began the open frame.
	enum class HeadPose : int
	{
		LatchSlot = 0,
		Landing = 1,
		BeginPose = 2
	};
	constexpr int kHeadPoseCount = 3;
	constexpr uint64_t kSlotUs = 16667;       // one 60 Hz display slot
	constexpr uint64_t kMaxLeadUs = 8300;     // the Landing lead never exceeds 8.3 ms
	constexpr int64_t kLeadIgnoreGapUs = 4 * (int64_t)kSlotUs; // a gap this long is a kept or stale pair, not a late landing

	inline HeadPose HeadPoseFromValue(int value)
	{
		return value == 1 ? HeadPose::Landing : value == 2 ? HeadPose::BeginPose : HeadPose::LatchSlot;
	}

	inline const char* HeadPoseName(HeadPose mode)
	{
		return mode == HeadPose::Landing ? "Landing" : mode == HeadPose::BeginPose ? "Begin Pose" : "Latch Slot";
	}

	// The Glow Test row (session only), a diagnostic for the red floor glow in Vah Ruta: what the pack's per-eye rewrites leave
	// out or change. Off is every build so far.
	enum class GlowTest : int
	{
		Off = 0,
		SkipLightRow6 = 1,
		SkipParticleRewrite = 2,
		LightRow6PerEye = 3
	};
	constexpr int kGlowTestCount = 4;

	inline GlowTest GlowTestFromValue(int value)
	{
		return value == 1 ? GlowTest::SkipLightRow6 : value == 2 ? GlowTest::SkipParticleRewrite : value == 3 ? GlowTest::LightRow6PerEye : GlowTest::Off;
	}

	inline const char* GlowTestName(GlowTest mode)
	{
		return mode == GlowTest::SkipLightRow6 ? "Skip Light Row 6" : mode == GlowTest::SkipParticleRewrite ? "Skip Particle Rewrite"
			: mode == GlowTest::LightRow6PerEye ? "Light Row 6 Per Eye" : "Off";
	}

	// The Beast Clouds row (session only), a diagnostic for the soft green circle in Vah Ruta at night: which view the cloud layers
	// recorded in a Divine Beast's background frame are written with. Main View is every build so far.
	enum class BeastClouds : int
	{
		MainView = 0,
		Recorded = 1,
		BackdropView = 2
	};
	constexpr int kBeastCloudsCount = 3;

	inline BeastClouds BeastCloudsFromValue(int value)
	{
		return value == 1 ? BeastClouds::Recorded : value == 2 ? BeastClouds::BackdropView : BeastClouds::MainView;
	}

	inline const char* BeastCloudsName(BeastClouds mode)
	{
		return mode == BeastClouds::Recorded ? "Recorded" : mode == BeastClouds::BackdropView ? "Backdrop View" : "Main View";
	}

	// The host's answer to the pack's cloud recalc inside a Beast: 0 the main eye view, 1 keep the recorded view, 2 the background
	// eye view. Backdrop View falls back to the main view while no background view has been written yet.
	inline int BeastCloudsAnswer(BeastClouds mode, bool haveBackdropView)
	{
		return mode == BeastClouds::Recorded ? 1 : mode == BeastClouds::BackdropView && haveBackdropView ? 2 : 0;
	}

	// How far past the open slot's display time the eyes' pose is asked for (us): the measured landing gap, held to the cap,
	// in Landing mode only
	inline uint64_t LeadUs(HeadPose mode, uint64_t measuredUs)
	{
		return mode == HeadPose::Landing ? (measuredUs < kMaxLeadUs ? measuredUs : kMaxLeadUs) : 0;
	}

	// The measured lead after a frame whose landing slot came `gapUs` after the slot its views were located for: an average
	// of about 8 frames of the gap, held between 0 and the cap. A gap of several slots (a kept pair) is left out.
	inline uint64_t NextLeadUs(uint64_t leadUs, int64_t gapUs)
	{
		if (gapUs > kLeadIgnoreGapUs)
			return leadUs;
		const int64_t sample = gapUs < 0 ? 0 : gapUs > (int64_t)kMaxLeadUs ? (int64_t)kMaxLeadUs : gapUs;
		const int64_t next = (int64_t)leadUs + (sample - (int64_t)leadUs) / 8;
		return next < 0 ? 0 : next > (int64_t)kMaxLeadUs ? kMaxLeadUs : (uint64_t)next;
	}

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

	// The Late Warp row (Reprojection (Debug) card, session only): with it On, xrEndFrame asks the tracker for the head again
	// just before it records the compose, for the display time of the slot the picture lands in, and compose.comp turns each
	// eye's picture by the rotation from the pose it was rendered from to that fresh pose (rotation only; a head that moved
	// sideways is not corrected). The fresh pose and time go to Hmd2 with the picture. Quaternions are x, y, z, w.
	// The rotation that takes a direction in the fresh head's frame to the same direction in the render head's frame:
	// conj(render) * fresh, unit length, w >= 0 (the shortest turn). Seat and tracker frame cancel: both are tracker poses.
	inline void WarpDelta(const float render[4], const float fresh[4], float delta[4])
	{
		const float a[4] = {-render[0], -render[1], -render[2], render[3]};
		const float* b = fresh;
		float q[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
			a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
		const float length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
		const float sign = q[3] < 0.0f ? -1.0f : 1.0f;
		for (int i = 0; i < 4; i++)
			delta[i] = length > 0.0f ? q[i] * sign / length : (i == 3 ? 1.0f : 0.0f);
	}

	// A fresh pose Late Warp may use: every component of its quaternion and of its position (both go to Hmd2 with the picture)
	// is a finite number
	inline bool WarpPoseFinite(const float quat[4], const float pos[3])
	{
		return std::isfinite(quat[0]) && std::isfinite(quat[1]) && std::isfinite(quat[2]) && std::isfinite(quat[3]) && std::isfinite(pos[0])
			&& std::isfinite(pos[1]) && std::isfinite(pos[2]);
	}

	// Whether Late Warp is tried for a frame: the row and Reprojection are on, the compose is stereo with both eyes' pictures,
	// the render pose is known (found: in the ring, or kept from when a re-shown pair was published, which is turned from its
	// own render pose), the pair is not a stale one drawn as the HUD quad's frame, not a mono picture, and the headset is up
	inline bool WarpFrameWanted(bool rowOn, bool reprojectionOn, bool stereo, bool bothEyes, bool found, bool stalePair, bool monoViews, bool hmdUp)
	{
		return rowOn && reprojectionOn && stereo && bothEyes && found && !stalePair && !monoViews && hmdUp;
	}

	// the angle of a WarpDelta, in degrees
	inline double WarpAngleDegrees(const float delta[4])
	{
		const double axis = std::sqrt((double)delta[0] * delta[0] + (double)delta[1] * delta[1] + (double)delta[2] * delta[2]);
		return 2.0 * std::atan2(axis, std::fabs((double)delta[3])) * 180.0 / 3.14159265358979323846;
	}

	// Where in the picture an output pixel of one eye is taken from, as the picture's UV (0 to 1 across the eye; compose.comp's
	// warpUv is this function). (u, v) is the output pixel, tl, tr, tu, td the eye's tangents (left and down are negative):
	// the pixel's ray (tl + (tr - tl) u, tu + (td - tu) v, -1) is turned by `delta` into the picture's frame and read back
	// as a UV through the same projection; outside the picture the UV is held at its edge. A ray that turns to the side of
	// the picture's eye or behind it keeps (u, v).
	inline void WarpSource(const float delta[4], float tl, float tr, float tu, float td, float u, float v, float* su, float* sv)
	{
		const float d[3] = {tl + (tr - tl) * u, tu + (td - tu) * v, -1.0f};
		const float t[3] = {2.0f * (delta[1] * d[2] - delta[2] * d[1]), 2.0f * (delta[2] * d[0] - delta[0] * d[2]), 2.0f * (delta[0] * d[1] - delta[1] * d[0])};
		const float r[3] = {d[0] + delta[3] * t[0] + (delta[1] * t[2] - delta[2] * t[1]), d[1] + delta[3] * t[1] + (delta[2] * t[0] - delta[0] * t[2]),
			d[2] + delta[3] * t[2] + (delta[0] * t[1] - delta[1] * t[0])};
		if (!(r[2] < -0.01f))
		{
			*su = u, *sv = v;
			return;
		}
		const float x = r[0] / -r[2], y = r[1] / -r[2];
		const float outU = (x - tl) / (tr - tl), outV = (tu - y) / (tu - td);
		*su = outU < 0.0f ? 0.0f : outU > 1.0f ? 1.0f : outU;
		*sv = outV < 0.0f ? 0.0f : outV > 1.0f ? 1.0f : outV;
	}

	// The two eyes' fields of view are the shader's one set of four tangents (out, in, up, down) when the left eye's left edge
	// is the right eye's right one and the other way round, with the same up and down; tl, tr, tu, td are each eye's own.
	inline bool WarpFovMirrored(const float tl[2], const float tr[2], const float tu[2], const float td[2])
	{
		return std::fabs(tl[0] + tr[1]) < 1e-3f && std::fabs(tr[0] + tl[1]) < 1e-3f && std::fabs(tu[0] - tu[1]) < 1e-3f && std::fabs(td[0] - td[1]) < 1e-3f;
	}

	// The frames Late Warp turned in the 600 since the last Take: their warp angle and how far ahead of the display the fresh
	// pose was asked for (ms, query to the slot's display time)
	struct WarpStats
	{
		uint32_t count = 0;
		double sumDegrees = 0, maxDegrees = 0;
		Lateness horizon;

		void Add(double degrees, double horizonMs)
		{
			if (count == 0 || degrees > maxDegrees)
				maxDegrees = degrees;
			sumDegrees += degrees;
			horizon.Add(horizonMs);
			count++;
		}
		void Reset() { *this = WarpStats{}; }
	};

	// "Late Warp: on, warp angle deg avg/max 0.62/3.10, fresh pose horizon ms avg/max 14.8/21.0 (590 of 600 frames)"
	inline int FormatLateWarp(char* out, size_t size, const WarpStats& stats, uint32_t frames)
	{
		if (stats.count == 0)
			return std::snprintf(out, size, "Late Warp: on, no frame was warped in these %u", (unsigned)frames);
		return std::snprintf(out, size, "Late Warp: on, warp angle deg avg/max %.2f/%.2f, fresh pose horizon ms avg/max %.1f/%.1f (%u of %u frames)",
			stats.sumDegrees / stats.count, stats.maxDegrees, stats.horizon.Avg(), stats.horizon.max, (unsigned)stats.count, (unsigned)frames);
	}

	// The Hold Test button (Reprojection (Debug) card): for kHoldUs the last complete stereo picture is submitted again with
	// its own render pose and time, and no new game frame reaches the headset (the game keeps running); then frames go
	// out as before. A press waits (`armed`) for a frame that is a complete stereo picture with a known render pose, so the
	// menu can be closed first; that frame is submitted as always and is the one held.
	constexpr uint64_t kHoldUs = 5'000'000;

	struct HoldState
	{
		bool armed = false;   // pressed, waiting for the first stereo frame
		bool holding = false; // the picture of the frame that started it is being shown again
		uint64_t untilUs = 0; // the console clock time the hold ends at
	};

	enum class HoldAction
	{
		Submit,  // the frame goes out as without a hold
		Start,   // the frame goes out as always and is the picture held from the next frame on
		Repeat,  // the frame's own picture is dropped: the held one is submitted again
		End,     // the 5 s are over: the frame goes out as always
		Abort    // the frame is not a stereo picture (the menu or a cutscene): it goes out as always
	};

	// One frame's step. `press` is a Hold Test press since the last step, `holdable` whether this frame is a complete stereo
	// picture with a known render pose, `nowUs` the console clock.
	inline HoldAction HoldStep(HoldState& hold, bool press, bool holdable, uint64_t nowUs)
	{
		if (press && !hold.holding)
			hold.armed = true;
		if (hold.holding)
		{
			if (!holdable)
			{
				hold.holding = false;
				return HoldAction::Abort;
			}
			if (nowUs >= hold.untilUs)
			{
				hold.holding = false;
				return HoldAction::End;
			}
			return HoldAction::Repeat;
		}
		if (hold.armed && holdable)
		{
			hold.armed = false;
			hold.holding = true;
			hold.untilUs = nowUs + kHoldUs;
			return HoldAction::Start;
		}
		return HoldAction::Submit;
	}

	// the frame that was to start a hold did not reach Hmd2: the press stays armed for the next stereo frame
	inline void HoldStartFailed(HoldState& hold)
	{
		hold.holding = false;
		hold.armed = true;
	}
}

#endif
