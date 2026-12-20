/*
 * Quasar Setup: verification; see Verifier.h.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include "Verifier.h"

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>

#include "GpuDetect.h"

#ifdef __HAIKU__
#include <OS.h>
#endif


static const char *const kBootMarker = "Welcome to syslog debug output!";
static const char *const kSyslog = "/boot/system/var/log/syslog";
static const char *const kSyslogPrevious = "/boot/system/var/log/syslog.1";


bool
HaikuProbe::Exists(const std::string &path)
{
	struct stat st;
	return lstat(path.c_str(), &st) == 0;
}


std::string
HaikuProbe::ReadFile(const std::string &path)
{
	std::ifstream in(path, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in),
		std::istreambuf_iterator<char>());
}


std::string
HaikuProbe::Output(const std::string &command)
{
	std::string output;
	FILE *pipe = popen((command + " 2>/dev/null").c_str(), "r");
	if (pipe == nullptr)
		return output;
	char buffer[4096];
	size_t length;
	while ((length = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
		output.append(buffer, length);
	pclose(pipe);
	return output;
}


bool
HaikuProbe::HasCommand(const std::string &name)
{
	return !Output("which " + name).empty();
}


time_t
HaikuProbe::BootTime()
{
#ifdef __HAIKU__
	system_info info;
	get_system_info(&info);
	return (time_t)(info.boot_time / 1000000);
#else
	return 0;
#endif
}


time_t
HaikuProbe::ModificationTime(const std::string &path)
{
	struct stat st;
	return stat(path.c_str(), &st) == 0 ? st.st_mtime : 0;
}


std::vector<Leftover>
HaikuProbe::Scan()
{
	return ScanForLeftovers("/");
}


std::string
HaikuProbe::DeviceTree()
{
	return ReadDeviceTree();
}


std::string
ReadDeviceTree()
{
	// For the QEMU tests: a saved "listdev -d" with a GPU added stands in
	// for the machine's (M-36, "QEMU tests with a stubbed GPU").
	if (const char *stub = getenv("QUASAR_SETUP_LISTDEV")) {
		std::ifstream in(stub);
		return std::string(std::istreambuf_iterator<char>(in),
			std::istreambuf_iterator<char>());
	}
	HaikuProbe probe;
	return probe.Output("/bin/listdev -d");
}


static std::vector<std::string>
Lines(const std::string &text)
{
	std::vector<std::string> lines;
	std::istringstream in(text);
	std::string line;
	while (std::getline(in, line))
		lines.push_back(line);
	return lines;
}


// The lines from the last boot marker on; false when there is none.
static bool
FromLastMarker(const std::vector<std::string> &lines,
	std::vector<std::string> &out)
{
	for (size_t i = lines.size(); i-- > 0;) {
		if (lines[i].find(kBootMarker) != std::string::npos) {
			out.assign(lines.begin() + i, lines.end());
			return true;
		}
	}
	return false;
}


std::vector<std::string>
CurrentBootLog(const std::string &previous, const std::string &current)
{
	std::vector<std::string> lines = Lines(current);
	std::vector<std::string> log;
	if (FromLastMarker(lines, log))
		return log;
	// The boot began in the previous file. With no marker in either, this
	// boot cannot be told from earlier ones: nothing is claimed.
	if (!FromLastMarker(Lines(previous), log))
		return std::vector<std::string>();
	log.insert(log.end(), lines.begin(), lines.end());
	return log;
}


static bool
Contains(const std::string &text, const char *what)
{
	return text.find(what) != std::string::npos;
}


VerifyReport
Verify(SystemProbe &probe, bool afterRestart, time_t now)
{
	VerifyReport report;
	auto add = [&](const std::string &name, CheckState state,
			const std::string &detail) {
		report.checks.push_back({name, state, detail});
	};

	// 1. The package.
	std::string installedPath, version;
	for (const Leftover &l : probe.Scan()) {
		if (l.kind == LeftoverKind::InstalledQuasar) {
			installedPath = l.path;
			std::string file = l.path.substr(l.path.rfind('/') + 1);
			version = PackageVersion(file);
			version = version.substr(0, version.find('-'));
		}
	}
	if (installedPath.empty()) {
		add("package", CheckState::Fail, "the quasar package is not installed");
		report.exitCode = 3;
	} else {
		add("package", CheckState::Pass, installedPath);
	}

	// 2. A supported GPU.
	std::vector<NvidiaGpu> gpus = FindNvidiaGpus(
		ParseListdevTree(probe.DeviceTree()));
	std::string gpuText;
	bool supported = false;
	for (const NvidiaGpu &gpu : gpus) {
		if (!gpuText.empty())
			gpuText += "; ";
		gpuText += gpu.model + " at " + gpu.pci.Location()
			+ (gpu.supported ? "" : " (not supported)");
		supported |= gpu.supported;
	}
	if (supported) {
		add("GPU", CheckState::Pass, gpuText);
	} else {
		add("GPU", CheckState::Fail, gpus.empty() ? "no NVIDIA GPU found"
			: gpuText);
		if (report.exitCode == 0)
			report.exitCode = 2;
	}

	// 3. The firmware of the installed release.
	if (!version.empty()) {
		const std::string folders[] = {
			"/boot/home/config/data/firmware/nvidia/" + version,
			"/boot/system/data/firmware/nvidia/" + version,
		};
		std::string found;
		for (const std::string &folder : folders) {
			if (probe.Exists(folder + "/gsp_ga10x.bin")
				&& probe.Exists(folder + "/gsp_tu10x.bin"))
				found = folder;
		}
		if (found.empty())
			add("firmware", CheckState::Fail, "gsp_ga10x.bin and gsp_tu10x.bin"
				" of " + version + " not found");
		else
			add("firmware", CheckState::Pass, found);
	}

	// The checks of the running driver wait for the restart when the
	// package came after this boot.
	bool waiting = !afterRestart && !installedPath.empty()
		&& probe.ModificationTime(installedPath) > probe.BootTime();
	auto driverCheck = [&](const std::string &name, bool ok,
			const std::string &passDetail, const std::string &failDetail) {
		if (ok)
			add(name, CheckState::Pass, passDetail);
		else if (waiting)
			add(name, CheckState::AfterRestart, "restart to load the driver");
		else
			add(name, CheckState::Fail, failDetail);
	};

	if (!installedPath.empty() && supported) {
		// 4. The kernel driver published its devices.
		bool devices = probe.Exists("/dev/nvidiactl")
			&& probe.Exists("/dev/graphics/nvidia0");
		driverCheck("kernel driver", devices,
			"/dev/nvidiactl and /dev/graphics/nvidia0",
			"/dev/nvidiactl or /dev/graphics/nvidia0 is missing: the driver "
			"did not load or found no GPU");

		// 5. The GPU started, and has reported no error since.
		std::vector<std::string> log = CurrentBootLog(
			probe.ReadFile(kSyslogPrevious), probe.ReadFile(kSyslog));
		std::string errors;
		int errorCount = 0;
		for (const std::string &line : log) {
			if (Contains(line, "RmInitAdapter failed")
				|| Contains(line, "NVRM: Xid")
				|| Contains(line, "fallen off the bus")) {
				if (errorCount++ < 3)
					errors += "\n      " + line;
			}
		}
		if (log.empty())
			add("driver errors", CheckState::Skipped, "no syslog of this boot");
		else if (errorCount > 0)
			add("driver errors", CheckState::Fail, std::to_string(errorCount)
				+ " error lines in this boot's syslog:" + errors);
		else if (waiting)
			add("driver errors", CheckState::AfterRestart,
				"restart to load the driver");
		else
			add("driver errors", CheckState::Pass, "none in this boot's syslog");

		// 6. app_server uses Quasar's accelerant.
		std::string images = probe.Output("listimage app_server");
		driverCheck("accelerant",
			Contains(images, "nvidia_gsp.accelerant"),
			"app_server runs nvidia_gsp.accelerant",
			Contains(images, ".accelerant")
				? "app_server runs another accelerant"
				: "app_server's accelerant could not be read");

		// 7. Vulkan finds NVK. quasar-vk-check comes with the quasar package
		// (Renga has no vulkaninfo, R-29) and runs as its own process with a
		// watchdog; vulkaninfo serves for older packages.
		if (probe.HasCommand("quasar-vk-check")) {
			VkCheck vk = ParseVkCheck(probe.Output("quasar-vk-check"));
			std::string found;
			for (const std::string &device : vk.devices)
				found += (found.empty() ? "" : "; ") + device;
			driverCheck("Vulkan", vk.nvk == "yes" && !vk.nvkDevice.empty(),
				vk.nvkDevice,
				vk.nvk.empty() ? std::string("quasar-vk-check gave no answer")
					: vk.nvk == "yes" || vk.nvk == "no"
						? "Vulkan does not find NVK on the NVIDIA GPU"
							+ (found.empty() ? std::string()
								: " (it finds " + found + ")")
					: vk.nvk);
		} else if (!probe.HasCommand("vulkaninfo")) {
			add("Vulkan", CheckState::Skipped, "vulkaninfo is not installed");
		} else {
			std::string summary = probe.Output("vulkaninfo --summary");
			driverCheck("Vulkan", Contains(summary, "driverName")
					&& Contains(summary, "NVK"),
				"vulkaninfo lists NVK",
				"vulkaninfo does not list NVK on the NVIDIA GPU");
		}

		// 8. OpenGL runs through Zink on NVK, and 9. draws what it should.
		// quasar-gl-check comes with the quasar package (it needs Mesa,
		// which Setup does not) and runs as its own process with a
		// watchdog, so a hung GPU cannot hang Setup.
		if (!probe.HasCommand("quasar-gl-check")) {
			add("GL (Zink)", CheckState::Skipped,
				"quasar-gl-check is not installed (quasar packages before "
				"2026-12-19)");
		} else {
			GlCheck gl = ParseGlCheck(probe.Output("quasar-gl-check"));
			bool onNvk = Contains(gl.renderer, "zink")
				&& Contains(gl.renderer, "NVK");
			driverCheck("GL (Zink)", onNvk,
				gl.renderer + ", " + gl.version,
				gl.renderer.empty()
					? "no OpenGL: " + (gl.render.empty() ? std::string(
						"quasar-gl-check gave no answer") : gl.render)
					: "OpenGL does not run on NVK: " + gl.renderer);
			driverCheck("render test", gl.render == "ok",
				"a triangle drawn and read back",
				gl.render.empty() ? "quasar-gl-check gave no answer"
					: gl.render);
		}
	}

	bool failed = false;
	for (const CheckResult &c : report.checks)
		failed |= c.state == CheckState::Fail;
	if (failed && report.exitCode == 0)
		report.exitCode = 1;

	char when[64];
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime(&now));
	std::string text = "Quasar Setup verification, " + std::string(when)
		+ (afterRestart ? " (after the restart)" : "") + "\n"
		+ "Quasar, graphics driver for NVIDIA GPUs"
		+ (version.empty() ? "" : " " + version) + "\n\n";
	for (const CheckResult &c : report.checks) {
		char line[64];
		snprintf(line, sizeof(line), "%-13s %-15s ", CheckStateName(c.state),
			c.name.c_str());
		text += line + c.detail + "\n";
	}
	text += std::string("\nResult: ")
		+ (report.exitCode == 0 ? "working" : "NOT working") + " (exit "
		+ std::to_string(report.exitCode) + ")\n";
	report.text = text;
	return report;
}


GlCheck
ParseGlCheck(const std::string &output)
{
	GlCheck check;
	size_t start = 0;
	while (start < output.size()) {
		size_t end = output.find('\n', start);
		if (end == std::string::npos)
			end = output.size();
		std::string line = output.substr(start, end - start);
		start = end + 1;
		auto value = [&](const char *key, std::string &into) {
			size_t length = strlen(key);
			if (line.compare(0, length, key) == 0)
				into = line.substr(length);
		};
		value("renderer: ", check.renderer);
		value("version: ", check.version);
		value("render: ", check.render);
	}
	return check;
}


VkCheck
ParseVkCheck(const std::string &output)
{
	VkCheck check;
	size_t start = 0;
	while (start < output.size()) {
		size_t end = output.find('\n', start);
		if (end == std::string::npos)
			end = output.size();
		std::string line = output.substr(start, end - start);
		start = end + 1;
		if (line.compare(0, 8, "device: ") == 0) {
			std::string device = line.substr(8);
			check.devices.push_back(device);
			if (check.nvkDevice.empty()
				&& device.find("| vendor: 0x10de |") != std::string::npos
				&& device.find("| driver: NVK |") != std::string::npos)
				check.nvkDevice = device;
		} else if (line.compare(0, 5, "nvk: ") == 0)
			check.nvk = line.substr(5);
	}
	return check;
}


const char *
CheckStateName(CheckState state)
{
	switch (state) {
		case CheckState::Pass:			return "PASS";
		case CheckState::Fail:			return "FAIL";
		case CheckState::Skipped:		return "SKIPPED";
		case CheckState::AfterRestart:	return "AFTER RESTART";
	}
	return "?";
}
