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
