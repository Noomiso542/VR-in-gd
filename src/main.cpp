#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/CCKeyboardDispatcher.hpp>
#include <Geode/modify/CCDirector.hpp>
#include "VRManager.hpp"
#include <algorithm>

using namespace geode::prelude;

class VRMenu : public geode::Popup {
protected:
    CCLabelBMFont* m_infoLbl = nullptr;
    static inline VRMenu* s_open = nullptr;

    bool init() override {
        if (!Popup::init(380.0f, 220.0f)) return false;
        s_open = this;

        this->setTitle("VR Mode Settings (F1)");

        auto mid = m_mainLayer->getContentSize() / 2.f;

        m_infoLbl = CCLabelBMFont::create("", "goldFont.fnt");
        m_infoLbl->setScale(0.48f);
        m_infoLbl->setPosition({ mid.width, mid.height + 54.f });
        m_mainLayer->addChild(m_infoLbl);

        auto addBtn = [&](const char* text, const char* bg, float scale, CCPoint pos, SEL_MenuHandler cb) {
            auto spr = ButtonSprite::create(text, "goldFont.fnt", bg, scale);
            auto btn = CCMenuItemSpriteExtra::create(spr, this, cb);
            btn->setPosition(pos);
            m_buttonMenu->addChild(btn);
            };

        addBtn("HTC Vive", "GJ_button_01.png", 0.7f, { mid.width - 110.f, mid.height + 8.f }, menu_selector(VRMenu::onVive));
        addBtn("Meta Quest", "GJ_button_01.png", 0.7f, { mid.width, mid.height + 8.f }, menu_selector(VRMenu::onQuest));
        addBtn("Auto Ctrl", "GJ_button_04.png", 0.7f, { mid.width + 110.f, mid.height + 8.f }, menu_selector(VRMenu::onAuto));

        auto hint = CCLabelBMFont::create("F1 Menu | F2 Off | F7/F8 Zoom | F9 Controller | F10 Center", "chatFont.fnt");
        hint->setScale(0.58f);
        hint->setPosition({ mid.width, mid.height - 32.f });
        m_mainLayer->addChild(hint);

        addBtn("Center (F10)", "GJ_button_04.png", 0.65f, { mid.width - 90.f, mid.height - 70.f }, menu_selector(VRMenu::onCenter));
        addBtn("Start/Stop VR", "GJ_button_01.png", 0.65f, { mid.width + 35.f, mid.height - 70.f }, menu_selector(VRMenu::onToggle));
        addBtn("OK", "GJ_button_01.png", 0.65f, { mid.width + 140.f, mid.height - 70.f }, menu_selector(VRMenu::onOk));

        refresh();
        return true;
    }

    void onExit() override {
        if (s_open == this) s_open = nullptr;
        Popup::onExit();
    }

    void onVive(CCObject*) { VRManager::get().setController(VRController::Vive); refresh(); }
    void onQuest(CCObject*) { VRManager::get().setController(VRController::Quest); refresh(); }
    void onAuto(CCObject*) { VRManager::get().setController(VRController::Auto); refresh(); }
    void onCenter(CCObject*) { VRManager::get().recenter(); }
    void onToggle(CCObject*) {
        auto& vr = VRManager::get();
        if (vr.isRunning()) vr.stop();
        else vr.start(true);
        refresh();
    }
    void onOk(CCObject*) { this->onClose(nullptr); }

public:
    void refresh() {
        if (!m_infoLbl) return;
        auto& vr = VRManager::get();
        const char* c = "Auto";
        if (vr.getController() == VRController::Vive) c = "Vive";
        else if (vr.getController() == VRController::Quest) c = "Quest";

        auto text = fmt::format(
            "VR Status: {}  |  Controller: {}",
            vr.isRunning() ? "ON" : "OFF",
            c
        );
        m_infoLbl->setString(text.c_str());
    }

    static void toggle() {
        if (s_open) {
            s_open->onClose(nullptr);
            return;
        }
        auto p = new VRMenu();
        if (p && p->init()) {
            p->autorelease();
            p->show();
        }
        else {
            CC_SAFE_DELETE(p);
        }
    }

    static void refreshOpen() {
        if (s_open) s_open->refresh();
    }
};
class $modify(VRDirectorHook, CCDirector) {
    void drawScene() {
        CCDirector::drawScene();
        if (VRManager::get().isRunning()) {
            VRManager::get().submitFrame();
        }
    }
};

class $modify(VRMenuHook, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;

        if (auto bar = this->getChildByID("bottom-menu")) {
            auto spr = CCSprite::create("GJ_button_01.png");
            spr->setScale(0.85f);

            auto lbl = CCLabelBMFont::create("VR", "bigFont.fnt");
            lbl->setScale(0.55f);
            lbl->setPosition(spr->getContentSize() / 2.f + CCPoint{ 0.f, 2.f });
            spr->addChild(lbl);

            auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(VRMenuHook::openVR));
            btn->setID("vr-settings-btn"_spr);
            bar->addChild(btn);
            bar->updateLayout();
        }
        return true;
    }

    void openVR(CCObject*) {
        VRManager::get().start(false);
        VRMenu::toggle();
    }
};

class $modify(VRPlayHook, PlayLayer) {
    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);

        auto& vr = VRManager::get();
        if (!vr.isRunning() || !m_player1) return;

        bool jump = false, pause = false;
        vr.readInput(jump, pause);

        if (!m_isPaused) {
            if (jump && !vr.m_prevJump) {
                m_player1->pushButton(PlayerButton::Jump);
                vr.vibrate(900, 1);
            }
            else if (!jump && vr.m_prevJump) {
                m_player1->releaseButton(PlayerButton::Jump);
            }
        }
        else if (vr.m_prevJump) {
            m_player1->releaseButton(PlayerButton::Jump);
        }
        vr.m_prevJump = jump;

        if (pause && !vr.m_prevPause && !m_isPaused) {
            vr.vibrate(1500, 1);
            this->pauseGame(true);
        }
        vr.m_prevPause = pause;
    }

    void destroyPlayer(PlayerObject * player, GameObject * object) {
        PlayLayer::destroyPlayer(player, object);
        if (VRManager::get().isRunning() && player == m_player1) {
            VRManager::get().vibrate(3500, 3);
        }
    }
};

class $modify(VRKeys, CCKeyboardDispatcher) {
    bool dispatchKeyboardMSG(enumKeyCodes key, bool down, bool repeat, double timestamp) {
        if (!down || repeat) {
            return CCKeyboardDispatcher::dispatchKeyboardMSG(key, down, repeat, timestamp);
        }

        auto& vr = VRManager::get();
        if (key == KEY_F1) { VRMenu::toggle(); return true; }
        if (key == KEY_F2 && vr.isRunning()) {
            vr.stop();
            Notification::create("VR mode disabled", NotificationIcon::Info)->show();
            return true;
        }
        if (key == KEY_F7) {
            double z = std::max(0.6, Mod::get()->getSettingValue<double>("screen-zoom") - 0.1);
            Mod::get()->setSettingValue<double>("screen-zoom", z);
            return true;
        }
        if (key == KEY_F8) {
            double z = std::min(1.8, Mod::get()->getSettingValue<double>("screen-zoom") + 0.1);
            Mod::get()->setSettingValue<double>("screen-zoom", z);
            return true;
        }
        if (key == KEY_F9) { vr.cycleController(); VRMenu::refreshOpen(); return true; }
        if (key == KEY_F10) { vr.recenter(); return true; }

        return CCKeyboardDispatcher::dispatchKeyboardMSG(key, down, repeat, timestamp);
    }
};
