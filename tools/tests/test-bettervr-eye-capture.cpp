// SPDX-License-Identifier: GPL-3.0-or-later
// The Capture Both Eyes (Debug) burst's pure parts (port/bettervr/xr/eye_capture.h) on a PC: the PNG writer, the
// downscale, the angles, the CSV, and a whole burst written to the folder named by argv[1] (which the shell test then
// hands to tools/eye-capture.py).
#include "bettervr/xr/eye_capture.h"

#include <chrono>
#include <iostream>
#include <thread>

static int failures = 0;
static void Check(bool ok, const char* name)
{
	std::cout << (ok ? "PASS " : "FAIL ") << name << '\n';
	failures += !ok;
}

static uint64_t g_clock = 0, g_step = 0;
static uint64_t StepClock() { return g_clock += g_step; }
static std::string s_log;
static void Log(const std::string& line) { s_log = line; }

int main(int argc, char** argv)
{
	using namespace eyecap;
	const std::string folder = argc > 1 ? argv[1] : "eye-capture-test";

	// checksums against known values
	const uint8_t abc[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
	Check(Crc32(abc, 9) == 0xcbf43926u, "CRC-32 of 123456789 is cbf43926");
	Check(Adler32(abc, 9) == 0x091e01deu, "Adler-32 of 123456789 is 091e01de");

	// a PNG: signature, IHDR size, chunk order, and the end of the last chunk
	std::vector<uint8_t> rgb(5 * 3 * 3);
	for (size_t i = 0; i < rgb.size(); i++)
		rgb[i] = (uint8_t)(i * 7);
	const std::vector<uint8_t> png = EncodePngRgb(rgb.data(), 5, 3);
	Check(png.size() > 8 && std::memcmp(png.data(), "\x89PNG\r\n\x1a\n", 8) == 0, "the PNG starts with the signature");
	Check(std::memcmp(png.data() + 12, "IHDR", 4) == 0 && png[19] == 5 && png[23] == 3 && png[24] == 8 && png[25] == 2, "IHDR says 5x3, 8-bit RGB");
	Check(std::memcmp(png.data() + png.size() - 8, "IEND", 4) == 0, "the PNG ends with IEND");
	// a picture over 65535 bytes of raw data uses more than one stored block
	std::vector<uint8_t> big(200 * 150 * 3, 9);
	Check(EncodePngRgb(big.data(), 200, 150).size() > 90000, "a 90000-byte picture is stored in several blocks");

	// the downscale: a 16x8 eye (scale 4) of pixels whose red is x and green is y
	const uint32_t eyeW = 16, eyeH = 8, rowPixels = 2 * eyeW;
	std::vector<uint8_t> rgba((size_t)rowPixels * eyeH * 4);
	for (uint32_t y = 0; y < eyeH; y++)
		for (uint32_t x = 0; x < rowPixels; x++)
		{
			uint8_t* p = &rgba[((size_t)y * rowPixels + x) * 4];
			p[0] = (uint8_t)x, p[1] = (uint8_t)y, p[2] = (uint8_t)(x < eyeW ? 10 : 200), p[3] = 255;
		}
	std::vector<uint8_t> small(8 * 2 * 3);
	Downscale(rgba.data(), rowPixels, eyeW, eyeH, 4, small.data());
	Check(small[0] == 2 && small[1] == 2 && small[2] == 10, "the first sample is the middle of the first 4x4 block, left eye");
	Check(small[3 * 3] == 14 && small[3 * 3 + 2] == 10, "the fourth column is the left eye's last block");
	Check(small[4 * 3] == 18 && small[4 * 3 + 2] == 200, "the fifth column is the right eye's first block, with no sample across the seam");
	Check(small[(8 + 7) * 3] == 30 && small[(8 + 7) * 3 + 1] == 6, "the last sample is the right eye's last block, second row");

	// angles: identity looks along -z; a quarter turn about +y looks left (-x), yaw +90; pitch up is positive
	float yaw = 99, pitch = 99;
	const float identity[4] = {0, 0, 0, 1};
	YawPitchDegrees(identity, yaw, pitch);
	Check(std::fabs(yaw) < 1e-4f && std::fabs(pitch) < 1e-4f, "the identity pose is yaw 0, pitch 0");
	const float s = std::sqrt(0.5f);
	const float left[4] = {0, s, 0, s};
	YawPitchDegrees(left, yaw, pitch);
	Check(std::fabs(yaw - 90.0f) < 1e-3f && std::fabs(pitch) < 1e-3f, "a quarter turn about +y is yaw +90");
	const float up[4] = {s, 0, 0, s}; // about +x by 90 degrees: -z turns to +y
	YawPitchDegrees(up, yaw, pitch);
	Check(std::fabs(pitch - 90.0f) < 0.1f, "a quarter turn about +x looks up, pitch +90");

	// the CSV and folder name
	FrameMeta meta;
	meta.frame = 1234, meta.displayTimeNs = 987654321012LL, meta.renderYaw = 12.5f, meta.eyeImage[0] = 1, meta.eyeImage[1] = 2, meta.poseFound = 1, meta.copyUs = 777;
	const std::string line = CsvLine(3, meta, "f03.png");
	Check(line.rfind("3,1234,987654321012,12.500,", 0) == 0 && line.find(",1,2,") != std::string::npos && line.find(",777,f03.png\n") != std::string::npos,
		"a CSV line has the frame, the time, the yaw, the images and the file");
	size_t columns = 1, headerColumns = 1;
	for (char c : line)
		columns += c == ',';
	for (const char* c = CsvHeader(); *c; c++)
		headerColumns += *c == ',';
	Check(columns == headerColumns, "a CSV line has the header's columns");
	Check(FolderName(0) == "19700101-000000" && FolderName(1796000000) == "20261130-005320", "the folder is the UTC date and time");

	// a burst of 128x96 eyes (a 64x24 picture): not wanted until requested, one press at a time, 60 frames of which 3
	// cannot be taken
	const uint32_t burstW = 128, burstH = 96, burstRow = 2 * burstW;
	Burst burst;
	Check(!burst.Wanted() && !burst.Busy(), "a new burst is idle and wants no frame");
	burst.Frame(rgba.data(), eyeW, eyeH, &meta);
	Check(!burst.Busy(), "a frame offered while idle starts nothing");
	Check(burst.Request(folder, Log), "a press starts a burst");
	Check(!burst.Request(folder, Log), "a press during a burst does nothing");
	Check(burst.Wanted(), "the armed burst wants the next frame");
	bool wantedThroughout = true;
	for (int i = 0; i < kFrames; i++)
	{
		std::vector<uint8_t> frame((size_t)burstRow * burstH * 4);
		for (uint32_t y = 0; y < burstH; y++)
			for (uint32_t x = 0; x < burstRow; x++)
			{
				uint8_t* p = &frame[((size_t)y * burstRow + x) * 4];
				// the left eye's picture slides right a pixel a frame, the right eye's stays
				const uint32_t sx = x < burstW ? (x + (uint32_t)i) % burstW : x;
				p[0] = (uint8_t)(sx * 2), p[1] = (uint8_t)(y * 2), p[2] = (uint8_t)(x < burstW ? 40 : 220), p[3] = 255;
			}
		FrameMeta m = meta;
		m.frame = 100 + (uint64_t)i;
		m.renderYaw = 10.0f + (float)i * 0.5f;
		m.shownYaw = m.renderYaw + 0.25f;
		m.eyeYaw[0] = m.eyeYaw[1] = m.renderYaw;
		const bool lost = i == 5 || i == 6 || i == 40;
		burst.Frame(lost ? nullptr : frame.data(), burstW, burstH, lost ? nullptr : &m);
		if (i < kFrames - 1 && !burst.Wanted())
			wantedThroughout = false;
	}
	Check(wantedThroughout, "the burst wants every frame up to the sixtieth");
	Check(!burst.Wanted(), "a finished burst wants no more frames");
	for (int wait = 0; wait < 500 && burst.Busy(); wait++)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	Check(!burst.Busy(), "the burst is idle again after it is written");
	Check(s_log.find("57 frames captured, 3 dropped, peak extra ") != std::string::npos && s_log.find("(59 files, 0 failed") != std::string::npos,
		"the one log line names the captured, dropped, peak and written counts");
	std::cout << s_log << '\n';
	Check(burst.Request(folder, Log), "a new press is taken once the burst is written");

	// a press while a compose is pending, or in the mono menu, does not start the burst: it waits for the first frame that
	// has its metadata and a stereo picture (the runtime skips the frame while WaitsForStereo says so)
	{
		Burst waiting;
		waiting.Request(folder, Log);
		Check(waiting.WaitsForStereo(false, false), "an armed burst waits for a frame without metadata");
		Check(waiting.WaitsForStereo(true, true), "an armed burst waits for a mono (menu) frame");
		Check(!waiting.WaitsForStereo(true, false) && !waiting.Started(), "an armed burst takes the first stereo frame with metadata");
		waiting.Frame(rgba.data(), eyeW, eyeH, &meta);
		Check(waiting.Started(), "that frame starts the burst");
		Check(!waiting.WaitsForStereo(false, false) && !waiting.WaitsForStereo(true, true), "a started burst waits for nothing (a bad frame counts as dropped)");
	}

	// no memory for the burst: one log line, back to idle, nothing wanted
	{
		Burst nomem;
		s_log.clear();
		nomem.Request(folder, Log);
		nomem.Frame(nullptr, 1u << 28, 1u << 28, nullptr);
		Check(s_log.find("no memory for the burst") != std::string::npos, "an allocation that fails logs one line");
		Check(!nomem.Busy() && !nomem.Wanted() && !nomem.Started(), "and the burst is idle again");
		Check(nomem.Request(folder, Log), "and a new press is taken");
	}

	// a frame whose capture work takes over kAbortUs ends the burst at once; the clock is set by the test
	{
		Burst slow;
		slow.SetClockForTest(StepClock);
		slow.SetMemory(3, 0x7);
		std::vector<uint8_t> frame((size_t)burstRow * burstH * 4, 200);
		s_log.clear();
		slow.Request(folder, Log);
		g_step = kAbortUs - 1000;
		slow.Frame(frame.data(), burstW, burstH, &meta);
		slow.Frame(frame.data(), burstW, burstH, &meta);
		Check(slow.Started() && slow.Wanted() && s_log.empty(), "frames under the limit go on");
		g_step = kAbortUs;
		slow.Frame(frame.data(), burstW, burstH, &meta);
		Check(slow.Started() && s_log.empty(), "a frame exactly at the limit goes on");
		g_step = kAbortUs + 1000;
		slow.Frame(frame.data(), burstW, burstH, &meta);
		Check(!slow.Wanted() && !slow.Busy(), "a frame over the limit ends the burst and it is idle at once");
		Check(s_log.find("aborted after 4 frames") != std::string::npos && s_log.find("took 5.00 ms") != std::string::npos
				&& s_log.find("memory type 3, Vulkan flags 0x7") != std::string::npos,
			"one log line names the frames, the ms and the memory type");
		std::cout << s_log << '\n';
		Check(slow.Request(folder, Log), "a new press is taken after an abort");
	}

	std::cout << (failures ? "FAILED: " : "ALL PASS: ") << failures << " failures\n";
	return failures ? 1 : 0;
}
