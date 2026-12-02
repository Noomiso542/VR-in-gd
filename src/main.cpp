#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/CCKeyboardDispatcher.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <openvr.h>
#include <GL/gl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>

using namespace geode::prelude;

void ensureOpenVRLoaded() {
    if (GetModuleHandleW(L"openvr_api.dll") != nullptr) return;

    auto gameDir = dirs::getGameDir();
    auto targetDll = gameDir / "openvr_api.dll";
    auto modDir = dirs::getGeodeDir() / "unzipped" / Mod::get()->getID();
    auto resDir = Mod::get()->getResourcesDir();

    std::array<std::filesystem::path, 5> candidates = {
        targetDll,
        modDir / "openvr_api.dll",
        modDir / "resources" / "openvr_api.dll",
        resDir / "openvr_api.dll",
        resDir.parent_path() / "openvr_api.dll"
    };

    for (const auto& src : candidates) {
        if (std::filesystem::exists(src)) {
            if (src != targetDll && !std::filesystem::exists(targetDll)) {
                std::error_code ec;
                std::filesystem::copy_file(src, targetDll, std::filesystem::copy_options::overwrite_existing, ec);
            }
            if (LoadLibraryW(src.c_str()) != nullptr) {
                log::info("[VR Mode] Loaded openvr_api.dll from {}", src.string());
                return;
            }
        }
    }
    log::error("[VR Mode] Could not find openvr_api.dll in {}", modDir.string());
}

$execute{
    ensureOpenVRLoaded();
}

bool checkSteamVRRunning() {
    if (FindWindowA(nullptr, "SteamVR Status") != nullptr) return true;
    if (FindWindowA(nullptr, "Состояние SteamVR") != nullptr) return true;
    if (FindWindowA("vrmonitor", nullptr) != nullptr) return true;
    return false;
}

void toggleVRSettingsPopup();
void refreshVRSettingsPopup();

namespace VRState {
    enum class ControllerType { Auto = 0, Vive = 1, Quest = 2 };
    enum class ScreenMode { Cinema2D = 0, Stereo3D = 1 };

    inline vr::IVRSystem* vrSystem = nullptr;
    inline bool isVRActive = false;
    inline ControllerType controller = ControllerType::Auto;
    inline ScreenMode screenMode = ScreenMode::Stereo3D;
    inline bool firstPersonMode = false;
    inline float screenZoom = 1.0f;
    inline bool settingsLoaded = false;

    inline bool jumpHeldPrev = false;
    inline bool pauseHeldPrev = false;
    inline bool menuClickPrev = false;

    inline GLuint vrEyeTexture = 0;
    inline int texWidth = 0;
    inline int texHeight = 0;

    inline float headYaw = 0.f;
    inline float headPitch = 0.f;
    inline float zeroYaw = 0.f;
    inline float zeroPitch = 0.f;
    inline bool needRecenter = true;

    inline float pointerNormX = 0.5f;
    inline float pointerNormY = 0.5f;
    inline bool pointerActive = false;
    inline float smoothCamX = 0.f;
    inline float smoothCamY = 0.f;
    inline bool camInit = false;

    inline void loadSettings() {
        if (settingsLoaded) return;
        settingsLoaded = true;
        auto mod = Mod::get();
        controller = static_cast<ControllerType>(mod->getSavedValue<int64_t>("vr-controller", 0));
        screenMode = static_cast<ScreenMode>(mod->getSavedValue<int64_t>("vr-screen-mode", 1));
        firstPersonMode = mod->getSavedValue<bool>("vr-first-person", false);
        screenZoom = static_cast<float>(mod->getSavedValue<double>("vr-screen-zoom", 1.0));
    }

    inline void saveSettings() {
        auto mod = Mod::get();
        mod->setSavedValue<int64_t>("vr-controller", static_cast<int64_t>(controller));
        mod->setSavedValue<int64_t>("vr-screen-mode", static_cast<int64_t>(screenMode));
        mod->setSavedValue<bool>("vr-first-person", firstPersonMode);
        mod->setSavedValue<double>("vr-screen-zoom", static_cast<double>(screenZoom));
    }

    inline void triggerHaptics(unsigned short durationMicroSec, int pulses = 1) {
        if (!isVRActive || !vrSystem) return;
        for (vr::TrackedDeviceIndex_t i = 0; i < 64; ++i) {
            if (vrSystem->GetTrackedDeviceClass(i) == vr::TrackedDeviceClass_Controller) {
                for (int p = 0; p < pulses; ++p) {
                    vrSystem->TriggerHapticPulse(i, 0, durationMicroSec);
                }
            }
        }
    }

    inline void cleanupGLTexture() {
        if (vrEyeTexture != 0) {
            glDeleteTextures(1, &vrEyeTexture);
            vrEyeTexture = 0;
            texWidth = 0;
            texHeight = 0;
        }
    }

    inline void stopVR(bool notify, const std::string& text) {
        if (vrSystem || isVRActive) {
            cleanupGLTexture();
            vr::VR_Shutdown();
            vrSystem = nullptr;
            isVRActive = false;
            jumpHeldPrev = false;
            pauseHeldPrev = false;
            menuClickPrev = false;
            pointerActive = false;
            if (notify) FLAlertLayer::create("VR Mode", text, "OK")->show();
        }
    }

    inline bool tryStartVR(bool forceStart = false) {
        loadSettings();
        ensureOpenVRLoaded();
        if (GetModuleHandleW(L"openvr_api.dll") == nullptr) {
            if (forceStart) FLAlertLayer::create("VR Error", "File <cr>openvr_api.dll</c> not found!", "OK")->show();
            return false;
        }

        if (isVRActive && vrSystem) return true;
        if (!forceStart && !checkSteamVRRunning()) return false;
        if (!vr::VR_IsRuntimeInstalled()) return false;
        if (!forceStart && !vr::VR_IsHmdPresent()) return false;

        vr::EVRInitError err = vr::VRInitError_None;
        vrSystem = vr::VR_Init(&err, vr::VRApplication_Scene);
        if (err != vr::VRInitError_None || !vrSystem || !vr::VRCompositor()) {
            if (vrSystem) { vr::VR_Shutdown(); vrSystem = nullptr; }
            isVRActive = false;
            return false;
        }

        isVRActive = true;
        jumpHeldPrev = false;
        pauseHeldPrev = false;
        menuClickPrev = false;
        needRecenter = true;
        camInit = false;
        triggerHaptics(2500, 2);
        return true;
    }
    inline void submitFrameToSteamVR() {
        if (!isVRActive || !vrSystem || !vr::VRCompositor()) return;

        std::array<vr::TrackedDevicePose_t, 64> poses{};
        if (vr::VRCompositor()->WaitGetPoses(poses.data(), 64, nullptr, 0) != vr::VRCompositorError_None) return;

        const auto& hmdPose = poses.at(vr::k_unTrackedDeviceIndex_Hmd);
        if (hmdPose.bPoseIsValid) {
            std::array<float, 12> mat{};
            std::memcpy(mat.data(), &hmdPose.mDeviceToAbsoluteTracking, sizeof(float) * 12);
            float rawYaw = std::atan2(-mat.at(2), mat.at(10));
            float rawPitch = std::asin(std::clamp(mat.at(6), -1.0f, 1.0f));
            if (needRecenter) { zeroYaw = rawYaw; zeroPitch = rawPitch; needRecenter = false; }
            headYaw = rawYaw - zeroYaw;
            headPitch = rawPitch - zeroPitch;
        }

        pointerActive = false;
        for (vr::TrackedDeviceIndex_t i = 0; i < 64; ++i) {
            if (vrSystem->GetTrackedDeviceClass(i) == vr::TrackedDeviceClass_Controller && poses.at(i).bPoseIsValid) {
                std::array<float, 12> cMat{};
                std::memcpy(cMat.data(), &poses.at(i).mDeviceToAbsoluteTracking, sizeof(float) * 12);
                float cYaw = std::atan2(-cMat.at(2), cMat.at(10)) - zeroYaw;
                float cPitch = std::asin(std::clamp(cMat.at(6), -1.0f, 1.0f)) - zeroPitch;
                pointerNormX = std::clamp(0.5f - cYaw * 0.85f, 0.02f, 0.98f);
                pointerNormY = std::clamp(0.5f + cPitch * 0.85f, 0.02f, 0.98f);
                pointerActive = true;
                break;
            }
        }

        std::array<GLint, 4> viewport = { 0, 0, 0, 0 };
        glGetIntegerv(GL_VIEWPORT, viewport.data());
        int w = viewport.at(2), h = viewport.at(3);
        if (w <= 0 || h <= 0) return;

        if (vrEyeTexture == 0 || texWidth != w || texHeight != h) {
            cleanupGLTexture();
            glGenTextures(1, &vrEyeTexture);
            glBindTexture(GL_TEXTURE_2D, vrEyeTexture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            texWidth = w; texHeight = h;
        }
        else {
            glBindTexture(GL_TEXTURE_2D, vrEyeTexture);
        }

        glReadBuffer(GL_BACK);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
        glBindTexture(GL_TEXTURE_2D, 0);

        vr::Texture_t vrTex = { reinterpret_cast<void*>(static_cast<uintptr_t>(vrEyeTexture)), vr::TextureType_OpenGL, vr::ColorSpace_Gamma };
        float headSens = firstPersonMode ? 0.25f : 0.14f;
        float yawOffset = std::clamp(headYaw * headSens, -0.22f, 0.22f);
        float pitchOffset = std::clamp(headPitch * headSens, -0.22f, 0.22f);
        float ipdShift = (screenMode == ScreenMode::Stereo3D) ? (firstPersonMode ? 0.018f : 0.011f) : 0.0f;
        float halfSpan = std::clamp(0.48f / screenZoom, 0.25f, 0.49f);
        float uMin = 0.5f - halfSpan, uMax = 0.5f + halfSpan;

        vr::VRTextureBounds_t leftBounds = { uMin + yawOffset + ipdShift, uMin - pitchOffset, uMax + yawOffset + ipdShift, uMax - pitchOffset };
        vr::VRTextureBounds_t rightBounds = { uMin + yawOffset - ipdShift, uMin - pitchOffset, uMax + yawOffset - ipdShift, uMax - pitchOffset };
        vr::VRCompositor()->Submit(vr::Eye_Left, &vrTex, &leftBounds);
        vr::VRCompositor()->Submit(vr::Eye_Right, &vrTex, &rightBounds);
    }

    inline void readControllers(bool& jump, bool& pause) {
        jump = false; pause = false;
        if (!isVRActive || !vrSystem) return;

        uint64_t jumpMask = vr::ButtonMaskFromId(vr::k_EButton_SteamVR_Trigger);
        uint64_t pauseMask = vr::ButtonMaskFromId(vr::k_EButton_ApplicationMenu) | vr::ButtonMaskFromId(vr::k_EButton_Grip);
        if (controller == ControllerType::Vive) jumpMask |= vr::ButtonMaskFromId(vr::k_EButton_SteamVR_Touchpad);
        else if (controller == ControllerType::Quest) jumpMask |= vr::ButtonMaskFromId(vr::k_EButton_A);
        else jumpMask |= vr::ButtonMaskFromId(vr::k_EButton_SteamVR_Touchpad) | vr::ButtonMaskFromId(vr::k_EButton_A);

        for (vr::TrackedDeviceIndex_t i = 0; i < 64; ++i) {
            if (vrSystem->GetTrackedDeviceClass(i) != vr::TrackedDeviceClass_Controller) continue;
            vr::VRControllerState_t st;
            if (vrSystem->GetControllerState(i, &st, sizeof(st))) {
                if ((st.ulButtonPressed & jumpMask) != 0) jump = true;
                if ((st.ulButtonPressed & pauseMask) != 0) pause = true;
            }
        }
    }

    inline void updateLaserCursorInMenu() {
        auto scene = CCDirector::sharedDirector()->getRunningScene();
        if (!scene) return;

        auto cursor = typeinfo_cast<CCSprite*>(scene->getChildByTag(774422));
        auto pl = PlayLayer::get();
        bool inMenuOrPaused = (!pl || pl->m_isPaused);

        if (!isVRActive || !pointerActive || !inMenuOrPaused) {
            if (cursor) cursor->setVisible(false);
            menuClickPrev = false;
            return;
        }

        if (!cursor) {
            cursor = CCSprite::createWithSpriteFrameName("GJ_select_001.png");
            if (!cursor) cursor = CCSprite::create("GJ_button_01.png");
            if (cursor) {
                cursor->setScale(0.35f);
                cursor->setTag(774422);
                cursor->setZOrder(9999);
                scene->addChild(cursor);
            }
        }

        auto win = CCDirector::sharedDirector()->getWinSize();
        float cx = pointerNormX * win.width;
        float cy = pointerNormY * win.height;
        if (cursor) {
            cursor->setVisible(true);
            cursor->setPosition(ccp(cx, cy));
        }

        bool trigger = false, pause = false;
        readControllers(trigger, pause);
        if (trigger && !menuClickPrev) {
            triggerHaptics(1200, 1);
            auto egl = CCEGLView::sharedOpenGLView();
            auto frame = egl->getFrameSize();
            int id = 0;
            float sx = pointerNormX * frame.width;
            float sy = (1.0f - pointerNormY) * frame.height;
            egl->handleTouchesBegin(1, &id, &sx, &sy, 0.0);
            egl->handleTouchesEnd(1, &id, &sx, &sy, 0.0);
        }
        menuClickPrev = trigger;
    }
}

class $modify(VRScheduler, CCScheduler) {
    void update(float dt) {
        CCScheduler::update(dt);
        if (VRState::isVRActive && VRState::vrSystem) {
            VRState::updateLaserCursorInMenu();
            VRState::submitFrameToSteamVR();
        }
    }
};

class $modify(VRMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        VRState::loadSettings();
        auto spr = CCSprite::create("GJ_button_01.png");
        spr->setScale(0.85f);
        auto lbl = CCLabelBMFont::create("VR", "bigFont.fnt");
        lbl->setScale(0.55f);
        lbl->setPosition(ccp(spr->getContentSize().width / 2.f, spr->getContentSize().height / 2.f + 2.f));
        spr->addChild(lbl);
        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(VRMenuLayer::onVRClick));
        btn->setID("vr-mode-btn");
        if (auto menu = this->getChildByID("bottom-menu")) { menu->addChild(btn); menu->updateLayout(); }
        return true;
    }
    void onVRClick(CCObject*) { VRState::tryStartVR(false); toggleVRSettingsPopup(); }
};
class $modify(VRPlayLayer, PlayLayer) {
    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);

        if (VRState::isVRActive && VRState::firstPersonMode && this->m_player1 && this->m_objectLayer) {
            this->m_player1->setVisible(false);
            auto win = CCDirector::sharedDirector()->getWinSize();
            auto pPos = this->m_player1->getPosition();
            float fpZoom = 1.75f * VRState::screenZoom;

            float goalX = (win.width * 0.28f) - (pPos.x * fpZoom) - VRState::headYaw * 170.f;
            float goalY = (win.height * 0.50f) - (pPos.y * fpZoom) + VRState::headPitch * 140.f;

            if (!VRState::camInit) {
                VRState::smoothCamX = goalX;
                VRState::smoothCamY = goalY;
                VRState::camInit = true;
            }
            else {
                VRState::smoothCamX = goalX;
                VRState::smoothCamY += (goalY - VRState::smoothCamY) * std::min(1.0f, dt * 14.0f);
            }

            this->m_objectLayer->setScale(fpZoom);
            this->m_objectLayer->setPosition(ccp(VRState::smoothCamX, VRState::smoothCamY));
            this->m_objectLayer->setRotation(-this->m_player1->getRotation() * 0.25f);
        }
        else {
            VRState::camInit = false;
            if (this->m_player1 && !this->m_player1->isVisible()) {
                this->m_player1->setVisible(true);
            }
            if (this->m_objectLayer && this->m_objectLayer->getRotation() != 0.f) {
                this->m_objectLayer->setRotation(0.f);
            }
        }

        if (!VRState::isVRActive || !VRState::vrSystem) return;
        bool jump = false, pause = false;
        VRState::readControllers(jump, pause);

        if (!this->m_isPaused && this->m_player1) {
            if (jump && !VRState::jumpHeldPrev) {
                this->m_player1->pushButton(PlayerButton::Jump);
                VRState::triggerHaptics(900, 1);
            }
            else if (!jump && VRState::jumpHeldPrev) {
                this->m_player1->releaseButton(PlayerButton::Jump);
            }
        }
        else if (this->m_player1 && VRState::jumpHeldPrev) {
            this->m_player1->releaseButton(PlayerButton::Jump);
        }
        VRState::jumpHeldPrev = jump;

        if (pause && !VRState::pauseHeldPrev && !this->m_isPaused) {
            VRState::triggerHaptics(1500, 1);
            this->pauseGame(true);
        }
        VRState::pauseHeldPrev = pause;
    }

    void destroyPlayer(PlayerObject * player, GameObject * object) {
        PlayLayer::destroyPlayer(player, object);
        if (VRState::isVRActive && player == this->m_player1) {
            VRState::triggerHaptics(3800, 3);
        }
    }
};

class $modify(VRKeyDispatcher, CCKeyboardDispatcher) {
    bool dispatchKeyboardMSG(enumKeyCodes key, bool down, bool repeat, double timestamp) {
        if (down && !repeat) {
            if (key == KEY_F1) { toggleVRSettingsPopup(); return true; }
            if (key == KEY_F2 && VRState::isVRActive) { VRState::stopVR(true, "Emergency Exit (<cr>F2</c>): VR Mode disabled."); return true; }
            if (key == KEY_F3) { VRState::screenMode = (VRState::screenMode == VRState::ScreenMode::Stereo3D) ? VRState::ScreenMode::Cinema2D : VRState::ScreenMode::Stereo3D; VRState::saveSettings(); refreshVRSettingsPopup(); return true; }
            if (key == KEY_F4) { VRState::firstPersonMode = !VRState::firstPersonMode; VRState::saveSettings(); refreshVRSettingsPopup(); return true; }
            if (key == KEY_F7) { VRState::screenZoom = std::max(0.6f, VRState::screenZoom - 0.1f); VRState::saveSettings(); return true; }
            if (key == KEY_F8) { VRState::screenZoom = std::min(1.8f, VRState::screenZoom + 0.1f); VRState::saveSettings(); return true; }
            if (key == KEY_F9) { VRState::controller = (VRState::controller == VRState::ControllerType::Auto) ? VRState::ControllerType::Vive : (VRState::controller == VRState::ControllerType::Vive ? VRState::ControllerType::Quest : VRState::ControllerType::Auto); VRState::saveSettings(); refreshVRSettingsPopup(); return true; }
            if (key == KEY_F10) { VRState::needRecenter = true; return true; }
        }
        return CCKeyboardDispatcher::dispatchKeyboardMSG(key, down, repeat, timestamp);
    }
};

class VRMenuLayerPopup : public FLAlertLayer {
public:
    CCLabelBMFont* m_infoLbl = nullptr;

    bool init() {
        if (!FLAlertLayer::init(165)) return false;
        VRState::loadSettings();
        auto win = CCDirector::sharedDirector()->getWinSize();

        auto bg = cocos2d::extension::CCScale9Sprite::create("GJ_square01.png");
        bg->setContentSize(CCSizeMake(400.f, 265.f));
        bg->setPosition(ccp(win.width / 2.f, win.height / 2.f));
        m_mainLayer->addChild(bg);

        auto title = CCLabelBMFont::create("VR Mode Settings (F1)", "bigFont.fnt");
        title->setScale(0.58f);
        title->setPosition(ccp(win.width / 2.f, win.height / 2.f + 108.f));
        m_mainLayer->addChild(title);

        m_infoLbl = CCLabelBMFont::create("", "goldFont.fnt");
        m_infoLbl->setScale(0.45f);
        m_infoLbl->setPosition(ccp(win.width / 2.f, win.height / 2.f + 80.f));
        m_mainLayer->addChild(m_infoLbl);

        m_buttonMenu = CCMenu::create();
        m_buttonMenu->setPosition(ccp(win.width / 2.f, win.height / 2.f));
        m_mainLayer->addChild(m_buttonMenu);

        auto bVive = CCMenuItemSpriteExtra::create(ButtonSprite::create("HTC Vive", "goldFont.fnt", "GJ_button_01.png", 0.7f), this, menu_selector(VRMenuLayerPopup::onVive));
        bVive->setPosition(ccp(-115.f, 35.f));
        m_buttonMenu->addChild(bVive);

        auto bQuest = CCMenuItemSpriteExtra::create(ButtonSprite::create("Meta Quest", "goldFont.fnt", "GJ_button_01.png", 0.7f), this, menu_selector(VRMenuLayerPopup::onQuest));
        bQuest->setPosition(ccp(0.f, 35.f));
        m_buttonMenu->addChild(bQuest);

        auto bAuto = CCMenuItemSpriteExtra::create(ButtonSprite::create("Auto Ctrl", "goldFont.fnt", "GJ_button_04.png", 0.7f), this, menu_selector(VRMenuLayerPopup::onAuto));
        bAuto->setPosition(ccp(115.f, 35.f));
        m_buttonMenu->addChild(bAuto);

        auto b2D = CCMenuItemSpriteExtra::create(ButtonSprite::create("2D Cinema", "goldFont.fnt", "GJ_button_01.png", 0.7f), this, menu_selector(VRMenuLayerPopup::on2D));
        b2D->setPosition(ccp(-115.f, -15.f));
        m_buttonMenu->addChild(b2D);

        auto b3D = CCMenuItemSpriteExtra::create(ButtonSprite::create("3D VR", "goldFont.fnt", "GJ_button_01.png", 0.7f), this, menu_selector(VRMenuLayerPopup::on3D));
        b3D->setPosition(ccp(0.f, -15.f));
        m_buttonMenu->addChild(b3D);

        auto bFP = CCMenuItemSpriteExtra::create(ButtonSprite::create("1st-Person", "goldFont.fnt", "GJ_button_04.png", 0.7f), this, menu_selector(VRMenuLayerPopup::onFP));
        bFP->setPosition(ccp(115.f, -15.f));
        m_buttonMenu->addChild(bFP);

        auto hint = CCLabelBMFont::create("F1 Menu | F2 Off | F3 2D/3D | F4 1st-Person | F7/F8 Zoom | F9 Ctrl | F10 Center", "chatFont.fnt");
        hint->setScale(0.55f);
        hint->setPosition(ccp(0.f, -55.f));
        m_buttonMenu->addChild(hint);

        auto bCenter = CCMenuItemSpriteExtra::create(ButtonSprite::create("Center (F10)", "goldFont.fnt", "GJ_button_04.png", 0.65f), this, menu_selector(VRMenuLayerPopup::onCenter));
        bCenter->setPosition(ccp(-95.f, -94.f));
        m_buttonMenu->addChild(bCenter);

        auto bToggle = CCMenuItemSpriteExtra::create(ButtonSprite::create("Start/Stop VR", "goldFont.fnt", "GJ_button_01.png", 0.65f), this, menu_selector(VRMenuLayerPopup::onToggle));
        bToggle->setPosition(ccp(35.f, -94.f));
        m_buttonMenu->addChild(bToggle);

        auto bOk = CCMenuItemSpriteExtra::create(ButtonSprite::create("OK", "goldFont.fnt", "GJ_button_01.png", 0.65f), this, menu_selector(VRMenuLayerPopup::onClose));
        bOk->setPosition(ccp(145.f, -94.f));
        m_buttonMenu->addChild(bOk);

        refreshUI();
        return true;
    }

    void refreshUI() {
        if (!m_infoLbl) return;
        std::string c = (VRState::controller == VRState::ControllerType::Vive) ? "Vive" : (VRState::controller == VRState::ControllerType::Quest ? "Quest" : "Auto");
        std::string m = (VRState::screenMode == VRState::ScreenMode::Stereo3D) ? "3D VR" : "2D Cinema";
        std::string fp = VRState::firstPersonMode ? "ON" : "OFF";
        std::string vr = VRState::isVRActive ? "ON" : "OFF";
        std::string full = std::string("VR: ") + vr + " | Ctrl: " + c + " | Mode: " + m + " | 1st-Person: " + fp;
        m_infoLbl->setString(full.c_str());
    }

    void onVive(CCObject*) { VRState::controller = VRState::ControllerType::Vive; VRState::saveSettings(); refreshUI(); }
    void onQuest(CCObject*) { VRState::controller = VRState::ControllerType::Quest; VRState::saveSettings(); refreshUI(); }
    void onAuto(CCObject*) { VRState::controller = VRState::ControllerType::Auto; VRState::saveSettings(); refreshUI(); }
    void on2D(CCObject*) { VRState::screenMode = VRState::ScreenMode::Cinema2D; VRState::saveSettings(); refreshUI(); }
    void on3D(CCObject*) { VRState::screenMode = VRState::ScreenMode::Stereo3D; VRState::saveSettings(); refreshUI(); }
    void onFP(CCObject*) { VRState::firstPersonMode = !VRState::firstPersonMode; VRState::saveSettings(); refreshUI(); }
    void onCenter(CCObject*) { VRState::needRecenter = true; }
    void onToggle(CCObject*) {
        if (VRState::isVRActive) VRState::stopVR(false, "");
        else VRState::tryStartVR(true);
        refreshUI();
    }
    void onClose(CCObject*) { this->keyBackClicked(); }

    static VRMenuLayerPopup* create() {
        auto p = new VRMenuLayerPopup();
        if (p && p->init()) {
            p->setTag(774411);
            p->autorelease();
            return p;
        }
        delete p;

} 
};
 
void toggleVRSettingsPopup() { auto s = CCDirector::sharedDirector()->getRunningScene(); if (!s) return; if (auto e = typeinfo_cast<VRMenuLayerPopup*>(s->getChildByTag(774411))) { e->keyBackClicked(); return; } if (auto p = VRMenuLayerPopup::create()) p->show(); } 
void refreshVRSettingsPopup() { auto s = CCDirector::sharedDirector()->getRunningScene(); if (!s) return; if (auto e = typeinfo_cast<VRMenuLayerPopup*>(s->getChildByTag(774411))) e->refreshUI(); }
