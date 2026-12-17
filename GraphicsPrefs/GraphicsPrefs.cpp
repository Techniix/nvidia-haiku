/*
 * Graphics: Quasar's preferences for the NVIDIA driver.
 *
 *  - "GPU": what the driver reports about each GPU (name, PCI location,
 *    video memory in use, performance state, driver version), refreshed
 *    every two seconds.
 *  - "Settings": the driver's user-facing switches, saved as soon as they
 *    change, like the other preferences:
 *      Recover from GPU hangs, after N seconds -> hang_timeout in
 *        ~/config/settings/quasar/nvk (NVK; 0 = off; programs started
 *        afterwards). NVK_NVRM_HANG_TIMEOUT still overrides it.
 *      Hardware mouse cursor -> hardware_cursor in
 *        ~/config/settings/kernel/drivers/nvidia_gsp (the accelerant; at
 *        the next start of the desktop).
 *      Detailed driver log -> verbose in the same file (the kernel driver;
 *        at the next boot).
 *      Hardware video decoding (experimental) -> video_decode in
 *        ~/config/settings/quasar/nvk (NVK's Vulkan Video; programs started
 *        afterwards; NVK_EXPERIMENTAL, when set, overrides it).
 *      Image compression (experimental) -> image_compression in the same
 *        file (NVK's compressible PTE kinds with RM's compression tags;
 *        programs started afterwards; NVK_NVRM_COMPRESSION overrides it).
 *      Monitor brightness over DDC/CI (experimental) -> ddc_brightness in
 *        ~/config/settings/kernel/drivers/nvidia_gsp (the accelerant's
 *        brightness hooks, for the Screen preferences' slider; at the next
 *        start of the desktop).
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <Application.h>
#include <Box.h>
#include <Button.h>
#include <Messenger.h>
#include <CheckBox.h>
#include <FindDirectory.h>
#include <GroupLayout.h>
#include <GridLayoutBuilder.h>
#include <LayoutBuilder.h>
#include <MessageRunner.h>
#include <SpaceLayoutItem.h>
#include <Path.h>
#include <OptionPopUp.h>
#include <StringView.h>
#include <TabView.h>
#include <Window.h>

#include <cstdio>
#include <memory>
#include <utility>
#include <vector>
#include <string>

#include "DisplayInfo.h"
#include "GpuInfo.h"
#include "SettingsFile.h"


static const char *kSignature = "application/x-vnd.Quasar-GraphicsPrefs";

static const long kDefaultHangTimeout = 10;	// NVK's default, seconds
static const long kMaxHangTimeout = 3600;		// NVK's limit

// The hang timeouts offered, in seconds.
static const long kTimeoutChoices[] = {5, 10, 20, 30, 60, 120, 300, 600};

static std::string
TimeoutLabel(long seconds)
{
	if (seconds % 60 == 0 && seconds >= 60)
		return std::to_string(seconds / 60)
			+ (seconds == 60 ? " minute" : " minutes");
	return std::to_string(seconds) + (seconds == 1 ? " second" : " seconds");
}

enum {
	kMsgRefresh = 'rfsh',
	kMsgChanged = 'chng',
	kMsgDefaults = 'dflt',
	kMsgRevert = 'rvrt',
	kMsgRefreshDisplays = 'rfdp',
	kMsgTabSelected = 'tabs',
	kMsgDisplaysRead = 'dprd',
};


static std::string
UserSettingsPath(const char *leaf)
{
	BPath path;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK)
		return std::string("/boot/home/config/settings/") + leaf;
	path.Append(leaf);
	return path.Path();
}


static std::string
FormatBytes(uint64_t bytes)
{
	char buffer[32];
	if (bytes >= (1ull << 30))
		snprintf(buffer, sizeof(buffer), "%.1f GiB", bytes / (double)(1ull << 30));
	else
		snprintf(buffer, sizeof(buffer), "%llu MiB",
			(unsigned long long)(bytes >> 20));
	return buffer;
}


// The values the Settings tab edits, read from and written to the two
// files.
struct Settings {
	bool hangRecovery = true;
	long hangTimeout = kDefaultHangTimeout;
	bool hardwareCursor = true;
	bool verbose = false;
	bool videoDecode = false;
	bool imageCompression = false;
	bool ddcBrightness = false;

	static std::string NvkPath() { return UserSettingsPath("quasar/nvk"); }
	static std::string DriverPath()
		{ return UserSettingsPath("kernel/drivers/nvidia_gsp"); }

	void Load()
	{
		SettingsFile nvk, driver;
		nvk.Load(NvkPath());
		driver.Load(DriverPath());
		long timeout = nvk.GetNumber("hang_timeout", kDefaultHangTimeout, 0,
			kMaxHangTimeout);
		hangRecovery = timeout != 0;
		hangTimeout = timeout != 0 ? timeout : kDefaultHangTimeout;
		hardwareCursor = driver.GetBool("hardware_cursor", true);
		verbose = driver.GetBool("verbose", false);
		videoDecode = nvk.GetBool("video_decode", false);
		imageCompression = nvk.GetBool("image_compression", false);
		ddcBrightness = driver.GetBool("ddc_brightness", false);
	}

	bool Save() const
	{
		SettingsFile nvk, driver;
		if (!nvk.Load(NvkPath()) || !driver.Load(DriverPath()))
			return false;
		nvk.Set("hang_timeout",
			std::to_string(hangRecovery ? hangTimeout : 0));
		nvk.Set("video_decode", videoDecode ? "true" : "false");
		nvk.Set("image_compression", imageCompression ? "true" : "false");
		driver.Set("hardware_cursor", hardwareCursor ? "true" : "false");
		driver.Set("verbose", verbose ? "true" : "false");
		driver.Set("ddc_brightness", ddcBrightness ? "true" : "false");
		return nvk.Save(NvkPath()) && driver.Save(DriverPath());
	}

	bool IsDefault() const
	{
		return hangRecovery && hangTimeout == kDefaultHangTimeout
			&& hardwareCursor && !verbose && !videoDecode && !imageCompression
			&& !ddcBrightness;
	}

	bool operator==(const Settings &o) const
	{
		return hangRecovery == o.hangRecovery && hangTimeout == o.hangTimeout
			&& hardwareCursor == o.hardwareCursor && verbose == o.verbose
			&& videoDecode == o.videoDecode
			&& imageCompression == o.imageCompression
			&& ddcBrightness == o.ddcBrightness;
	}
};


// Removes and deletes every view of a page before it is rebuilt.
static void
ClearLayout(BGroupLayout *layout)
{
	while (layout->CountItems() > 0) {
		BLayoutItem *item = layout->RemoveItem((int32)0);
		BView *view = item->View();
		delete item;
		if (view != nullptr) {
			view->RemoveSelf();
			delete view;
		}
	}
}


class GpuView : public BView {
public:
	GpuView()
		:
		BView("GPU", 0)
	{
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		fLayout = new BGroupLayout(B_VERTICAL, B_USE_DEFAULT_SPACING);
		SetLayout(fLayout);
		fLayout->SetInsets(B_USE_WINDOW_SPACING);
	}

	void Update(const GpuSummary &summary)
	{
		// Rebuild: there are a handful of labels, every two seconds.
		ClearLayout(fLayout);

		if (!summary.error.empty())
			fLayout->AddView(new BStringView("error", summary.error.c_str()));
		for (const GpuInfo &gpu : summary.gpus) {
			BBox *box = new BBox("gpu");
			box->SetLabel(gpu.name.empty() ? "NVIDIA GPU" : gpu.name.c_str());
			BGridLayout *grid = new BGridLayout(B_USE_DEFAULT_SPACING,
				B_USE_SMALL_SPACING);
			BView *inner = new BView("grid", 0, grid);
			inner->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
			grid->SetInsets(B_USE_DEFAULT_SPACING);
			int row = 0;
			auto addRow = [&](const char *label, const std::string &value) {
				grid->AddView(new BStringView("label", label), 0, row);
				grid->AddView(new BStringView("value", value.c_str()), 1, row);
				row++;
			};
			char pci[64];
			snprintf(pci, sizeof(pci), "%04x:%02x:%02x.%x (device %04x)",
				gpu.pciDomain, gpu.pciBus, gpu.pciSlot, gpu.pciFunction,
				gpu.pciDeviceId);
			addRow("PCI location:", pci);
			addRow("Video memory in use:", gpu.vramTotal != 0
				? FormatBytes(gpu.vramTotal - gpu.vramFree) + " of "
					+ FormatBytes(gpu.vramTotal)
				: std::string("unknown"));
			auto percent = [](int32_t value) {
				return value >= 0 ? std::to_string(value) + " %"
					: std::string("unknown");
			};
			addRow("Graphics load:", percent(gpu.graphicsLoad));
			addRow("Memory bandwidth load:", percent(gpu.memoryLoad));
			addRow("Video decoder load:", percent(gpu.videoDecodeLoad));
			addRow("Performance state:", gpu.pstate >= 0
				? "P" + std::to_string(gpu.pstate)
					+ (gpu.pstate == 0 ? " (fastest)" : "")
				: std::string("unknown"));
			if (!gpu.error.empty())
				addRow("Error:", gpu.error);
			box->AddChild(inner);
			fLayout->AddView(box);
		}
		if (summary.driverLoaded) {
			fLayout->AddView(new BStringView("version",
				("Driver version: " + (summary.driverVersion.empty()
					? std::string("unknown") : summary.driverVersion)).c_str()));
		}
		fLayout->AddItem(BSpaceLayoutItem::CreateGlue());
	}

private:
	BGroupLayout *fLayout;
};


// The Displays page's data: each GPU's displays, read by
// DisplayQueryThread() so the window never waits for NVKMS.
struct DisplayGroup {
	std::string prefix;			// "GPU name: " with several GPUs, else ""
	DisplaySummary summary;
};

struct DisplayQueryResult {
	bool driverLoaded = false;
	std::vector<DisplayGroup> groups;
};

struct DisplayQueryJob {
	BMessenger target;
	bool driverLoaded = false;
	std::vector<std::pair<std::string, uint32_t>> gpus;	// prefix, device id
};


// Reads every GPU's displays and posts kMsgDisplaysRead with the result
// (a DisplayQueryResult the window then owns). If the window is gone the
// message cannot be sent and the result is freed here.
static status_t
DisplayQueryThread(void *data)
{
	std::unique_ptr<DisplayQueryJob> job((DisplayQueryJob *)data);
	auto result = std::make_unique<DisplayQueryResult>();
	result->driverLoaded = job->driverLoaded;
	for (const auto &[prefix, deviceId] : job->gpus)
		result->groups.push_back({prefix, QueryDisplays(deviceId)});
	BMessage done(kMsgDisplaysRead);
	done.AddPointer("result", result.get());
	if (job->target.SendMessage(&done) == B_OK)
		result.release();
	return B_OK;
}


// The connected displays, as NVKMS reports them. Read when the tab is
// chosen and on "Refresh", not on a timer, and on a thread of its own:
// NVKMS probes the displays again (EDID over I2C or the DisplayPort AUX
// channel) for every query.
class DisplaysView : public BView {
public:
	DisplaysView()
		:
		BView("Displays", 0)
	{
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		fLayout = new BGroupLayout(B_VERTICAL, B_USE_DEFAULT_SPACING);
		SetLayout(fLayout);
		fLayout->SetInsets(B_USE_WINDOW_SPACING);
	}

	void ShowReading()
	{
		ClearLayout(fLayout);
		fLayout->AddView(new BStringView("reading", "Reading the displays\xe2\x80\xa6"));
		fLayout->AddItem(BSpaceLayoutItem::CreateGlue());
	}

	void Update(const DisplayQueryResult &result)
	{
		ClearLayout(fLayout);
		if (!result.driverLoaded) {
			fLayout->AddView(new BStringView("error",
				"The NVIDIA driver is not loaded."));
		}
		for (const DisplayGroup &group : result.groups) {
			const std::string &prefix = group.prefix;
			const DisplaySummary &summary = group.summary;
			if (!summary.error.empty()) {
				fLayout->AddView(new BStringView("error",
					(prefix + summary.error).c_str()));
				continue;
			}
			if (summary.displays.empty()) {
				fLayout->AddView(new BStringView("none",
					(prefix + "No display connected.").c_str()));
			}
			for (const DisplayInfo &display : summary.displays)
				AddDisplay(prefix, display);
		}
		BButton *refresh = new BButton("Refresh", new BMessage(kMsgRefreshDisplays));
		BLayoutBuilder::Group<>(fLayout)
			.AddGroup(B_HORIZONTAL)
				.AddGlue()
				.Add(refresh)
			.End()
			.AddGlue();
	}

private:
	void AddDisplay(const std::string &prefix, const DisplayInfo &display)
	{
		BBox *box = new BBox("display");
		box->SetLabel((prefix + (display.name.empty() ? std::string("Display")
			: display.name)).c_str());
		BGridLayout *grid = new BGridLayout(B_USE_DEFAULT_SPACING,
			B_USE_SMALL_SPACING);
		BView *inner = new BView("grid", 0, grid);
		inner->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		grid->SetInsets(B_USE_DEFAULT_SPACING);
		int row = 0;
		auto addRow = [&](const char *label, const std::string &value) {
			grid->AddView(new BStringView("label", label), 0, row);
			grid->AddView(new BStringView("value", value.c_str()), 1, row);
			row++;
		};
		if (display.internal)
			addRow("Type:", "Built-in panel");
		if (display.widthCm != 0 && display.heightCm != 0) {
			addRow("Size:", std::to_string(display.widthCm) + " \xc3\x97 "
				+ std::to_string(display.heightCm) + " cm");
		}
		std::string depth = display.currentBpc > 0
			? FormatBpc(display.currentBpc) + " bits per colour"
			: std::string("not in use");
		if (display.maxBpc > 0)
			depth += " (the display takes up to " + FormatBpc(display.maxBpc) + ")";
		addRow("Colour depth:", depth);
		addRow("HDR:", display.hdr ? "supported by the display"
			: "not supported by the display");
		addRow("Variable refresh rate:", FormatVrr(display.vrr));
		box->AddChild(inner);
		fLayout->AddView(box);
	}

	BGroupLayout *fLayout;
};


// Tells the window which tab was chosen, so the Displays page reads the
// displays when it is shown.
class TabView : public BTabView {
public:
	TabView() : BTabView("tabs", B_WIDTH_FROM_LABEL) {}

	void Select(int32 index) override
	{
		BTabView::Select(index);
		if (Window() != nullptr)
			Window()->PostMessage(kMsgTabSelected);
	}
};


class SettingsView : public BView {
public:
	SettingsView()
		:
		BView("Settings", 0)
	{
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

		fHangRecovery = new BCheckBox("hang", "Recover from GPU hangs",
			new BMessage(kMsgChanged));
		fHangTimeout = new BOptionPopUp("timeout",
			"Stop a program's GPU work after:", new BMessage(kMsgChanged));
		for (long seconds : kTimeoutChoices)
			fHangTimeout->AddOption(TimeoutLabel(seconds).c_str(), seconds);
		BStringView *hangNote = new BStringView("hangNote",
			"A program whose GPU work makes no progress for that long gets "
			"a device-lost error instead of freezing the display.");
		BStringView *hangNote2 = new BStringView("hangNote2",
			"Applies to programs started afterwards.");

		fVideoDecode = new BCheckBox("video",
			"Hardware video decoding (experimental)", new BMessage(kMsgChanged));
		BStringView *videoNote = new BStringView("videoNote",
			"H.264 through Vulkan Video, for the Media Kit and other "
			"programs. Applies to programs started afterwards.");

		fImageCompression = new BCheckBox("compression",
			"Image compression (experimental)", new BMessage(kMsgChanged));
		BStringView *compressionNote = new BStringView("compressionNote",
			"Compresses render targets in video memory for speed. Applies "
			"to programs started afterwards.");

		fHardwareCursor = new BCheckBox("cursor", "Hardware mouse cursor",
			new BMessage(kMsgChanged));
		BStringView *cursorNote = new BStringView("cursorNote",
			"Takes effect the next time the desktop starts.");

		fDdcBrightness = new BCheckBox("ddc",
			"Monitor brightness over DDC/CI (experimental)",
			new BMessage(kMsgChanged));
		BStringView *ddcNote = new BStringView("ddcNote",
			"Lets the Screen preferences set an external monitor's "
			"brightness. Takes effect the next time the desktop starts.");

		fVerbose = new BCheckBox("verbose",
			"Detailed driver log (for bug reports)", new BMessage(kMsgChanged));
		BStringView *verboseNote = new BStringView("verboseNote",
			"Takes effect at the next boot.");

		BFont small(be_plain_font);
		small.SetSize(small.Size() * 0.9f);
		for (BStringView *note : {hangNote, hangNote2, videoNote,
				compressionNote, cursorNote, ddcNote, verboseNote})
			note->SetFont(&small);

		fDefaults = new BButton("Defaults", new BMessage(kMsgDefaults));
		fRevert = new BButton("Revert", new BMessage(kMsgRevert));

		BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_DEFAULT_SPACING)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(fHangRecovery)
			.AddGroup(B_VERTICAL, B_USE_SMALL_SPACING)
				.SetInsets(B_USE_ITEM_INSETS, 0, 0, 0)
				.Add(fHangTimeout)
				.Add(hangNote)
				.Add(hangNote2)
			.End()
			.Add(fVideoDecode)
			.AddGroup(B_VERTICAL, 0)
				.SetInsets(B_USE_ITEM_INSETS, 0, 0, 0)
				.Add(videoNote)
			.End()
			.Add(fImageCompression)
			.AddGroup(B_VERTICAL, 0)
				.SetInsets(B_USE_ITEM_INSETS, 0, 0, 0)
				.Add(compressionNote)
			.End()
			.Add(fHardwareCursor)
			.AddGroup(B_VERTICAL, 0)
				.SetInsets(B_USE_ITEM_INSETS, 0, 0, 0)
				.Add(cursorNote)
			.End()
			.Add(fDdcBrightness)
			.AddGroup(B_VERTICAL, 0)
				.SetInsets(B_USE_ITEM_INSETS, 0, 0, 0)
				.Add(ddcNote)
			.End()
			.Add(fVerbose)
			.AddGroup(B_VERTICAL, 0)
				.SetInsets(B_USE_ITEM_INSETS, 0, 0, 0)
				.Add(verboseNote)
			.End()
			.AddGlue()
			.AddGroup(B_HORIZONTAL)
				.Add(fDefaults)
				.Add(fRevert)
				.AddGlue()
			.End();

		fOriginal.Load();
		fCurrent = fOriginal;
	}

	void AttachedToWindow() override
	{
		BView::AttachedToWindow();
		for (BControl *control : std::initializer_list<BControl *>{
				fHangRecovery, fHangTimeout, fVideoDecode, fImageCompression,
				fHardwareCursor, fDdcBrightness, fVerbose,
				fDefaults, fRevert})
			control->SetTarget(this);
		Show(fCurrent);
	}

	void MessageReceived(BMessage *message) override
	{
		switch (message->what) {
			case kMsgChanged:
				fCurrent.hangRecovery = fHangRecovery->Value() == B_CONTROL_ON;
				{
					int32 seconds;
					if (fHangTimeout->SelectedOption(nullptr, &seconds) >= 0)
						fCurrent.hangTimeout = seconds;
				}
				fCurrent.hardwareCursor = fHardwareCursor->Value() == B_CONTROL_ON;
				fCurrent.verbose = fVerbose->Value() == B_CONTROL_ON;
				fCurrent.ddcBrightness = fDdcBrightness->Value() == B_CONTROL_ON;
				fCurrent.videoDecode = fVideoDecode->Value() == B_CONTROL_ON;
				fCurrent.imageCompression
					= fImageCompression->Value() == B_CONTROL_ON;
				Apply();
				break;
			case kMsgDefaults:
				fCurrent = Settings();
				Apply();
				break;
			case kMsgRevert:
				fCurrent = fOriginal;
				Apply();
				break;
			default:
				BView::MessageReceived(message);
		}
	}

private:
	void Apply()
	{
		if (!fCurrent.Save()) {
			// Show what is really on disk.
			fCurrent.Load();
		}
		Show(fCurrent);
	}

	void Show(const Settings &s)
	{
		fHangRecovery->SetValue(s.hangRecovery ? B_CONTROL_ON : B_CONTROL_OFF);
		// A value set outside the panel gets its own entry.
		if (fHangTimeout->SelectOptionFor((int32)s.hangTimeout) != B_OK) {
			fHangTimeout->AddOption(TimeoutLabel(s.hangTimeout).c_str(),
				s.hangTimeout);
			fHangTimeout->SelectOptionFor((int32)s.hangTimeout);
		}
		fHangTimeout->SetEnabled(s.hangRecovery);
		fHardwareCursor->SetValue(s.hardwareCursor ? B_CONTROL_ON : B_CONTROL_OFF);
		fVerbose->SetValue(s.verbose ? B_CONTROL_ON : B_CONTROL_OFF);
		fDdcBrightness->SetValue(s.ddcBrightness ? B_CONTROL_ON : B_CONTROL_OFF);
		fVideoDecode->SetValue(s.videoDecode ? B_CONTROL_ON : B_CONTROL_OFF);
		fImageCompression->SetValue(
			s.imageCompression ? B_CONTROL_ON : B_CONTROL_OFF);
		fDefaults->SetEnabled(!s.IsDefault());
		fRevert->SetEnabled(!(s == fOriginal));
	}

	BCheckBox *fHangRecovery;
	BOptionPopUp *fHangTimeout;
	BCheckBox *fHardwareCursor;
	BCheckBox *fVerbose;
	BCheckBox *fDdcBrightness;
	BCheckBox *fVideoDecode;
	BCheckBox *fImageCompression;
	BButton *fDefaults;
	BButton *fRevert;
	Settings fOriginal;
	Settings fCurrent;
};


class GraphicsWindow : public BWindow {
public:
	GraphicsWindow()
		:
		BWindow(BRect(100, 100, 300, 200), "Graphics", B_TITLED_WINDOW,
			B_AUTO_UPDATE_SIZE_LIMITS | B_QUIT_ON_WINDOW_CLOSE
				| B_NOT_ZOOMABLE)
	{
		fTabs = new TabView();
		fTabs->SetBorder(B_NO_BORDER);
		fGpuView = new GpuView();
		fTabs->AddTab(fGpuView);
		fDisplaysView = new DisplaysView();
		fTabs->AddTab(fDisplaysView);
		fTabs->AddTab(new SettingsView());

		BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
			.SetInsets(0, B_USE_SMALL_SPACING, 0, 0)
			.Add(fTabs);

		fGpus = QueryGpus();
		fGpuView->Update(fGpus);
		BMessage refresh(kMsgRefresh);
		fRunner = new BMessageRunner(BMessenger(this), &refresh, 2000000);
		CenterOnScreen();
	}

	~GraphicsWindow() override
	{
		delete fRunner;
	}

	void MessageReceived(BMessage *message) override
	{
		switch (message->what) {
			case kMsgRefresh:
				fGpus = QueryGpus();
				fGpuView->Update(fGpus);
				return;
			case kMsgTabSelected:
				if (fTabs->ViewForTab(fTabs->Selection()) == fDisplaysView)
					StartDisplayQuery();
				return;
			case kMsgRefreshDisplays:
				StartDisplayQuery();
				return;
			case kMsgDisplaysRead: {
				DisplayQueryResult *raw = nullptr;
				message->FindPointer("result", (void **)&raw);
				std::unique_ptr<DisplayQueryResult> result(raw);
				fDisplayQueryRunning = false;
				if (result)
					fDisplaysView->Update(*result);
				if (fDisplayQueryAgain) {
					fDisplayQueryAgain = false;
					StartDisplayQuery();
				}
				return;
			}
		}
		BWindow::MessageReceived(message);
	}

private:
	// One query at a time; a request meanwhile runs once more afterwards.
	void StartDisplayQuery()
	{
		if (fDisplayQueryRunning) {
			fDisplayQueryAgain = true;
			return;
		}
		auto job = std::make_unique<DisplayQueryJob>();
		job->target = BMessenger(this);
		job->driverLoaded = fGpus.driverLoaded;
		for (const GpuInfo &gpu : fGpus.gpus) {
			if (!gpu.error.empty())
				continue;
			std::string prefix = fGpus.gpus.size() > 1
				? (gpu.name.empty() ? std::string("NVIDIA GPU") : gpu.name) + ": "
				: std::string();
			job->gpus.emplace_back(prefix, gpu.deviceInstance);
		}
		thread_id thread = spawn_thread(DisplayQueryThread, "display query",
			B_NORMAL_PRIORITY, job.get());
		if (thread < 0)
			return;
		job.release();
		fDisplayQueryRunning = true;
		fDisplaysView->ShowReading();
		resume_thread(thread);
	}

	TabView *fTabs;
	GpuView *fGpuView;
	DisplaysView *fDisplaysView;
	GpuSummary fGpus;
	bool fDisplayQueryRunning = false;
	bool fDisplayQueryAgain = false;
	BMessageRunner *fRunner;
};


class GraphicsApp : public BApplication {
public:
	GraphicsApp() : BApplication(kSignature) {}

	void ReadyToRun() override
	{
		(new GraphicsWindow())->Show();
	}
};


int
main()
{
	GraphicsApp app;
	app.Run();
	return 0;
}
