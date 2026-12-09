// SPDX-License-Identifier: GPL-3.0-or-later
// Settings > VR's ladders (port/frontend/vr_choices.h): the +32° the runtime uses when bettervr.json
// has no gripPitch, and the ranges BetterVR's in-game menu offers. Header only, no shell; the last
// check reads the Hand angle row's default from vr_settings.cpp, so run it from the repository root.
#include "frontend/vr_choices.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

static int failures = 0;
static void Check(bool ok, const char* name)
{
	std::cout << (ok ? "PASS " : "FAIL ") << name << '\n';
	failures += !ok;
}
static std::string FileText(const char* path)
{
	std::string text;
	std::FILE* file = std::fopen(path, "rb");
	if (file == nullptr)
		return text;
	char buffer[4096];
	std::size_t read = 0;
	while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0)
		text.append(buffer, read);
	std::fclose(file);
	return text;
}
static bool Contains(const std::string& text, const char* needle)
{
	return text.find(needle) != std::string::npos;
}
static int Count(const std::vector<std::string>& list, const std::string& value)
{
	return (int)std::count(list.begin(), list.end(), value);
}
static bool Has(const std::vector<std::string>& list, const std::string& value)
{
	return Count(list, value) == 1;
}

int main()
{
	const std::vector<std::string> grip = ps5vr::GripDegrees();
	Check(Count(grip, "+32°") == 1, "+32° present once");
	// the row reads JsonFloat("gripPitch", 32): no key in bettervr.json, and nothing written yet
	Check(grip.at(ps5vr::GripIndex(32.0f)) == "+32°", "absent key maps to +32°");
	Check(grip.size() == 20 && Has(grip, "-45°") && Has(grip, "+45°") && Has(grip, "0°"), "the grip keeps -45…+45 and one 0°");
	Check(grip.at(ps5vr::GripIndex(90.0f)) == "+45°", "a stored grip past +45° shows +45°");

	const std::vector<std::string> cm = ps5vr::Centimetres();
	Check(Has(cm, "+100 cm") && Has(cm, "-50 cm"), "+100 cm and -50 cm present");
	Check(cm.size() == 31 && ps5vr::HeightIndex(1.0f) == 30 && ps5vr::HeightIndex(-0.5f) == 0, "height reaches 1.0 m and -0.5 m at 5 cm steps");
	Check(std::fabs(ps5vr::HeightValue(30) - 1.0f) < 1e-4f && std::fabs(ps5vr::HeightValue(0) + 0.5f) < 1e-4f, "height index round trip");
	Check(ps5vr::HeightIndex(2.0f) == 50 && (size_t)ps5vr::HeightIndex(2.0f) >= cm.size(),
		  "a stored height past +1.0 m lands past the ladder, which the row clamps");

	const std::vector<std::string> distances = ps5vr::HudDistances();
	const std::vector<std::string> sizes = ps5vr::HudSizes();
	Check(Has(distances, "0.50 m") && Has(sizes, "40%"), "0.5 m and 0.4 size present");
	Check(distances.back() == "2.50 m" && sizes.back() == "175%", "menu distance and size keep their tops");
	Check(ps5vr::Nearest(ps5vr::kHudDistances, 0.5f) == 0 && ps5vr::Nearest(ps5vr::kHudDistances, 1.85f) == 5 &&
		  ps5vr::Nearest(ps5vr::kHudSizes, 0.4f) == 0 && ps5vr::Nearest(ps5vr::kHudSizes, 0.85f) == 4, "the ladders still find the old and the new values");

	const std::vector<std::string> aim = ps5vr::AimDegrees();
	Check(Count(aim, "0°") == 1 && Count(aim, "+32°") == 0 && aim.at(ps5vr::AimIndex(0.0f)) == "0°", "aim keeps 0° only");

	// the Hand angle row passes the runtime's +32° when bettervr.json has no gripPitch
	const std::string vr = FileText("port/frontend/shell/vr_settings.cpp");
	Check(Contains(vr, "ps5vr::GripIndex(JsonFloat(\"gripPitch\", 32))"), "the Hand angle row's absent key comes in as +32°");

	return failures ? 1 : 0;
}
