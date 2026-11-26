//------------------------Description------------------------
// 个体汇总头：引入 Individual 基类及可组合的状态特性。

// SPDX-License-Identifier: BSD-3-Clause

#pragma once
#include "individual.h"            // 基类 + 特性袋 + Registry<Feature> 基础特性(vector/scalar/solution/pbest)
#include "feature-setvelocity.h"   // setvelocity 特性(集合式 PSO;包裹 SetVelocity)
#include "feature-two-opt-memory.h"
