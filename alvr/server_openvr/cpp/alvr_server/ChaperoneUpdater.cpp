#include <cstring>
#include "ALVR-common/packet_types.h"
#include "Logger.h"
#include "bindings.h"
#include <memory>
#include <mutex>

#ifndef __APPLE__
// Workaround symbol clash in openvr.h / openvr_driver.h
namespace alvr_chaperone {
#include <openvr.h>
}
using namespace alvr_chaperone;
#endif

std::mutex chaperone_mutex;

bool isOpenvrInit = false;
#ifdef __linux__
static bool compositorReady = false;
#endif

void InitOpenvrClient() {
    Debug("InitOpenvrClient");

#ifndef __APPLE__
    std::unique_lock<std::mutex> lock(chaperone_mutex);

    if (isOpenvrInit) {
        return;
    }

    vr::EVRInitError error;
    // Background needed for VRCompositor()->GetTrackingSpace()
    vr::VR_Init(&error, vr::VRApplication_Background);

    if (error != vr::VRInitError_None) {
        Warn("Failed to init OpenVR client! Error: %d", error);
        return;
    }
    isOpenvrInit = true;
#endif
}

void ShutdownOpenvrClient() {
    Debug("ShutdownOpenvrClient");

#ifndef __APPLE__
    std::unique_lock<std::mutex> lock(chaperone_mutex);

    if (!isOpenvrInit) {
        return;
    }

    isOpenvrInit = false;
#ifdef __linux__
    compositorReady = false;
#endif
    vr::VR_Shutdown();
#endif
}

bool IsOpenvrClientReady() { return isOpenvrInit; }

void _SetChaperoneArea(float areaWidth, float areaHeight) {
    Debug("SetChaperoneArea");

#ifndef __APPLE__
    std::unique_lock<std::mutex> lock(chaperone_mutex);

    const vr::HmdMatrix34_t MATRIX_IDENTITY
        = { { { 1.0, 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0, 0.0 }, { 0.0, 0.0, 1.0, 0.0 } } };

    float perimeterPoints[4][2];

    perimeterPoints[0][0] = -1.0f * areaWidth;
    perimeterPoints[0][1] = -1.0f * areaHeight;
    perimeterPoints[1][0] = -1.0f * areaWidth;
    perimeterPoints[1][1] = 1.0f * areaHeight;
    perimeterPoints[2][0] = 1.0f * areaWidth;
    perimeterPoints[2][1] = 1.0f * areaHeight;
    perimeterPoints[3][0] = 1.0f * areaWidth;
    perimeterPoints[3][1] = -1.0f * areaHeight;

    auto setup = vr::VRChaperoneSetup();

    if (setup != nullptr) {
        vr::VRChaperoneSetup()->SetWorkingPerimeter(
            reinterpret_cast<vr::HmdVector2_t*>(perimeterPoints), 4
        );
        vr::VRChaperoneSetup()->SetWorkingStandingZeroPoseToRawTrackingPose(&MATRIX_IDENTITY);
        vr::VRChaperoneSetup()->SetWorkingSeatedZeroPoseToRawTrackingPose(&MATRIX_IDENTITY);
        vr::VRChaperoneSetup()->SetWorkingPlayAreaSize(areaWidth, areaHeight);
        vr::VRChaperoneSetup()->CommitWorkingCopy(vr::EChaperoneConfigFile_Live);
    }

    auto settings = vr::VRSettings();

    if (settings != nullptr) {
        // Hide SteamVR Chaperone
        vr::VRSettings()->SetFloat(
            vr::k_pch_CollisionBounds_Section, vr::k_pch_CollisionBounds_FadeDistance_Float, 0.0f
        );
    }

#endif
}

#ifdef __linux__
// Asking for VRCompositor during driver startup can time out and leave the
// interface unavailable for the entire session. Wait for a presented frame.

std::unique_ptr<vr::HmdMatrix34_t> GetInvZeroPose() {
    Debug("GetInvZeroPose");

    std::unique_lock<std::mutex> lock(chaperone_mutex);
    if (!isOpenvrInit || !compositorReady) {
        return nullptr;
    }
    auto mat = std::make_unique<vr::HmdMatrix34_t>();
    // revert pulls live into working copy
    vr::VRChaperoneSetup()->RevertWorkingCopy();
    auto compositor = vr::VRCompositor();
    if (compositor == nullptr) {
        return nullptr;
    }
    if (compositor->GetTrackingSpace() == vr::TrackingUniverseStanding) {
        vr::VRChaperoneSetup()->GetWorkingStandingZeroPoseToRawTrackingPose(mat.get());
    } else {
        vr::VRChaperoneSetup()->GetWorkingSeatedZeroPoseToRawTrackingPose(mat.get());
    }
    return mat;
}

// SteamVR builds without render-thread symbols cannot provide a pose via
// the Vulkan layer. Query the compositor from our background OpenVR client.
void ResolveCompositorHeadPose(float (&matrix)[3][4]) {
    std::unique_lock<std::mutex> lock(chaperone_mutex, std::try_to_lock);
    if (!lock || !isOpenvrInit) {
        return;
    }
    compositorReady = true;
    // Preserve the Vulkan layer's pose when available.
    if (matrix[0][0] != 0 || matrix[0][1] != 0 || matrix[0][2] != 0) {
        return;
    }
    auto compositor = vr::VRCompositor();
    if (!compositor) {
        return;
    }
    vr::TrackedDevicePose_t pose {};
    vr::TrackedDevicePose_t gamePose {};
    auto err = compositor->GetLastPoseForTrackedDeviceIndex(
        vr::k_unTrackedDeviceIndex_Hmd, &pose, &gamePose
    );
    if (err != vr::VRCompositorError_None || !pose.bPoseIsValid) {
        vr::Compositor_FrameTiming timing {};
        timing.m_nSize = sizeof(timing);
        if (!compositor->GetFrameTiming(&timing) || !timing.m_HmdPose.bPoseIsValid) {
            return;
        }
        pose = timing.m_HmdPose;
    }
    std::memcpy(matrix, pose.mDeviceToAbsoluteTracking.m, sizeof(matrix));
}
#endif
