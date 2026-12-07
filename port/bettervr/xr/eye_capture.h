// SPDX-License-Identifier: GPL-3.0-or-later
// BotW VR (docs/bettervr-ps5): the menu's "Capture Both Eyes (Debug)" burst. No PS5 tool records both PS VR2 eyes (the
// recording is Hmd2's own social screen), so the runtime keeps its own pictures: right after a frame has gone to Hmd2,
// the side-by-side eye buffer it was composed in (Hmd2's external image, linear RGBA8, two eyes of kEyeWidth x
// kEyeHeight) is sampled down to a quarter size and kept, for 60 frames. A worker thread then writes
// <captures>/<date-time>/: one side-by-side PNG a frame (f00.png ...), frames.csv with one line a frame, capture.txt.
// tools/eye-capture.py checks the folder and makes the MP4.
//
// Pure C++ (no Vulkan, no OpenXR), so tools/tests/test-bettervr-eye-capture.sh builds it on a PC. The runtime asks
// Burst::Wanted() once a frame: a relaxed load, the whole cost while no burst runs. The PNGs are written with stored
// (uncompressed) deflate blocks: no compression time on the console and no dependency (stb's writer is static in
// another file, port/bettervr/TileArt.cpp).
#pragma once

#include "../../app/own_status.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace eyecap
{
	constexpr int kFrames = 60;       // a burst: about 1 s of the headset's 60 submitted frames a second
	constexpr uint32_t kScale = 4;    // each eye is sampled one pixel in kScale both ways: 1984x2048 -> 496x512
	constexpr uint32_t kAbortUs = 4000; // a frame's capture work on the pump thread over this ends the burst (one slow frame at worst)

	// What the runtime knows of one submitted frame. The angles are degrees: yaw about +y, positive turning left
	// (atan2(-forward.x, -forward.z), the hands' log line's), pitch positive looking up.
	struct FrameMeta
	{
		uint64_t frame = 0;          // the runtime's submitted-frame count
		int64_t displayTimeNs = 0;   // xrEndFrame's XrTime displayTime: the XR predicted display time
		float renderYaw = 0, renderPitch = 0; // the head pose the frame was submitted as rendered from
		float shownYaw = 0, shownPitch = 0;   // the pose Hmd2 predicted for the display, the one it re-aims to
		float eyeYaw[2] = {};        // each eye's own view pose, from the projection layer: equal tilt, a different
		float eyePos[2][3] = {};     // yaw or position than the other eye says the two come from different renders
		int32_t eyeImage[2] = {-1, -1}; // which swapchain image each eye shows
		uint8_t poseFound = 0;       // the render pose was found among the located views (else the display pose)
		uint8_t poseKept = 0;        // a re-shown pair: the render pose kept from when it was published
		uint8_t mono = 0;            // one picture in both eyes (a menu or flat frame)
		uint32_t copyUs = 0;         // what this frame's sampling cost, microseconds
	};

	// -- pure parts ---------------------------------------------------------------------------------------

	inline uint32_t Crc32(const uint8_t* data, size_t size, uint32_t crc = 0)
	{
		static const std::vector<uint32_t> table = [] {
			std::vector<uint32_t> t(256);
			for (uint32_t i = 0; i < 256; i++)
			{
				uint32_t c = i;
				for (int k = 0; k < 8; k++)
					c = (c & 1u) ? 0xedb88320u ^ (c >> 1) : c >> 1;
				t[i] = c;
			}
			return t;
		}();
		crc = ~crc;
		for (size_t i = 0; i < size; i++)
			crc = table[(crc ^ data[i]) & 0xffu] ^ (crc >> 8);
		return ~crc;
	}

	inline uint32_t Adler32(const uint8_t* data, size_t size)
	{
		uint32_t a = 1, b = 0;
		for (size_t i = 0; i < size; i++)
		{
			a = (a + data[i]) % 65521u;
			b = (b + a) % 65521u;
		}
		return (b << 16) | a;
	}

	inline void PutBe32(std::vector<uint8_t>& out, uint32_t v)
	{
		for (int shift = 24; shift >= 0; shift -= 8)
			out.push_back((uint8_t)(v >> shift));
	}

	inline void PngChunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& body)
	{
		PutBe32(out, (uint32_t)body.size());
		const size_t start = out.size();
		out.insert(out.end(), type, type + 4);
		out.insert(out.end(), body.begin(), body.end());
		PutBe32(out, Crc32(out.data() + start, out.size() - start));
	}

	// An RGB (8 bits a channel) PNG, its deflate stream stored blocks: valid, uncompressed, no filter.
	inline std::vector<uint8_t> EncodePngRgb(const uint8_t* rgb, uint32_t width, uint32_t height)
	{
		std::vector<uint8_t> raw;
		raw.reserve((size_t)height * (1 + (size_t)width * 3));
		for (uint32_t y = 0; y < height; y++)
		{
			raw.push_back(0); // filter: none
			raw.insert(raw.end(), rgb + (size_t)y * width * 3, rgb + (size_t)(y + 1) * width * 3);
		}
		std::vector<uint8_t> z{0x78, 0x01};
		for (size_t at = 0; at < raw.size() || at == 0;)
		{
			const size_t n = std::min<size_t>(65535, raw.size() - at);
			const bool last = at + n >= raw.size();
			z.push_back(last ? 1 : 0);
			z.push_back((uint8_t)(n & 0xff));
			z.push_back((uint8_t)(n >> 8));
			z.push_back((uint8_t)(~n & 0xff));
			z.push_back((uint8_t)((~n >> 8) & 0xff));
			z.insert(z.end(), raw.begin() + (std::ptrdiff_t)at, raw.begin() + (std::ptrdiff_t)(at + n));
			at += n;
			if (last)
				break;
		}
		PutBe32(z, Adler32(raw.data(), raw.size()));
		std::vector<uint8_t> png{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
		std::vector<uint8_t> header;
		PutBe32(header, width);
		PutBe32(header, height);
		header.insert(header.end(), {8, 2, 0, 0, 0}); // 8 bit, RGB, deflate, no filter method, no interlace
		PngChunk(png, "IHDR", header);
		PngChunk(png, "IDAT", z);
		PngChunk(png, "IEND", {});
		return png;
	}

	// The side-by-side RGBA8 buffer (rows of rowPixels pixels, each eye eyeWidth wide) sampled one pixel in `scale`
	// both ways, from the middle of each block, to RGB: outWidth = 2 * (eyeWidth / scale) wide, eyeHeight / scale high.
	// Each eye's size is a multiple of the scale, so no sample crosses the seam.
	inline void Downscale(const uint8_t* rgba, uint32_t rowPixels, uint32_t eyeWidth, uint32_t eyeHeight, uint32_t scale, uint8_t* rgb)
	{
		const uint32_t outWidth = 2 * (eyeWidth / scale), outHeight = eyeHeight / scale;
		for (uint32_t y = 0; y < outHeight; y++)
		{
			const uint8_t* row = rgba + (size_t)(y * scale + scale / 2) * rowPixels * 4;
			uint8_t* out = rgb + (size_t)y * outWidth * 3;
			for (uint32_t x = 0; x < outWidth; x++)
			{
				const uint8_t* p = row + (size_t)(x * scale + scale / 2) * 4;
				out[0] = p[0], out[1] = p[1], out[2] = p[2];
				out += 3;
			}
		}
	}

	// Yaw and pitch, degrees, of the direction a pose's orientation (x, y, z, w) looks along -z.
	inline void YawPitchDegrees(const float q[4], float& yaw, float& pitch)
	{
		const float x = q[0], y = q[1], z = q[2], w = q[3];
		const float fx = -2.0f * (x * z + w * y), fy = -2.0f * (y * z - w * x), fz = -(1.0f - 2.0f * (x * x + y * y));
		const float deg = 180.0f / 3.14159265f;
		yaw = std::atan2(-fx, -fz) * deg;
		pitch = std::asin(std::fmax(-1.0f, std::fmin(1.0f, fy))) * deg;
	}

	inline const char* CsvHeader()
	{
		return "n,frame,displayTimeNs,renderYawDeg,renderPitchDeg,shownYawDeg,shownPitchDeg,leftYawDeg,rightYawDeg,"
			   "leftImage,rightImage,leftX,leftY,leftZ,rightX,rightY,rightZ,poseFound,poseKept,mono,copyUs,file\n";
	}

	inline std::string CsvLine(int n, const FrameMeta& m, const char* file)
	{
		char text[512];
		std::snprintf(text, sizeof(text), "%d,%llu,%lld,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%d,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%d,%d,%d,%u,%s\n", n,
			(unsigned long long)m.frame, (long long)m.displayTimeNs, m.renderYaw, m.renderPitch, m.shownYaw, m.shownPitch, m.eyeYaw[0],
			m.eyeYaw[1], m.eyeImage[0], m.eyeImage[1], m.eyePos[0][0], m.eyePos[0][1], m.eyePos[0][2], m.eyePos[1][0], m.eyePos[1][1],
			m.eyePos[1][2], m.poseFound, m.poseKept, m.mono, m.copyUs, file);
		return text;
	}

	// The folder's own name: the UTC date and time, 20261207-143012
	inline std::string FolderName(std::time_t when)
	{
		std::tm parts{};
		gmtime_r(&when, &parts);
		char text[32];
		std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &parts);
		return text;
	}

	inline std::string FrameFile(int n)
	{
		char text[16];
		std::snprintf(text, sizeof(text), "f%02d.png", n);
		return text;
	}

	// -- the burst ----------------------------------------------------------------------------------------

	class Burst
	{
	public:
		using LogFn = void (*)(const std::string&);

		// The menu's press. False, and nothing happens, while a burst is being taken or written.
		bool Request(const std::string& captures, LogFn log)
		{
			uint8_t expected = kIdle;
			if (!state_.compare_exchange_strong(expected, kSetting, std::memory_order_acquire))
				return false;
			captures_ = captures;
			log_ = log;
			state_.store(kArmed, std::memory_order_release);
			return true;
		}

		// The runtime's one check a frame: a burst is to take this frame.
		bool Wanted() const
		{
			const uint8_t state = state_.load(std::memory_order_relaxed);
			return state == kArmed || state == kTaking;
		}

		// The burst has taken its first frame (it waits for one with a stereo picture, see CaptureEyes)
		bool Started() const { return state_.load(std::memory_order_relaxed) == kTaking; }

		bool Busy() const { return state_.load(std::memory_order_acquire) != kIdle; }

		// The runtime's check before it offers a frame: a burst that has not started waits for a frame that has its metadata
		// (a compose that was pending at the press stored none) and a stereo picture (the menu is mono).
		bool WaitsForStereo(bool haveMeta, bool mono) const { return (!haveMeta || mono) && !Started(); }

		// The eye buffer's memory as the runtime allocated it, for capture.txt and the log lines
		void SetMemory(uint32_t type, uint32_t flags)
		{
			memoryType_.store(type, std::memory_order_relaxed);
			memoryFlags_.store(flags, std::memory_order_relaxed);
		}

		// The microsecond clock the frame's cost is measured with; a host test sets its own
		void SetClockForTest(uint64_t (*now)()) { clock_ = now; }

		// One frame that has gone to Hmd2: the side-by-side buffer and what is known of it. A null buffer or meta is a
		// frame that could not be taken: it counts as dropped and still uses one of the burst's frames.
		void Frame(const uint8_t* rgba, uint32_t eyeWidth, uint32_t eyeHeight, const FrameMeta* meta)
		{
			const uint8_t state = state_.load(std::memory_order_acquire);
			if (state != kArmed && state != kTaking)
				return;
			const uint64_t started = NowUs();
			if (state == kArmed)
			{
				eyeWidth_ = eyeWidth, eyeHeight_ = eyeHeight;
				outWidth_ = 2 * (eyeWidth / kScale), outHeight_ = eyeHeight / kScale;
				frameBytes_ = (size_t)outWidth_ * outHeight_ * 3;
				pixels_.reset(new (std::nothrow) uint8_t[frameBytes_ * kFrames]);
				if (!pixels_)
				{
					char line[256];
					std::snprintf(line, sizeof(line), "Capture Both Eyes (Debug): no memory for the burst (%zu bytes), nothing captured", frameBytes_ * kFrames);
					if (log_)
						log_(line);
					state_.store(kIdle, std::memory_order_release);
					return;
				}
				metas_.assign(kFrames, FrameMeta{});
				taken_ = dropped_ = 0;
				peakUs_ = 0;
				began_ = std::time(nullptr);
				state_.store(kTaking, std::memory_order_relaxed);
			}
			if (rgba && meta && eyeWidth == eyeWidth_ && eyeHeight == eyeHeight_)
			{
				Downscale(rgba, 2 * eyeWidth, eyeWidth, eyeHeight, kScale, pixels_.get() + frameBytes_ * taken_);
				metas_[taken_] = *meta;
				taken_++;
			}
			else
				dropped_++;
			const uint32_t spent = (uint32_t)(NowUs() - started);
			if (rgba && meta && taken_ > 0)
				metas_[taken_ - 1].copyUs = spent;
			peakUs_ = std::max(peakUs_, spent);
			if (spent > kAbortUs)
			{
				// the read of the eye buffer is slow (uncached memory): the burst stops here, so the worst case is this one frame
				char line[512];
				std::snprintf(line, sizeof(line),
					"Capture Both Eyes (Debug): aborted after %d frames, a frame's capture work took %.2f ms (limit %.1f ms), nothing written; %s",
					taken_ + dropped_, spent / 1000.0, kAbortUs / 1000.0, MemoryText().c_str());
				if (log_)
					log_(line);
				pixels_.reset();
				state_.store(kIdle, std::memory_order_release);
				return;
			}
			if (taken_ + dropped_ >= kFrames)
			{
				state_.store(kWriting, std::memory_order_release);
				std::thread([this] { Write(); }).detach();
			}
		}

	private:
		enum : uint8_t { kIdle, kSetting, kArmed, kTaking, kWriting };

		void Write()
		{
			namespace fs = std::filesystem;
			const auto started = std::chrono::steady_clock::now();
			const std::string folder = captures_ + "/" + FolderName(began_);
			std::error_code ec;
			fs::create_directories(folder, ec);
			int written = 0, failed = 0;
			if (ps5files::OwnStatus(folder, ec).type() != fs::file_type::directory)
				failed = taken_ + 2;
			else
			{
				std::string csv = CsvHeader();
				for (int n = 0; n < taken_; n++)
				{
					const std::vector<uint8_t> png = EncodePngRgb(pixels_.get() + frameBytes_ * (size_t)n, outWidth_, outHeight_);
					const std::string file = FrameFile(n);
					csv += CsvLine(n, metas_[(size_t)n], file.c_str());
					Save(folder + "/" + file, png.data(), png.size()) ? written++ : failed++;
				}
				Save(folder + "/frames.csv", reinterpret_cast<const uint8_t*>(csv.data()), csv.size()) ? written++ : failed++;
				const std::string note = Note();
				Save(folder + "/capture.txt", reinterpret_cast<const uint8_t*>(note.data()), note.size()) ? written++ : failed++;
			}
			const long long writeMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
			char line[768];
			std::snprintf(line, sizeof(line),
				"Capture Both Eyes (Debug): %d frames captured, %d dropped, peak extra %.2f ms per frame, written to %s (%d files, %d failed, %lld ms off the frame path); %s",
				taken_, dropped_, peakUs_ / 1000.0, folder.c_str(), written, failed, writeMs, MemoryText().c_str());
			if (log_)
				log_(line);
			pixels_.reset();
			state_.store(kIdle, std::memory_order_release);
		}

		uint64_t NowUs() const
		{
			if (clock_)
				return clock_();
			return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		std::string MemoryText() const
		{
			const uint32_t type = memoryType_.load(std::memory_order_relaxed);
			if (type == UINT32_MAX)
				return "eye buffer memory type unknown";
			char text[96];
			std::snprintf(text, sizeof(text), "eye buffer memory type %u, Vulkan flags 0x%x", type, memoryFlags_.load(std::memory_order_relaxed));
			return text;
		}

		static bool Save(const std::string& path, const uint8_t* data, size_t size)
		{
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			if (!file)
				return false;
			file.write(reinterpret_cast<const char*>(data), (std::streamsize)size);
			return (bool)file;
		}

		std::string Note() const
		{
			char text[1024];
			std::snprintf(text, sizeof(text),
				"Capture Both Eyes (Debug): %d submitted frames, each f<n>.png the left eye (left half) and the right eye (right half)\n"
				"as composed for Hmd2 (HUD included), sampled one pixel in %u both ways: %ux%u a picture, %ux%u an eye.\n"
				"Colours are the compositor's bytes (sRGB encoded). The folder's name is the burst's start, UTC; the frames are\n"
				"consecutive submits, about 60 a second. Angles are degrees, yaw about +y positive turning left, pitch positive up.\n"
				"render* is the head pose the frame was submitted as rendered from, shown* the pose Hmd2 predicted for its display;\n"
				"left/rightYaw and left/rightX/Y/Z are each eye's own view pose from the projection layer, leftImage/rightImage the\n"
				"swapchain image each shows. poseFound 1: the render pose matched the located views, 0: the display pose was used.\n"
				"copyUs is what taking that frame cost inside the submit.\n"
				"Memory: %s.\n",
				taken_, kScale, outWidth_, outHeight_, eyeWidth_, eyeHeight_, MemoryText().c_str());
			return text;
		}

		std::atomic<uint8_t> state_{kIdle};
		std::string captures_;
		LogFn log_ = nullptr;
		uint64_t (*clock_)() = nullptr;
		std::atomic<uint32_t> memoryType_{UINT32_MAX}, memoryFlags_{0};
		uint32_t eyeWidth_ = 0, eyeHeight_ = 0, outWidth_ = 0, outHeight_ = 0;
		size_t frameBytes_ = 0;
		std::unique_ptr<uint8_t[]> pixels_;
		std::vector<FrameMeta> metas_;
		int taken_ = 0, dropped_ = 0;
		uint32_t peakUs_ = 0;
		std::time_t began_ = 0;
	};
}
