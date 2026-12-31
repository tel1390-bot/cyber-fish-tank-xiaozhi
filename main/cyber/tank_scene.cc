#include "cyber/tank_scene.h"

#include <esp_heap_caps.h>

// 热带鱼缸渲染代码移植自 cyber-tank-main/03_cybertank（header-only，命名空间 tide）
#include "tide/Render.h"
#include "tide/FishSmooth.h"

namespace tank {

void Start(uint32_t seed) {
    if (!tide::light) {
        tide::light = static_cast<uint8_t*>(heap_caps_malloc(
            kFrameWidth * kFrameHeight, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!tide::light) {
            tide::light = static_cast<uint8_t*>(
                heap_caps_malloc(kFrameWidth * kFrameHeight, MALLOC_CAP_8BIT));
        }
    }
    if (tide::light) tide::erase();
    tide::startTank(static_cast<int>(seed & 0xFFFFu));
}

void Step(float dt_sec) {
    tide::stepTank(dt_sec);
}

void Compose(uint16_t* frame, float cycle_pos) {
    tide::render(2, cycle_pos);
    for (int i = 0; i < kFrameWidth * kFrameHeight; ++i) {
        frame[i] = tide::colors[tide::light[i]];
    }
    tide::drawSmoothFish(frame);
    tide::drawFrontAnemones(frame, cycle_pos);
    tide::drawFood(frame);
}

int Feed(void) {
    return tide::feedFood();
}

}  // namespace tank
