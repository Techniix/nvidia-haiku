#include "DisplayInfo.h"
#include "Translation.h"

#include <cstring>
#include <memory>
#include <fcntl.h>
#include <unistd.h>
#ifdef __HAIKU__
#	include <sys/ioctl.h>
#endif

// nvkms-api.h first: through cpuopsys.h it defines the platform macro
// (NV_HAIKU) that nvUnixVersion.h checks.
extern "C" {
#include "nvkms-api.h"
#include "nvkms-ioctl.h"
#include "nvUnixVersion.h"
}
#ifdef __HAIKU__
#	include "nvkms-haiku.h"
#endif


static DisplayInfo::Vrr
ToVrr(enum NvKmsDpyVRRType type)
{
	switch (type) {
		case NVKMS_DPY_VRR_TYPE_GSYNC:
			return DisplayInfo::Vrr::GSync;
		case NVKMS_DPY_VRR_TYPE_ADAPTIVE_SYNC_DEFAULTLISTED:
			return DisplayInfo::Vrr::AdaptiveSync;
		case NVKMS_DPY_VRR_TYPE_ADAPTIVE_SYNC_NON_DEFAULTLISTED:
			return DisplayInfo::Vrr::AdaptiveSyncOther;
		default:
			return DisplayInfo::Vrr::None;
	}
}


static void
AddDisplay(const KmsControl &control, NvKmsDeviceHandle device,
	NvKmsDispHandle disp, NVDpyId dpy, DisplaySummary &summary)
{
	// The reply holds the EDID buffer: not on the stack.
	auto dynamic = std::make_unique<NvKmsQueryDpyDynamicDataParams>();
	dynamic->request.deviceHandle = device;
	dynamic->request.dispHandle = disp;
	dynamic->request.dpyId = dpy;
	if (control(NVKMS_IOCTL_QUERY_DPY_DYNAMIC_DATA, dynamic.get(),
			sizeof(*dynamic)) < 0 || !dynamic->reply.connected)
		return;
	const NvKmsQueryDpyDynamicDataReply &reply = dynamic->reply;

	DisplayInfo info;
	info.name.assign(reply.name, strnlen(reply.name, sizeof(reply.name)));
	info.hdr = reply.supportsHDR;
	info.vrr = ToVrr(reply.vrrType);
	info.widthCm = reply.physicalDimensions.widthInCM;
	info.heightCm = reply.physicalDimensions.heightInCM;
	if (reply.supportedOutputColorFormats.rgb444.maxBpc
			!= NV_KMS_DPY_ATTRIBUTE_CURRENT_COLOR_BPC_UNKNOWN)
		info.maxBpc = (int32_t)reply.supportedOutputColorFormats.rgb444.maxBpc;

	NvKmsQueryDpyStaticDataParams staticData {};
	staticData.request.deviceHandle = device;
	staticData.request.dispHandle = disp;
	staticData.request.dpyId = dpy;
	if (control(NVKMS_IOCTL_QUERY_DPY_STATIC_DATA, &staticData,
			sizeof(staticData)) >= 0)
		info.internal = staticData.reply.mobileInternal;

	// What the display is driven with now; fails while it is off.
	NvKmsGetDpyAttributeParams bpc {};
	bpc.request.deviceHandle = device;
	bpc.request.dispHandle = disp;
	bpc.request.dpyId = dpy;
	bpc.request.attribute = NV_KMS_DPY_ATTRIBUTE_CURRENT_COLOR_BPC;
	if (control(NVKMS_IOCTL_GET_DPY_ATTRIBUTE, &bpc, sizeof(bpc)) >= 0
			&& bpc.reply.value != NV_KMS_DPY_ATTRIBUTE_CURRENT_COLOR_BPC_UNKNOWN)
		info.currentBpc = (int32_t)bpc.reply.value;

	summary.displays.push_back(std::move(info));
}


DisplaySummary
QueryDisplays(const KmsControl &control, uint32_t deviceId)
{
	DisplaySummary summary;

	NvKmsAllocDeviceParams alloc {};
	strncpy(alloc.request.versionString, NV_VERSION_STRING,
		sizeof(alloc.request.versionString) - 1);
	alloc.request.deviceId = deviceId;
	if (control(NVKMS_IOCTL_ALLOC_DEVICE, &alloc, sizeof(alloc)) < 0
			|| alloc.reply.status != NVKMS_ALLOC_DEVICE_STATUS_SUCCESS) {
		summary.error = GP_MARK("The display driver did not answer.");
		return summary;
	}
	NvKmsDeviceHandle device = alloc.reply.deviceHandle;

	for (NvU32 d = 0; d < alloc.reply.numDisps && d < NVKMS_MAX_SUBDEVICES; d++) {
		NvKmsDispHandle disp = alloc.reply.dispHandles[d];
		NvKmsQueryDispParams query {};
		query.request.deviceHandle = device;
		query.request.dispHandle = disp;
		if (control(NVKMS_IOCTL_QUERY_DISP, &query, sizeof(query)) < 0)
			continue;

		// Static displays, then DisplayPort MST ones (dynamic, not in
		// validDpys), as the accelerant finds them.
		NVDpyIdList dpys = query.reply.validDpys;
		for (NvU32 c = 0; c < query.reply.numConnectors
				&& c < NVKMS_MAX_CONNECTORS_PER_DISP; c++) {
			NvKmsQueryConnectorDynamicDataParams connector {};
			connector.request.deviceHandle = device;
			connector.request.dispHandle = disp;
			connector.request.connectorHandle = query.reply.connectorHandles[c];
			if (control(NVKMS_IOCTL_QUERY_CONNECTOR_DYNAMIC_DATA, &connector,
					sizeof(connector)) >= 0) {
				dpys = nvAddDpyIdListToDpyIdList(dpys,
					connector.reply.dynamicDpyIdList);
			}
		}
		for (NVDpyId dpy = nvNextDpyIdInDpyIdListUnsorted(nvInvalidDpyId(), dpys);
				!nvDpyIdIsInvalid(dpy);
				dpy = nvNextDpyIdInDpyIdListUnsorted(dpy, dpys)) {
			AddDisplay(control, device, disp, dpy, summary);
		}
	}

	NvKmsFreeDeviceParams freeDevice {};
	freeDevice.request.deviceHandle = device;
	control(NVKMS_IOCTL_FREE_DEVICE, &freeDevice, sizeof(freeDevice));
	return summary;
}


DisplaySummary
QueryDisplays(uint32_t deviceId)
{
#ifdef __HAIKU__
	int fd = open("/dev/" NVIDIA_MODESET_DEVICE_NAME, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		DisplaySummary summary;
		summary.error = GP_MARK("The NVIDIA display driver is not loaded.");
		return summary;
	}
	DisplaySummary summary = QueryDisplays(
		[fd](uint32_t cmd, void *params, uint32_t size) {
			return ioctl(fd, NV_HAIKU_KMS_BASE + cmd, params, size);
		}, deviceId);
	close(fd);
	return summary;
#else
	(void)deviceId;
	DisplaySummary summary;
	summary.error = GP_MARK("Not on Haiku.");
	return summary;
#endif
}


std::string
FormatBpc(int32_t bpc)
{
	return bpc > 0 ? std::to_string(bpc) : std::string(GP_MARK("unknown"));
}


const char *
FormatVrr(DisplayInfo::Vrr vrr)
{
	switch (vrr) {
		case DisplayInfo::Vrr::GSync:
			return "G-SYNC";
		case DisplayInfo::Vrr::AdaptiveSync:
			return "Adaptive-Sync";
		case DisplayInfo::Vrr::AdaptiveSyncOther:
			return GP_MARK("Adaptive-Sync (not validated by NVIDIA)");
		default:
			return GP_MARK("no");
	}
}
