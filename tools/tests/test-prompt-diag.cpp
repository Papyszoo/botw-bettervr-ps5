// SPDX-License-Identifier: GPL-3.0-or-later
// The button-prompt diagnostic's keys, marks and caps (port/cemu/PromptDiag.cpp), on a PC.
//
// The keys are FNV-1a 64 over the decoded upload bytes, so they must be the same every boot; the
// marks group what the draws sampled since the last one; and all five tables (files, keys,
// addresses, marks, keys a mark) must stay capped. The Cemu hooks only supply the values tested here.

#include "PromptDiag.h"

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

static std::vector<std::string> g_lines;
static int g_failures = 0;

namespace ps5promptdiag
{
	void LogLine(const char* line)
	{
		g_lines.emplace_back(line ? line : "");
	}
}

static void Check(bool ok, const char* name)
{
	std::cout << (ok ? "PASS " : "FAIL ") << name << '\n';
	g_failures += ok ? 0 : 1;
}

static bool Has(const std::string& needle)
{
	for (const std::string& line : g_lines)
		if (line.find(needle) != std::string::npos)
			return true;
	return false;
}

static std::size_t Count(const std::string& needle)
{
	std::size_t count = 0;
	for (const std::string& line : g_lines)
		if (line.find(needle) != std::string::npos)
			count++;
	return count;
}

// A fresh session with the setting on; the startup line is dropped.
static void Start()
{
	ps5promptdiag::SetEnabled(false);
	g_lines.clear();
	ps5promptdiag::SetEnabled(true);
	g_lines.clear();
}

static void TestHash()
{
	const char* empty = "";
	const char* a = "a";
	const char* foobar = "foobar";
	Check(ps5promptdiag::Fnv1a64(empty, 0) == 0xcbf29ce484222325ULL, "FNV-1a 64 of nothing is the offset basis");
	Check(ps5promptdiag::Fnv1a64(a, 1) == 0xaf63dc4c8601ec8cULL, "FNV-1a 64 of \"a\" is the standard vector");
	Check(ps5promptdiag::Fnv1a64(foobar, 6) == 0x85944171f73967e8ULL, "FNV-1a 64 of \"foobar\" is the standard vector");
}

static void TestOff()
{
	ps5promptdiag::SetEnabled(false);
	g_lines.clear();
	ps5promptdiag::FileOpened("/vol/content/Font/Font_EUen.sbfarc", 1);
	ps5promptdiag::TextureUploaded(0x1000, 128, 1024, 0x34, 1);
	ps5promptdiag::TextureSampled(0x1000, 128, 1024, 0x34);
	Check(!ps5promptdiag::Mark("off", 1), "a mark with the diagnostic off reports nothing written");
	Check(g_lines.empty(), "off writes no line and keeps no keys");
}

static void TestFiles()
{
	Start();
	ps5promptdiag::FileOpened("/vol/content/Font/Font_EUen.sbfarc", 1234);
	ps5promptdiag::FileOpened("/vol/content/Font/Font_EUen.sbfarc", 1234);
	ps5promptdiag::FileOpened("/vol/content/Pack/Bootup.pack", 456);
	ps5promptdiag::FileOpened("/vol/content/Sound/stream.bfstm", 1);
	ps5promptdiag::FileOpened("/vol/content/Layout/Common.sblarc", 789);
	Check(Count("[promptdiag] open ") == 3, "a Font/ path, the layout pack and a Layout/ archive are logged once each");
	Check(Has("Font_EUen.sbfarc 1234"), "the font archive's path and size are logged");
	Check(!Has("stream.bfstm"), "a file outside Font/ and Layout/ is not logged");
	ps5promptdiag::FileOpened("/vol/content/Font/Font_EUen.sbfarc", 1234);
	Check(Count("[promptdiag] open ") == 3, "an already logged path stays one line");
}

static void TestMarks()
{
	Start();
	ps5promptdiag::BeginDraw(true);
	ps5promptdiag::TextureUploaded(0x1000, 128, 1024, 0x34, 0xabc);
	ps5promptdiag::TextureSampled(0x1000, 128, 1024, 0x34);
	ps5promptdiag::TextureSampled(0x1000, 128, 1024, 0x34);
	ps5promptdiag::EndDraw();
	ps5promptdiag::Mark("scene one", 42);
	Check(Has("[promptdiag] mark 1 \"scene one\" frame 42: 1 keys live (1 ui)"), "a mark sums the keys sampled since the last one");
	Check(Count("[promptdiag] mark 1 key ") == 1, "a texture sampled twice is one key");
	Check(Has("0000000000000abc-128x1024-0034@0x00001000 ui=1"), "the key line has the hash, size, format, address and UI hint");
	ps5promptdiag::Mark("scene one", 43);
	Check(Has("[promptdiag] mark 2 \"scene one\" frame 43: no textures"), "a second mark starts empty");

	ps5promptdiag::BeginDraw(false);
	ps5promptdiag::TextureUploaded(0x2000, 48, 48, 0x01, 0xdef);
	ps5promptdiag::TextureSampled(0x2000, 48, 48, 0x01);
	ps5promptdiag::EndDraw();
	ps5promptdiag::Mark("scene two", 44);
	Check(Has("1 keys live (0 ui)") && Has("0000000000000def-48x48-0001@0x00002000 ui=0"), "a draw with a depth test is not marked UI");

	Start();
	ps5promptdiag::TextureUploaded(0x1000, 64, 64, 0x01, 0x123);
	ps5promptdiag::TextureUploaded(0x2000, 64, 64, 0x01, 0x123);
	ps5promptdiag::BeginDraw(true);
	ps5promptdiag::TextureSampled(0x1000, 64, 64, 0x01);
	ps5promptdiag::TextureSampled(0x2000, 64, 64, 0x01);
	ps5promptdiag::EndDraw();
	ps5promptdiag::Mark("same content", 1);
	Check(Has("1 keys live (1 ui)"), "the same content at two addresses is one key");

	Start();
	ps5promptdiag::TextureUploaded(0x1000, 64, 64, 0x01, 0x789);
	ps5promptdiag::TextureUploaded(0x2000, 64, 64, 0x01, 0x789);
	ps5promptdiag::BeginDraw(true);
	ps5promptdiag::TextureSampled(0x2000, 64, 64, 0x01);
	ps5promptdiag::EndDraw();
	ps5promptdiag::Mark("sampled copy", 1);
	Check(Has("0000000000000789-64x64-0001@0x00002000 ui=1") &&
		!Has("0000000000000789-64x64-0001@0x00001000"), "the key line names the copy the draw sampled");

	Start();
	ps5promptdiag::TextureUploaded(0x3000, 64, 64, 0x01, 0x456);
	ps5promptdiag::Mark("not sampled", 1);
	Check(Has("no textures"), "an uploaded texture no draw sampled is not live");

	ps5promptdiag::BeginDraw(true);
	ps5promptdiag::TextureSampled(0x4000, 64, 64, 0x01);
	ps5promptdiag::EndDraw();
	ps5promptdiag::Mark("not uploaded", 1);
	Check(Has("no textures"), "a sampled texture with no upload key is ignored");
}

static void TestCaps()
{
	Start();
	for (int i = 0; i < 130; i++)
	{
		const std::string path = "/vol/content/Font/Font_" + std::to_string(i) + ".sbfarc";
		ps5promptdiag::FileOpened(path.c_str(), (uint64_t)i);
	}
	Check(Count("[promptdiag] open ") == 128, "the file table stops at 128 paths");
	Check(Has("[promptdiag] file cap:"), "the file cap is said once");

	Start();
	bool lastMark = true;
	for (uint32_t i = 0; i < 40; i++)
		lastMark = ps5promptdiag::Mark("cap", i);
	Check(Has("[promptdiag] mark cap:"), "the mark table stops at 32 marks");
	Check(Has("[promptdiag] mark 32 \"cap\""), "the 32nd mark is still written");
	Check(!lastMark, "a mark past the cap reports nothing written");
	Check(Count("[promptdiag] mark cap:") == 1, "the mark cap is said once");
	Check(!Has("[promptdiag] mark 0 "), "no mark is written past the cap");

	Start();
	for (uint32_t i = 0; i < 2049; i++)
		ps5promptdiag::TextureUploaded(0x10000 + i, 128, 1024, 0x34, 0x500000 + i);
	Check(Has("[promptdiag] key cap:"), "the key table stops at 2048 keys");

	Start();
	for (uint32_t i = 0; i < 4097; i++)
		ps5promptdiag::TextureUploaded(0x700000 + i * 4, 48, 48, 0x01, 0x777);
	Check(Has("[promptdiag] address cap:"), "the address table stops at 4096 addresses");
	Check(Count("[promptdiag] address cap:") == 1, "the address cap is said once");

	Start();
	for (uint32_t i = 0; i < 70; i++)
		ps5promptdiag::TextureUploaded(0x20000 + i, 48, 48, 0x01, 0x600000 + i);
	ps5promptdiag::BeginDraw(true);
	for (uint32_t i = 0; i < 70; i++)
		ps5promptdiag::TextureSampled(0x20000 + i, 48, 48, 0x01);
	ps5promptdiag::EndDraw();
	ps5promptdiag::Mark("many", 1);
	Check(Has("70 keys live (70 ui)"), "a mark counts every live key");
	Check(Count("[promptdiag] mark 1 key ") == 64, "a mark lists 64 keys at most");
	Check(Has("(+6 keys not listed)"), "a mark says how many keys it left out");
}

int main()
{
	std::cout << "== the diagnostic off\n";
	TestOff();
	std::cout << "== the hash\n";
	TestHash();
	std::cout << "== files\n";
	TestFiles();
	std::cout << "== marks\n";
	TestMarks();
	std::cout << "== caps\n";
	TestCaps();
	ps5promptdiag::SetEnabled(false);
	std::cout << (g_failures ? "FAIL" : "PASS") << " (" << g_failures << " failures)\n";
	return g_failures ? 1 : 0;
}
