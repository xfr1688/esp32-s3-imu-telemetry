#include "key_manager.h"

#include "app_config.h"
#include "fault_manager.h"
#include "led_manager.h"
#include "log_hub.h"

namespace {
struct KeyItem {
    KeyAction action;
    uint32_t duration;
};

QueueHandle_t g_keyQueue = nullptr;
uint32_t g_lastPoll = 0;
uint32_t g_pressStart = 0;

uint32_t g_releaseDuration = 0;
bool g_stablePressed = false;
bool g_rawPressed = false;
uint8_t g_sameCount = 0;
bool g_longAnnounced = false;
bool g_waitingDouble = false;
uint32_t g_doubleWindowStart = 0;
bool g_ultraTriggered = false;
bool g_stuck = false;
uint32_t g_count = 0;

void pushAction(KeyAction action, uint32_t duration) {
    if (g_keyQueue == nullptr) return;
    KeyItem item{action, duration};
    if (xQueueSend(g_keyQueue, &item, 0) == pdTRUE) {
        g_count++;
    }
}
}  // namespace

void keyBegin() {
    pinMode(PIN_BOOT, INPUT_PULLUP);
    g_keyQueue = xQueueCreate(KEY_QUEUE_DEPTH, sizeof(KeyItem));
    g_lastPoll = millis();
}

void keyPoll() {
    uint32_t now = millis();
    if ((now - g_lastPoll) < KEY_PERIOD_MS) return;
    g_lastPoll = now;

    bool raw = (digitalRead(PIN_BOOT) == LOW);
    if (raw == g_rawPressed) {
        if (g_sameCount < 255) g_sameCount++;
    } else {
        g_rawPressed = raw;
        g_sameCount = 0;
    }

    if (g_sameCount >= 3) {
        if (raw && !g_stablePressed) {
            g_stablePressed = true;
            g_pressStart = now;
            g_longAnnounced = false;
            g_ultraTriggered = false;
            if (g_waitingDouble && (now - g_doubleWindowStart) <= 400) {
                // 第二次按下：双击窗口命中，等待释放后提交
            }
        } else if (!raw && g_stablePressed) {
            g_stablePressed = false;
            uint32_t dur = now - g_pressStart;

            g_releaseDuration = dur;

            if (g_stuck) {
                g_stuck = false;
            } else if (dur >= 50 && dur < 3000) {
                if (g_waitingDouble && (now - g_doubleWindowStart) <= 400) {
                    g_waitingDouble = false;
                    pushAction(KeyAction::Double, dur);
                } else {
                    g_waitingDouble = true;
                    g_doubleWindowStart = now;
                }
            } else if (dur >= 3000 && dur < 8000) {
                pushAction(KeyAction::Long, dur);
            }
        }
    }

    if (g_stablePressed && !g_stuck) {
        uint32_t held = now - g_pressStart;
        if (held >= 3000 && held < 8000 && !g_longAnnounced) {
            g_longAnnounced = true;
            LOG_I("KEY", "长按已识别");
        }
        if (held >= 8000 && !g_ultraTriggered) {
            g_ultraTriggered = true;
            g_longAnnounced = true;
            ledFlashUltraConfirm();
            pushAction(KeyAction::UltraLong, held);
        }
        if (held >= 15000) {
            faultRaise(FaultCode::KeyStuck, FaultLevel::Warning, "key stuck");
            g_stuck = true;
        }
    }

    if (g_waitingDouble && (now - g_doubleWindowStart) > 400) {
        g_waitingDouble = false;
        pushAction(KeyAction::Short, g_releaseDuration);
    }
}

bool keyTakeAction(KeyAction& action, uint32_t& durationMs) {
    if (g_keyQueue == nullptr) return false;
    KeyItem item;
    if (xQueueReceive(g_keyQueue, &item, 0) != pdTRUE) return false;
    action = item.action;
    durationMs = item.duration;
    return true;
}

uint32_t keyCount() {
    return g_count;
}