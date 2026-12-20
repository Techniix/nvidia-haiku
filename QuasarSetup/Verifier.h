#pragma once

/*
 * Quasar Setup, step d (docs/QUASAR-SETUP.md): is Quasar installed and
 * working? A list of checks, each passing, failing, skipped (the tool it
 * needs is missing) or waiting for the restart that loads the driver, and a
 * plain-text report saved for the user and for Renga Doctor (R-27 b).
 *
 * The checks read the system through a SystemProbe, so the tests can give
 * them a fake system.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <ctime>
#include <string>
#include <vector>

#include "LeftoverScan.h"


class SystemProbe {
public:
	virtual ~SystemProbe() = default;
	virtual bool Exists(const std::string &path) = 0;
	virtual std::string ReadFile(const std::string &path) = 0;
	// The command's standard output, or "" when it can't be run.
	virtual std::string Output(const std::string &command) = 0;
	virtual bool HasCommand(const std::string &name) = 0;
	virtual time_t BootTime() = 0;
	virtual time_t ModificationTime(const std::string &path) = 0;
	// The leftover scan of this system.
	virtual std::vector<Leftover> Scan() = 0;
	// "listdev -d".
	virtual std::string DeviceTree() = 0;
};


// The real system ("/").
class HaikuProbe : public SystemProbe {
public:
	bool Exists(const std::string &path) override;
	std::string ReadFile(const std::string &path) override;
	std::string Output(const std::string &command) override;
	bool HasCommand(const std::string &name) override;
	time_t BootTime() override;
	time_t ModificationTime(const std::string &path) override;
	std::vector<Leftover> Scan() override;
	std::string DeviceTree() override;
};


enum class CheckState {
	Pass,
	Fail,
	Skipped,		// cannot be checked here (a tool is missing)
	AfterRestart,	// installed since this boot: the driver is not loaded yet
};


struct CheckResult {
	std::string	name;
	CheckState	state;
	std::string	detail;
};


// quasar-gl-check's answer: its "renderer: ", "version: " and "render: "
// lines, empty when missing.
struct GlCheck {
	std::string renderer;
	std::string version;
	std::string render;
};

GlCheck ParseGlCheck(const std::string &output);


// quasar-vk-check's answer: its "device: " lines, the one where NVK drives
// an NVIDIA GPU, and its "nvk: " line (yes, no, or why there is no Vulkan);
// empty when missing.
struct VkCheck {
	std::vector<std::string> devices;
	std::string nvkDevice;
	std::string nvk;
};

VkCheck ParseVkCheck(const std::string &output);


struct VerifyReport {
	std::vector<CheckResult>	checks;
	int			exitCode = 0;	// R-27's codes: 0, 1, 2 no GPU, 3 not installed
	std::string	text;			// the report as saved
};


// \a afterRestart: the driver must be loaded now (R-27 a's verifier after
// the restart); without it, driver checks wait when the package was
// installed after this boot.
VerifyReport Verify(SystemProbe &probe, bool afterRestart, time_t now);

const char *CheckStateName(CheckState state);

// "listdev -d", or the file QUASAR_SETUP_LISTDEV names (the QEMU tests'
// stubbed GPU).
std::string ReadDeviceTree();

// The syslog lines of the current boot (from the last "Welcome to syslog
// debug output!"), syslog.1 included when the boot started there.
std::vector<std::string> CurrentBootLog(const std::string &previous,
	const std::string &current);
