// Host test of the Graphics preferences' display page queries
// (GraphicsPrefs/DisplayInfo.cpp, used as is) against a fake NVKMS.

#include "DisplayInfo.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

extern "C" {
#include "nvkms-api.h"
#include "nvkms-ioctl.h"
#include "nvUnixVersion.h"
}


static int sFailures = 0;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) { \
			fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
			fprintf(stderr, __VA_ARGS__); \
			fprintf(stderr, "\n"); \
			sFailures++; \
		} \
	} while (false)


static NvU32 Bits(NVDpyId dpy)
{
	return nvDpyIdListToNvU32(nvAddDpyIdToEmptyDpyIdList(dpy));
}


struct FakeDpy {
	const char *name;
	bool connected;
	bool internal;
	bool hdr;
	NvKmsDpyVRRType vrr;
	NvU8 widthCm, heightCm;
	NvKmsDpyAttributeColorBpcValue maxBpc;
	int currentBpc;			// -1: GET_DPY_ATTRIBUTE fails (display off)
};


struct FakeKms {
	static const NvKmsDeviceHandle kDevice = 7;
	static const NvKmsDispHandle kDisp = 3;
	uint32_t deviceId = 0;
	bool failAlloc = false;
	int allocs = 0, frees = 0, badHandles = 0;
	std::map<NvU32, FakeDpy> dpys;		// by dpy id bits
	NvU32 staticDpys = 0, mstDpys = 0;

	int Control(uint32_t cmd, void *arg, uint32_t)
	{
		switch (cmd) {
			case NVKMS_IOCTL_ALLOC_DEVICE: {
				auto p = (NvKmsAllocDeviceParams*)arg;
				allocs++;
				if (failAlloc || p->request.deviceId != deviceId
						|| strcmp(p->request.versionString, NV_VERSION_STRING) != 0) {
					p->reply.status = NVKMS_ALLOC_DEVICE_STATUS_NO_HARDWARE_AVAILABLE;
					return 0;
				}
				p->reply.status = NVKMS_ALLOC_DEVICE_STATUS_SUCCESS;
				p->reply.deviceHandle = kDevice;
				p->reply.numDisps = 1;
				p->reply.dispHandles[0] = kDisp;
				return 0;
			}
			case NVKMS_IOCTL_FREE_DEVICE: {
				auto p = (NvKmsFreeDeviceParams*)arg;
				badHandles += p->request.deviceHandle != kDevice;
				frees++;
				return 0;
			}
			case NVKMS_IOCTL_QUERY_DISP: {
				auto p = (NvKmsQueryDispParams*)arg;
				badHandles += p->request.deviceHandle != kDevice
					|| p->request.dispHandle != kDisp;
				p->reply.validDpys = nvNvU32ToDpyIdList(staticDpys);
				p->reply.numConnectors = 1;
				p->reply.connectorHandles[0] = 1;
				return 0;
			}
			case NVKMS_IOCTL_QUERY_CONNECTOR_DYNAMIC_DATA: {
				auto p = (NvKmsQueryConnectorDynamicDataParams*)arg;
				p->reply.dynamicDpyIdList = nvNvU32ToDpyIdList(mstDpys);
				return 0;
			}
			case NVKMS_IOCTL_QUERY_DPY_DYNAMIC_DATA: {
				auto p = (NvKmsQueryDpyDynamicDataParams*)arg;
				auto it = dpys.find(Bits(p->request.dpyId));
				if (it == dpys.end()) {
					errno = EINVAL;
					return -1;
				}
				const FakeDpy &d = it->second;
				strncpy(p->reply.name, d.name, sizeof(p->reply.name) - 1);
				p->reply.connected = d.connected;
				p->reply.supportsHDR = d.hdr;
				p->reply.vrrType = d.vrr;
				p->reply.physicalDimensions.widthInCM = d.widthCm;
				p->reply.physicalDimensions.heightInCM = d.heightCm;
				p->reply.supportedOutputColorFormats.rgb444.maxBpc = d.maxBpc;
				return 0;
			}
			case NVKMS_IOCTL_QUERY_DPY_STATIC_DATA: {
				auto p = (NvKmsQueryDpyStaticDataParams*)arg;
				auto it = dpys.find(Bits(p->request.dpyId));
				if (it == dpys.end()) {
					errno = EINVAL;
					return -1;
				}
				p->reply.mobileInternal = it->second.internal;
				return 0;
			}
			case NVKMS_IOCTL_GET_DPY_ATTRIBUTE: {
				auto p = (NvKmsGetDpyAttributeParams*)arg;
				auto it = dpys.find(Bits(p->request.dpyId));
				if (it == dpys.end()
						|| p->request.attribute != NV_KMS_DPY_ATTRIBUTE_CURRENT_COLOR_BPC
						|| it->second.currentBpc < 0) {
					errno = EINVAL;
					return -1;
				}
				p->reply.value = it->second.currentBpc;
				return 0;
			}
		}
		fprintf(stderr, "fake NVKMS: unexpected ioctl %u\n", cmd);
		sFailures++;
		errno = ENOTTY;
		return -1;
	}

	KmsControl Bind()
	{
		return [this](uint32_t cmd, void *arg, uint32_t size) {
			return Control(cmd, arg, size);
		};
	}
};


static void TestDisplays()
{
	FakeKms k;
	k.staticDpys = 0x1 | 0x2;
	k.mstDpys = 0x10;
	k.dpys[0x1] = {"Panel (eDP-1)", true, true, false, NVKMS_DPY_VRR_TYPE_NONE,
		34, 19, NV_KMS_DPY_ATTRIBUTE_CURRENT_COLOR_BPC_8, 8};
	k.dpys[0x2] = {"HDMI-1", false, false, false, NVKMS_DPY_VRR_TYPE_NONE,
		0, 0, NV_KMS_DPY_ATTRIBUTE_CURRENT_COLOR_BPC_UNKNOWN, -1};
	k.dpys[0x10] = {"DELL U2723QE (DP-1.1)", true, false, true,
		NVKMS_DPY_VRR_TYPE_ADAPTIVE_SYNC_NON_DEFAULTLISTED, 60, 34,
		NV_KMS_DPY_ATTRIBUTE_CURRENT_COLOR_BPC_10, -1};

	DisplaySummary s = QueryDisplays(k.Bind(), 0);
	CHECK(s.error.empty(), "error: %s", s.error.c_str());
	CHECK(s.displays.size() == 2, "%zu displays (want the two connected)",
		s.displays.size());
	CHECK(k.allocs == 1 && k.frees == 1 && k.badHandles == 0,
		"allocs %d, frees %d, bad handles %d", k.allocs, k.frees, k.badHandles);
	if (s.displays.size() != 2)
		return;

	const DisplayInfo *panel = nullptr, *mst = nullptr;
	for (const DisplayInfo &d : s.displays) {
		if (d.name == "Panel (eDP-1)")
			panel = &d;
		else if (d.name == "DELL U2723QE (DP-1.1)")
			mst = &d;
	}
	CHECK(panel != nullptr && mst != nullptr, "names: %s, %s",
		s.displays[0].name.c_str(), s.displays[1].name.c_str());
	if (panel == nullptr || mst == nullptr)
		return;
	CHECK(panel->internal && !panel->hdr && panel->currentBpc == 8
		&& panel->maxBpc == 8 && panel->widthCm == 34 && panel->heightCm == 19
		&& panel->vrr == DisplayInfo::Vrr::None, "panel fields");
	CHECK(!mst->internal && mst->hdr && mst->currentBpc == -1 && mst->maxBpc == 10
		&& mst->vrr == DisplayInfo::Vrr::AdaptiveSyncOther,
		"MST display: hdr %d, current %d, max %d", mst->hdr, mst->currentBpc,
		mst->maxBpc);
}


static void TestFailures()
{
	FakeKms k;
	k.failAlloc = true;
	DisplaySummary s = QueryDisplays(k.Bind(), 0);
	CHECK(!s.error.empty() && s.displays.empty() && k.frees == 0,
		"refused device: error '%s', frees %d", s.error.c_str(), k.frees);

	FakeKms none;
	s = QueryDisplays(none.Bind(), 0);
	CHECK(s.error.empty() && s.displays.empty() && none.frees == 1,
		"no displays: error '%s', frees %d", s.error.c_str(), none.frees);

	FakeKms other;
	other.deviceId = 1;
	s = QueryDisplays(other.Bind(), 1);
	CHECK(s.error.empty() && other.allocs == 1, "device id not passed through");
}


static void TestFormat()
{
	CHECK(FormatBpc(10) == "10" && FormatBpc(-1) == "unknown", "FormatBpc");
	CHECK(strcmp(FormatVrr(DisplayInfo::Vrr::GSync), "G-SYNC") == 0
		&& strcmp(FormatVrr(DisplayInfo::Vrr::None), "no") == 0, "FormatVrr");
}


int main()
{
	TestDisplays();
	TestFailures();
	TestFormat();
	if (sFailures == 0)
		printf("display info: all checks passed\n");
	return sFailures == 0 ? 0 : 1;
}
