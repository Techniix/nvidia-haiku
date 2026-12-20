/*
 * Host test of Quasar Setup's verification (QuasarSetup/Verifier.cpp) with
 * a fake system.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <cstdio>
#include <map>
#include <set>
#include <string>

#include "Verifier.h"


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


static const char *kPackage
	= "/boot/home/config/packages/quasar-570.133.07-1-x86_64.hpkg";
static const char *kFirmware = "/boot/home/config/data/firmware/nvidia/570.133.07";


static std::string
GpuNode(int id)
{
	char text[512];
	snprintf(text, sizeof(text),
		"(3)\n"
		"\"pci/domain\" : uint8 : 0 (0)\n"
		"\"pci/bus\" : uint8 : 1 (0x1)\n"
		"\"pci/device\" : uint8 : 0 (0)\n"
		"\"pci/function\" : uint8 : 0 (0)\n"
		"\"device/vendor\" : uint16 : 4318 (0x10de)\n"
		"\"device/id\" : uint16 : %d (0x%x)\n"
		"\"device/type\" : uint16 : 3 (0x3)\n"
		"\"device/subtype\" : uint16 : 0 (0)\n", id, id);
	return text;
}


// A working system with an RTX 5070, booted before the package came.
// quasar-gl-check on the RTX 5070, as Zink names it.
static const char *kGlOnNvk = "renderer: zink Vulkan 1.4(NVIDIA GeForce RTX "
	"5070 (NVK GB205))\nversion: 4.6 (Core Profile) Mesa 26.3.0\n"
	"render: ok\n";
// quasar-vk-check's device line on the RTX 5070.
static const char *kVkOnNvk = "device: NVIDIA GeForce RTX 5070 (NVK GB205) | "
	"vendor: 0x10de | driver: NVK | api: 1.4.318\n";


class FakeSystem : public SystemProbe {
public:
	FakeSystem()
	{
		files = {kPackage, std::string(kFirmware) + "/gsp_ga10x.bin",
			std::string(kFirmware) + "/gsp_tu10x.bin", "/dev/nvidiactl",
			"/dev/graphics/nvidia0"};
		contents["/boot/system/var/log/syslog"]
			= "KERN: Welcome to syslog debug output!\n"
			"KERN: NVRM: Xid (PCI:0000:01:00): 13, an old boot\n"
			"KERN: Welcome to syslog debug output!\n"
			"KERN: nvidia_gsp: NVIDIA PCI devices:\n";
		outputs["listimage app_server"]
			= " 4313 0x1 0x2 0 0 /boot/home/config/add-ons/accelerants/"
			"nvidia_gsp.accelerant\n";
		outputs["vulkaninfo --summary"]
			= "GPU0:\n\tdriverName = NVK\n\tdeviceName = NVIDIA GeForce RTX 5070\n";
		outputs["quasar-gl-check"] = kGlOnNvk;
		commands = {"vulkaninfo", "quasar-gl-check"};
		tree = GpuNode(0x2f04);
	}

	bool Exists(const std::string &path) override
		{ return files.count(path) != 0; }
	std::string ReadFile(const std::string &path) override
		{ return contents[path]; }
	std::string Output(const std::string &command) override
		{ return outputs[command]; }
	bool HasCommand(const std::string &name) override
		{ return commands.count(name) != 0; }
	time_t BootTime() override { return 1000; }
	time_t ModificationTime(const std::string &path) override
		{ return path == kPackage ? packageTime : 0; }
	std::vector<Leftover> Scan() override
	{
		std::vector<Leftover> found;
		if (installed) {
			found.push_back({LeftoverKind::InstalledQuasar,
				LeftoverAction::Keep, kPackage,
				"quasar 570.133.07-1-x86_64 (home)"});
		}
		return found;
	}
	std::string DeviceTree() override { return tree; }

	std::set<std::string> files;
	std::map<std::string, std::string> contents;
	std::map<std::string, std::string> outputs;
	std::set<std::string> commands;
	std::string tree;
	bool installed = true;
	time_t packageTime = 500;
};


static std::string
States(const VerifyReport &r)
{
	std::string s;
	for (const CheckResult &c : r.checks)
		s += c.name + "=" + CheckStateName(c.state) + ";";
	return s;
}


int
main()
{
	const time_t now = 2000;

	{
		FakeSystem system;
		VerifyReport r = Verify(system, false, now);
		CHECK(r.exitCode == 0, "working system: exit %d, %s", r.exitCode,
			States(r).c_str());
		CHECK(States(r) == "package=PASS;GPU=PASS;firmware=PASS;"
			"kernel driver=PASS;driver errors=PASS;accelerant=PASS;Vulkan=PASS;"
			"GL (Zink)=PASS;render test=PASS;",
			"%s", States(r).c_str());
		CHECK(r.text.find("Result: working (exit 0)") != std::string::npos
			&& r.text.find("NVIDIA GeForce RTX 5070 at 0000:01:00.0")
				!= std::string::npos
			&& r.text.find("Quasar, graphics driver for NVIDIA GPUs 570.133.07")
				!= std::string::npos, "report:\n%s", r.text.c_str());
	}
	{
		FakeSystem system;
		system.installed = false;
		VerifyReport r = Verify(system, false, now);
		CHECK(r.exitCode == 3 && r.checks[0].state == CheckState::Fail,
			"not installed: exit %d", r.exitCode);
	}
	{
		FakeSystem system;
		system.tree = "";
		VerifyReport r = Verify(system, false, now);
		CHECK(r.exitCode == 2, "no GPU: exit %d, %s", r.exitCode,
			States(r).c_str());
		system.tree = GpuNode(0x1b80);	// GTX 1080
		r = Verify(system, false, now);
		CHECK(r.exitCode == 2 && r.checks[1].detail.find("not supported")
			!= std::string::npos, "GTX 1080: exit %d, %s", r.exitCode,
			r.checks[1].detail.c_str());
	}
	{
		// Installed since this boot, driver not loaded: wait, not fail.
		FakeSystem system;
		system.packageTime = 1500;
		system.files.erase("/dev/nvidiactl");
		system.outputs["listimage app_server"]
			= " 1 0 0 0 0 /boot/system/add-ons/accelerants/vesa.accelerant\n";
		system.outputs["vulkaninfo --summary"] = "";
		system.outputs["quasar-gl-check"] = "render: no EGL display\n";
		VerifyReport r = Verify(system, false, now);
		CHECK(r.exitCode == 0 && States(r) == "package=PASS;GPU=PASS;"
			"firmware=PASS;kernel driver=AFTER RESTART;"
			"driver errors=AFTER RESTART;accelerant=AFTER RESTART;"
			"Vulkan=AFTER RESTART;GL (Zink)=AFTER RESTART;"
			"render test=AFTER RESTART;", "before restart: exit %d, %s",
			r.exitCode, States(r).c_str());
		// The verifier after the restart is strict.
		r = Verify(system, true, now);
		CHECK(r.exitCode == 1 && r.checks[3].state == CheckState::Fail
			&& r.checks[5].detail == "app_server runs another accelerant",
			"after restart: exit %d, %s", r.exitCode, States(r).c_str());
		CHECK(r.text.find("(after the restart)") != std::string::npos
			&& r.text.find("NOT working (exit 1)") != std::string::npos,
			"report:\n%s", r.text.c_str());
	}
	{
		// An error in this boot fails even before a restart; the Xid of the
		// earlier boot did not.
		FakeSystem system;
		system.contents["/boot/system/var/log/syslog"]
			+= "KERN: NVRM: GPU 0000:01:00.0: RmInitAdapter failed! (0x62:0x55:2068)\n";
		VerifyReport r = Verify(system, false, now);
		CHECK(r.exitCode == 1 && r.checks[4].state == CheckState::Fail
			&& r.checks[4].detail.find("1 error lines") == 0,
			"adapter error: exit %d, %s", r.exitCode,
			r.checks[4].detail.c_str());
	}
	{
		// The boot started in syslog.1.
		std::vector<std::string> log = CurrentBootLog(
			"a\nKERN: Welcome to syslog debug output!\nb\n", "c\nd\n");
		CHECK(log.size() == 4 && log[1] == "b" && log[3] == "d",
			"boot across files: %zu lines", log.size());
		// No marker anywhere: this boot can't be told apart, nothing claimed.
		CHECK(CurrentBootLog("x\n", "y\n").empty(), "no marker");
		CHECK(CurrentBootLog("", "").empty(), "empty logs");
	}
	{
		// Without a syslog of this boot the error check is skipped, not passed.
		FakeSystem system;
		system.contents["/boot/system/var/log/syslog"] = "KERN: no marker\n";
		VerifyReport r = Verify(system, false, now);
		CHECK(r.exitCode == 0 && r.checks[4].state == CheckState::Skipped,
			"no marker: exit %d, %s", r.exitCode, States(r).c_str());
	}
	{
		FakeSystem system;
		system.files.erase(std::string(kFirmware) + "/gsp_ga10x.bin");
		system.commands.clear();
		VerifyReport r = Verify(system, false, now);
		CHECK(r.exitCode == 1 && r.checks[2].state == CheckState::Fail
			&& r.checks.back().state == CheckState::Skipped,
			"missing firmware: exit %d, %s", r.exitCode, States(r).c_str());
	}

	{
		// OpenGL on another driver (llvmpipe) fails the GL check; the render
		// test can still pass there.
		FakeSystem system;
		system.outputs["quasar-gl-check"] = "renderer: llvmpipe (LLVM 21.1.8, "
			"256 bits)\nversion: 4.5 (Core Profile) Mesa 26.3.0\nrender: ok\n";
		VerifyReport r = Verify(system, false, now);
		CHECK(r.exitCode == 1 && r.checks[7].name == "GL (Zink)"
			&& r.checks[7].state == CheckState::Fail
			&& r.checks[7].detail == "OpenGL does not run on NVK: llvmpipe "
				"(LLVM 21.1.8, 256 bits)"
			&& r.checks[8].state == CheckState::Pass,
			"llvmpipe: exit %d, %s", r.exitCode, States(r).c_str());
	}
	{
		// Wrong pixels on NVK, and a check that hung (the watchdog's line).
		FakeSystem system;
		system.outputs["quasar-gl-check"] = std::string(kGlOnNvk).substr(0,
			std::string(kGlOnNvk).find("render: "))
			+ "render: wrong pixels: triangle 0,0,255 (want 255,0,0), "
			"background 0,0,255 (want 0,0,255)\n";
		VerifyReport r = Verify(system, false, now);
		CHECK(r.exitCode == 1 && r.checks[7].state == CheckState::Pass
			&& r.checks[8].state == CheckState::Fail
			&& r.checks[8].detail.find("wrong pixels: triangle 0,0,255") == 0,
			"wrong pixels: %s", States(r).c_str());
		system.outputs["quasar-gl-check"] = "render: no answer within 20 s\n";
		r = Verify(system, true, now);
		CHECK(r.checks[7].state == CheckState::Fail
			&& r.checks[7].detail == "no OpenGL: no answer within 20 s"
			&& r.checks[8].detail == "no answer within 20 s",
			"watchdog: %s / %s", r.checks[7].detail.c_str(),
			r.checks[8].detail.c_str());
		system.outputs["quasar-gl-check"] = "";
		r = Verify(system, true, now);
		CHECK(r.checks[8].detail == "quasar-gl-check gave no answer",
			"no output: %s", r.checks[8].detail.c_str());
	}
	{
		// quasar-vk-check, from the quasar package, is preferred to
		// vulkaninfo (R-29).
		FakeSystem system;
		system.commands.insert("quasar-vk-check");
		system.outputs["vulkaninfo --summary"] = "";
		system.outputs["quasar-vk-check"] = std::string(kVkOnNvk) + "nvk: yes\n";
		VerifyReport r = Verify(system, false, now);
		CHECK(r.checks[6].state == CheckState::Pass
			&& r.checks[6].detail == "NVIDIA GeForce RTX 5070 (NVK GB205) | "
				"vendor: 0x10de | driver: NVK | api: 1.4.318",
			"vk-check pass: %s", r.checks[6].detail.c_str());
		system.outputs["quasar-vk-check"] = "device: llvmpipe (LLVM 21.1.8, "
			"256 bits) | vendor: 0x10005 | driver: llvmpipe | api: 1.4.318\n"
			"nvk: no\n";
		r = Verify(system, false, now);
		CHECK(r.checks[6].state == CheckState::Fail
			&& r.checks[6].detail == "Vulkan does not find NVK on the NVIDIA "
				"GPU (it finds llvmpipe (LLVM 21.1.8, 256 bits) | vendor: "
				"0x10005 | driver: llvmpipe | api: 1.4.318)",
			"vk-check llvmpipe: %s", r.checks[6].detail.c_str());
		CHECK(r.exitCode == 1, "vk-check llvmpipe: exit %d", r.exitCode);
		system.outputs["quasar-vk-check"] = "nvk: Vulkan finds no device\n";
		r = Verify(system, false, now);
		CHECK(r.checks[6].state == CheckState::Fail
			&& r.checks[6].detail == "Vulkan finds no device",
			"vk-check no device: %s", r.checks[6].detail.c_str());
		system.outputs["quasar-vk-check"] = "nvk: no answer within 20 s\n";
		r = Verify(system, false, now);
		CHECK(r.checks[6].detail == "no answer within 20 s",
			"vk-check watchdog: %s", r.checks[6].detail.c_str());
		system.outputs["quasar-vk-check"] = "";
		r = Verify(system, false, now);
		CHECK(r.checks[6].detail == "quasar-vk-check gave no answer",
			"vk-check silent: %s", r.checks[6].detail.c_str());
		// "nvk: yes" without the device line is not believed.
		system.outputs["quasar-vk-check"] = "nvk: yes\n";
		r = Verify(system, false, now);
		CHECK(r.checks[6].state == CheckState::Fail, "vk-check yes alone");
		// Installed since this boot: wait, not fail.
		system.packageTime = 1500;
		system.outputs["quasar-vk-check"] = "nvk: no Vulkan loader "
			"(libvulkan.so.1)\n";
		r = Verify(system, false, now);
		CHECK(r.checks[6].state == CheckState::AfterRestart,
			"vk-check before restart: %s", CheckStateName(r.checks[6].state));
		// Neither tool: skipped.
		FakeSystem bare;
		bare.commands = {"quasar-gl-check"};
		r = Verify(bare, false, now);
		CHECK(r.checks[6].state == CheckState::Skipped
			&& r.checks[6].detail == "vulkaninfo is not installed",
			"no vk tool: %s", r.checks[6].detail.c_str());
	}
	{
		VkCheck vk = ParseVkCheck(std::string("noise\n") + kVkOnNvk
			+ "device: x | vendor: 0x10de | driver: NVIDIA | api: 1.4.0\n"
			"nvk: yes");
		CHECK(vk.devices.size() == 2 && vk.nvk == "yes"
			&& vk.nvkDevice.compare(0, 23, "NVIDIA GeForce RTX 5070") == 0,
			"vk parse: %zu %s|%s", vk.devices.size(), vk.nvk.c_str(),
			vk.nvkDevice.c_str());
		vk = ParseVkCheck("device: x | vendor: 0x10de | driver: NVIDIA | "
			"api: 1.4.0\n");
		CHECK(vk.nvkDevice.empty() && vk.nvk.empty(), "vk parse, no NVK");
	}
	{
		GlCheck gl = ParseGlCheck("renderer: a: b\nversion: 4.6\nrender: ok");
		CHECK(gl.renderer == "a: b" && gl.version == "4.6" && gl.render == "ok",
			"parse: %s|%s|%s", gl.renderer.c_str(), gl.version.c_str(),
			gl.render.c_str());
		gl = ParseGlCheck("noise\nrender: wrong\n");
		CHECK(gl.renderer.empty() && gl.render == "wrong", "parse partial");
	}

	if (sFailures != 0) {
		fprintf(stderr, "verify-test: %d of %d checks failed\n", sFailures,
			sChecks);
		return 1;
	}
	printf("verify-test: %d checks passed\n", sChecks);
	return 0;
}
