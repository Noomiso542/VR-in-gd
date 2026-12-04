#pragma once

#include <Geode/Geode.hpp>
#include <openvr.h>
#include <GL/gl.h>

enum class VRController {
    Auto = 0,
    Vive = 1,
    Quest = 2
};

class VRManager {
public:
    static VRManager& get();

    bool start(bool force);
    void stop();
    bool isRunning() const { return m_running && m_vr != nullptr; }

    void submitFrame();
    void readInput(bool& jump, bool& pause);
    void vibrate(unsigned short duration, int pulses = 1);
    void recenter() { m_recenter = true; }

    VRController getController() const;
    void setController(VRController ctrl);
    void cycleController();

    float getYaw() const { return m_yaw; }
    float getPitch() const { return m_pitch; }

    bool m_prevJump = false;
    bool m_prevPause = false;

private:
    VRManager() = default;
    bool loadDll();
    void freeTexture();

    vr::IVRSystem* m_vr = nullptr;
    bool m_running = false;
    bool m_dllReady = false;

    GLuint m_tex = 0;
    int m_texW = 0;
    int m_texH = 0;

    float m_yaw = 0.f;
    float m_pitch = 0.f;
    float m_zeroYaw = 0.f;
    float m_zeroPitch = 0.f;
    bool m_recenter = true;
};
