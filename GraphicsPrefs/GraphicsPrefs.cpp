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
 *      Programs with their own time limit -> application "<name>"
 *        { hang_timeout N } blocks in the same file (NVK matches the
 *        executable's name; the block wins over the setting above).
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
 *      Sync drawing to the screen's refresh (experimental) ->
 *        vertical_retrace in the same file (the accelerant's retrace
 *        semaphore, which Renga's tear-free drawing waits on; at the next
 *        start of the desktop).
 *
 * Every string shown is translated (Translation.h; the English keys are
 * in locales/en.catkeys, see tools/update-catkeys.sh).
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <Application.h>
#include <Entry.h>
#include <FilePanel.h>
#include <ListView.h>
#include <Screen.h>
#include <ScrollView.h>
#include <Box.h>
#include <Alert.h>
#include <Button.h>
#include <Roster.h>
#include <Messenger.h>
#include <CheckBox.h>
#include <FindDirectory.h>
#include <GroupLayout.h>
#include <GridLayoutBuilder.h>
#include <LayoutBuilder.h>
#include <MessageRunner.h>
#include <SpaceLayoutItem.h>
#include <String.h>
#include <StringFormat.h>
#include <Path.h>
#include <OptionPopUp.h>
#include <StringView.h>
#include <TabView.h>
#include <TextView.h>
#include <Window.h>

#include "PageScroller.h"

#include <math.h>

#include <algorithm>
#include <strings.h>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <utility>
#include <vector>
#include <string>

#include "DisplayInfo.h"
#include "GpuInfo.h"
#include "SettingsFile.h"
#include "Translation.h"


static const char *kSignature = "application/x-vnd.Quasar-GraphicsPrefs";

static const long kDefaultHangTimeout = 10;	// NVK's default, seconds
static const long kMaxHangTimeout = 3600;		// NVK's limit

// The hang timeouts offered, in seconds.
static const long kTimeoutChoices[] = {5, 10, 20, 30, 60, 120, 300, 600};

static std::string
Plural(const char *pattern, long count)
{
	BString text;
	if (BStringFormat(pattern).Format(text, count) != B_OK)
		text.SetToFormat("%ld", count);
	return text.String();
}


static std::string
TimeoutLabel(long seconds)
{
	if (seconds % 60 == 0 && seconds >= 60) {
		return Plural(B_TRANSLATE("{0, plural, one{# minute} other{# minutes}}"),
			seconds / 60);
	}
	return Plural(B_TRANSLATE("{0, plural, one{# second} other{# seconds}}"),
		seconds);
}


// A translated text with %name% placeholders filled in.
static std::string
Fill(const char *text, std::initializer_list<std::pair<const char *, std::string>> values)
{
	BString result(text);
	for (const auto &[name, value] : values)
		result.ReplaceAll(name, value.c_str());
	return result.String();
}


// A message from the query code (GpuInfo, DisplayInfo): its fixed part
// translated, then the detail (an error text from the system) as it is.
static std::string
QueryMessage(const std::string &message, const std::string &detail)
{
	std::string text = B_TRANSLATE_NOCOLLECT(message.c_str());
	if (!detail.empty())
		text += " " + detail;
	return text;
}

enum {
	kMsgRefresh = 'rfsh',
	kMsgChanged = 'chng',
	kMsgDefaults = 'dflt',
	kMsgRevert = 'rvrt',
	kMsgRefreshDisplays = 'rfdp',
	kMsgTabSelected = 'tabs',
	kMsgDisplaysRead = 'dprd',
	kMsgProgramSelected = 'psel',
	kMsgProgramTimeout = 'ptim',
	kMsgAddProgram = 'padd',
	kMsgRemoveProgram = 'prem',
	kMsgOpenSetup = 'oset',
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
	bool verticalRetrace = false;
	// Programs with their own hang timeout (seconds, 0 = none), by the
	// executable's name.
	std::map<std::string, long> programTimeouts;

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
		verticalRetrace = driver.GetBool("vertical_retrace", false);
		programTimeouts.clear();
		for (const std::string &name : nvk.BlockNames("application")) {
			std::optional<std::string> value
				= nvk.GetIn("application", name, "hang_timeout");
			if (!value)
				continue;
			char *end;
			long seconds = strtol(value->c_str(), &end, 10);
			if (end != value->c_str() && *end == '\0' && seconds >= 0
				&& seconds <= kMaxHangTimeout)
				programTimeouts[name] = seconds;
		}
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
		driver.Set("vertical_retrace", verticalRetrace ? "true" : "false");
		// Only the hang_timeout entries are the panel's: other entries a
		// program's block may have stay.
		for (const std::string &name : nvk.BlockNames("application")) {
			if (programTimeouts.count(name) == 0)
				nvk.RemoveIn("application", name, "hang_timeout");
		}
		for (const auto &[name, seconds] : programTimeouts)
			nvk.SetIn("application", name, "hang_timeout", std::to_string(seconds));
		return nvk.Save(NvkPath()) && driver.Save(DriverPath());
	}

	bool IsDefault() const
	{
		return hangRecovery && hangTimeout == kDefaultHangTimeout
			&& hardwareCursor && !verbose && !videoDecode && !imageCompression
			&& !ddcBrightness && !verticalRetrace && programTimeouts.empty();
	}

	bool operator==(const Settings &o) const
	{
		return hangRecovery == o.hangRecovery && hangTimeout == o.hangTimeout
			&& hardwareCursor == o.hardwareCursor && verbose == o.verbose
			&& videoDecode == o.videoDecode
			&& imageCompression == o.imageCompression
			&& ddcBrightness == o.ddcBrightness
			&& verticalRetrace == o.verticalRetrace
			&& programTimeouts == o.programTimeouts;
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


/*!	"5.0 x16 now, at most 5.0 x16". The generation is shown as PCIe
	versions are named (1.0 .. 6.0); GPUs slow the link down when idle.
*/
static std::string
PcieText(const PcieLink &link, const std::string &unknown)
{
	auto part = [](int32_t generation, int32_t width) {
		return Fill(B_TRANSLATE_COMMENT("%generation%.0 x%lanes%",
				"A PCI Express link: its version, then its number of lanes"),
			{{"%generation%", std::to_string(generation)},
			 {"%lanes%", std::to_string(width)}});
	};
	const bool now = link.generation > 0 && link.width > 0;
	const bool most = link.maxGeneration > 0 && link.maxWidth > 0;
	if (now && most) {
		return Fill(B_TRANSLATE("%now% now, at most %most%"),
			{{"%now%", part(link.generation, link.width)},
			 {"%most%", part(link.maxGeneration, link.maxWidth)}});
	}
	if (now)
		return part(link.generation, link.width);
	return unknown;
}


class GpuView : public BView {
public:
	GpuView()
		:
		BView(B_TRANSLATE("GPU"), 0)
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

		if (!summary.error.empty()) {
			fLayout->AddView(new BStringView("error",
				QueryMessage(summary.error, summary.errorDetail).c_str()));
		}
		for (const GpuInfo &gpu : summary.gpus) {
			BBox *box = new BBox("gpu");
			box->SetLabel(gpu.name.empty() ? B_TRANSLATE("NVIDIA GPU")
				: gpu.name.c_str());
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
			char location[32], device[8];
			snprintf(location, sizeof(location), "%04x:%02x:%02x.%x",
				gpu.pciDomain, gpu.pciBus, gpu.pciSlot, gpu.pciFunction);
			snprintf(device, sizeof(device), "%04x", gpu.pciDeviceId);
			addRow(B_TRANSLATE("PCI location:"),
				Fill(B_TRANSLATE("%location% (device %device%)"),
					{{"%location%", location}, {"%device%", device}}));
			const std::string unknown = B_TRANSLATE("unknown");
			addRow(B_TRANSLATE("Video memory in use:"), gpu.vramTotal != 0
				? Fill(B_TRANSLATE("%used% of %total%"),
					{{"%used%", FormatBytes(gpu.vramTotal - gpu.vramFree)},
					 {"%total%", FormatBytes(gpu.vramTotal)}})
				: unknown);
			auto percent = [&](int32_t value) {
				return value >= 0
					? Fill(B_TRANSLATE("%value% %"), {{"%value%", std::to_string(value)}})
					: unknown;
			};
			addRow(B_TRANSLATE("Graphics load:"), percent(gpu.graphicsLoad));
			addRow(B_TRANSLATE("Memory bandwidth load:"), percent(gpu.memoryLoad));
			addRow(B_TRANSLATE("Video decoder load:"), percent(gpu.videoDecodeLoad));
			std::string pstate = unknown;
			if (gpu.pstate >= 0) {
				pstate = Fill(gpu.pstate == 0 ? B_TRANSLATE("P%number% (fastest)")
					: B_TRANSLATE("P%number%"),
					{{"%number%", std::to_string(gpu.pstate)}});
			}
			addRow(B_TRANSLATE("Performance state:"), pstate);
			addRow(B_TRANSLATE("PCI Express link:"), PcieText(gpu.pcie, unknown));
			if (!gpu.error.empty())
				addRow(B_TRANSLATE("Error:"), QueryMessage(gpu.error, gpu.errorDetail));
			box->AddChild(inner);
			fLayout->AddView(box);
		}
		if (summary.driverLoaded) {
			fLayout->AddView(new BStringView("version",
				Fill(B_TRANSLATE("Driver version: %version%"),
					{{"%version%", summary.driverVersion.empty()
						? std::string(B_TRANSLATE("unknown"))
						: summary.driverVersion}}).c_str()));
		}
		fLayout->AddItem(BSpaceLayoutItem::CreateGlue());
	}

private:
	BGroupLayout *fLayout;
};


// The Displays page's data: each GPU's displays, read by
// DisplayQueryThread() so the window never waits for NVKMS.
struct DisplayGroup {
	std::string gpuName;		// with several GPUs, else ""
	DisplaySummary summary;
};

struct DisplayQueryResult {
	bool driverLoaded = false;
	std::vector<DisplayGroup> groups;
};

struct DisplayQueryJob {
	BMessenger target;
	bool driverLoaded = false;
	std::vector<std::pair<std::string, uint32_t>> gpus;	// GPU name, device id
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
	for (const auto &[gpuName, deviceId] : job->gpus)
		result->groups.push_back({gpuName, QueryDisplays(deviceId)});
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
		BView(B_TRANSLATE("Displays"), 0)
	{
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		fLayout = new BGroupLayout(B_VERTICAL, B_USE_DEFAULT_SPACING);
		SetLayout(fLayout);
		fLayout->SetInsets(B_USE_WINDOW_SPACING);
	}

	void ShowReading()
	{
		ClearLayout(fLayout);
		fLayout->AddView(new BStringView("reading",
			B_TRANSLATE("Reading the displays\xe2\x80\xa6")));
		fLayout->AddItem(BSpaceLayoutItem::CreateGlue());
	}

	void Update(const DisplayQueryResult &result)
	{
		ClearLayout(fLayout);
		if (!result.driverLoaded) {
			fLayout->AddView(new BStringView("error",
				B_TRANSLATE("The NVIDIA driver is not loaded.")));
		}
		for (const DisplayGroup &group : result.groups) {
			const DisplaySummary &summary = group.summary;
			if (!summary.error.empty()) {
				fLayout->AddView(new BStringView("error", WithGpu(group.gpuName,
					B_TRANSLATE_NOCOLLECT(summary.error.c_str())).c_str()));
				continue;
			}
			if (summary.displays.empty()) {
				fLayout->AddView(new BStringView("none", WithGpu(group.gpuName,
					B_TRANSLATE("No display connected.")).c_str()));
			}
			for (const DisplayInfo &display : summary.displays)
				AddDisplay(group.gpuName, display);
		}
		BButton *refresh = new BButton(B_TRANSLATE("Refresh"),
			new BMessage(kMsgRefreshDisplays));
		BLayoutBuilder::Group<>(fLayout)
			.AddGroup(B_HORIZONTAL)
				.AddGlue()
				.Add(refresh)
			.End()
			.AddGlue();
	}

private:
	// With several GPUs, which one a line is about.
	static std::string WithGpu(const std::string &gpuName, const std::string &text)
	{
		if (gpuName.empty())
			return text;
		return Fill(B_TRANSLATE("%gpu%: %text%"),
			{{"%gpu%", gpuName}, {"%text%", text}});
	}

	void AddDisplay(const std::string &gpuName, const DisplayInfo &display)
	{
		BBox *box = new BBox("display");
		box->SetLabel(WithGpu(gpuName, display.name.empty()
			? std::string(B_TRANSLATE("Display")) : display.name).c_str());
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
			addRow(B_TRANSLATE("Type:"), B_TRANSLATE("Built-in panel"));
		if (display.widthCm != 0 && display.heightCm != 0) {
			addRow(B_TRANSLATE("Size:"),
				Fill(B_TRANSLATE("%width% \xc3\x97 %height% cm"),
					{{"%width%", std::to_string(display.widthCm)},
					 {"%height%", std::to_string(display.heightCm)}}));
		}
		std::string depth;
		if (display.currentBpc > 0 && display.maxBpc > 0) {
			depth = Fill(B_TRANSLATE("%bits% bits per colour (the display takes up to %max%)"),
				{{"%bits%", FormatBpc(display.currentBpc)},
				 {"%max%", FormatBpc(display.maxBpc)}});
		} else if (display.currentBpc > 0) {
			depth = Fill(B_TRANSLATE("%bits% bits per colour"),
				{{"%bits%", FormatBpc(display.currentBpc)}});
		} else if (display.maxBpc > 0) {
			depth = Fill(B_TRANSLATE("not in use (the display takes up to %max%)"),
				{{"%max%", FormatBpc(display.maxBpc)}});
		} else
			depth = B_TRANSLATE("not in use");
		addRow(B_TRANSLATE("Colour depth:"), depth);
		addRow(B_TRANSLATE("HDR:"), display.hdr
			? B_TRANSLATE("supported by the display")
			: B_TRANSLATE("not supported by the display"));
		addRow(B_TRANSLATE("Variable refresh rate:"),
			B_TRANSLATE_NOCOLLECT(FormatVrr(display.vrr)));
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


// A note under a setting: smaller text that wraps to the width the page
// has. A BStringView keeps its text on one line, and at a large system
// font the long notes made the window wider than the screen.
class NoteView : public BTextView {
public:
	NoteView(const char *name, const char *text)
		:
		BTextView(name)
	{
		MakeEditable(false);
		MakeSelectable(false);
		SetStylable(true);
		SetWordWrap(true);
		SetInsets(0, 0, 0, 0);
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		SetLowUIColor(B_PANEL_BACKGROUND_COLOR);
		fFont = *be_plain_font;
		fFont.SetSize(fFont.Size() * 0.9f);
		SetText(text);
		ApplyTextColor();
		// The window opens at its minimum width. A note asks for its whole
		// line, as before, unless that is more than 60% of the screen's
		// width (a large font): then it wraps there.
		float width = std::min(ceilf(fFont.StringWidth(text)) + 1,
			floorf(BScreen().Frame().Width() * 0.6f));
		SetExplicitMinSize(BSize(width, B_SIZE_UNSET));
		SetExplicitPreferredSize(BSize(width, B_SIZE_UNSET));
	}

	void MessageReceived(BMessage *message) override
	{
		// The text's colour is kept with the text, not taken from the
		// view: a new palette (a dark theme) has to be applied to it.
		if (message->what == B_COLORS_UPDATED) {
			ApplyTextColor();
			Invalidate();
		}
		BTextView::MessageReceived(message);
	}

private:
	void ApplyTextColor()
	{
		rgb_color color = ui_color(B_PANEL_TEXT_COLOR);
		SetFontAndColor(0, TextLength(), &fFont, B_FONT_ALL, &color);
	}

	BFont fFont;
};


static BView *
MakeNote(const char *name, const char *text)
{
	return new NoteView(name, text);
}


class SettingsView : public BView {
public:
	SettingsView()
		:
		BView(B_TRANSLATE("Settings"), 0)
	{
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

		fHangRecovery = new BCheckBox("hang", B_TRANSLATE("Recover from GPU hangs"),
			new BMessage(kMsgChanged));
		fHangTimeout = new BOptionPopUp("timeout",
			B_TRANSLATE("Stop a program's GPU work after:"), new BMessage(kMsgChanged));
		for (long seconds : kTimeoutChoices)
			fHangTimeout->AddOption(TimeoutLabel(seconds).c_str(), seconds);
		BView *hangNote = MakeNote("hangNote",
			B_TRANSLATE("A program whose GPU work makes no progress for that long "
				"gets a device-lost error instead of freezing the display."));
		BView *hangNote2 = MakeNote("hangNote2",
			B_TRANSLATE("Applies to programs started afterwards."));

		BStringView *programsLabel = new BStringView("programsLabel",
			B_TRANSLATE("Programs with their own time limit:"));
		fPrograms = new BListView("programs");
		fPrograms->SetSelectionMessage(new BMessage(kMsgProgramSelected));
		BScrollView *programsScroll = new BScrollView("programsScroll",
			fPrograms, 0, false, true);
		programsScroll->SetExplicitMinSize(BSize(B_SIZE_UNSET,
			be_plain_font->Size() * 6));
		fProgramTimeout = new BOptionPopUp("programTimeout",
			B_TRANSLATE("Time limit:"), new BMessage(kMsgProgramTimeout));
		for (long seconds : kTimeoutChoices)
			fProgramTimeout->AddOption(TimeoutLabel(seconds).c_str(), seconds);
		fProgramTimeout->AddOption(B_TRANSLATE("No time limit"), 0);
		fAddProgram = new BButton("addProgram",
			B_TRANSLATE("Add program\xe2\x80\xa6"), new BMessage(kMsgAddProgram));
		fRemoveProgram = new BButton("removeProgram", B_TRANSLATE("Remove"),
			new BMessage(kMsgRemoveProgram));

		fVideoDecode = new BCheckBox("video",
			B_TRANSLATE("Hardware video decoding (experimental)"), new BMessage(kMsgChanged));
		BView *videoNote = MakeNote("videoNote",
			B_TRANSLATE("H.264 through Vulkan Video, for the Media Kit and other "
				"programs. Applies to programs started afterwards."));

		fImageCompression = new BCheckBox("compression",
			B_TRANSLATE("Image compression (experimental)"), new BMessage(kMsgChanged));
		BView *compressionNote = MakeNote("compressionNote",
			B_TRANSLATE("Compresses render targets in video memory for speed. "
				"Applies to programs started afterwards."));

		fHardwareCursor = new BCheckBox("cursor", B_TRANSLATE("Hardware mouse cursor"),
			new BMessage(kMsgChanged));
		BView *cursorNote = MakeNote("cursorNote",
			B_TRANSLATE("Takes effect the next time the desktop starts."));

		fDdcBrightness = new BCheckBox("ddc",
			B_TRANSLATE("Monitor brightness over DDC/CI (experimental)"),
			new BMessage(kMsgChanged));
		BView *ddcNote = MakeNote("ddcNote",
			B_TRANSLATE("Lets the Screen preferences set an external monitor's "
				"brightness. Takes effect the next time the desktop starts."));

		fVerticalRetrace = new BCheckBox("retrace",
			B_TRANSLATE("Sync drawing to the screen's refresh (experimental)"),
			new BMessage(kMsgChanged));
		BView *retraceNote = MakeNote("retraceNote",
			B_TRANSLATE("Lets tear-free drawing copy each frame right after "
				"the screen's refresh. Takes effect the next time the desktop "
				"starts."));

		fVerbose = new BCheckBox("verbose",
			B_TRANSLATE("Detailed driver log (for bug reports)"), new BMessage(kMsgChanged));
		BView *verboseNote = MakeNote("verboseNote",
			B_TRANSLATE("Takes effect at the next boot."));

		fDefaults = new BButton(B_TRANSLATE("Defaults"), new BMessage(kMsgDefaults));
		fRevert = new BButton(B_TRANSLATE("Revert"), new BMessage(kMsgRevert));
		// Install, verify, repair or remove the driver (docs/QUASAR-SETUP.md).
		fOpenSetup = new BButton("openSetup",
			B_TRANSLATE("Open Quasar Setup" B_UTF8_ELLIPSIS),
			new BMessage(kMsgOpenSetup));

		BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_DEFAULT_SPACING)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(fHangRecovery)
			.AddGroup(B_VERTICAL, B_USE_SMALL_SPACING)
				.SetInsets(B_USE_ITEM_INSETS, 0, 0, 0)
				.Add(fHangTimeout)
				.Add(hangNote)
				.Add(hangNote2)
				.Add(programsLabel)
				.Add(programsScroll)
				.AddGroup(B_HORIZONTAL)
					.Add(fAddProgram)
					.Add(fRemoveProgram)
					.AddGlue()
					.Add(fProgramTimeout)
				.End()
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
			.Add(fVerticalRetrace)
			.AddGroup(B_VERTICAL, 0)
				.SetInsets(B_USE_ITEM_INSETS, 0, 0, 0)
				.Add(retraceNote)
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
				.Add(fOpenSetup)
			.End();

		fOriginal.Load();
		fCurrent = fOriginal;
	}

	void AttachedToWindow() override
	{
		BView::AttachedToWindow();
		for (BControl *control : std::initializer_list<BControl *>{
				fHangRecovery, fHangTimeout, fVideoDecode, fImageCompression,
				fHardwareCursor, fDdcBrightness, fVerticalRetrace, fVerbose,
				fDefaults, fRevert, fProgramTimeout, fAddProgram,
				fRemoveProgram, fOpenSetup})
			control->SetTarget(this);
		fPrograms->SetTarget(this);
		Show(fCurrent);
	}

	~SettingsView() override
	{
		delete fFilePanel;
		for (int32 i = fPrograms->CountItems() - 1; i >= 0; i--)
			delete fPrograms->RemoveItem(i);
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
				fCurrent.verticalRetrace
					= fVerticalRetrace->Value() == B_CONTROL_ON;
				fCurrent.videoDecode = fVideoDecode->Value() == B_CONTROL_ON;
				fCurrent.imageCompression
					= fImageCompression->Value() == B_CONTROL_ON;
				Apply();
				break;
			case kMsgOpenSetup: {
				status_t status = be_roster->Launch("application/x-vnd.Quasar-Setup");
				if (status != B_OK && status != B_ALREADY_RUNNING) {
					BAlert *alert = new BAlert(B_TRANSLATE("Quasar Setup"),
						B_TRANSLATE("Quasar Setup is not installed. It comes in "
							"the quasar_setup package."),
						B_TRANSLATE("OK"), nullptr, nullptr, B_WIDTH_AS_USUAL,
						B_INFO_ALERT);
					alert->SetFlags(alert->Flags() | B_CLOSE_ON_ESCAPE);
					alert->Go(nullptr);
				}
				break;
			}
			case kMsgDefaults:
				fCurrent = Settings();
				Apply();
				break;
			case kMsgRevert:
				fCurrent = fOriginal;
				Apply();
				break;
			case kMsgProgramSelected:
				ShowSelectedProgram();
				break;
			case kMsgProgramTimeout: {
				std::string name = SelectedProgram();
				int32 seconds;
				if (!name.empty()
					&& fProgramTimeout->SelectedOption(nullptr, &seconds) >= 0) {
					fCurrent.programTimeouts[name] = seconds;
					Apply();
				}
				break;
			}
			case kMsgAddProgram:
				if (fFilePanel == nullptr) {
					BEntry apps("/boot/system/apps");
					entry_ref appsRef;
					apps.GetRef(&appsRef);
					fFilePanel = new BFilePanel(B_OPEN_PANEL, new BMessenger(this),
						&appsRef, B_FILE_NODE, false);
				}
				fFilePanel->Show();
				break;
			case B_REFS_RECEIVED: {
				entry_ref ref;
				if (message->FindRef("refs", &ref) != B_OK)
					break;
				// A link (a Deskbar entry) stands for the program it
				// points at: NVK sees the executable's own name.
				BEntry entry(&ref, true);
				char name[B_FILE_NAME_LENGTH];
				if (entry.GetName(name) != B_OK)
					break;
				if (fCurrent.programTimeouts.count(name) == 0) {
					fCurrent.programTimeouts[name]
						= fCurrent.hangRecovery ? fCurrent.hangTimeout : 0;
				}
				fSelectName = name;
				Apply();
				break;
			}
			case kMsgRemoveProgram: {
				std::string name = SelectedProgram();
				if (!name.empty()) {
					fCurrent.programTimeouts.erase(name);
					Apply();
				}
				break;
			}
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
		fVerticalRetrace->SetValue(
			s.verticalRetrace ? B_CONTROL_ON : B_CONTROL_OFF);
		fVideoDecode->SetValue(s.videoDecode ? B_CONTROL_ON : B_CONTROL_OFF);
		fImageCompression->SetValue(
			s.imageCompression ? B_CONTROL_ON : B_CONTROL_OFF);
		fDefaults->SetEnabled(!s.IsDefault());
		fRevert->SetEnabled(!(s == fOriginal));

		// The program list, keeping (or moving to) the selected name.
		std::string selected = fSelectName.empty() ? SelectedProgram()
			: fSelectName;
		fSelectName.clear();
		for (int32 i = fPrograms->CountItems() - 1; i >= 0; i--)
			delete fPrograms->RemoveItem(i);
		fProgramNames.clear();
		// In the order a person reads names in, not byte order.
		std::vector<std::pair<std::string, long>> programs(
			s.programTimeouts.begin(), s.programTimeouts.end());
		std::stable_sort(programs.begin(), programs.end(),
			[](const auto &a, const auto &b) {
				return strcasecmp(a.first.c_str(), b.first.c_str()) < 0;
			});
		int32 index = 0, select = -1;
		for (const auto &[name, seconds] : programs) {
			std::string limit = seconds == 0
				? std::string(B_TRANSLATE("no time limit"))
				: TimeoutLabel(seconds);
			BStringItem *item = new BStringItem(
				Fill(B_TRANSLATE("%program%: %limit%"),
					{{"%program%", name}, {"%limit%", limit}}).c_str());
			fProgramNames[item] = name;
			fPrograms->AddItem(item);
			if (name == selected)
				select = index;
			index++;
		}
		if (select >= 0)
			fPrograms->Select(select);
		ShowSelectedProgram();
	}

	std::string SelectedProgram() const
	{
		int32 index = fPrograms->CurrentSelection();
		if (index < 0)
			return std::string();
		auto it = fProgramNames.find(fPrograms->ItemAt(index));
		return it != fProgramNames.end() ? it->second : std::string();
	}

	void ShowSelectedProgram()
	{
		std::string name = SelectedProgram();
		auto it = fCurrent.programTimeouts.find(name);
		bool have = !name.empty() && it != fCurrent.programTimeouts.end();
		fProgramTimeout->SetEnabled(have);
		fRemoveProgram->SetEnabled(have);
		if (have && fProgramTimeout->SelectOptionFor((int32)it->second) != B_OK) {
			// A value set outside the panel gets its own entry.
			fProgramTimeout->AddOption(TimeoutLabel(it->second).c_str(),
				it->second);
			fProgramTimeout->SelectOptionFor((int32)it->second);
		}
	}

	BCheckBox *fHangRecovery;
	BOptionPopUp *fHangTimeout;
	BCheckBox *fHardwareCursor;
	BCheckBox *fVerbose;
	BCheckBox *fDdcBrightness;
	BCheckBox *fVerticalRetrace;
	BCheckBox *fVideoDecode;
	BCheckBox *fImageCompression;
	BButton *fDefaults;
	BButton *fRevert;
	BButton *fOpenSetup;
	BListView *fPrograms;
	BOptionPopUp *fProgramTimeout;
	BButton *fAddProgram;
	BButton *fRemoveProgram;
	BFilePanel *fFilePanel = nullptr;
	std::map<const BListItem *, std::string> fProgramNames;
	std::string fSelectName;
	Settings fOriginal;
	Settings fCurrent;
};


class GraphicsWindow : public BWindow {
public:
	GraphicsWindow()
		:
		BWindow(BRect(100, 100, 300, 200), B_TRANSLATE_SYSTEM_NAME("Graphics"),
			B_TITLED_WINDOW,
			B_AUTO_UPDATE_SIZE_LIMITS | B_QUIT_ON_WINDOW_CLOSE
				| B_NOT_ZOOMABLE)
	{
		fTabs = new TabView();
		fTabs->SetBorder(B_NO_BORDER);
		// Each page scrolls when it is taller than the screen allows (a
		// large system font): see PageScroller.
		fGpuView = new GpuView();
		fTabs->AddTab(new PageScroller(fGpuView));
		fDisplaysView = new DisplaysView();
		fDisplaysPage = new PageScroller(fDisplaysView);
		fTabs->AddTab(fDisplaysPage);
		fTabs->AddTab(new PageScroller(new SettingsView()));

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
				if (fTabs->ViewForTab(fTabs->Selection()) == fDisplaysPage)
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
			std::string gpuName = fGpus.gpus.size() > 1
				? (gpu.name.empty() ? std::string(B_TRANSLATE("NVIDIA GPU")) : gpu.name)
				: std::string();
			job->gpus.emplace_back(gpuName, gpu.deviceInstance);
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
	PageScroller *fDisplaysPage;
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
