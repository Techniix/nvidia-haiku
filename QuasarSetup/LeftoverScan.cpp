/*
 * Quasar Setup: the leftover scan; see LeftoverScan.h.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include "LeftoverScan.h"

#include <fnmatch.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <system_error>


namespace fs = std::filesystem;


const char *const kInstallScriptEnvironmentBegin
	= "# >>> nvidia-haiku: managed by tools/install.sh, removed by "
		"tools/uninstall.sh >>>";
const char *const kInstallScriptEnvironmentEnd = "# <<< nvidia-haiku <<<";


// Files of any earlier build, relative to a non-packaged folder: the
// remnant list of tools/install.sh. A '*' may appear in the last part.
static const char *const kRemnantPatterns[] = {
	"add-ons/kernel/drivers/bin/nvidia_gsp",
	"add-ons/kernel/drivers/bin/nvidia_gsp_modeset",
	"add-ons/kernel/drivers/dev/graphics/nvidia_gsp",
	"add-ons/kernel/drivers/dev/nvidia_gsp_modeset",
	"add-ons/accelerants/nvidia_gsp.accelerant",
	"lib/libvulkan_nouveau.so",
	"data/vulkan/icd.d/nouveau_icd.*.json",
	"add-ons/vulkan/icd.d/nouveau_icd.*.json",
	"add-ons/vulkan/icd.d/libvulkan_nouveau.so",
	"add-ons/vulkan/implicit_layer.d/VideoStreamsWsi.so",
	"add-ons/vulkan/implicit_layer.d/VideoStreamsWsi.json",
	"data/firmware/nvidia/*",
	"apps/Nebula",
	"data/deskbar/menu/Applications/Nebula",
	"lib/pkgconfig/nvrm.pc",
	"lib/pkgconfig/nvkms.pc",
};

// EGL vendor files in a non-packaged folder: Nebula put Mesa's there;
// Renga's own Mesa is a package.
static const char *const kEglVendorPatterns[] = {
	"data/glvnd/egl_vendor.d/*.json",
	"add-ons/opengl/egl_vendor.d/*.json",
};

// Haiku's own driver for old NVIDIA cards, in the haiku package.
static const char *const kHaikuDriverFiles[] = {
	"add-ons/kernel/drivers/bin/nvidia",
	"add-ons/kernel/drivers/dev/graphics/nvidia",
	"add-ons/accelerants/nvidia.accelerant",
};

// Quasar's own settings, relative to the user settings folder.
static const char *const kQuasarSettings[] = {
	"kernel/drivers/nvidia_gsp",
	"quasar",
	"nvidia-haiku",
};


static bool
Exists(const fs::path &path)
{
	std::error_code error;
	return fs::symlink_status(path, error).type() != fs::file_type::not_found
		&& !error;
}


// The paths under \a base that \a pattern names.
static std::vector<fs::path>
Match(const fs::path &base, const std::string &pattern)
{
	std::vector<fs::path> found;
	fs::path relative(pattern);
	std::string last = relative.filename().string();
	fs::path folder = base / relative.parent_path();
	if (last.find('*') == std::string::npos) {
		if (Exists(base / relative))
			found.push_back(base / relative);
		return found;
	}
	std::error_code error;
	for (const fs::directory_entry &entry
			: fs::directory_iterator(folder, error)) {
		if (fnmatch(last.c_str(), entry.path().filename().c_str(), 0) == 0)
			found.push_back(entry.path());
	}
	std::sort(found.begin(), found.end());
	return found;
}


// "quasar-570.133.07-1-x86_64.hpkg" -> "quasar"
std::string
PackageName(const std::string &fileName)
{
	size_t dash = fileName.find('-');
	return dash == std::string::npos ? fileName : fileName.substr(0, dash);
}


std::string
PackageVersion(const std::string &fileName)
{
	size_t dash = fileName.find('-');
	if (dash == std::string::npos)
		return std::string();
	std::string rest = fileName.substr(dash + 1);
	if (rest.size() > 5 && rest.compare(rest.size() - 5, 5, ".hpkg") == 0)
		rest.resize(rest.size() - 5);
	return rest;
}


static void
ScanPackages(const fs::path &root, const ScanRoots &roots,
	std::vector<Leftover> &found, bool &quasarInHome)
{
	struct Folder {
		fs::path path;
		bool home;
	};
	// Home first: Setup installs there, so that one is the quasar in use.
	const Folder folders[] = {
		{root / roots.userPackages, true},
		{root / roots.systemPackages, false},
	};
	bool quasarSeen = false;
	quasarInHome = false;
	for (const Folder &folder : folders) {
		for (const fs::path &hpkg : Match(folder.path, "*.hpkg")) {
			std::string file = hpkg.filename().string();
			std::string name = PackageName(file);
			std::string detail = name + " " + PackageVersion(file)
				+ (folder.home ? " (home)" : " (system)");
			if (name == "quasar") {
				if (!quasarSeen) {
					quasarSeen = true;
					quasarInHome = folder.home;
					found.push_back({LeftoverKind::InstalledQuasar,
						LeftoverAction::Keep, hpkg.string(), detail});
				} else {
					found.push_back({LeftoverKind::OldPackage,
						LeftoverAction::UninstallPackage, hpkg.string(),
						detail + ": a second quasar package"});
				}
			} else if (name == "nebula" || name == "nvidia_haiku") {
				found.push_back({LeftoverKind::OldPackage,
					LeftoverAction::UninstallPackage, hpkg.string(), detail});
			}
		}
	}
}


static void
ScanEnvironment(const fs::path &file, std::vector<Leftover> &found)
{
	std::ifstream in(file);
	if (!in)
		return;
	std::string line;
	bool inBlock = false;
	bool blockFound = false;
	while (std::getline(in, line)) {
		if (line == kInstallScriptEnvironmentBegin) {
			inBlock = true;
			blockFound = true;
			continue;
		}
		if (inBlock) {
			if (line == kInstallScriptEnvironmentEnd)
				inBlock = false;
			continue;
		}
		size_t first = line.find_first_not_of(" \t");
		if (first == std::string::npos || line[first] == '#')
			continue;
		if (line.find("VK_DRIVER_FILES") != std::string::npos
				|| line.find("VK_ICD_FILENAMES") != std::string::npos) {
			found.push_back({LeftoverKind::EnvironmentOverride,
				LeftoverAction::ReportOnly, file.string(),
				"a Vulkan driver selection Setup did not write: " + line});
		}
	}
	if (blockFound) {
		found.push_back({LeftoverKind::EnvironmentOverride,
			LeftoverAction::RemoveEnvironmentBlock, file.string(),
			"tools/install.sh's VK_DRIVER_FILES block"});
	}
}


std::vector<Leftover>
ScanForLeftovers(const std::string &rootText, const ScanRoots &roots)
{
	const fs::path root(rootText);
	std::vector<Leftover> found;

	bool quasarInHome = false;
	ScanPackages(root, roots, found, quasarInHome);

	for (const std::string &np : {roots.userNonPackaged, roots.systemNonPackaged}) {
		for (const char *pattern : kRemnantPatterns) {
			for (const fs::path &path : Match(root / np, pattern)) {
				found.push_back({LeftoverKind::NonPackagedCopy,
					LeftoverAction::BackUpAndRemove, path.string(),
					"from an earlier build or a copy made by hand"});
			}
		}
		for (const char *pattern : kEglVendorPatterns) {
			for (const fs::path &path : Match(root / np, pattern)) {
				found.push_back({LeftoverKind::StrayEglVendor,
					LeftoverAction::BackUpAndRemove, path.string(),
					"OpenGL comes from Renga's Mesa package"});
			}
		}
	}

	// NVK manifests from packages: the system's are another package's (never
	// touched); the home one is quasar's own when quasar is in home.
	struct IcdFolder {
		std::string base;
		bool home;
	};
	const IcdFolder icdFolders[] = {
		{roots.system, false},
		{roots.userConfig, true},
	};
	for (const IcdFolder &folder : icdFolders) {
		if (folder.home && quasarInHome)
			continue;
		for (const char *pattern : {"add-ons/vulkan/icd.d/nouveau_icd*.json",
				"data/vulkan/icd.d/nouveau_icd*.json"}) {
			for (const fs::path &path : Match(root / folder.base, pattern)) {
				found.push_back({LeftoverKind::StrayVulkanDriver,
					LeftoverAction::ReportOnly, path.string(),
					"another NVK from a package; Quasar's tools select "
					"Quasar's NVK explicitly"});
			}
		}
	}

	ScanEnvironment(root / roots.userSettings / "boot/UserSetupEnvironment",
		found);

	for (const char *file : kHaikuDriverFiles) {
		fs::path path = root / roots.system / file;
		if (Exists(path)) {
			found.push_back({LeftoverKind::HaikuNvidiaDriver,
				LeftoverAction::DriverChoice, path.string(),
				"Haiku's driver for older NVIDIA cards (haiku package)"});
		}
	}

	for (const char *file : kQuasarSettings) {
		fs::path path = root / roots.userSettings / file;
		if (Exists(path)) {
			found.push_back({LeftoverKind::QuasarSettings,
				LeftoverAction::Keep, path.string(), "Quasar's settings"});
		}
	}
	return found;
}


const char *
LeftoverKindName(LeftoverKind kind)
{
	switch (kind) {
		case LeftoverKind::InstalledQuasar:		return "installed";
		case LeftoverKind::OldPackage:			return "old package";
		case LeftoverKind::NonPackagedCopy:		return "earlier copy";
		case LeftoverKind::StrayVulkanDriver:	return "another NVK";
		case LeftoverKind::StrayEglVendor:		return "EGL vendor file";
		case LeftoverKind::EnvironmentOverride:	return "boot environment";
		case LeftoverKind::HaikuNvidiaDriver:	return "Haiku's nvidia driver";
		case LeftoverKind::QuasarSettings:		return "settings";
	}
	return "?";
}


const char *
LeftoverActionName(LeftoverAction action)
{
	switch (action) {
		case LeftoverAction::Keep:				return "kept";
		case LeftoverAction::BackUpAndRemove:	return "moved to the backup";
		case LeftoverAction::UninstallPackage:	return "copy kept, uninstalled";
		case LeftoverAction::RemoveEnvironmentBlock:
			return "block removed (a copy kept)";
		case LeftoverAction::DriverChoice:
			return "set aside through driver choice";
		case LeftoverAction::ReportOnly:		return "left for you to decide";
	}
	return "?";
}
