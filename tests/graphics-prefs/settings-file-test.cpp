/*
 * Host test for GraphicsPrefs/SettingsFile: the Graphics preferences change
 * one key of a driver_settings file and must keep everything else.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include "SettingsFile.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <unistd.h>

static int sChecks;
#define CHECK(x) do { sChecks++; if (!(x)) { \
	fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
	exit(1); } } while (0)

int
main()
{
	// Unknown keys, comments and blocks survive; only top level counts.
	SettingsFile f;
	f.Parse("# Quasar\n"
		"verbose false   # quiet\n"
		"registry_dwords RMForceX=1\n"
		"device {\n"
		"  verbose true\n"
		"}\n"
		"hardware_cursor\n");
	CHECK(f.Get("verbose") == std::string("false"));
	CHECK(!f.GetBool("verbose", true));
	CHECK(f.GetBool("hardware_cursor", false));		// bare key is true
	CHECK(!f.Get("cursor_timing"));
	CHECK(f.GetBool("cursor_timing", true));		// fallback when absent
	CHECK(f.Get("registry_dwords") == std::string("RMForceX=1"));

	f.Set("verbose", "true");
	CHECK(f.Text() == "# Quasar\n"
		"verbose true\n"
		"registry_dwords RMForceX=1\n"
		"device {\n"
		"  verbose true\n"
		"}\n"
		"hardware_cursor\n");

	// Duplicates collapse to the first; appending when absent.
	SettingsFile d;
	d.Parse("hang_timeout 5\nfoo bar\nhang_timeout 7\n");
	CHECK(d.GetNumber("hang_timeout", 10, 0, 3600) == 5);
	d.Set("hang_timeout", "30");
	CHECK(d.Text() == "hang_timeout 30\nfoo bar\n");
	d.Set("new_key", "1");
	CHECK(d.Text() == "hang_timeout 30\nfoo bar\nnew_key 1\n");
	d.Remove("foo");
	CHECK(d.Text() == "hang_timeout 30\nnew_key 1\n");

	// Numbers: range and junk give the fallback.
	SettingsFile n;
	n.Parse("a 99999\nb 12x\nc -1\nd 0\n");
	CHECK(n.GetNumber("a", 10, 0, 3600) == 10);
	CHECK(n.GetNumber("b", 10, 0, 3600) == 10);
	CHECK(n.GetNumber("c", 10, 0, 3600) == 10);
	CHECK(n.GetNumber("d", 10, 0, 3600) == 0);
	CHECK(n.GetBool("d", true) == false);

	// A block opened and closed on one line keeps depth 0 after it.
	SettingsFile b;
	b.Parse("x { y 1 }\nverbose on\n");
	CHECK(b.GetBool("verbose", false));
	CHECK(!b.Get("x"));		// a block line is not a key line

	// Named blocks: application "<program>" { hang_timeout N }.
	SettingsFile a;
	a.Parse("hang_timeout 10\n"
		"application \"Blender\" {\n"
		"\thang_timeout 120\n"
		"\t# a comment\n"
		"}\n"
		"application obs\n"
		"{\n"
		"\thang_timeout 0\n"
		"\tother x\n"
		"}\n"
		"application \"My \\\"Game\\\"\" {  # quoted quotes\n"
		"\thang_timeout 30\n"
		"}\n"
		"unrelated { hang_timeout 99 }\n");
	CHECK(a.GetNumber("hang_timeout", 0, 0, 3600) == 10);	// top level only
	CHECK((a.BlockNames("application")
		== std::vector<std::string>{"Blender", "obs", "My \"Game\""}));
	CHECK(a.GetIn("application", "Blender", "hang_timeout") == std::string("120"));
	CHECK(a.GetIn("application", "obs", "hang_timeout") == std::string("0"));
	CHECK(a.GetIn("application", "My \"Game\"", "hang_timeout") == std::string("30"));
	CHECK(!a.GetIn("application", "blender", "hang_timeout"));	// exact name
	CHECK(!a.GetIn("application", "Blender", "other"));
	CHECK(a.BlockNames("unrelated").empty());		// one-line blocks: not read

	a.SetIn("application", "obs", "hang_timeout", "60");		// change in place
	a.SetIn("application", "Blender", "video", "1");		// add before the brace
	a.SetIn("application", "Krita", "hang_timeout", "20");	// new block at the end
	a.RemoveBlock("application", "My \"Game\"");
	CHECK(a.Text() == "hang_timeout 10\n"
		"application \"Blender\" {\n"
		"\thang_timeout 120\n"
		"\t# a comment\n"
		"\tvideo 1\n"
		"}\n"
		"application obs\n"
		"{\n"
		"\thang_timeout 60\n"
		"\tother x\n"
		"}\n"
		"unrelated { hang_timeout 99 }\n"
		"application \"Krita\" {\n"
		"\thang_timeout 20\n"
		"}\n");
	// What it wrote reads back, and the top-level key is still separate.
	SettingsFile a2;
	a2.Parse(a.Text());
	CHECK(a2.GetIn("application", "Krita", "hang_timeout") == std::string("20"));
	CHECK((a2.BlockNames("application")
		== std::vector<std::string>{"Blender", "obs", "Krita"}));
	a2.Set("hang_timeout", "5");
	CHECK(a2.GetIn("application", "Blender", "hang_timeout") == std::string("120"));
	CHECK(a2.Text().rfind("hang_timeout 5\napplication \"Blender\"", 0) == 0);
	// RemoveIn keeps a block with other entries, drops an emptied one.
	a2.RemoveIn("application", "obs", "hang_timeout");
	a2.RemoveIn("application", "Krita", "hang_timeout");
	CHECK((a2.BlockNames("application")
		== std::vector<std::string>{"Blender", "obs"}));
	CHECK(a2.GetIn("application", "obs", "other") == std::string("x"));
	CHECK(!a2.GetIn("application", "obs", "hang_timeout"));
	a2.RemoveIn("application", "Nobody", "hang_timeout");	// no such block

	// Quoting a name written by the panel.
	SettingsFile q;
	q.SetIn("application", "a \"b\" \\c", "hang_timeout", "1");
	CHECK(q.Text() == "application \"a \\\"b\\\" \\\\c\" {\n\thang_timeout 1\n}\n");
	SettingsFile q2;
	q2.Parse(q.Text());
	CHECK(q2.GetIn("application", "a \"b\" \\c", "hang_timeout") == std::string("1"));

	// Save/Load round trip; a missing file loads as empty; the directory
	// is created.
	char dir[] = "/tmp/settings-file-test.XXXXXX";
	CHECK(mkdtemp(dir) != nullptr);
	std::string path = std::string(dir) + "/sub/dir/nvk";
	SettingsFile e;
	CHECK(e.Load(path));
	CHECK(e.Text().empty());
	e.Set("hang_timeout", "0");
	CHECK(e.Save(path));
	SettingsFile r;
	CHECK(r.Load(path));
	CHECK(r.GetNumber("hang_timeout", 10, 0, 3600) == 0);
	CHECK(access((path + ".tmp").c_str(), F_OK) != 0);
	std::string cmd = std::string("rm -rf ") + dir;
	CHECK(system(cmd.c_str()) == 0);

	printf("settings-file test: %d checks passed\n", sChecks);
	return 0;
}
