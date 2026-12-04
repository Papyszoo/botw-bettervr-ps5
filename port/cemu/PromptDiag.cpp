// SPDX-License-Identifier: GPL-3.0-or-later
// PS5Cemu: the game's own button-prompt textures, found rather than guessed (patches/cemu 0090).
//
// The hooks live in Cemu's texture upload, texture binding and file open paths; this file holds
// what they collect. It is plain C++ so tools/tests/test-prompt-diag.cpp can run it on a PC: the
// only outside symbol is LogLine, which the Cemu side sends to cemuLog_log.

#include "PromptDiag.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace ps5promptdiag
{
	namespace
	{
		// A session's text stays well under a megabyte with these: 128 file lines, 2048 keys (each
		// key line is written only inside a mark), 64 key lines a mark and 32 marks.
		constexpr std::size_t kMaxFileLines = 128;
		constexpr std::size_t kMaxKeys = 2048;
		constexpr std::size_t kMarkKeyLines = 64;
		constexpr uint32_t kMaxMarks = 32;
		// The address table maps uploads to keys: two addresses for every key is plenty, and a cap
		// keeps the table bounded when the game re-uploads one texture at many addresses.
		constexpr std::size_t kMaxAddresses = 4096;

		// A texture the game might draw a prompt from: small enough to be UI, not a world surface.
		constexpr uint32_t kMaxDimension = 2048;

		struct TextureId
		{
			uint32_t address;
			uint32_t width;
			uint32_t height;
			uint32_t format;

			bool operator<(const TextureId& other) const
			{
				if (address != other.address)
					return address < other.address;
				if (width != other.width)
					return width < other.width;
				if (height != other.height)
					return height < other.height;
				return format < other.format;
			}
		};

		struct KeyEntry
		{
			uint32_t id = 0;
			uint64_t hash = 0;
			uint32_t width = 0;
			uint32_t height = 0;
			uint32_t format = 0;
			uint32_t address = 0;
			bool live = false;
			bool ui = false;
		};

		std::atomic<bool> s_enabled{false};
		std::atomic<bool> s_uiDraw{false};

		std::mutex s_mutex;
		std::set<std::string> s_files;
		std::map<TextureId, std::string> s_byTexture;
		std::map<std::string, KeyEntry> s_keys;
		uint32_t s_nextKey = 1;
		uint32_t s_marks = 0;
		bool s_fileCapLogged = false;
		bool s_keyCapLogged = false;
		bool s_markCapLogged = false;
		bool s_addressCapLogged = false;

		bool EndsWith(const std::string& text, const char* suffix)
		{
			const std::size_t length = std::char_traits<char>::length(suffix);
			return text.size() >= length && text.compare(text.size() - length, length, suffix) == 0;
		}

		// The files the diagnostic is about: the font archive, the layout archive inside the pack,
		// and any other .sbfarc/.sblarc the game opens. Everything else is left alone.
		bool WantedFile(const std::string& path)
		{
			if (path.find("/Font/") != std::string::npos || path.compare(0, 5, "Font/") == 0)
				return true;
			if (path.find("/Layout/") != std::string::npos || path.compare(0, 7, "Layout/") == 0)
				return true;
			if (path.find("Bootup.pack") != std::string::npos)
				return true;
			return EndsWith(path, ".sbfarc") || EndsWith(path, ".sblarc");
		}

		// The key the next substitution patch will look up: the content hash, the geometry and the
		// GX2 format. The guest address is kept beside it, not in the key, so two copies of the same
		// texture are one key.
		std::string FormatKey(uint64_t hash, uint32_t width, uint32_t height, uint32_t format)
		{
			char buffer[64];
			std::snprintf(buffer, sizeof(buffer), "%016llx-%ux%u-%04x",
				static_cast<unsigned long long>(hash), width, height, format);
			return buffer;
		}

		std::string FormatKeyAt(uint64_t hash, uint32_t width, uint32_t height, uint32_t format, uint32_t address)
		{
			char buffer[80];
			std::snprintf(buffer, sizeof(buffer), "%s@0x%08x", FormatKey(hash, width, height, format).c_str(), address);
			return buffer;
		}

		void Log(const std::string& line)
		{
			LogLine(line.c_str());
		}

		void LogKeyCap()
		{
			char buffer[192];
			std::snprintf(buffer, sizeof(buffer),
				"[promptdiag] key cap: %zu textures recorded; later uploads are not listed (restart the game for a new table)",
				kMaxKeys);
			Log(buffer);
		}

		void LogMarkCap()
		{
			char buffer[192];
			std::snprintf(buffer, sizeof(buffer),
				"[promptdiag] mark cap: %u marks recorded; later marks are not listed (restart the game for a new table)",
				kMaxMarks);
			Log(buffer);
		}

		void LogAddressCap()
		{
			char buffer[192];
			std::snprintf(buffer, sizeof(buffer),
				"[promptdiag] address cap: %zu texture addresses recorded; later uploads are not matched to a key (restart the game for a new table)",
				kMaxAddresses);
			Log(buffer);
		}
	}

	void SetEnabled(bool enabled)
	{
		s_enabled.store(enabled, std::memory_order_relaxed);
		s_uiDraw.store(false, std::memory_order_relaxed);
		{
			std::lock_guard lock(s_mutex);
			s_files.clear();
			s_byTexture.clear();
			s_keys.clear();
			s_nextKey = 1;
			s_marks = 0;
			s_fileCapLogged = false;
			s_keyCapLogged = false;
			s_markCapLogged = false;
			s_addressCapLogged = false;
		}
		if (enabled)
		{
			char buffer[256];
			std::snprintf(buffer, sizeof(buffer),
				"[promptdiag] on: Font/ and Layout/ opens once; decoded 2D texture keys in marks (up to %u marks, %zu keys a mark, %zu keys a session); depth-off draws are ui",
				kMaxMarks, kMarkKeyLines, kMaxKeys);
			Log(buffer);
		}
	}

	bool Enabled()
	{
		return s_enabled.load(std::memory_order_relaxed);
	}

	uint64_t Fnv1a64(const void* data, std::size_t size)
	{
		const auto* bytes = static_cast<const unsigned char*>(data);
		uint64_t hash = 14695981039346656037ULL; // FNV-1a 64's offset basis
		for (std::size_t i = 0; i < size; i++)
		{
			hash ^= bytes[i];
			hash *= 1099511628211ULL; // FNV-1a 64's prime
		}
		return hash;
	}

	void FileOpened(const char* path, uint64_t size)
	{
		if (!path || !Enabled())
			return;
		const std::string name(path);
		if (!WantedFile(name))
			return;
		std::string line;
		bool cap = false;
		{
			std::lock_guard lock(s_mutex);
			if (s_files.find(name) != s_files.end())
				return;
			if (s_files.size() >= kMaxFileLines)
			{
				if (s_fileCapLogged)
					return;
				s_fileCapLogged = true;
				cap = true;
			}
			else
			{
				s_files.insert(name);
				char buffer[1024];
				std::snprintf(buffer, sizeof(buffer), "[promptdiag] open %.900s %llu", name.c_str(),
					static_cast<unsigned long long>(size));
				line = buffer;
			}
		}
		if (cap)
			Log("[promptdiag] file cap: later Font/ or Layout/ opens are not listed");
		else if (!line.empty())
			Log(line);
	}

	void TextureUploaded(uint32_t address, uint32_t width, uint32_t height, uint32_t format, uint64_t hash)
	{
		if (!Enabled() || width == 0 || height == 0 || width > kMaxDimension || height > kMaxDimension)
			return;
		const std::string key = FormatKey(hash, width, height, format);
		bool cap = false;
		bool addressCap = false;
		{
			std::lock_guard lock(s_mutex);
			if (!Enabled())
				return;
			auto found = s_keys.find(key);
			if (found == s_keys.end())
			{
				if (s_keys.size() >= kMaxKeys)
				{
					if (!s_keyCapLogged)
					{
						s_keyCapLogged = true;
						cap = true;
					}
				}
				else
				{
					KeyEntry entry;
					entry.id = s_nextKey++;
					entry.hash = hash;
					entry.width = width;
					entry.height = height;
					entry.format = format;
					entry.address = address;
					s_keys.emplace(key, entry);
					found = s_keys.find(key);
				}
			}
			if (found != s_keys.end())
			{
				const TextureId id{address, width, height, format};
				if (s_byTexture.find(id) == s_byTexture.end() && s_byTexture.size() >= kMaxAddresses)
				{
					if (!s_addressCapLogged)
					{
						s_addressCapLogged = true;
						addressCap = true;
					}
				}
				else
					s_byTexture[id] = key;
			}
		}
		if (cap)
			LogKeyCap();
		if (addressCap)
			LogAddressCap();
	}

	void TextureSampled(uint32_t address, uint32_t width, uint32_t height, uint32_t format)
	{
		if (!Enabled())
			return;
		const bool ui = s_uiDraw.load(std::memory_order_relaxed);
		std::lock_guard lock(s_mutex);
		const auto texture = s_byTexture.find(TextureId{address, width, height, format});
		if (texture == s_byTexture.end())
			return;
		const auto key = s_keys.find(texture->second);
		if (key == s_keys.end())
			return;
		// the key line names the copy this draw sampled, not the first one uploaded
		key->second.address = address;
		key->second.live = true;
		key->second.ui = key->second.ui || ui;
	}

	void BeginDraw(bool uiDraw)
	{
		if (!Enabled())
			return;
		s_uiDraw.store(uiDraw, std::memory_order_relaxed);
	}

	void EndDraw()
	{
		s_uiDraw.store(false, std::memory_order_relaxed);
	}

	bool Mark(const char* label, uint32_t frame)
	{
		if (!Enabled())
			return false;
		struct Live
		{
			uint32_t id;
			uint64_t hash;
			uint32_t width;
			uint32_t height;
			uint32_t format;
			uint32_t address;
			bool ui;
		};
		std::vector<Live> live;
		uint32_t mark = 0;
		bool full = false;
		bool cap = false;
		{
			std::lock_guard lock(s_mutex);
			if (!Enabled())
				return false;
			if (s_marks >= kMaxMarks)
			{
				full = true;
				if (!s_markCapLogged)
				{
					s_markCapLogged = true;
					cap = true;
				}
			}
			else
			{
				mark = ++s_marks;
				for (auto& item : s_keys)
				{
					KeyEntry& entry = item.second;
					if (!entry.live)
						continue;
					live.push_back(Live{entry.id, entry.hash, entry.width, entry.height, entry.format, entry.address, entry.ui});
					entry.live = false;
					entry.ui = false;
				}
			}
		}
		if (full)
		{
			if (cap)
				LogMarkCap();
			return false;
		}
		const char* name = label && label[0] ? label : "mark";
		if (live.empty())
		{
			char buffer[256];
			std::snprintf(buffer, sizeof(buffer), "[promptdiag] mark %u \"%.48s\" frame %u: no textures", mark, name, frame);
			Log(buffer);
			return true;
		}
		std::sort(live.begin(), live.end(), [](const Live& a, const Live& b) {
			if (a.ui != b.ui)
				return a.ui;
			const uint64_t areaA = static_cast<uint64_t>(a.width) * a.height;
			const uint64_t areaB = static_cast<uint64_t>(b.width) * b.height;
			if (areaA != areaB)
				return areaA < areaB;
			return a.id < b.id;
		});
		const std::size_t uiCount = std::count_if(live.begin(), live.end(), [](const Live& entry) { return entry.ui; });
		{
			char buffer[256];
			std::snprintf(buffer, sizeof(buffer), "[promptdiag] mark %u \"%.48s\" frame %u: %zu keys live (%zu ui)",
				mark, name, frame, live.size(), uiCount);
			Log(buffer);
		}
		const std::size_t shown = std::min(live.size(), kMarkKeyLines);
		for (std::size_t i = 0; i < shown; i++)
		{
			const Live& entry = live[i];
			char buffer[256];
			std::snprintf(buffer, sizeof(buffer), "[promptdiag] mark %u key %u %s ui=%u", mark, entry.id,
				FormatKeyAt(entry.hash, entry.width, entry.height, entry.format, entry.address).c_str(), entry.ui ? 1u : 0u);
			Log(buffer);
		}
		if (live.size() > shown)
		{
			char buffer[192];
			std::snprintf(buffer, sizeof(buffer), "[promptdiag] mark %u (+%zu keys not listed)", mark, live.size() - shown);
			Log(buffer);
		}
		return true;
	}
}
