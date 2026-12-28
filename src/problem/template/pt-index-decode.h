//------------------------Description------------------------
// 模板可选的零基索引解码。先检查原始值的范围，再按模板约定转换，不修复变量。

// SPDX-License-Identifier: BSD-3-Clause

#pragma once
#include <cmath>

namespace EvoFlow::pt_detail
{
    enum class IndexDecodeMode { Truncate, Nearest, Exact };

    [[nodiscard]] inline bool indexInRange(double value, int count) noexcept
    {
        return count > 0 && std::isfinite(value) && value >= 0.0 && value <= double(count - 1);
    }

    template<IndexDecodeMode Mode>
    [[nodiscard]] inline bool tryDecodeIndex(double value, int count, int& index) noexcept
    {
        if (!indexInRange(value, count)) return false;
        // count 本身是 int；在 [0, count-1] 内加 0.5 再截断也不会越界。
        int id = static_cast<int>(value + (Mode == IndexDecodeMode::Nearest ? 0.5 : 0.0));
        if constexpr (Mode == IndexDecodeMode::Exact)
            if (value != id) return false;
        index = id;
        return true;
    }
}
