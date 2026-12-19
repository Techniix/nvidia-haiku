/*
 * Quasar Setup's window (docs/QUASAR-SETUP.md, M-36): the graphics card,
 * whether Quasar is installed and working, what earlier drivers left, and
 * the buttons to install, verify, repair and remove.
 *
 * What it shows comes from the same code as quasar-setup's detect, scan
 * and verify. What changes the system runs "quasar-setup <command> --yes"
 * after the window has asked, and shows its output: the window and the
 * command line can't do different things.
 *
 * "Quasar Setup --device <PCI location>" (Devices and drivers, R-27) puts
 * that card first and marks it; a second start while Setup runs passes the
 * device to the open window.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <Alert.h>
#include <AppFileInfo.h>
#include <Application.h>
#include <Bitmap.h>
#include <Box.h>
#include <Button.h>
#include <Catalog.h>
#include <ControlLook.h>
#include <File.h>
#include <FilePanel.h>
#include <IconUtils.h>
#include <LayoutBuilder.h>
#include <Path.h>
#include <Resources.h>
#include <Roster.h>
#include <ScrollView.h>
#include <String.h>
#include <StringView.h>
#include <TextView.h>
#include <View.h>
#include <Window.h>

#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#include "GpuDetect.h"
#include "LeftoverScan.h"
#include "Verifier.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Quasar Setup"


static const char *kSignature = "application/x-vnd.Quasar-Setup";

static const char *kTrademarkNotice
	= "NVIDIA and GeForce are trademarks of NVIDIA Corporation. Quasar is an "
	"independent project, not affiliated with or endorsed by NVIDIA.";

enum {
	kMsgInstall = 'inst',
	kMsgInstallFile = 'insf',
	kMsgVerify = 'vrfy',
	kMsgRepair = 'rpar',
	kMsgRemove = 'rmov',
	kMsgAbout = 'abot',
	kMsgRefresh = 'rfsh',
	kMsgOutput = 'outp',
	kMsgCommandDone = 'cmdd',
	kMsgDevice = 'dvce',		// "device": the location from --device
	kMsgFit = 'fit ',
};


static std::string
AppVersion()
{
	app_info info;
	if (be_app->GetAppInfo(&info) != B_OK)
		return "?";
	BFile file(&info.ref, B_READ_ONLY);
	BAppFileInfo appInfo(&file);
	version_info version;
	if (appInfo.GetVersionInfo(&version, B_APP_VERSION_KIND) != B_OK)
		return "?";
	char text[64];
	snprintf(text, sizeof(text), "%" B_PRIu32 ".%" B_PRIu32 ".%" B_PRIu32,
		version.major, version.middle, version.minor);
	return text;
}


// The application's vector icon at \a size, or NULL.
static BBitmap *
AppIcon(float size)
{
	app_info info;
	if (be_app->GetAppInfo(&info) != B_OK)
		return nullptr;
	BFile file(&info.ref, B_READ_ONLY);
	BResources resources(&file);
	size_t length = 0;
	const void *data = resources.LoadResource(B_VECTOR_ICON_TYPE, "BEOS:ICON",
		&length);
	if (data == nullptr)
		return nullptr;
	BBitmap *icon = new BBitmap(BRect(0, 0, size - 1, size - 1), B_RGBA32);
	if (BIconUtils::GetVectorIcon((const uint8 *)data, length, icon) != B_OK) {
		delete icon;
		return nullptr;
	}
	return icon;
}


class IconView : public BView {
public:
	IconView(float size)
		: BView("icon", B_WILL_DRAW), fIcon(AppIcon(size))
	{
		SetExplicitSize(BSize(size, size));
		SetDrawingMode(B_OP_ALPHA);
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	}
	~IconView() { delete fIcon; }
	void Draw(BRect) override
	{
		if (fIcon != nullptr)
			DrawBitmap(fIcon, BPoint(0, 0));
	}

private:
	BBitmap *fIcon;
};


static BTextView *
MakeTextView(const char *name)
{
	BTextView *view = new BTextView(name);
	view->MakeEditable(false);
	view->SetStylable(false);
	view->SetWordWrap(true);
	view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	view->SetLowUIColor(B_PANEL_BACKGROUND_COLOR);
	rgb_color text = ui_color(B_PANEL_TEXT_COLOR);
	view->SetFontAndColor(be_plain_font, B_FONT_ALL, &text);
	return view;
}


// About: name, version, the notice, the licences (M-36 item 1).
class AboutWindow : public BWindow {
public:
	AboutWindow(BRect frame)
		: BWindow(frame, B_TRANSLATE("About Quasar Setup"), B_TITLED_WINDOW,
			B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_CLOSE_ON_ESCAPE)
	{
		BStringView *name = new BStringView("name", "Quasar Setup");
		BFont big(be_bold_font);
		big.SetSize(big.Size() * 1.5f);
		name->SetFont(&big);
		BTextView *text = MakeTextView("text");
		std::string body
			= std::string(B_TRANSLATE("Quasar, graphics driver for NVIDIA GPUs"))
			+ "\n" + B_TRANSLATE("Setup version") + " " + AppVersion() + ", "
			+ B_TRANSLATE("for NVIDIA's open GPU kernel modules") + " "
			+ SupportedGpusRelease() + "\n\n"
			+ "Copyright 2026, Quasar contributors.\n\n"
			+ kTrademarkNotice + "\n\n"
			+ B_TRANSLATE("Licences") + "\n"
			+ "  Quasar Setup, the driver's Haiku parts: MIT.\n"
			+ "  NVIDIA's open GPU kernel modules: MIT and GPL 2.0 parts, "
				"as their COPYING says.\n"
			+ "  Mesa's NVK: MIT.\n"
			+ "  The GSP firmware (" + SupportedGpusRelease() + "): from "
				"NVIDIA. Its licence is being recorded before the package "
				"is published.\n";
		text->SetText(body.c_str());
		text->SetExplicitMinSize(BSize(be_plain_font->StringWidth("m") * 44,
			B_SIZE_UNSET));
		BButton *close = new BButton(B_TRANSLATE("Close"),
			new BMessage(B_QUIT_REQUESTED));
		BLayoutBuilder::Group<>(this, B_VERTICAL)
			.SetInsets(B_USE_WINDOW_SPACING)
			.AddGroup(B_HORIZONTAL)
				.Add(new IconView(64))
				.Add(name)
				.AddGlue()
			.End()
			.Add(text)
			.AddGroup(B_HORIZONTAL)
				.AddGlue()
				.Add(close)
			.End();
		close->MakeDefault(true);
		ResizeToPreferred();
	}
};


class SetupWindow : public BWindow {
public:
	// device: the PCI location from --device, or empty.
	SetupWindow(const std::string &device);
	~SetupWindow() override;
	void MessageReceived(BMessage *message) override;
	bool QuitRequested() override;

private:
	void Refresh();
	void SetDevice(const std::string &location);
	void RunCommand(const std::vector<std::string> &args);
	void SetBusy(bool busy);
	static status_t CommandThread(void *data);

	BTextView		*fGpu;
	BTextView		*fStatus;
	BTextView		*fLeftovers;
	BTextView		*fLog;
	BScrollView		*fLogScroll;
	BButton			*fInstall;
	BButton			*fVerify;
	BButton			*fRepair;
	BButton			*fRemove;
	BFilePanel		*fPanel = nullptr;
	bool			fSupportedGpu = false;
	bool			fInstalled = false;
	thread_id		fThread = -1;
	pid_t			fChild = -1;
	std::vector<std::string>	fArgs;
	// The PCI location given with --device (NormalizePciLocation()'s form),
	// or what was given when it was not a location; empty without it.
	std::string		fDevice;
	bool			fDeviceValid = false;
};


SetupWindow::SetupWindow(const std::string &device)
	:
	BWindow(BRect(100, 100, 700, 600), B_TRANSLATE("Quasar Setup"),
		B_TITLED_WINDOW, B_AUTO_UPDATE_SIZE_LIMITS | B_QUIT_ON_WINDOW_CLOSE)
{
	BStringView *title = new BStringView("title", "Quasar Setup");
	BFont big(be_bold_font);
	big.SetSize(big.Size() * 1.5f);
	title->SetFont(&big);
	BStringView *subtitle = new BStringView("subtitle",
		B_TRANSLATE("Quasar, graphics driver for NVIDIA GPUs"));

	fGpu = MakeTextView("gpu");
	fStatus = MakeTextView("status");
	fLeftovers = MakeTextView("leftovers");
	// Wide enough for a driver path on one line.
	fLeftovers->SetExplicitMinSize(BSize(be_plain_font->StringWidth(
		"Haiku's nvidia driver: /boot/system/add-ons/kernel/drivers/dev/"
		"graphics/nvidia") + be_plain_font->StringWidth("mm"), B_SIZE_UNSET));
	fLog = MakeTextView("log");
	fLog->SetViewUIColor(B_DOCUMENT_BACKGROUND_COLOR);
	fLog->SetLowUIColor(B_DOCUMENT_BACKGROUND_COLOR);
	rgb_color logText = ui_color(B_DOCUMENT_TEXT_COLOR);
	fLog->SetFontAndColor(be_fixed_font, B_FONT_ALL, &logText);
	fLogScroll = new BScrollView("log scroll", fLog, 0, false, true);
	fLogScroll->SetExplicitMinSize(BSize(B_SIZE_UNSET,
		be_fixed_font->Size() * 6));

	BBox *gpuBox = new BBox("gpu box");
	gpuBox->SetLabel(B_TRANSLATE("Graphics card"));
	BLayoutBuilder::Group<>(gpuBox, B_VERTICAL)
		.SetInsets(B_USE_DEFAULT_SPACING, B_USE_BIG_SPACING,
			B_USE_DEFAULT_SPACING, B_USE_DEFAULT_SPACING)
		.Add(fGpu);
	BBox *statusBox = new BBox("status box");
	statusBox->SetLabel(B_TRANSLATE("Quasar"));
	BLayoutBuilder::Group<>(statusBox, B_VERTICAL)
		.SetInsets(B_USE_DEFAULT_SPACING, B_USE_BIG_SPACING,
			B_USE_DEFAULT_SPACING, B_USE_DEFAULT_SPACING)
		.Add(fStatus);
	BBox *leftoverBox = new BBox("leftover box");
	leftoverBox->SetLabel(B_TRANSLATE("Earlier drivers"));
	BLayoutBuilder::Group<>(leftoverBox, B_VERTICAL)
		.SetInsets(B_USE_DEFAULT_SPACING, B_USE_BIG_SPACING,
			B_USE_DEFAULT_SPACING, B_USE_DEFAULT_SPACING)
		.Add(fLeftovers);

	fInstall = new BButton(B_TRANSLATE("Install" B_UTF8_ELLIPSIS),
		new BMessage(kMsgInstall));
	fVerify = new BButton(B_TRANSLATE("Verify"), new BMessage(kMsgVerify));
	fRepair = new BButton(B_TRANSLATE("Repair"), new BMessage(kMsgRepair));
	fRemove = new BButton(B_TRANSLATE("Remove" B_UTF8_ELLIPSIS),
		new BMessage(kMsgRemove));
	BButton *about = new BButton(B_TRANSLATE("About"), new BMessage(kMsgAbout));

	BLayoutBuilder::Group<>(this, B_VERTICAL)
		.SetInsets(B_USE_WINDOW_SPACING)
		.AddGroup(B_HORIZONTAL)
			.Add(new IconView(48))
			.AddGroup(B_VERTICAL, 0)
				.Add(title)
				.Add(subtitle)
			.End()
			.AddGlue()
		.End()
		.Add(gpuBox)
		.Add(statusBox)
		.Add(leftoverBox)
		.Add(fLogScroll)
		.AddGroup(B_HORIZONTAL)
			.Add(about)
			.AddGlue()
			.Add(fRemove)
			.Add(fRepair)
			.Add(fVerify)
			.Add(fInstall)
		.End();

	if (!device.empty())
		SetDevice(device);
	Refresh();
	ResizeToPreferred();
	CenterOnScreen();
}


SetupWindow::~SetupWindow()
{
	delete fPanel;
}


void
SetupWindow::Refresh()
{
	std::vector<NvidiaGpu> gpus = FindNvidiaGpus(
		ParseListdevTree(ReadDeviceTree()));
	std::string gpuText;
	fSupportedGpu = false;

	// The card --device named goes first, marked.
	bool deviceFound = false;
	if (fDeviceValid) {
		for (size_t i = 0; i < gpus.size(); i++) {
			if (gpus[i].pci.Location() == fDevice) {
				std::rotate(gpus.begin(), gpus.begin() + i,
					gpus.begin() + i + 1);
				deviceFound = true;
				break;
			}
		}
	}
	if (!fDevice.empty() && !deviceFound) {
		BString text(fDeviceValid
			? B_TRANSLATE("The device at %location% is not an NVIDIA "
				"graphics card.")
			: B_TRANSLATE("\"%location%\" is not a PCI location."));
		text.ReplaceAll("%location%", fDevice.c_str());
		gpuText = text.String();
	}

	for (size_t i = 0; i < gpus.size(); i++) {
		const NvidiaGpu &gpu = gpus[i];
		if (!gpuText.empty())
			gpuText += "\n";
		if (deviceFound && i == 0)
			gpuText += std::string("\u25B6 ");	// the device asked about
		gpuText += gpu.model + " (" + gpu.pci.Location() + "): "
			+ (gpu.supported ? B_TRANSLATE("supported")
				: B_TRANSLATE("not supported"));
		if (!gpu.supported)
			gpuText += "\n" + gpu.reason;
		fSupportedGpu |= gpu.supported;
	}
	if (gpus.empty()) {
		if (!gpuText.empty())
			gpuText += "\n";
		gpuText += B_TRANSLATE("No NVIDIA graphics card was found.");
	}
	fGpu->SetText(gpuText.c_str());

	HaikuProbe probe;
	VerifyReport report = Verify(probe, false, time(nullptr));
	fInstalled = report.exitCode != 3;
	std::string status;
	for (const CheckResult &c : report.checks) {
		if (!fInstalled)
			break;	// the sentence below says it all
		status += std::string(CheckStateName(c.state)) + "  " + c.name + ": "
			+ c.detail + "\n";
	}
	status += report.exitCode == 0
		? B_TRANSLATE("Quasar is installed and working.")
		: !fInstalled ? B_TRANSLATE("Quasar is not installed.")
		: B_TRANSLATE("Quasar is installed but not working: see the checks.");
	fStatus->SetText(status.c_str());

	std::string leftovers;
	for (const Leftover &l : ScanForLeftovers("/")) {
		if (l.kind == LeftoverKind::InstalledQuasar
			|| l.kind == LeftoverKind::QuasarSettings)
			continue;
		leftovers += std::string(LeftoverKindName(l.kind)) + ": " + l.path
			+ "\n    " + LeftoverActionName(l.action) + "\n";
	}
	if (leftovers.empty())
		leftovers = B_TRANSLATE("None: nothing to clean up.");
	fLeftovers->SetText(leftovers.c_str());

	SetBusy(false);

	// The texts' heights changed: grow the window when they need more room
	// (a second card, a longer reason), keeping a width the user chose. The
	// constructor sizes the window itself.
	// Asked after this message, once the layout has taken the new texts.
	if (!IsHidden()) {
		InvalidateLayout(true);
		PostMessage(kMsgFit);
	}
}


void
SetupWindow::SetBusy(bool busy)
{
	fInstall->SetEnabled(!busy && fSupportedGpu);
	fVerify->SetEnabled(!busy);
	fRepair->SetEnabled(!busy && fInstalled);
	fRemove->SetEnabled(!busy);
	if (!fSupportedGpu) {
		fInstall->SetToolTip(B_TRANSLATE("Quasar needs a supported NVIDIA "
			"graphics card (Turing or newer)."));
	} else
		fInstall->SetToolTip((const char *)nullptr);
}


// Runs "quasar-setup <args>" in a thread; its output goes to the log.
void
SetupWindow::RunCommand(const std::vector<std::string> &args)
{
	if (fThread >= 0)
		return;
	fArgs = args;
	fLog->SetText("");
	SetBusy(true);
	fThread = spawn_thread(CommandThread, "quasar-setup", B_NORMAL_PRIORITY,
		this);
	if (fThread < 0 || resume_thread(fThread) != B_OK) {
		fThread = -1;
		fLog->SetText(B_TRANSLATE("Could not start quasar-setup."));
		SetBusy(false);
	}
}


status_t
SetupWindow::CommandThread(void *data)
{
	SetupWindow *window = (SetupWindow *)data;
	BMessenger messenger(window);
	std::vector<std::string> args = window->fArgs;
	args.insert(args.begin(), "quasar-setup");

	int pipeFds[2];
	int exitCode = -1;
	if (pipe(pipeFds) == 0) {
		pid_t child = fork();
		if (child == 0) {
			dup2(pipeFds[1], 1);
			dup2(pipeFds[1], 2);
			close(pipeFds[0]);
			close(pipeFds[1]);
			int devNull = open("/dev/null", O_RDONLY);
			if (devNull >= 0)
				dup2(devNull, 0);
			std::vector<char *> argv;
			for (std::string &arg : args)
				argv.push_back(arg.data());
			argv.push_back(nullptr);
			execvp(argv[0], argv.data());
			fprintf(stderr, "quasar-setup could not be started\n");
			_exit(127);
		}
		close(pipeFds[1]);
		window->fChild = child;
		char buffer[1024];
		ssize_t length;
		while ((length = read(pipeFds[0], buffer, sizeof(buffer))) > 0) {
			BMessage output(kMsgOutput);
			output.AddData("text", B_RAW_TYPE, buffer, length);
			messenger.SendMessage(&output);
		}
		close(pipeFds[0]);
		int status = 0;
		if (child > 0 && waitpid(child, &status, 0) == child
			&& WIFEXITED(status))
			exitCode = WEXITSTATUS(status);
	}
	BMessage done(kMsgCommandDone);
	done.AddInt32("exit", exitCode);
	messenger.SendMessage(&done);
	return B_OK;
}


void
SetupWindow::MessageReceived(BMessage *message)
{
	switch (message->what) {
		case kMsgInstall:
			if (fPanel == nullptr) {
				BMessenger target(this);
				fPanel = new BFilePanel(B_OPEN_PANEL, &target, nullptr,
					B_FILE_NODE, false, new BMessage(kMsgInstallFile));
				fPanel->Window()->SetTitle(
					B_TRANSLATE("Quasar Setup: choose the quasar package"));
			}
			fPanel->Show();
			break;
		case kMsgInstallFile: {
			entry_ref ref;
			if (message->FindRef("refs", &ref) != B_OK)
				break;
			BPath path(&ref);
			std::string question = std::string(B_TRANSLATE("Install this "
				"package? Earlier drivers are moved into a backup in "
				"~/quasar-backups, not deleted, and everything is put back "
				"if a step fails.")) + "\n\n" + path.Leaf();
			BAlert *alert = new BAlert(B_TRANSLATE("Install Quasar"),
				question.c_str(), B_TRANSLATE("Cancel"), B_TRANSLATE("Install"),
				nullptr, B_WIDTH_AS_USUAL, B_IDEA_ALERT);
			alert->SetShortcut(0, B_ESCAPE);
			if (alert->Go() == 1)
				RunCommand({"install", "--yes", path.Path()});
			break;
		}
		case kMsgVerify:
			RunCommand({"verify"});
			break;
		case kMsgRepair: {
			BAlert *alert = new BAlert(B_TRANSLATE("Repair Quasar"),
				B_TRANSLATE("Install the same Quasar again and clean up what "
					"earlier drivers left? Files are moved into a backup."),
				B_TRANSLATE("Cancel"), B_TRANSLATE("Repair"), nullptr,
				B_WIDTH_AS_USUAL, B_IDEA_ALERT);
			alert->SetShortcut(0, B_ESCAPE);
			if (alert->Go() == 1)
				RunCommand({"repair", "--yes"});
			break;
		}
		case kMsgRemove: {
			BAlert *alert = new BAlert(B_TRANSLATE("Remove Quasar"),
				B_TRANSLATE("Uninstall Quasar? Your settings and the backups "
					"of earlier drivers can be kept or removed too."),
				B_TRANSLATE("Cancel"), B_TRANSLATE("Remove everything"),
				B_TRANSLATE("Remove, keep settings"), B_WIDTH_AS_USUAL,
				B_WARNING_ALERT);
			alert->SetShortcut(0, B_ESCAPE);
			int32 choice = alert->Go();
			if (choice == 1)
				RunCommand({"remove", "--yes", "--settings", "--backups"});
			else if (choice == 2)
				RunCommand({"remove", "--yes"});
			break;
		}
		case kMsgAbout: {
			BRect frame = Frame();
			frame.OffsetBy(40, 40);
			(new AboutWindow(frame))->Show();
			break;
		}
		case kMsgOutput: {
			const void *data;
			ssize_t length;
			if (message->FindData("text", B_RAW_TYPE, &data, &length) == B_OK) {
				fLog->Insert(fLog->TextLength(), (const char *)data, length);
				fLog->ScrollToOffset(fLog->TextLength());
			}
			break;
		}
		case kMsgCommandDone: {
			wait_for_thread(fThread, nullptr);
			fThread = -1;
			fChild = -1;
			int32 exitCode = message->GetInt32("exit", -1);
			// quasar-setup's exit codes (R-27).
			const char *meaning;
			switch (exitCode) {
				case 0: meaning = B_TRANSLATE("Done."); break;
				case 1: meaning = B_TRANSLATE("Failed: see above."); break;
				case 2: meaning = B_TRANSLATE("No supported graphics card."); break;
				case 3: meaning = B_TRANSLATE("Quasar is not installed."); break;
				case 4: meaning = B_TRANSLATE("Cancelled: nothing was changed."); break;
				default: meaning = B_TRANSLATE("quasar-setup did not finish."); break;
			}
			char line[160];
			snprintf(line, sizeof(line), "\n%s (%" B_PRId32 ")\n", meaning,
				exitCode);
			fLog->Insert(fLog->TextLength(), line, strlen(line));
			fLog->ScrollToOffset(fLog->TextLength());
			Refresh();
			break;
		}
		case kMsgFit: {
			// Word-wrapped text views don't report the height their text
			// needs, so the layout's preferred size can't be used: measure
			// how far the buttons were pushed below the window instead.
			BRect buttons = fInstall->Bounds();
			fInstall->ConvertToScreen(&buttons);
			ConvertFromScreen(&buttons);
			float inset = be_control_look->ComposeSpacing(B_USE_WINDOW_SPACING);
			float overflow = buttons.bottom + inset - Bounds().bottom;
			if (overflow > 0.5f)
				ResizeBy(0, ceilf(overflow));
			break;
		}
		case kMsgDevice: {
			const char *location;
			if (message->FindString("location", &location) == B_OK) {
				SetDevice(location);
				Refresh();
			}
			break;
		}
		default:
			BWindow::MessageReceived(message);
	}
}


void
SetupWindow::SetDevice(const std::string &location)
{
	fDevice = NormalizePciLocation(location);
	fDeviceValid = !fDevice.empty();
	if (!fDeviceValid)
		fDevice = location;
}


bool
SetupWindow::QuitRequested()
{
	if (fThread < 0)
		return true;
	BAlert *alert = new BAlert(B_TRANSLATE("Quasar Setup"),
		B_TRANSLATE("Quasar Setup is still working. Wait until it is done."),
		B_TRANSLATE("OK"), nullptr, nullptr, B_WIDTH_AS_USUAL, B_STOP_ALERT);
	alert->Go();
	return false;
}


class SetupApp : public BApplication {
public:
	SetupApp() : BApplication(kSignature) {}

	// "--device <location>": at start, before ReadyToRun(), or from a
	// second start while Setup runs (single launch).
	void ArgvReceived(int32 argc, char **argv) override
	{
		for (int32 i = 1; i + 1 < argc; i++) {
			if (strcmp(argv[i], "--device") == 0)
				fDevice = argv[i + 1];
		}
		if (fWindow != nullptr && !fDevice.empty()) {
			BMessage message(kMsgDevice);
			message.AddString("location", fDevice.c_str());
			fWindow->PostMessage(&message);
		}
	}

	void ReadyToRun() override
	{
		fWindow = new SetupWindow(fDevice);
		fWindow->Show();
	}

private:
	SetupWindow		*fWindow = nullptr;
	std::string		fDevice;
};


int
main()
{
	SetupApp app;
	app.Run();
	return 0;
}
