/*
 * Host test of Quasar Setup's leftover scan (QuasarSetup/LeftoverScan.cpp)
 * on fake Haiku folder trees in a temporary folder.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "LeftoverScan.h"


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


static const Leftover *
Find(const std::vector<Leftover> &found, const std::string &suffix)
{
	for (const Leftover &l : found) {
		if (l.path.size() >= suffix.size()
			&& l.path.compare(l.path.size() - suffix.size(), suffix.size(),
				suffix) == 0)
			return &l;
	}
	return nullptr;
}


static std::map<LeftoverKind, int>
Count(const std::vector<Leftover> &found)
{
	std::map<LeftoverKind, int> count;
	for (const Leftover &l : found)
		count[l.kind]++;
	return count;
}


int
main()
{
	char pattern[] = "/tmp/quasar-scan-XXXXXX";
	const char *made = mkdtemp(pattern);
	if (made == nullptr) {
		perror("mkdtemp");
		return 2;
	}
	const fs::path base(made);

	// A clean system: nothing.
	{
		fs::path root = base / "clean";
		fs::create_directories(root / "boot/system/packages");
		Put(root, "boot/system/packages/haiku-r1~beta5-x86_64.hpkg");
		std::vector<Leftover> found = ScanForLeftovers(root.string());
		CHECK(found.empty(), "%zu findings on a clean system", found.size());
	}

	// Everything at once.
	{
		fs::path root = base / "dirty";
		Put(root, "boot/home/config/packages/quasar-570.133.07-1-x86_64.hpkg");
		Put(root, "boot/system/packages/quasar-570.86.16-1-x86_64.hpkg");
		Put(root, "boot/system/packages/nebula-0.9-1-x86_64.hpkg");
		Put(root, "boot/system/packages/haiku-r1~beta5-x86_64.hpkg");
		Put(root, "boot/home/config/non-packaged/add-ons/kernel/drivers/bin/nvidia_gsp");
		Put(root, "boot/home/config/non-packaged/data/firmware/nvidia/570.86.16/gsp_tu10x.bin");
		Put(root, "boot/home/config/non-packaged/data/vulkan/icd.d/nouveau_icd.x86_64.json");
		Put(root, "boot/home/config/non-packaged/data/glvnd/egl_vendor.d/50_mesa.json");
		Put(root, "boot/system/non-packaged/lib/libvulkan_nouveau.so");
		// another package's NVK; quasar's own in home is not a leftover
		Put(root, "boot/system/add-ons/vulkan/icd.d/nouveau_icd.x86_64.json");
		Put(root, "boot/home/config/add-ons/vulkan/icd.d/nouveau_icd.x86_64.json");
		Put(root, "boot/system/add-ons/kernel/drivers/bin/nvidia");
		Put(root, "boot/system/add-ons/accelerants/nvidia.accelerant");
		Put(root, "boot/home/config/settings/boot/UserSetupEnvironment",
			"export LANG=en\n"
			"# >>> nvidia-haiku: managed by tools/install.sh, removed by "
				"tools/uninstall.sh >>>\n"
			"export VK_DRIVER_FILES=/boot/home/config/non-packaged/x.json\n"
			"# <<< nvidia-haiku <<<\n"
			"# export VK_ICD_FILENAMES=/commented/out\n"
			"export VK_ICD_FILENAMES=/my/own.json\n");
		Put(root, "boot/home/config/settings/kernel/drivers/nvidia_gsp",
			"hardware_cursor true\n");

		std::vector<Leftover> found = ScanForLeftovers(root.string());
		std::map<LeftoverKind, int> n = Count(found);
		CHECK(n[LeftoverKind::InstalledQuasar] == 1, "%d installed",
			n[LeftoverKind::InstalledQuasar]);
		CHECK(n[LeftoverKind::OldPackage] == 2, "%d old packages (want "
			"nebula and the system quasar)", n[LeftoverKind::OldPackage]);
		CHECK(n[LeftoverKind::NonPackagedCopy] == 4, "%d earlier copies",
			n[LeftoverKind::NonPackagedCopy]);
		CHECK(n[LeftoverKind::StrayEglVendor] == 1, "%d EGL vendor files",
			n[LeftoverKind::StrayEglVendor]);
		CHECK(n[LeftoverKind::StrayVulkanDriver] == 1, "%d other NVKs (the "
			"home one is quasar's own)", n[LeftoverKind::StrayVulkanDriver]);
		CHECK(n[LeftoverKind::EnvironmentOverride] == 2, "%d environment "
			"findings (want the block and the user's own line)",
			n[LeftoverKind::EnvironmentOverride]);
		CHECK(n[LeftoverKind::HaikuNvidiaDriver] == 2, "%d Haiku driver files",
			n[LeftoverKind::HaikuNvidiaDriver]);
		CHECK(n[LeftoverKind::QuasarSettings] == 1, "%d settings",
			n[LeftoverKind::QuasarSettings]);

		const Leftover *l = Find(found,
			"home/config/packages/quasar-570.133.07-1-x86_64.hpkg");
		CHECK(l != nullptr && l->kind == LeftoverKind::InstalledQuasar
			&& l->action == LeftoverAction::Keep
			&& l->detail == "quasar 570.133.07-1-x86_64 (home)",
			"home quasar: %s", l ? l->detail.c_str() : "(missing)");
		l = Find(found, "system/packages/nebula-0.9-1-x86_64.hpkg");
		CHECK(l != nullptr && l->action == LeftoverAction::UninstallPackage,
			"nebula");
		CHECK(Find(found, "haiku-r1~beta5-x86_64.hpkg") == nullptr,
			"the haiku package reported");
		l = Find(found, "non-packaged/data/firmware/nvidia/570.86.16");
		CHECK(l != nullptr && l->action == LeftoverAction::BackUpAndRemove,
			"old firmware folder as one unit");
		l = Find(found, "system/add-ons/vulkan/icd.d/nouveau_icd.x86_64.json");
		CHECK(l != nullptr && l->action == LeftoverAction::ReportOnly,
			"a package's file is never moved");
		CHECK(Find(found, "home/config/add-ons/vulkan/icd.d/nouveau_icd.x86_64.json")
			== nullptr, "quasar's own manifest reported");
		l = Find(found, "add-ons/accelerants/nvidia.accelerant");
		CHECK(l != nullptr && l->action == LeftoverAction::DriverChoice,
			"Haiku's accelerant must go through driver choice");
		bool block = false, own = false;
		for (const Leftover &e : found) {
			if (e.kind != LeftoverKind::EnvironmentOverride)
				continue;
			block |= e.action == LeftoverAction::RemoveEnvironmentBlock;
			own |= e.action == LeftoverAction::ReportOnly
				&& e.detail.find("/my/own.json") != std::string::npos;
		}
		CHECK(block && own, "environment: block %d, user's line %d", block, own);
		for (const Leftover &e : found) {
			CHECK(e.path.compare(0, root.string().size(), root.string()) == 0,
				"outside the root: %s", e.path.c_str());
		}
	}

	// quasar only in the system packages: the home manifest is not its own.
	{
		fs::path root = base / "system-quasar";
		Put(root, "boot/system/packages/quasar-570.133.07-1-x86_64.hpkg");
		Put(root, "boot/home/config/add-ons/vulkan/icd.d/nouveau_icd.x86_64.json");
		std::vector<Leftover> found = ScanForLeftovers(root.string());
		std::map<LeftoverKind, int> n = Count(found);
		CHECK(n[LeftoverKind::InstalledQuasar] == 1
			&& n[LeftoverKind::StrayVulkanDriver] == 1,
			"system quasar: %d installed, %d other NVKs",
			n[LeftoverKind::InstalledQuasar], n[LeftoverKind::StrayVulkanDriver]);
	}

	// A root that does not exist: nothing, no exception.
	CHECK(ScanForLeftovers((base / "missing").string()).empty(),
		"findings under a missing root");

	fs::remove_all(base);
	if (sFailures != 0) {
		fprintf(stderr, "scan-test: %d of %d checks failed\n", sFailures,
			sChecks);
		return 1;
	}
	printf("scan-test: %d checks passed\n", sChecks);
	return 0;
}
