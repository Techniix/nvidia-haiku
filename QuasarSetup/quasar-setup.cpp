/*
 * quasar-setup: Quasar Setup's command line (docs/QUASAR-SETUP.md, M-36).
 *
 *   quasar-setup detect      the NVIDIA GPUs and whether Quasar supports them
 *   quasar-setup scan [--root <folder>]
 *                            what earlier drivers left, and what Setup does
 *                            with each (nothing is changed)
 *   quasar-setup install [--yes] [--no-gpu-check] <quasar-*.hpkg>
 *                            install it and retire what it replaces, with
 *                            a backup; undone if a step fails
 *   quasar-setup verify [--after-restart]
 *                            is Quasar installed and working; the report is
 *                            saved in ~/config/settings/quasar
 *   quasar-setup repair [--yes]
 *                            install the same quasar again, clear leftovers
 *   quasar-setup remove [--yes] [--settings] [--backups]
 *                            uninstall quasar and delete Setup's files
 *
 * install, verify, repair and remove follow (docs/QUASAR-SETUP.md, "Order of
 * work"). Exit codes, as proposed to Renga in R-27:
 *   0  done (detect: at least one supported GPU)
 *   1  a check or step failed
 *   2  no supported GPU
 *   3  Quasar is not installed
 *   4  refused (by the user or a policy)
 *   64 wrong usage
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "GpuDetect.h"
#include "Installer.h"
#include "Verifier.h"
#include "LeftoverScan.h"


enum {
	kExitOk = 0,
	kExitFailed = 1,
	kExitNoSupportedGpu = 2,
	kExitNotInstalled = 3,
	kExitRefused = 4,
	kExitUsage = 64,
};


static int
Detect()
{
	std::string tree = ReadDeviceTree();
	if (tree.empty()) {
		fprintf(stderr, "quasar-setup: listdev printed nothing\n");
		return kExitFailed;
	}
	std::vector<NvidiaGpu> gpus = FindNvidiaGpus(ParseListdevTree(tree));
	if (gpus.empty()) {
		printf("No NVIDIA GPU found.\n");
		return kExitNoSupportedGpu;
	}
	bool anySupported = false;
	for (const NvidiaGpu &gpu : gpus) {
		printf("%s  %s (10de:%04x): %s\n", gpu.pci.Location().c_str(),
			gpu.model.c_str(), gpu.pci.deviceId,
			gpu.supported ? "supported" : "not supported");
		if (!gpu.supported)
			printf("    %s\n", gpu.reason.c_str());
		anySupported |= gpu.supported;
	}
	printf("Supported list: %zu GPUs, NVIDIA open kernel modules %s.\n",
		SupportedGpuCount(), SupportedGpusRelease());
	return anySupported ? kExitOk : kExitNoSupportedGpu;
}


static int
Scan(const char *root)
{
	std::vector<Leftover> found = ScanForLeftovers(root);
	if (found.empty()) {
		printf("Nothing found: no earlier driver, no Quasar.\n");
		return kExitNotInstalled;
	}
	bool installed = false;
	for (const Leftover &l : found) {
		printf("%-22s %s\n    %s; %s\n", LeftoverKindName(l.kind),
			l.path.c_str(), l.detail.c_str(), LeftoverActionName(l.action));
		installed |= l.kind == LeftoverKind::InstalledQuasar;
	}
	return installed ? kExitOk : kExitNotInstalled;
}


static std::string
FileContents(const std::string &path)
{
	std::ifstream in(path, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in),
		std::istreambuf_iterator<char>());
}




static int
VerifyCommand(bool afterRestart)
{
	HaikuProbe probe;
	VerifyReport report = Verify(probe, afterRestart, time(nullptr));
	fputs(report.text.c_str(), stdout);
	std::error_code error;
	std::filesystem::path folder = "/boot/home/config/settings/quasar";
	std::filesystem::create_directories(folder, error);
	std::filesystem::path file = folder / (afterRestart
		? "verify-after-restart.txt" : "verify.txt");
	std::ofstream out(file, std::ios::trunc);
	if (out << report.text)
		printf("Saved: %s\n", file.c_str());
	return report.exitCode;
}


static bool
Confirm(bool assumeYes, const char *question)
{
	if (assumeYes)
		return true;
	printf("\n%s [y/N] ", question);
	fflush(stdout);
	char answer[16] = "";
	if (fgets(answer, sizeof(answer), stdin) == nullptr
		|| (answer[0] != 'y' && answer[0] != 'Y')) {
		printf("Nothing was changed.\n");
		return false;
	}
	return true;
}


static std::string
Stamp()
{
	char stamp[32];
	time_t now = time(nullptr);
	strftime(stamp, sizeof(stamp), "%Y-%m-%d-%H%M%S", localtime(&now));
	return stamp;
}


static int
Install(const std::string &packageArgument, bool assumeYes, bool checkGpu)
{
	std::error_code error;
	std::filesystem::path package
		= std::filesystem::absolute(packageArgument, error);
	if (error || !std::filesystem::is_regular_file(package)
		|| PackageName(package.filename().string()) != "quasar") {
		fprintf(stderr, "quasar-setup: %s is not a quasar package file\n",
			packageArgument.c_str());
		return kExitUsage;
	}
	if (checkGpu) {
		int detected = Detect();
		if (detected != kExitOk) {
			fprintf(stderr, "quasar-setup: no supported NVIDIA GPU; nothing "
				"was changed\n");
			return detected;
		}
	}

	std::vector<Leftover> found = ScanForLeftovers("/");
	bool same = false;
	for (const Leftover &l : found) {
		if (l.kind == LeftoverKind::InstalledQuasar
			&& FileContents(l.path) == FileContents(package.string()))
			same = true;
	}
	InstallPlan plan = MakeInstallPlan(found, package.string(), same);
	if (same)
		printf("This quasar package is already installed.\n");
	printf("\nQuasar Setup will:\n");
	for (const PlanStep &step : plan.steps)
		printf("  %-26s %s\n", StepKindName(step.kind), step.path.c_str());
	for (const Leftover &l : plan.notActedOn) {
		printf("  %-26s %s\n    %s\n", "not changed", l.path.c_str(),
			l.detail.c_str());
	}
	if (plan.steps.empty()) {
		printf("  nothing\n");
		return kExitOk;
	}
	if (!Confirm(assumeYes, "Go ahead? Files are moved into a backup, not "
			"deleted."))
		return kExitRefused;

	PkgmanTool pkgman;
	InstallResult result = RunInstall("/", ScanRoots(), plan, pkgman, Stamp());
	for (const std::string &line : result.log)
		printf("  %s\n", line.c_str());
	if (!result.ok) {
		fprintf(stderr, "quasar-setup: the install failed and was undone; "
			"the journal is %s\n", result.journal.c_str());
		return kExitFailed;
	}
	printf("\nQuasar is installed.\n");
	if (!result.backupFolder.empty())
		printf("Backup: %s\n", result.backupFolder.c_str());
	printf("Restart to load the driver.\n");
	return kExitOk;
}


static int
Repair(bool assumeYes)
{
	std::vector<Leftover> found = ScanForLeftovers("/");
	std::string installed;
	for (const Leftover &l : found) {
		if (l.kind == LeftoverKind::InstalledQuasar)
			installed = l.path;
	}
	if (installed.empty()) {
		printf("Quasar is not installed; nothing to repair.\n");
		return kExitNotInstalled;
	}
	namespace fs = std::filesystem;
	std::error_code error;
	fs::path folder = fs::temp_directory_path(error) / ("quasar-repair-"
		+ Stamp());
	fs::path copy = folder / fs::path(installed).filename();
	fs::create_directories(folder, error);
	fs::copy_file(installed, copy, error);
	if (error) {
		fprintf(stderr, "quasar-setup: can't copy %s: %s\n", installed.c_str(),
			error.message().c_str());
		return kExitFailed;
	}
	InstallPlan plan = MakeRepairPlan(found, copy.string());
	printf("Quasar Setup will reinstall %s and:\n",
		fs::path(installed).filename().c_str());
	for (const PlanStep &step : plan.steps)
		printf("  %-26s %s\n", StepKindName(step.kind), step.path.c_str());
	if (!Confirm(assumeYes, "Go ahead? Files are moved into a backup, not "
			"deleted.")) {
		fs::remove_all(folder, error);
		return kExitRefused;
	}
	PkgmanTool pkgman;
	InstallResult result = RunInstall("/", ScanRoots(), plan, pkgman, Stamp());
	fs::remove_all(folder, error);
	for (const std::string &line : result.log)
		printf("  %s\n", line.c_str());
	if (!result.ok) {
		fprintf(stderr, "quasar-setup: the repair failed and was undone; the "
			"journal is %s\n", result.journal.c_str());
		return kExitFailed;
	}
	printf("\nQuasar was reinstalled. Backup: %s\nRestart, then run "
		"\"quasar-setup verify\".\n", result.backupFolder.c_str());
	return kExitOk;
}


static int
Remove(bool assumeYes, const RemoveOptions &options)
{
	printf("Quasar Setup will uninstall the quasar package and delete its own "
		"journals and reports%s%s.\n",
		options.settings ? ", Quasar's settings" : "",
		options.backups ? ", the backups in ~/quasar-backups" : "");
	if (!Confirm(assumeYes, "Go ahead?"))
		return kExitRefused;
	PkgmanTool pkgman;
	RemoveResult result = RunRemove("/", ScanRoots(), pkgman, options);
	for (const std::string &line : result.log)
		printf("  %s\n", line.c_str());
	if (!result.ok) {
		fprintf(stderr, "quasar-setup: the removal failed\n");
		return kExitFailed;
	}
	if (!result.kept.empty()) {
		printf("\nKept (remove with --settings or --backups):\n");
		for (const std::string &path : result.kept)
			printf("  %s\n", path.c_str());
	}
	if (!result.wasInstalled) {
		printf("\nQuasar was not installed.\n");
		return result.removed.empty() ? kExitNotInstalled : kExitOk;
	}
	printf("\nQuasar is removed. Restart to unload the driver.\n");
	return kExitOk;
}


static void
Usage(FILE *to)
{
	fprintf(to,
		"Quasar Setup, for Quasar, graphics driver for NVIDIA GPUs.\n"
		"\n"
		"usage: quasar-setup detect\n"
		"       quasar-setup scan [--root <folder>]\n"
		"       quasar-setup install [--yes] [--no-gpu-check] <quasar-*.hpkg>\n"
		"       quasar-setup verify [--after-restart]\n"
		"       quasar-setup repair [--yes]\n"
		"       quasar-setup remove [--yes] [--settings] [--backups]\n"
		"\n"
		"  detect   list the NVIDIA GPUs and whether Quasar supports them\n"
		"  scan     list what earlier drivers left and what Setup would do\n"
		"           with each; changes nothing (exit 3: Quasar not installed)\n"
		"  install  install the package into the home packages and retire\n"
		"           what it replaces (backup in ~/quasar-backups); undone if\n"
		"           a step fails\n"
		"  verify   check that Quasar is installed and working; the report\n"
		"           goes to ~/config/settings/quasar (exit 1: not working)\n"
		"  repair   install the same quasar again and clear leftovers\n"
		"  remove   uninstall quasar and delete Setup's journals and reports;\n"
		"           settings and backups only when asked\n"
		"\n"
		"Exit codes: 0 done, 1 failed, 2 no supported GPU, 3 Quasar not\n"
		"installed, 4 refused, 64 wrong usage.\n"
		"\n"
		"For tests, QUASAR_SETUP_LISTDEV=<file> replaces \"listdev -d\".\n"
		"\n"
		"NVIDIA and GeForce are trademarks of NVIDIA Corporation. Quasar is\n"
		"an independent project, not affiliated with or endorsed by NVIDIA.\n");
}


int
main(int argc, char **argv)
{
	if (argc == 2 && strcmp(argv[1], "detect") == 0)
		return Detect();
	if (argc >= 2 && strcmp(argv[1], "scan") == 0) {
		if (argc == 2)
			return Scan("/");
		if (argc == 4 && strcmp(argv[2], "--root") == 0)
			return Scan(argv[3]);
	}
	if (argc == 2 && strcmp(argv[1], "verify") == 0)
		return VerifyCommand(false);
	if (argc == 3 && strcmp(argv[1], "verify") == 0
			&& strcmp(argv[2], "--after-restart") == 0)
		return VerifyCommand(true);
	if (argc >= 2 && (strcmp(argv[1], "repair") == 0
			|| strcmp(argv[1], "remove") == 0)) {
		bool assumeYes = false, bad = false;
		RemoveOptions options;
		bool repair = strcmp(argv[1], "repair") == 0;
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--yes") == 0 || strcmp(argv[i], "-y") == 0)
				assumeYes = true;
			else if (!repair && strcmp(argv[i], "--settings") == 0)
				options.settings = true;
			else if (!repair && strcmp(argv[i], "--backups") == 0)
				options.backups = true;
			else
				bad = true;
		}
		if (!bad)
			return repair ? Repair(assumeYes) : Remove(assumeYes, options);
	}
	if (argc >= 3 && strcmp(argv[1], "install") == 0) {
		bool assumeYes = false, checkGpu = true;
		const char *package = nullptr;
		bool bad = false;
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--yes") == 0 || strcmp(argv[i], "-y") == 0)
				assumeYes = true;
			else if (strcmp(argv[i], "--no-gpu-check") == 0)
				checkGpu = false;
			else if (argv[i][0] != '-' && package == nullptr)
				package = argv[i];
			else
				bad = true;
		}
		if (!bad && package != nullptr)
			return Install(package, assumeYes, checkGpu);
	}
	if (argc == 2 && (strcmp(argv[1], "--help") == 0
			|| strcmp(argv[1], "-h") == 0)) {
		Usage(stdout);
		return kExitOk;
	}
	Usage(stderr);
	return kExitUsage;
}
