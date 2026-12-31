#pragma once

#include <cstdint>

namespace tank {

constexpr int kFrameWidth = 240;
constexpr int kFrameHeight = 240;

// 从 cyber-tank-main 03_cybertank 移植的热带鱼缸场景（3 条小丑鱼 + 2 只水母 + 海葵/水草/气泡）
void Start(uint32_t seed);
void Step(float dt_sec);
// 合成一帧 240x240 RGB565 画面（数字字节序）
void Compose(uint16_t* frame, float cycle_pos);
// 投喂鱼食，返回本次新增的鱼食颗粒数（最多 5）
int Feed(void);

}  // namespace tank
