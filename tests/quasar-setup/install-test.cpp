/*
 * Host test of Quasar Setup's installer (QuasarSetup/Installer.cpp) on fake
 * Haiku folder trees, with a fake package tool that installs by copying
 * into the packages folder and uninstalls by removing from it.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "Installer.h"


namespace fs = std::filesystem;

static int sFailures = 0;
static int sChecks = 0;
#define CHECK(cond, ...) do { \
	sChecks++; \
	if (!(cond)) { \
		sFailures++; \
		fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
		fprintf(stderr, __VA_ARGS__); \
		fputc('\n', stderr); \
	} \
} while (0)


static void
Put(const fs::path &root, const std::string &relative,
	const std::string &content = "x")
{
	fs::path path = root / relative;
	fs::create_directories(path.parent_path());
	std::ofstream(path) << content;
}


static std::string
Read(const fs::path &path)
{
	std::ifstream in(path);
	std::stringstream s;
	s << in.rdbuf();
	return s.str();
}


class FakePackages : public PackageTool {
public:
	FakePackages(const fs::path &root, const ScanRoots &roots)
		: fRoot(root), fRoots(roots) {}

	bool Install(const std::string &file, bool home) override
	{
		calls += "install " + fs::path(file).filename().string()
			+ (home ? " home;" : " system;");
		if (!failInstallOf.empty()
			&& fs::path(file).filename().string() == failInstallOf)
			return false;
		fs::path to = Folder(home) / fs::path(file).filename();
		std::error_code error;
		fs::create_directories(to.parent_path(), error);
		fs::copy_file(file, to, fs::copy_options::overwrite_existing, error);
		return !error;
	}

	bool Uninstall(const std::string &name, bool home) override
	{
		calls += "uninstall " + name + (home ? " home;" : " system;");
		if (failUninstall)
			return false;
		bool removed = false;
		std::error_code error;
		for (const fs::directory_entry &e
				: fs::directory_iterator(Folder(home), error)) {
			if (PackageName(e.path().filename().string()) == name) {
				fs::remove(e.path());
				removed = true;
			}
		}
		return removed;
	}

	std::string calls;
	std::string failInstallOf;
	bool failUninstall = false;

private:
	fs::path Folder(bool home) const
	{
		return fRoot / (home ? fRoots.userPackages : fRoots.systemPackages);
	}

	fs::path fRoot;
	ScanRoots fRoots;
};


static const char *kEnvironment =
	"export LANG=en\n"
	"# >>> nvidia-haiku: managed by tools/install.sh, removed by "
		"tools/uninstall.sh >>>\n"
	"export VK_DRIVER_FILES=/x.json\n"
	"# <<< nvidia-haiku <<<\n"
	"export MINE=1\n";


static fs::path
MakeDirtyTree(const fs::path &root)
{
	Put(root, "boot/home/config/packages/quasar-570.86.16-1-x86_64.hpkg", "old");
	Put(root, "boot/system/packages/nebula-0.9-1-x86_64.hpkg", "nebula");
	Put(root, "boot/system/packages/haiku-r1~beta5-x86_64.hpkg");
	Put(root, "boot/home/config/non-packaged/add-ons/kernel/drivers/bin/nvidia_gsp");
	Put(root, "boot/home/config/non-packaged/data/firmware/nvidia/570.86.16/gsp.bin");
	Put(root, "boot/system/add-ons/accelerants/nvidia.accelerant");
	Put(root, "boot/home/config/settings/boot/UserSetupEnvironment",
		kEnvironment);
	Put(root, "boot/home/config/settings/kernel/drivers/nvidia_gsp",
		"hardware_cursor true\n");
	fs::path package = root / "Downloads/quasar-570.133.07-1-x86_64.hpkg";
	Put(root, "Downloads/quasar-570.133.07-1-x86_64.hpkg", "new");
	return package;
}


int
main()
{
	char pattern[] = "/tmp/quasar-install-XXXXXX";
	const char *made = mkdtemp(pattern);
	if (made == nullptr) {
		perror("mkdtemp");
		return 2;
	}
	const fs::path base(made);
	const ScanRoots roots;

	// The plan, in order.
	{
		fs::path root = base / "plan";
		fs::path package = MakeDirtyTree(root);
		InstallPlan plan = MakeInstallPlan(ScanForLeftovers(root.string()),
			package.string(), false);
		std::string order;
		for (const PlanStep &s : plan.steps)
			order += std::string(StepKindName(s.kind)) + ":" + s.package + ";";
		CHECK(order == "move-to-backup:;move-to-backup:;"
			"remove-environment-block:;keep-package-copy:quasar;"
			"keep-package-copy:nebula;uninstall-package:quasar;"
			"uninstall-package:nebula;install-package:quasar;",
			"order %s", order.c_str());
		CHECK(plan.notActedOn.size() == 1
			&& plan.notActedOn[0].kind == LeftoverKind::HaikuNvidiaDriver,
			"%zu not acted on", plan.notActedOn.size());
		CHECK(plan.steps[5].home && !plan.steps[6].home,
			"home flags: quasar %d, nebula %d", plan.steps[5].home,
			plan.steps[6].home);

		// The same file again: nothing to install, the quasar kept.
		InstallPlan same = MakeInstallPlan(ScanForLeftovers(root.string()),
			package.string(), true);
		bool installs = false;
		for (const PlanStep &s : same.steps)
			installs |= s.package == "quasar";
		CHECK(!installs, "the same quasar replaced");
	}

	// A full install.
	{
		fs::path root = base / "install";
		fs::path package = MakeDirtyTree(root);
		InstallPlan plan = MakeInstallPlan(ScanForLeftovers(root.string()),
			package.string(), false);
		FakePackages packages(root, roots);
		InstallResult r = RunInstall(root.string(), roots, plan, packages,
			"2026-12-19-0300");
		CHECK(r.ok, "install failed");
		CHECK(packages.calls == "uninstall quasar home;uninstall nebula system;"
			"install quasar-570.133.07-1-x86_64.hpkg home;",
			"calls %s", packages.calls.c_str());
		fs::path backup = root / "boot/home/quasar-backups/2026-12-19-0300";
		CHECK(r.backupFolder == backup.string(), "backup %s",
			r.backupFolder.c_str());
		CHECK(fs::exists(root / "boot/home/config/packages/"
			"quasar-570.133.07-1-x86_64.hpkg"), "new quasar not installed");
		CHECK(!fs::exists(root / "boot/home/config/packages/"
			"quasar-570.86.16-1-x86_64.hpkg"), "old quasar still there");
		CHECK(Read(backup / "packages/quasar-570.86.16-1-x86_64.hpkg") == "old",
			"old quasar's copy");
		CHECK(Read(backup / "packages/nebula-0.9-1-x86_64.hpkg") == "nebula",
			"nebula's copy");
		CHECK(!fs::exists(root / "boot/home/config/non-packaged/add-ons/"
			"kernel/drivers/bin/nvidia_gsp")
			&& fs::exists(backup / "files/boot/home/config/non-packaged/"
				"add-ons/kernel/drivers/bin/nvidia_gsp"),
			"non-packaged driver not moved");
		CHECK(fs::exists(backup / "files/boot/home/config/non-packaged/"
			"data/firmware/nvidia/570.86.16/gsp.bin"), "firmware folder");
		std::string env = Read(root
			/ "boot/home/config/settings/boot/UserSetupEnvironment");
		CHECK(env == "export LANG=en\nexport MINE=1\n", "environment: %s",
			env.c_str());
		CHECK(Read(backup / "files/boot/home/config/settings/boot/"
			"UserSetupEnvironment") == kEnvironment, "environment copy");
		CHECK(fs::exists(root / "boot/system/add-ons/accelerants/"
			"nvidia.accelerant"), "Haiku's accelerant touched");
		CHECK(Read(root / "boot/home/config/settings/kernel/drivers/"
			"nvidia_gsp") == "hardware_cursor true\n", "settings touched");
		std::string journal = Read(r.journal);
		CHECK(journal.find("result\tinstalled") != std::string::npos
			&& journal.find("uninstall-package\t") != std::string::npos,
			"journal: %s", journal.c_str());
		CHECK(journal.find("install-package\t" + package.string() + "\t"
			+ (root / "boot/home/config/packages/"
				"quasar-570.133.07-1-x86_64.hpkg").string() + "\tquasar\thome\n")
			!= std::string::npos, "the installed file in the journal: %s",
			journal.c_str());

		// A rescan now: the new quasar, Haiku's driver, the settings.
		std::vector<Leftover> after = ScanForLeftovers(root.string());
		int other = 0;
		for (const Leftover &l : after) {
			if (l.kind != LeftoverKind::InstalledQuasar
				&& l.kind != LeftoverKind::HaikuNvidiaDriver
				&& l.kind != LeftoverKind::QuasarSettings)
				other++;
		}
		CHECK(other == 0, "%d leftovers after installing", other);

		// A second install (a revision 2) on the same stamp gets its own
		// backup folder, with the replaced quasar in it.
		Put(root, "Downloads/quasar-570.133.07-2-x86_64.hpkg", "rev2");
		InstallResult again = RunInstall(root.string(), roots,
			MakeInstallPlan(after, (root / "Downloads/"
				"quasar-570.133.07-2-x86_64.hpkg").string(), false), packages,
			"2026-12-19-0300");
		CHECK(Read(backup.string() + "-2/packages/"
			"quasar-570.133.07-1-x86_64.hpkg") == "new", "rev 1 kept");
		CHECK(again.ok && again.backupFolder == backup.string() + "-2",
			"second backup %s", again.backupFolder.c_str());
	}

	// Only an install, nothing to back up: no empty backup folder.
	{
		fs::path root = base / "fresh";
		Put(root, "boot/system/packages/haiku-r1~beta5-x86_64.hpkg");
		Put(root, "pkg/quasar-570.133.07-1-x86_64.hpkg", "new");
		FakePackages packages(root, roots);
		InstallResult r = RunInstall(root.string(), roots,
			MakeInstallPlan(ScanForLeftovers(root.string()),
				(root / "pkg/quasar-570.133.07-1-x86_64.hpkg").string(), false),
			packages, "stamp");
		CHECK(r.ok && r.backupFolder.empty()
			&& !fs::exists(root / "boot/home/quasar-backups/stamp"),
			"fresh install: ok %d, backup '%s'", r.ok, r.backupFolder.c_str());
	}

	// The install fails: everything goes back.
	{
		fs::path root = base / "fail";
		fs::path package = MakeDirtyTree(root);
		InstallPlan plan = MakeInstallPlan(ScanForLeftovers(root.string()),
			package.string(), false);
		FakePackages packages(root, roots);
		packages.failInstallOf = "quasar-570.133.07-1-x86_64.hpkg";
		InstallResult r = RunInstall(root.string(), roots, plan, packages,
			"stamp");
		CHECK(!r.ok, "a failed install reported done");
		CHECK(packages.calls == "uninstall quasar home;uninstall nebula system;"
			"install quasar-570.133.07-1-x86_64.hpkg home;"
			"install nebula-0.9-1-x86_64.hpkg system;"
			"install quasar-570.86.16-1-x86_64.hpkg home;",
			"calls %s", packages.calls.c_str());
		CHECK(Read(root / "boot/home/config/packages/"
			"quasar-570.86.16-1-x86_64.hpkg") == "old", "old quasar back");
		CHECK(Read(root / "boot/system/packages/nebula-0.9-1-x86_64.hpkg")
			== "nebula", "nebula back");
		CHECK(fs::exists(root / "boot/home/config/non-packaged/add-ons/"
			"kernel/drivers/bin/nvidia_gsp"), "driver file back");
		CHECK(fs::exists(root / "boot/home/config/non-packaged/data/firmware/"
			"nvidia/570.86.16/gsp.bin"), "firmware back");
		CHECK(Read(root / "boot/home/config/settings/boot/UserSetupEnvironment")
			== kEnvironment, "environment back");
		std::string journal = Read(r.journal);
		CHECK(journal.find("result\tfailed, undone") != std::string::npos
			&& journal.find("\tfailed\n") == std::string::npos,
			"journal: %s", journal.c_str());
	}

	// Repair: the same quasar again from a copy, a new leftover cleared.
	{
		fs::path root = base / "repair";
		Put(root, "boot/home/config/packages/quasar-570.133.07-1-x86_64.hpkg",
			"installed");
		Put(root, "boot/home/config/non-packaged/lib/libvulkan_nouveau.so");
		CHECK(MakeRepairPlan(std::vector<Leftover>(), "x").steps.empty(),
			"a repair plan without quasar installed");
		fs::path copy = root / "tmp/quasar-570.133.07-1-x86_64.hpkg";
		Put(root, "tmp/quasar-570.133.07-1-x86_64.hpkg", "installed");
		FakePackages packages(root, roots);
		InstallResult r = RunInstall(root.string(), roots,
			MakeRepairPlan(ScanForLeftovers(root.string()), copy.string()),
			packages, "repair");
		CHECK(r.ok && packages.calls == "uninstall quasar home;"
			"install quasar-570.133.07-1-x86_64.hpkg home;",
			"repair: ok %d, calls %s", r.ok, packages.calls.c_str());
		CHECK(Read(root / "boot/home/config/packages/"
			"quasar-570.133.07-1-x86_64.hpkg") == "installed",
			"repaired package");
		CHECK(!fs::exists(root / "boot/home/config/non-packaged/lib/"
			"libvulkan_nouveau.so"), "repair left the leftover");
	}

	// Remove: default (settings and backups kept), then everything.
	{
		fs::path root = base / "remove";
		Put(root, "boot/home/config/packages/quasar-570.133.07-1-x86_64.hpkg");
		Put(root, "boot/system/packages/quasar-570.86.16-1-x86_64.hpkg");
		Put(root, "boot/home/config/settings/quasar/setup-2026.journal");
		Put(root, "boot/home/config/settings/quasar/verify.txt");
		Put(root, "boot/home/config/settings/quasar/verify-after-restart.txt");
		Put(root, "boot/home/config/settings/quasar/nvk", "compression off\n");
		Put(root, "boot/home/config/settings/kernel/drivers/nvidia_gsp", "x");
		Put(root, "boot/home/quasar-backups/2026/packages/nebula-1-x86_64.hpkg");
		Put(root, "boot/home/config/settings/other-app", "not ours");

		FakePackages failing(root, roots);
		failing.failUninstall = true;
		RemoveResult f = RunRemove(root.string(), roots, failing,
			RemoveOptions());
		CHECK(!f.ok && f.removed.empty() && fs::exists(root
			/ "boot/home/config/settings/quasar/verify.txt"),
			"failed uninstall: ok %d, %zu removed", f.ok, f.removed.size());

		FakePackages packages(root, roots);
		RemoveResult r = RunRemove(root.string(), roots, packages,
			RemoveOptions());
		CHECK(r.ok && r.wasInstalled, "remove: ok %d", r.ok);
		CHECK(packages.calls == "uninstall quasar home;uninstall quasar system;",
			"calls %s", packages.calls.c_str());
		CHECK(r.removed.size() == 3, "%zu removed", r.removed.size());
		CHECK(r.kept.size() == 3, "%zu kept (settings folder, driver "
			"settings, backups)", r.kept.size());
		std::vector<Leftover> after = ScanForLeftovers(root.string());
		bool onlySettings = true;
		for (const Leftover &l : after)
			onlySettings &= l.kind == LeftoverKind::QuasarSettings;
		CHECK(onlySettings && after.size() == 2, "after remove: %zu findings",
			after.size());

		RemoveOptions all;
		all.settings = true;
		all.backups = true;
		RemoveResult r2 = RunRemove(root.string(), roots, packages, all);
		CHECK(r2.ok && !r2.wasInstalled && r2.kept.empty(),
			"remove all: ok %d, was installed %d, %zu kept", r2.ok,
			r2.wasInstalled, r2.kept.size());
		CHECK(ScanForLeftovers(root.string()).empty()
			&& !fs::exists(root / "boot/home/quasar-backups")
			&& !fs::exists(root / "boot/home/config/settings/quasar"),
			"files left after removing everything");
		CHECK(Read(root / "boot/home/config/settings/other-app") == "not ours",
			"another program's settings touched");
	}

	fs::remove_all(base);
	if (sFailures != 0) {
		fprintf(stderr, "install-test: %d of %d checks failed\n", sFailures,
			sChecks);
		return 1;
	}
	printf("install-test: %d checks passed\n", sChecks);
	return 0;
}
