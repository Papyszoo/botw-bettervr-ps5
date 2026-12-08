// SPDX-License-Identifier: GPL-3.0-or-later
// PS5-ECAM: Settings > VR's ladders (port/frontend/shell/vr_settings.cpp), in a header of their own
// so a host test reads them without the shell (tools/tests/test-vr-choices.cpp). The numbers come
// from BetterVR's in-game menu, which is the same app in the headset: the height slider is
// -0.5…+1.0 m (imgui_menus.cpp:1053), the menu distance 0.5…2.5 m and the size 0.4…1.75x
// (utils/mod_settings.h:675-676). The grip's +32° is the default the runtime uses when
// bettervr.json has no gripPitch (port/bettervr/xr/runtime.cpp:2657), so the row offers the value
// the game uses and shows it when the key is absent.

#pragma once
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace ps5vr
{
	// height: BetterVR's in-game menu reaches -0.5…+1.0 m; the ladder is 5 cm steps
	inline constexpr int kHeightMinCm = -50;
	inline constexpr int kHeightMaxCm = 100;
	inline constexpr int kHeightStepCm = 5;

	// BetterVR's in-game minimum first, then the ladder the title screen had
	inline constexpr float kHudDistances[] = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 1.85f, 2.0f, 2.25f, 2.5f};
	inline constexpr float kHudSizes[] = {0.4f, 0.5f, 0.6f, 0.7f, 0.85f, 1.0f, 1.25f, 1.5f, 1.75f};

	// the Sense controllers' grip pitch: -45…+45 in 5° steps, and +32 (runtime.cpp:2657's default)
	inline constexpr int kGripAngles[] = {-45, -40, -35, -30, -25, -20, -15, -10, -5, 0, 5, 10, 15, 20, 25, 30, 32, 35, 40, 45};
	// the aim pitch keeps its 0° default (runtime.cpp:2658), so its ladder has no +32
	inline constexpr int kAimAngles[] = {-45, -40, -35, -30, -25, -20, -15, -10, -5, 0, 5, 10, 15, 20, 25, 30, 35, 40, 45};

	// the entry nearest a stored value, first one on a tie
	template <size_t N>
	int Nearest(const float (&values)[N], float value)
	{
		int best = 0;
		for (int i = 1; i < (int)N; i++)
			if (std::fabs(values[i] - value) < std::fabs(values[best] - value))
				best = i;
		return best;
	}
	template <size_t N>
	int Nearest(const int (&values)[N], int value)
	{
		int best = 0;
		for (int i = 1; i < (int)N; i++)
			if (std::abs(values[i] - value) < std::abs(values[best] - value))
				best = i;
		return best;
	}

	inline std::string Degrees(int degrees)
	{
		if (degrees == 0)
			return "0°";
		char text[16];
		std::snprintf(text, sizeof(text), "%+d°", degrees);
		return text;
	}
	template <size_t N>
	inline std::vector<std::string> Degrees(const int (&values)[N])
	{
		std::vector<std::string> options;
		for (int value : values)
			options.push_back(Degrees(value));
		return options;
	}
	inline std::vector<std::string> GripDegrees() { return Degrees(kGripAngles); }
	inline std::vector<std::string> AimDegrees() { return Degrees(kAimAngles); }

	inline std::vector<std::string> Centimetres()
	{
		std::vector<std::string> options;
		char text[16];
		for (int cm = kHeightMinCm; cm <= kHeightMaxCm; cm += kHeightStepCm)
		{
			if (cm == 0)
			{
				options.push_back("0 cm");
				continue;
			}
			std::snprintf(text, sizeof(text), "%+d cm", cm);
			options.push_back(text);
		}
		return options;
	}

	inline std::vector<std::string> HudDistances()
	{
		std::vector<std::string> options;
		char text[16];
		for (float distance : kHudDistances)
		{
			std::snprintf(text, sizeof(text), "%.2f m", distance);
			options.push_back(text);
		}
		return options;
	}
	inline std::vector<std::string> HudSizes()
	{
		std::vector<std::string> options;
		char text[16];
		for (float size : kHudSizes)
		{
			std::snprintf(text, sizeof(text), "%d%%", (int)std::lround(size * 100));
			options.push_back(text);
		}
		return options;
	}

	// the height row's index for a stored metres value: the ladder starts at -50 cm (10 entries below 0)
	inline int HeightIndex(float metres) { return (int)std::lround(metres * 100 / kHeightStepCm) + 10; }
	inline float HeightValue(int index) { return (index - 10) * (kHeightStepCm / 100.0f); }

	// the angle rows' index for a stored value; a key that is absent comes in as the runtime's default
	inline int GripIndex(float degrees) { return Nearest(kGripAngles, (int)std::lround(degrees)); }
	inline int AimIndex(float degrees) { return Nearest(kAimAngles, (int)std::lround(degrees)); }
}
