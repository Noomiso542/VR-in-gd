#include "VRManager.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>

using namespace geode::prelude;

VRManager& VRManager::get() {
    static VRManager instance;
    return instance;
}

bool VRManager::loadDll() {
    if (m_dllReady || GetModuleHandleW(L"openvr_api.dll") != nullptr) {
        m_dllReady = true;
        return true;
    }

    auto resDir = Mod::get()->getResourcesDir();
    std::array<std::filesystem::path, 3> paths = {
        resDir / "openvr_api.dll",
        resDir.parent_path() / "openvr_api.dll",
        dirs::getGameDir() / "openvr_api.dll"
    };

    for (const auto& p : paths) {
        std::error_code ec;
        if (!std::filesystem::exists(p, ec)) continue;
        if (LoadLibraryExW(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH) != nullptr) {
            m_dllReady = true;
            return true;
        }
    }
    return false;
}

bool VRManager::start(bool force) {
    if (m_running && m_vr) return true;

    if (!loadDll()) {
        if (force) {
            FLAlertLayer::create("VR Error", "openvr_api.dll not found in resources.", "OK")->show();
        }
        return false;
    }

    bool steamVR = FindWindowA("vrmonitor", nullptr) != nullptr ||
        FindWindowA(nullptr, "SteamVR Status") != nullptr;
    if (!force && !steamVR) return false;
    if (!vr::VR_IsRuntimeInstalled()) return false;
    if (!force && !vr::VR_IsHmdPresent()) return false;

    vr::EVRInitError err = vr::VRInitError_None;
    m_vr = vr::VR_Init(&err, vr::VRApplication_Scene);
    if (err != vr::VRInitError_None || !m_vr || !vr::VRCompositor()) {
        if (m_vr) {
            vr::VR_Shutdown();
            m_vr = nullptr;
        }
        m_running = false;
        return false;
    }

    m_running = true;
    m_prevJump = false;
    m_prevPause = false;
    m_recenter = true;
    vibrate(1800, 2);
    return true;
}

void VRManager::stop() {
    if (!m_running && !m_vr) return;
    freeTexture();
    vr::VR_Shutdown();
    m_vr = nullptr;
    m_running = false;
    m_prevJump = false;
    m_prevPause = false;
}

void VRManager::freeTexture() {
    if (m_tex != 0) {
        glDeleteTextures(1, &m_tex);
        m_tex = 0;
        m_texW = 0;
        m_texH = 0;
    }
}

void VRManager::vibrate(unsigned short duration, int pulses) {
    if (!isRunning()) return;
    for (vr::TrackedDeviceIndex_t i = 0; i < vr::k_unMaxTrackedDeviceCount; ++i) {
        if (m_vr->GetTrackedDeviceClass(i) != vr::TrackedDeviceClass_Controller) continue;
        for (int p = 0; p < pulses; ++p) {
            m_vr->TriggerHapticPulse(i, 0, duration);
        }
    }
}
void VRManager::submitFrame() {
    if (!isRunning() || !vr::VRCompositor()) return;

    std::array<vr::TrackedDevicePose_t, vr::k_unMaxTrackedDeviceCount> poses{};
    if (vr::VRCompositor()->WaitGetPoses(poses.data(), poses.size(), nullptr, 0) != vr::VRCompositorError_None) {
        return;
    }

    const auto& hmd = poses[vr::k_unTrackedDeviceIndex_Hmd];
    if (hmd.bPoseIsValid) {
        std::array<float, 12> mat{};
        std::memcpy(mat.data(), &hmd.mDeviceToAbsoluteTracking, sizeof(float) * 12);
        float yaw = std::atan2(-mat[2], mat[10]);
        float pitch = std::asin(std::clamp(mat[6], -1.0f, 1.0f));
        if (m_recenter) {
            m_zeroYaw = yaw;
            m_zeroPitch = pitch;
            m_recenter = false;
        }
        m_yaw = yaw - m_zeroYaw;
        m_pitch = pitch - m_zeroPitch;
    }

    std::array<GLint, 4> vp{};
    glGetIntegerv(GL_VIEWPORT, vp.data());
    int w = vp[2], h = vp[3];
    if (w <= 0 || h <= 0) return;

    GLint prevTex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);

    if (m_tex == 0 || m_texW != w || m_texH != h) {
        freeTexture();
        glGenTextures(1, &m_tex);
        glBindTexture(GL_TEXTURE_2D, m_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        m_texW = w;
        m_texH = h;
    }
    else {
        glBindTexture(GL_TEXTURE_2D, m_tex);
    }

    glReadBuffer(GL_BACK);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));

    vr::Texture_t vrTex = {
        reinterpret_cast<void*>(static_cast<uintptr_t>(m_tex)),
        vr::TextureType_OpenGL,
        vr::ColorSpace_Gamma
    };

    float zoom = static_cast<float>(Mod::get()->getSettingValue<double>("screen-zoom")) * 1.05f;
    float yawOff = std::clamp(m_yaw * 0.12f, -0.18f, 0.18f);
    float pitchOff = std::clamp(m_pitch * 0.12f, -0.18f, 0.18f);
    float ipd = 0.008f;

    float halfSpan = std::clamp(0.49f / zoom, 0.25f, 0.50f);
    float uMin = std::max(0.0f, 0.5f - halfSpan);
    float uMax = std::min(1.0f, 0.5f + halfSpan);

    vr::VRTextureBounds_t left = { uMin + yawOff + ipd, uMin + pitchOff, uMax + yawOff + ipd, uMax + pitchOff };
    vr::VRTextureBounds_t right = { uMin + yawOff - ipd, uMin + pitchOff, uMax + yawOff - ipd, uMax + pitchOff };

    vr::VRCompositor()->Submit(vr::Eye_Left, &vrTex, &left);
    vr::VRCompositor()->Submit(vr::Eye_Right, &vrTex, &right);
}

void VRManager::readInput(bool& jump, bool& pause) {
    jump = false;
    pause = false;
    if (!isRunning()) return;

    uint64_t jumpMask = vr::ButtonMaskFromId(vr::k_EButton_SteamVR_Trigger);
    uint64_t pauseMask = vr::ButtonMaskFromId(vr::k_EButton_ApplicationMenu) | vr::ButtonMaskFromId(vr::k_EButton_Grip);

    auto ctrl = getController();
    if (ctrl == VRController::Vive) jumpMask |= vr::ButtonMaskFromId(vr::k_EButton_SteamVR_Touchpad);
    else if (ctrl == VRController::Quest) jumpMask |= vr::ButtonMaskFromId(vr::k_EButton_A);
    else jumpMask |= vr::ButtonMaskFromId(vr::k_EButton_SteamVR_Touchpad) | vr::ButtonMaskFromId(vr::k_EButton_A);

    for (vr::TrackedDeviceIndex_t i = 0; i < vr::k_unMaxTrackedDeviceCount; ++i) {
        if (m_vr->GetTrackedDeviceClass(i) != vr::TrackedDeviceClass_Controller) continue;
        vr::VRControllerState_t st;
        if (m_vr->GetControllerState(i, &st, sizeof(st))) {
            if ((st.ulButtonPressed & jumpMask) != 0) jump = true;
            if ((st.ulButtonPressed & pauseMask) != 0) pause = true;
        }
    }
}

VRController VRManager::getController() const {
    auto s = Mod::get()->getSettingValue<std::string>("controller-type");
    if (s == "vive") return VRController::Vive;
    if (s == "quest") return VRController::Quest;
    return VRController::Auto;
}

void VRManager::setController(VRController ctrl) {
    std::string s = "auto";
    if (ctrl == VRController::Vive) s = "vive";
    else if (ctrl == VRController::Quest) s = "quest";
    Mod::get()->setSettingValue<std::string>("controller-type", s);
}

void VRManager::cycleController() {
    auto c = getController();
    if (c == VRController::Auto) setController(VRController::Vive);
    else if (c == VRController::Vive) setController(VRController::Quest);
    else setController(VRController::Auto);
}
