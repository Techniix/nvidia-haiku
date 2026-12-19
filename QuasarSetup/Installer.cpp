/*
 * Quasar Setup: installing; see Installer.h.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include "Installer.h"

#include <sys/wait.h>
#include <unistd.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>


namespace fs = std::filesystem;


InstallPlan
MakeInstallPlan(const std::vector<Leftover> &found,
	const std::string &newPackage, bool sameAsInstalled)
{
	InstallPlan plan;
	std::vector<PlanStep> files, copies, uninstalls;
	for (const Leftover &l : found) {
		std::string file = fs::path(l.path).filename().string();
		bool home = l.detail.find("(home)") != std::string::npos;
		switch (l.action) {
			case LeftoverAction::BackUpAndRemove:
				files.push_back({StepKind::MoveToBackup, l.path, "", false});
				break;
			case LeftoverAction::RemoveEnvironmentBlock:
				files.push_back({StepKind::RemoveEnvironmentBlock, l.path, "",
					false});
				break;
			case LeftoverAction::UninstallPackage:
				copies.push_back({StepKind::KeepPackageCopy, l.path,
					PackageName(file), home});
				uninstalls.push_back({StepKind::UninstallPackage, l.path,
					PackageName(file), home});
				break;
			case LeftoverAction::Keep:
				if (l.kind == LeftoverKind::InstalledQuasar && !sameAsInstalled) {
					// Going back to a known-good build must stay possible.
					copies.push_back({StepKind::KeepPackageCopy, l.path,
						"quasar", home});
					uninstalls.push_back({StepKind::UninstallPackage, l.path,
						"quasar", home});
				}
				break;
			case LeftoverAction::DriverChoice:
			case LeftoverAction::ReportOnly:
				plan.notActedOn.push_back(l);
				break;
		}
	}
	plan.steps = files;
	plan.steps.insert(plan.steps.end(), copies.begin(), copies.end());
	plan.steps.insert(plan.steps.end(), uninstalls.begin(), uninstalls.end());
	if (!sameAsInstalled)
		plan.steps.push_back({StepKind::InstallPackage, newPackage, "quasar",
			true});
	return plan;
}


static bool
Run(std::vector<std::string> args)
{
	std::vector<char *> argv;
	for (std::string &arg : args)
		argv.push_back(arg.data());
	argv.push_back(nullptr);
	pid_t child = fork();
	if (child < 0)
		return false;
	if (child == 0) {
		execvp(argv[0], argv.data());
		_exit(127);
	}
	int status = 0;
	if (waitpid(child, &status, 0) != child)
		return false;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}


bool
PkgmanTool::Install(const std::string &file, bool home)
{
	if (home)
		return Run({"pkgman", "install", "-H", "-y", file});
	return Run({"pkgman", "install", "-y", file});
}


bool
PkgmanTool::Uninstall(const std::string &name, bool home)
{
	if (home)
		return Run({"pkgman", "uninstall", "-H", "-y", name});
	return Run({"pkgman", "uninstall", "-y", name});
}


// rename(), or copy and remove across volumes.
static bool
MovePath(const fs::path &from, const fs::path &to)
{
	std::error_code error;
	fs::create_directories(to.parent_path(), error);
	fs::rename(from, to, error);
	if (!error)
		return true;
	fs::copy(from, to, fs::copy_options::recursive
		| fs::copy_options::copy_symlinks, error);
	if (error)
		return false;
	fs::remove_all(from, error);
	return !error;
}


// The file without tools/install.sh's block.
static bool
WithoutEnvironmentBlock(const fs::path &file)
{
	std::ifstream in(file);
	if (!in)
		return false;
	std::string out, line;
	bool inBlock = false;
	while (std::getline(in, line)) {
		if (line == kInstallScriptEnvironmentBegin)
			inBlock = true;
		else if (inBlock && line == kInstallScriptEnvironmentEnd)
			inBlock = false;
		else if (!inBlock)
			out += line + "\n";
	}
	in.close();
	fs::path temporary = file;
	temporary += ".quasar-setup";
	{
		std::ofstream tmp(temporary, std::ios::trunc);
		if (!(tmp << out))
			return false;
	}
	std::error_code error;
	fs::rename(temporary, file, error);
	return !error;
}


namespace {

// A done step and how to undo it.
struct Done {
	StepKind	kind;
	fs::path	original;
	fs::path	saved;		// where the backup copy is
	std::string	package;
	bool		home;
};

}	// namespace


static std::string
Quoted(const fs::path &path)
{
	// One field per tab; paths have no tabs on Haiku in practice, and the
	// journal is read back only by Setup.
	return path.string();
}


InstallResult
RunInstall(const std::string &rootText, const ScanRoots &roots,
	const InstallPlan &plan, PackageTool &packages, const std::string &stamp)
{
	InstallResult result;
	const fs::path root(rootText);
	fs::path backups = root / roots.userHome / "quasar-backups";
	fs::path backup = backups / stamp;
	for (int n = 2; fs::exists(backup); n++)
		backup = backups / (stamp + "-" + std::to_string(n));
	fs::path journalFolder = root / roots.userSettings / "quasar";
	fs::path journalPath = journalFolder / ("setup-" + backup.filename().string()
		+ ".journal");

	std::error_code error;
	fs::create_directories(backup, error);
	fs::create_directories(journalFolder, error);
	std::ofstream journal(journalPath);
	if (error || !journal) {
		result.log.push_back("can't make the backup folder " + backup.string());
		return result;
	}
	result.backupFolder = backup.string();
	result.journal = journalPath.string();
	journal << "quasar-setup journal 1\nbackup\t" << Quoted(backup) << "\n";

	std::vector<Done> done;
	bool failed = false;
	for (const PlanStep &step : plan.steps) {
		fs::path path(step.path);
		// Inside the backup, a path keeps its place under the root.
		fs::path saved = backup / "files" / path.lexically_relative(root);
		bool ok = false;
		switch (step.kind) {
			case StepKind::MoveToBackup:
				ok = MovePath(path, saved);
				break;
			case StepKind::RemoveEnvironmentBlock:
				fs::create_directories(saved.parent_path(), error);
				fs::copy_file(path, saved, fs::copy_options::overwrite_existing,
					error);
				ok = !error && WithoutEnvironmentBlock(path);
				break;
			case StepKind::KeepPackageCopy:
				saved = backup / "packages" / path.filename();
				fs::create_directories(saved.parent_path(), error);
				fs::copy_file(path, saved, fs::copy_options::overwrite_existing,
					error);
				ok = !error;
				break;
			case StepKind::UninstallPackage:
				saved = backup / "packages" / path.filename();
				ok = packages.Uninstall(step.package, step.home);
				break;
			case StepKind::InstallPackage:
				// Recorded where it now is, for repair and remove.
				saved = root / roots.userPackages / path.filename();
				ok = packages.Install(step.path, true);
				break;
		}
		result.log.push_back(std::string(ok ? "done: " : "FAILED: ")
			+ StepKindName(step.kind) + " " + step.path);
		if (!ok) {
			failed = true;
			break;
		}
		journal << StepKindName(step.kind) << "\t" << Quoted(path) << "\t"
			<< Quoted(saved) << "\t" << step.package << "\t"
			<< (step.home ? "home" : "system") << "\n";
		journal.flush();
		done.push_back({step.kind, path, saved, step.package, step.home});
	}

	if (!failed) {
		journal << "result\tinstalled\n";
		result.ok = true;
		// Nothing was backed up: no empty folder left behind.
		if (fs::is_empty(backup, error) && fs::remove(backup, error))
			result.backupFolder.clear();
		return result;
	}

	// Undo in reverse order. A package uninstalled is installed again from
	// its copy; files go back where they were.
	for (auto it = done.rbegin(); it != done.rend(); ++it) {
		bool ok = true;
		switch (it->kind) {
			case StepKind::MoveToBackup:
				ok = MovePath(it->saved, it->original);
				break;
			case StepKind::RemoveEnvironmentBlock:
				fs::copy_file(it->saved, it->original,
					fs::copy_options::overwrite_existing, error);
				ok = !error;
				break;
			case StepKind::KeepPackageCopy:
				break;	// the copy stays in the backup
			case StepKind::UninstallPackage:
				ok = packages.Install(it->saved.string(), it->home);
				break;
			case StepKind::InstallPackage:
				ok = packages.Uninstall(it->package, true);
				break;
		}
		result.log.push_back(std::string(ok ? "undone: " : "COULD NOT UNDO: ")
			+ StepKindName(it->kind) + " " + it->original.string());
		journal << "undone\t" << StepKindName(it->kind) << "\t"
			<< Quoted(it->original) << "\t" << (ok ? "ok" : "failed") << "\n";
	}
	journal << "result\tfailed, undone\n";
	return result;
}


const char *
StepKindName(StepKind kind)
{
	switch (kind) {
		case StepKind::MoveToBackup:			return "move-to-backup";
		case StepKind::RemoveEnvironmentBlock:	return "remove-environment-block";
		case StepKind::KeepPackageCopy:			return "keep-package-copy";
		case StepKind::UninstallPackage:		return "uninstall-package";
		case StepKind::InstallPackage:			return "install-package";
	}
	return "?";
}


InstallPlan
MakeRepairPlan(const std::vector<Leftover> &found,
	const std::string &installedCopy)
{
	bool installed = false;
	for (const Leftover &l : found)
		installed |= l.kind == LeftoverKind::InstalledQuasar;
	if (!installed)
		return InstallPlan();
	// The installed one counts as different from the copy: it is kept,
	// uninstalled and installed again.
	return MakeInstallPlan(found, installedCopy, false);
}


// The files Setup writes in its settings folder: journals and reports.
static bool
IsSetupFile(const std::string &name)
{
	auto ends = [&](const char *suffix) {
		size_t n = strlen(suffix);
		return name.size() >= n
			&& name.compare(name.size() - n, n, suffix) == 0;
	};
	return (name.rfind("setup-", 0) == 0 && ends(".journal"))
		|| name == "verify.txt" || name == "verify-after-restart.txt";
}


RemoveResult
RunRemove(const std::string &rootText, const ScanRoots &roots,
	PackageTool &packages, const RemoveOptions &options)
{
	RemoveResult result;
	const fs::path root(rootText);
	std::error_code error;

	// Every quasar package, the one in use and any other.
	for (const Leftover &l : ScanForLeftovers(rootText, roots)) {
		bool quasar = PackageName(fs::path(l.path).filename().string())
			== "quasar";
		if (!quasar || (l.kind != LeftoverKind::InstalledQuasar
				&& l.kind != LeftoverKind::OldPackage))
			continue;
		result.wasInstalled = true;
		bool home = l.detail.find("(home)") != std::string::npos;
		bool ok = packages.Uninstall("quasar", home);
		result.log.push_back(std::string(ok ? "done: " : "FAILED: ")
			+ "uninstall-package " + l.path);
		if (!ok)
			return result;
	}

	auto remove = [&](const fs::path &path) {
		if (!fs::exists(fs::symlink_status(path, error)))
			return;
		fs::remove_all(path, error);
		result.log.push_back(std::string(error ? "FAILED: " : "done: ")
			+ "delete " + path.string());
		if (!error)
			result.removed.push_back(path.string());
	};

	fs::path settings = root / roots.userSettings / "quasar";
	for (const fs::directory_entry &e : fs::directory_iterator(settings, error)) {
		if (IsSetupFile(e.path().filename().string()))
			remove(e.path());
	}
	const fs::path settingsPaths[] = {
		settings,
		root / roots.userSettings / "kernel/drivers/nvidia_gsp",
		root / roots.userSettings / "nvidia-haiku",
	};
	for (const fs::path &path : settingsPaths) {
		if (options.settings)
			remove(path);
		else if (fs::exists(path, error)
				&& !(fs::is_directory(path, error) && fs::is_empty(path, error)))
			result.kept.push_back(path.string());
		else if (fs::exists(path, error))
			remove(path);	// an empty folder of Setup's
	}
	fs::path backups = root / roots.userHome / "quasar-backups";
	if (options.backups)
		remove(backups);
	else if (fs::exists(backups, error))
		result.kept.push_back(backups.string());

	result.ok = true;
	for (const std::string &line : result.log)
		result.ok &= line.rfind("FAILED", 0) != 0;
	return result;
}
