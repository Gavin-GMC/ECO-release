//------------------------Description------------------------
// 逐维修复：边界、随机、贪心、模映射或不修复。可行域为空时按失败策略返回。

// SPDX-License-Identifier: BSD-3-Clause

#pragma once
#include <cmath>
#include "solution.h"
#include "evoflow-assert.h"
#include "problem-handle.h"
#include "parameter-template.h"
#include "registry.h"

namespace EvoFlow
{
    enum class RepairFailureMode { KeepOriginal = 0, Empty = 1 };

    struct RepairResult
    {
        double value;
        bool repaired;  // 非空域上执行过算法,不保证结果满足所有约束
    };

    class SolutionRepaireman
    {
        RepairFailureMode _failure;
        bool _enabled;
        bool _emptyFromBoundary = false;

        friend class OffspringGenerator;
        friend class BoundaryRepair;

        // 生成器已知本段的计数范围。只有离散边界查询能同时证明是否存在格点。
        RepairResult tryRepairAt(const Solution& solution, int d, ProblemHandle* handle, bool countFits)
        {
            if (!_enabled) return {solution.result[d], false};
            if (_emptyFromBoundary && countFits)
            {
                const double edge = repair(solution, d, handle);
                if (!is_empty(edge)) return {edge, true};
            }
            else if (handle->getChoiceNumber(d) != 0)
                return {repair(solution, d, handle), true};
            return {_failure == RepairFailureMode::Empty ? EMPTYVALUE : solution.result[d], false};
        }
    public:
        explicit SolutionRepaireman(RepairFailureMode failure = RepairFailureMode::KeepOriginal,
                                    bool enabled = true) : _failure(failure), _enabled(enabled) {}

        static ParameterTemplate getParameterTemplate()
        {
            return ParameterTemplate{ { {"failure_mode", ParamKind::Enum, 0, 1, false, 0, 0} } };
        }

        RepairResult tryRepair(const Solution& solution, int d, ProblemHandle* handle)
        {
            return tryRepairAt(solution, d, handle, false);
        }

        virtual ~SolutionRepaireman() {}

        virtual double repair(const Solution& solution, int demensionId, ProblemHandle* problem_handle) = 0;
    };

    // 边界修复:小于左界拉到左界,否则拉到右界
    class BoundaryRepair final : public SolutionRepaireman
    {
    public:
        BoundaryRepair() : BoundaryRepair(RepairFailureMode::KeepOriginal) {}
        explicit BoundaryRepair(RepairFailureMode mode, bool enabled = true)
            : SolutionRepaireman(mode, enabled) { _emptyFromBoundary = true; }

        double repair(const Solution& solution, int demensionId, ProblemHandle* problem_handle) override
        {
            const double v = solution.result[demensionId];
            if (v > problem_handle->getVariableUpbound(demensionId) || is_empty(v))
                return problem_handle->getBoundaryChoice(demensionId, false);
            const double left = problem_handle->getBoundaryChoice(demensionId);
            if (is_empty(left) || v < left) return left;
            return problem_handle->getBoundaryChoice(demensionId, false);
        }
        static void preAssert(AssertList& list, double* paras) {}
        static void postAssert(AssertList& list, double* paras) {}
    };

    // 随机修复:取可行域内随机值
    class RandomValueRepair final : public SolutionRepaireman
    {
    public:
        using SolutionRepaireman::SolutionRepaireman;
        double repair(const Solution& solution, int demensionId, ProblemHandle* problem_handle) override
        {
            return problem_handle->getRandomChoiceInspace(demensionId);
        }
        static void preAssert(AssertList& list, double* paras) {}
        static void postAssert(AssertList& list, double* paras) {}
    };

    // 贪心修复:取优先级最高的可行值
    class GreedyRepair final : public SolutionRepaireman
    {
    public:
        using SolutionRepaireman::SolutionRepaireman;
        double repair(const Solution& solution, int demensionId, ProblemHandle* problem_handle) override
        {
            return problem_handle->getPrioriChoice(demensionId);
        }
        static void preAssert(AssertList& list, double* paras) {}
        static void postAssert(AssertList& list, double* paras) {}
    };

    // 模运算映射修复:越界值绕回域内散布位置 x = L + |x| mod (U-L)(FWA 原文,避免夹边界导致边界堆积)
    class ModularRepair final : public SolutionRepaireman
    {
    public:
        using SolutionRepaireman::SolutionRepaireman;
        double repair(const Solution& solution, int demensionId, ProblemHandle* problem_handle) override
        {
            if (!std::isfinite(solution.result[demensionId]))
                return problem_handle->getRandomChoiceInspace(demensionId);
            double L = problem_handle->getVariableLowbound(demensionId);
            double U = problem_handle->getVariableUpbound(demensionId);
            double range = U - L;
            if (range <= 0.0) return L;
            return L + std::fmod(std::fabs(solution.result[demensionId]), range);
        }
        static void preAssert(AssertList& list, double* paras) {}
        static void postAssert(AssertList& list, double* paras) {}
    };

    // 不修复:返回原值
    class NoRepair final : public SolutionRepaireman
    {
    public:
        NoRepair() : SolutionRepaireman(RepairFailureMode::KeepOriginal, false) {}
        static ParameterTemplate getParameterTemplate() { return ParameterTemplate{}; }
        double repair(const Solution& solution, int demensionId, ProblemHandle* problem_handle) override
        {
            return solution.result[demensionId];
        }
        static void preAssert(AssertList& list, double* paras) {}
        static void postAssert(AssertList& list, double* paras) {}
    };

    // 自注册进 Registry<SolutionRepaireman>(T_Repair),取代原 RepaireFactory 的 F_boundary/F_random/F_greedy/F_no 分派。
    template<class Repair>
    inline SolutionRepaireman* makeRepair(const double* p)
    {
        return new Repair(p && p[0] == 1.0 ? RepairFailureMode::Empty : RepairFailureMode::KeepOriginal);
    }
    inline Registry<SolutionRepaireman>::Entry boundaryRepairEntry()
    {
        return { "Boundary", ModuleType::T_Repair, BoundaryRepair::getParameterTemplate(), sizeof(BoundaryRepair),
            makeRepair<BoundaryRepair>,
            [](AssertList&, const double*) {}, [](AssertList&, const double*) {} };
    }
    inline Registry<SolutionRepaireman>::Entry randomRepairEntry()
    {
        return { "Random", ModuleType::T_Repair, RandomValueRepair::getParameterTemplate(), sizeof(RandomValueRepair),
            makeRepair<RandomValueRepair>,
            [](AssertList&, const double*) {}, [](AssertList&, const double*) {} };
    }
    inline Registry<SolutionRepaireman>::Entry greedyRepairEntry()
    {
        return { "Greedy", ModuleType::T_Repair, GreedyRepair::getParameterTemplate(), sizeof(GreedyRepair),
            makeRepair<GreedyRepair>,
            [](AssertList&, const double*) {}, [](AssertList&, const double*) {} };
    }
    inline Registry<SolutionRepaireman>::Entry noRepairEntry()
    {
        return { "No", ModuleType::T_Repair, ParameterTemplate{}, sizeof(NoRepair),
            [](const double*) -> SolutionRepaireman* { return new NoRepair(); },
            [](AssertList&, const double*) {}, [](AssertList&, const double*) {} };
    }
    inline Registry<SolutionRepaireman>::Entry modularRepairEntry()
    {
        return { "Modular", ModuleType::T_Repair, ModularRepair::getParameterTemplate(), sizeof(ModularRepair),
            makeRepair<ModularRepair>,
            [](AssertList&, const double*) {}, [](AssertList&, const double*) {} };
    }
    EVOFLOW_REGISTER(rep_boundary, SolutionRepaireman, boundaryRepairEntry());
    EVOFLOW_REGISTER(rep_modular,  SolutionRepaireman, modularRepairEntry());
    EVOFLOW_REGISTER(rep_random,   SolutionRepaireman, randomRepairEntry());
    EVOFLOW_REGISTER(rep_greedy,   SolutionRepaireman, greedyRepairEntry());
    EVOFLOW_REGISTER(rep_no,       SolutionRepaireman, noRepairEntry());
}
