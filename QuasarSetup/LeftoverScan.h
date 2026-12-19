#pragma once

/*
 * Quasar Setup, step b (docs/QUASAR-SETUP.md): what an earlier driver left
 * behind, and what Setup does about each.
 *
 * The rules are those of tools/install.sh and tools/install-package.sh:
 *  - packages: quasar (the installed one is reported, not touched),
 *    nebula, nvidia_haiku;
 *  - non-packaged copies of any build of this driver (the remnant list of
 *    tools/install.sh), and EGL vendor files there;
 *  - NVK Vulkan manifests outside the quasar package that the loader would
 *    also offer;
 *  - VK_DRIVER_FILES or VK_ICD_FILENAMES in UserSetupEnvironment, and the
 *    block tools/install.sh writes there;
 *  - Haiku's own nvidia driver and accelerant (system package);
 *  - Quasar's own settings (kept).
 *
 * Setup moves non-packaged files into a dated backup, uninstalls old
 * packages through the package kit after keeping a copy, sets Haiku's
 * driver aside through driver choice (R-27) and never deletes a file of a
 * system package. This file only finds; the actions are elsewhere.
 *
 * Plain C++ over a root folder ("/" on Haiku, a fake tree in the tests).
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <string>
#include <vector>


enum class LeftoverKind {
	InstalledQuasar,		// the quasar package in use: reported
	OldPackage,				// nebula, nvidia_haiku, a second quasar
	NonPackagedCopy,		// a file or folder of an earlier build
	StrayVulkanDriver,		// an NVK manifest the loader would also load
	StrayEglVendor,			// an EGL vendor file in non-packaged
	EnvironmentOverride,	// VK_DRIVER_FILES / VK_ICD_FILENAMES at boot
	HaikuNvidiaDriver,		// Haiku's own driver, in the haiku package
	QuasarSettings,			// Quasar's settings: kept unless removing
};

enum class LeftoverAction {
	Keep,				// reported only
	BackUpAndRemove,	// moved into the backup folder
	UninstallPackage,	// a copy kept, then uninstalled with the package kit
	RemoveEnvironmentBlock,	// tools/install.sh's block taken out of the file
	DriverChoice,		// set aside for the GPU through driver choice (R-27)
	ReportOnly,			// the user decides (a line Setup did not write)
};


struct Leftover {
	LeftoverKind	kind;
	LeftoverAction	action;
	std::string		path;		// absolute, under the scanned root
	std::string		detail;		// package name and version, or why
};


struct ScanRoots {
	// Haiku's folders, relative to the root (finddir's answers).
	std::string	systemPackages = "boot/system/packages";
	std::string	userPackages = "boot/home/config/packages";
	std::string	system = "boot/system";
	std::string	systemNonPackaged = "boot/system/non-packaged";
	std::string	userConfig = "boot/home/config";
	std::string	userNonPackaged = "boot/home/config/non-packaged";
	std::string	userSettings = "boot/home/config/settings";
	std::string	userHome = "boot/home";
};


// Everything found under \a root ("/" on Haiku).
std::vector<Leftover> ScanForLeftovers(const std::string &root,
	const ScanRoots &roots = ScanRoots());

const char *LeftoverKindName(LeftoverKind kind);
const char *LeftoverActionName(LeftoverAction action);

// "quasar-570.133.07-1-x86_64.hpkg": "quasar", "570.133.07-1-x86_64".
std::string PackageName(const std::string &fileName);
std::string PackageVersion(const std::string &fileName);

// The first line of tools/install.sh's block in UserSetupEnvironment.
extern const char *const kInstallScriptEnvironmentBegin;
// Its last line.
extern const char *const kInstallScriptEnvironmentEnd;
