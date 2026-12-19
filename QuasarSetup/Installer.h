#pragma once

/*
 * Quasar Setup, step c (docs/QUASAR-SETUP.md): installing the quasar
 * package and retiring what it replaces, as tools/install-package.sh does,
 * with a journal so that a failed install is undone and repair and remove
 * know what Setup did.
 *
 * MakeInstallPlan() turns the leftover scan into ordered steps;
 * RunInstall() carries them out through a PackageTool (pkgman on Haiku, a
 * fake in the tests) and std::filesystem, writing each done step to the
 * journal first. When a step fails, the steps already done are undone in
 * reverse order.
 *
 * The package daemon keeps the state before each package change (the
 * restore point; R-27 c asks for a reason line on it). Setup's own backup
 * holds the files and package copies it moved or replaced.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <string>
#include <vector>

#include "LeftoverScan.h"


enum class StepKind {
	MoveToBackup,		// a non-packaged file or folder into the backup
	RemoveEnvironmentBlock,	// tools/install.sh's block, a copy kept
	KeepPackageCopy,	// copy a package file into the backup
	UninstallPackage,	// through the PackageTool
	InstallPackage,		// the new quasar, into the home packages
};


struct PlanStep {
	StepKind	kind;
	std::string	path;		// the file, folder or package file
	std::string	package;	// the package name (package steps)
	bool		home = false;	// home packages, not the system's
};


struct InstallPlan {
	std::vector<PlanStep>	steps;
	// Findings Setup does not act on, for the report: Haiku's driver
	// (driver choice, R-27 a), lines and files of the user's own.
	std::vector<Leftover>	notActedOn;
};


// \a newPackage is the quasar package file to install. The installed
// quasar is replaced unless it is the same file (\a sameAsInstalled).
InstallPlan MakeInstallPlan(const std::vector<Leftover> &found,
	const std::string &newPackage, bool sameAsInstalled);


class PackageTool {
public:
	virtual ~PackageTool() = default;
	// "pkgman install [-H] -y <file>"; true on success.
	virtual bool Install(const std::string &file, bool home) = 0;
	// "pkgman uninstall [-H] -y <name>".
	virtual bool Uninstall(const std::string &name, bool home) = 0;
};


// Runs pkgman (Haiku).
class PkgmanTool : public PackageTool {
public:
	bool Install(const std::string &file, bool home) override;
	bool Uninstall(const std::string &name, bool home) override;
};


struct InstallResult {
	bool			ok = false;
	std::string		backupFolder;
	std::string		journal;
	std::vector<std::string>	log;	// one line per step, for the user
};


// \a root is "/" on Haiku. The backup goes in a new folder under
// <home>/quasar-backups, the journal in <settings>/quasar.
InstallResult RunInstall(const std::string &root, const ScanRoots &roots,
	const InstallPlan &plan, PackageTool &packages, const std::string &stamp);

const char *StepKindName(StepKind kind);


// Repair (step f): the installed quasar again, from a copy of its own file,
// and the leftovers cleared as for an install. \a installedCopy is where
// the caller copied the installed package file (outside the packages
// folder). An empty plan when quasar is not installed.
InstallPlan MakeRepairPlan(const std::vector<Leftover> &found,
	const std::string &installedCopy);


struct RemoveOptions {
	bool	settings = false;	// Quasar's settings too
	bool	backups = false;	// ~/quasar-backups too
};


struct RemoveResult {
	bool			ok = false;
	bool			wasInstalled = false;
	std::vector<std::string>	removed;	// paths deleted
	std::vector<std::string>	kept;		// left on request, for the report
	std::vector<std::string>	log;
};


// Remove (step f): uninstall every quasar package, then delete the files
// Setup itself wrote (journals, reports), and with \a options the settings
// and backups. Nothing is deleted when the uninstall fails.
RemoveResult RunRemove(const std::string &root, const ScanRoots &roots,
	PackageTool &packages, const RemoveOptions &options);
