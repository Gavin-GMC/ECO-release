//------------------------Description------------------------
// 子代生成器 OffspringGenerator:亲代个体依学习图(topology 产出)+ 学习策略生成子代。4 种生成框架。

// SPDX-License-Identifier: BSD-3-Clause

#pragma once
#include <algorithm>
#include <queue>
#include <limits>
#include <cstring>
#include "solution.h"
#include "individual-array.h"
#include "learning-topology.h"
#include "learning-graph.h"
#include "learning-strategy.h"
#include "problem-handle.h"
#include "best-archive.h"
#include "terminator.h"
#include "solution-repairman.h"
#include "registry.h"

namespace EvoFlow
{
    class OffspringGenerator
    {
    protected:
        bool _inplace;
        ProblemHandle* _problem;

        // 解码器只含决策段(不含常量)。每次进入新段时才读取注记并计算不变量。
        struct DecisionCursor
        {
            const SolutionDecoder* decoder;
            int next = 0, end = 0;
            double low, high;
            DecisionGrid domain;
            bool grid, countFits;

            void advance(int d)
            {
                do
                {
                    const auto& note = decoder->getNote(next++);
                    end += note._length;
                    low = note._lowbound;
                    high = note._upbound;
                    grid = viewModeOf(note._type) == ViewMode::grid;
                    if (!grid)
                    {
                        // 把有限性检查折叠进连续段上下界；无穷端点也不能放行无穷决策。
                        low = std::max(low, std::numeric_limits<double>::lowest());
                        high = std::min(high, std::numeric_limits<double>::max());
                        countFits = false;
                        continue;
                    }
                    domain = DecisionGrid(low, high, note._accuracy);
                    // 给格点端点容差预留余量，不能保证 count() 不溢出时沿用原查询。
                    countFits = note._accuracy > 0 &&
                        (high - low) / note._accuracy < double(std::numeric_limits<int>::max() - 1);
                } while (d >= end);
            }

            bool interpret(double raw, double& actual) const {
                if (grid) return domain.project(raw, actual);
                actual = raw;
                return raw >= low && raw <= high;
            }
        };

        static void finishDecision(Solution& solution, int d, const DecisionCursor& segment,
                                   ProblemHandle* handle, SolutionRepaireman* repairman)
        {
            double actual;
            if (segment.interpret(solution.result[d], actual) && handle->checkInterpretedChoice(d, actual))
                return handle->commitInterpretedChoice(d, actual);
            repairDecision(solution, d, segment, handle, repairman);
        }

        static void repairDecision(Solution& solution, int d, const DecisionCursor& segment,
                                   ProblemHandle* handle, SolutionRepaireman* repairman)
        {
            double& v = solution.result[d];
            const auto result = repairman->tryRepairAt(solution, d, handle, segment.countFits);
            v = result.value;
            // 只校验写回值，不能把未落在格点上的修复结果重新吸附。
            double actual;
            if (!result.repaired || !segment.interpret(v, actual) || actual != v) return;
            if (handle->checkInterpretedChoice(d, actual)) handle->commitInterpretedChoice(d, actual);
        }

        // 非零端点图以首端点 nullptr 表示“本行不学习、直接透传”。
        // 零端点图（如 Isolate）没有可解引用的 learning_objects[0]，必须先按数量短路。
        static bool shouldPassThrough(LearningGraph* graph, Solution** learning_objects) noexcept
        {
            return graph->getEndSize() != 0 && learning_objects[0] == nullptr;
        }

    public:
        OffspringGenerator(bool inplace) : _inplace(inplace), _problem(nullptr) {}

        virtual ~OffspringGenerator() {}

        virtual void setProblem(ProblemHandle* problem_handle) { _problem = problem_handle; }

        // 子代生成(队列/编排由 的 RunGenerate 包装传入)
        virtual void generate(Terminator* terminator_pointer, SolutionRepaireman*& repairman, LearningTopology*& ltopology, LearningStrategy*& lstrategy,
            IndividualArray* offspring_ptr, IndividualArray** parent, BestArchive** archive, int subswarm_number,
            std::queue<LearningStrategy*>& after_fes, std::queue<LearningStrategy*>& after_upd, LearningGraph*& last_graph) = 0;
    };

    // 整体生成 + 约束修复
    class GeneratorWithGenerationFramework final : public OffspringGenerator
    {
    public:
        GeneratorWithGenerationFramework(bool inplace = false) : OffspringGenerator(inplace) {}
        ~GeneratorWithGenerationFramework() {}

        void generate(Terminator* terminator_pointer, SolutionRepaireman*& repairman, LearningTopology*& ltopology, LearningStrategy*& lstrategy,
            IndividualArray* offspring_ptr, IndividualArray** parent, BestArchive** archive, int subswarm_number,
            std::queue<LearningStrategy*>& after_fes, std::queue<LearningStrategy*>& after_upd, LearningGraph*& last_graph) override
        {
            IndividualArray& offspring = *offspring_ptr;

            Individual* individual;
            Solution** learning_objects;
            LearningGraph* graph = ltopology->getTopology(parent, archive, subswarm_number, offspring_ptr, last_graph);

            int offspring_size = offspring.getSize();
            size_t graph_size = graph->getSize();
            if (!_inplace)
                offspring.extend(int(graph_size));

            lstrategy->preparation_s(*(parent[0]), terminator_pointer);

            const auto decoder = _problem->getSolutionDecoder();
            int solution_size = offspring[0].getSolutionSize();
            Individual* child;

            for (int i = 0; i < (int)graph_size; i++)
            {
                individual = graph->getStartPoint(i);
                learning_objects = graph->getEndPoint(i);

                if (_inplace)
                {
                    if (individual->has_evaluted) continue;   // 已评估,不支持继续操作
                    else child = individual;
                }
                else
                {
                    child = &offspring[i + offspring_size];
                }

                if (shouldPassThrough(graph, learning_objects)) // 不学习,直接进入子代
                {
                    child->copy(*individual);
                    child->has_evaluted = true;
                    continue;
                }
                child->has_evaluted = false;
                if (child != individual) child->inheritFeaturesFrom(*individual);   // 继承 pbest 等记忆特性(父→子)

                lstrategy->preparation_i(individual, learning_objects, child); // 个体准备(部分策略会改内部变量内存)
                _problem->beginConstruction(child->solution.result);
                _problem->constrainReset();

                lstrategy->getNewIndividual(child, individual, learning_objects, _problem);

                _problem->clearStagedChoices();
                DecisionCursor cursor{decoder.get()};
                for (int d = 0; d < solution_size; d++)
                {
                    if (d >= cursor.end) cursor.advance(d);
                    finishDecision(child->solution, d, cursor, _problem, repairman);
                }
            }

            after_fes.push(lstrategy);
            after_upd.push(lstrategy);
            delete last_graph;
            last_graph = graph;
        }
    };

    // 整体生成,无约束修复
    class GeneratorWithNoCheckGeneration final : public OffspringGenerator
    {
    public:
        GeneratorWithNoCheckGeneration(bool inplace = false) : OffspringGenerator(inplace) {}
        ~GeneratorWithNoCheckGeneration() {}

        void generate(Terminator* terminator_pointer, SolutionRepaireman*& repairman, LearningTopology*& ltopology, LearningStrategy*& lstrategy,
            IndividualArray* offspring_ptr, IndividualArray** parent, BestArchive** archive, int subswarm_number,
            std::queue<LearningStrategy*>& after_fes, std::queue<LearningStrategy*>& after_upd, LearningGraph*& last_graph) override
        {
            IndividualArray& offspring = *offspring_ptr;

            Individual* individual;
            Solution** learning_objects;
            LearningGraph* graph = ltopology->getTopology(parent, archive, subswarm_number, offspring_ptr, last_graph);

            int offspring_size = offspring.getSize();
            size_t graph_size = graph->getSize();
            if (!_inplace)
                offspring.extend(int(graph_size));

            lstrategy->preparation_s(*(parent[0]), terminator_pointer);

            for (int i = 0; i < (int)graph_size; i++)
            {
                individual = graph->getStartPoint(i);
                learning_objects = graph->getEndPoint(i);
                Individual* child;

                if (_inplace)
                {
                    if (individual->has_evaluted) continue;
                    else child = individual;
                }
                else
                {
                    child = &offspring[i + offspring_size];
                }

                if (shouldPassThrough(graph, learning_objects))
                {
                    child->copy(*individual);
                    child->has_evaluted = true;
                    continue;
                }
                child->has_evaluted = false;
                if (child != individual) child->inheritFeaturesFrom(*individual);   // 继承 pbest 等记忆特性(父→子)

                lstrategy->preparation_i(individual, learning_objects, child);
                _problem->beginConstruction(child->solution.result);
                lstrategy->getNewIndividual(child, individual, learning_objects, _problem);
            }

            after_fes.push(lstrategy);
            after_upd.push(lstrategy);
            delete last_graph;
            last_graph = graph;
        }
    };

    // 逐维顺序构造
    class GeneratorWithOrderedConstruct final : public OffspringGenerator
    {
    public:
        GeneratorWithOrderedConstruct(bool inplace = false) : OffspringGenerator(inplace) {}
        ~GeneratorWithOrderedConstruct() {}

        void generate(Terminator* terminator_pointer, SolutionRepaireman*& repairman, LearningTopology*& ltopology, LearningStrategy*& lstrategy,
            IndividualArray* offspring_ptr, IndividualArray** parent, BestArchive** archive, int subswarm_number,
            std::queue<LearningStrategy*>& after_fes, std::queue<LearningStrategy*>& after_upd, LearningGraph*& last_graph) override
        {
            IndividualArray& offspring = *offspring_ptr;

            Individual* individual;
            Solution** learning_objects;
            LearningGraph* graph = ltopology->getTopology(parent, archive, subswarm_number, offspring_ptr, last_graph);

            int offspring_size = offspring.getSize();
            size_t graph_size = graph->getSize();
            if (!_inplace)
                offspring.extend(int(graph_size));

            lstrategy->preparation_s(*(parent[0]), terminator_pointer);

            const auto decoder = _problem->getSolutionDecoder();
            for (int i = 0; i < (int)graph_size; i++)
            {
                _problem->constrainReset();
                individual = graph->getStartPoint(i);
                learning_objects = graph->getEndPoint(i);

                Individual* child;
                if (_inplace)
                {
                    if (individual->has_evaluted) continue;
                    else child = individual;
                }
                else
                {
                    child = &offspring[i + offspring_size];
                }

                if (shouldPassThrough(graph, learning_objects))
                {
                    child->copy(*individual);
                    child->has_evaluted = true;
                    continue;
                }
                child->has_evaluted = false;
                if (child != individual) child->inheritFeaturesFrom(*individual);   // 继承 pbest 等记忆特性(父→子)

                lstrategy->preparation_i(individual, learning_objects, child);
                _problem->beginConstruction(child->solution.result);

                // 逐维构造
                DecisionCursor cursor{decoder.get()};
                for (int d = 0; d < child->getSolutionSize(); d++)
                {
                    lstrategy->preparation_d(d, individual, learning_objects, _problem, child);
                    child->solution.result[d] = lstrategy->nextDecision(d, individual, learning_objects, _problem, child);
                    if (d >= cursor.end) cursor.advance(d);
                    finishDecision(child->solution, d, cursor, _problem, repairman);
                    lstrategy->update_d(child, d);
                }
            }

            after_fes.push(lstrategy);
            after_upd.push(lstrategy);
            delete last_graph;
            last_graph = graph;
        }
    };

    // 逐维并行构造(每个体独立问题句柄)
    class GeneratorWithParallelConstruct final : public OffspringGenerator
    {
    protected:
        ProblemHandle** _problem_handles;
        int _handle_buffer_number;

        void extend_buffer(int size)
        {
            if (_handle_buffer_number >= size) return;

            ProblemHandle** _new_handles = new ProblemHandle * [size];
            if (_handle_buffer_number > 0)
                memcpy(_new_handles, _problem_handles, sizeof(ProblemHandle*) * _handle_buffer_number);
            for (int i = _handle_buffer_number; i < size; i++)
                _new_handles[i] = new ProblemHandle(*_problem);

            delete[] _problem_handles;
            _problem_handles = _new_handles;
            _handle_buffer_number = size;
        }

        void delete_buffer()
        {
            for (int i = 0; i < _handle_buffer_number; i++)
                delete _problem_handles[i];
            delete[] _problem_handles;
            _handle_buffer_number = 0;
        }

    public:
        GeneratorWithParallelConstruct(bool inplace = false) : OffspringGenerator(inplace)
        {
            _problem_handles = nullptr;
            _handle_buffer_number = 0;
        }

        ~GeneratorWithParallelConstruct() { delete_buffer(); }

        void setProblem(ProblemHandle* problem_handle) override
        {
            delete_buffer();
            OffspringGenerator::setProblem(problem_handle);
        }

        void generate(Terminator* terminator_pointer, SolutionRepaireman*& repairman, LearningTopology*& ltopology, LearningStrategy*& lstrategy,
            IndividualArray* offspring_ptr, IndividualArray** parent, BestArchive** archive, int subswarm_number,
            std::queue<LearningStrategy*>& after_fes, std::queue<LearningStrategy*>& after_upd, LearningGraph*& last_graph) override
        {
            IndividualArray& offspring = *offspring_ptr;

            Individual* individual;
            Solution** learning_objects;
            LearningGraph* graph = ltopology->getTopology(parent, archive, subswarm_number, offspring_ptr, last_graph);

            int offspring_size = offspring.getSize();
            size_t graph_size = graph->getSize();
            if (!_inplace)
                offspring.extend(int(graph_size));

            lstrategy->preparation_s(*(parent[0]), terminator_pointer);

            // 每个体独立句柄 + 准备
            extend_buffer(int(graph_size));
            for (int i = 0; i < (int)graph_size; i++)
                _problem_handles[i]->constrainReset();
            for (int i = 0; i < (int)graph_size; i++)
            {
                individual = graph->getStartPoint(i);
                learning_objects = graph->getEndPoint(i);
                auto* target = _inplace ? individual : &offspring[i + offspring_size];
                if ((_inplace && individual->has_evaluted) || shouldPassThrough(graph, learning_objects)) continue;
                if (target != individual) target->inheritFeaturesFrom(*individual);
                lstrategy->preparation_i(individual, learning_objects, target);
                _problem_handles[i]->beginConstruction(target->solution.result);
            }

            // 逐维(外)× 个体(内)并行构造
            Individual* child;
            ProblemHandle* corr_handle;
            int solution_size = offspring[0].getSolutionSize();
            const auto decoder = _problem->getSolutionDecoder();
            DecisionCursor cursor{decoder.get()};
            for (int d = 0; d < solution_size; d++)
            {
                if (d >= cursor.end) cursor.advance(d);
                for (int i = 0; i < (int)graph_size; i++)
                {
                    individual = graph->getStartPoint(i);
                    learning_objects = graph->getEndPoint(i);

                    if (_inplace)
                    {
                        if (individual->has_evaluted) continue;
                        else child = individual;
                    }
                    else
                    {
                        child = &offspring[i + offspring_size];
                    }

                    if (shouldPassThrough(graph, learning_objects))
                    {
                        child->copy(*individual);
                        child->has_evaluted = true;
                        continue;
                    }
                    child->has_evaluted = false;
                    corr_handle = _problem_handles[i];
                    lstrategy->preparation_d(d, individual, learning_objects, corr_handle, child);
                    child->solution.result[d] = lstrategy->nextDecision(d, individual, learning_objects, corr_handle, child);
                    finishDecision(child->solution, d, cursor, corr_handle, repairman);
                    lstrategy->update_d(child, d);
                }
            }

            after_fes.push(lstrategy);
            after_upd.push(lstrategy);
            delete last_graph;
            last_graph = graph;
        }
    };

    inline void generatorStatePostAssert(AssertList& list)
    {
        // 描述一次成功 Generator 执行后的状态。AssertMatcher 不累计这些声明，
        // 而是随 Evaluator/Selector/workflow 边界显式更新同名运行状态。
        list.add(new Assert(ModuleType::T_offspringgenerator, "offspringAvailable", 1, MatchType::postAssert));
        list.add(new Assert(ModuleType::T_offspringgenerator, "unevaluatedOffspringAvailable", 1, MatchType::postAssert));
        list.add(new Assert(ModuleType::T_offspringgenerator, "lastGraphAvailable", 1, MatchType::postAssert));
    }

    // 自注册进 Registry<OffspringGenerator>(T_offspringgenerator)。参数:inplace(bool)。
    inline Registry<OffspringGenerator>::Entry generationEntry()
    {
        return { "Generation", ModuleType::T_offspringgenerator,
            ParameterTemplate{ { {"inplace", ParamKind::Enum, 0, 1, false, 0, 0} } }, sizeof(GeneratorWithGenerationFramework),
            [](const double* p) -> OffspringGenerator* { return p ? new GeneratorWithGenerationFramework(p[0] != 0) : new GeneratorWithGenerationFramework(); },
            [](AssertList&, const double*) {}, [](AssertList& L, const double*) { generatorStatePostAssert(L); } };
    }
    inline Registry<OffspringGenerator>::Entry generationNoCheckEntry()
    {
        return { "GenerationNoCheck", ModuleType::T_offspringgenerator,
            ParameterTemplate{ { {"inplace", ParamKind::Enum, 0, 1, false, 0, 0} } }, sizeof(GeneratorWithNoCheckGeneration),
            [](const double* p) -> OffspringGenerator* { return p ? new GeneratorWithNoCheckGeneration(p[0] != 0) : new GeneratorWithNoCheckGeneration(); },
            [](AssertList&, const double*) {}, [](AssertList& L, const double*) { generatorStatePostAssert(L); } };
    }
    inline Registry<OffspringGenerator>::Entry orderedConstructEntry()
    {
        return { "OrderedConstruct", ModuleType::T_offspringgenerator,
            ParameterTemplate{ { {"inplace", ParamKind::Enum, 0, 1, false, 0, 0} } }, sizeof(GeneratorWithOrderedConstruct),
            [](const double* p) -> OffspringGenerator* { return p ? new GeneratorWithOrderedConstruct(p[0] != 0) : new GeneratorWithOrderedConstruct(); },
            // preAssert:要求 constructive 策略
            [](AssertList& L, const double*) { L.add(new Assert(ModuleType::T_learnstrategy, "constructive", 1, MatchType::equal)); },
            [](AssertList& L, const double*) { generatorStatePostAssert(L); } };
    }
    inline Registry<OffspringGenerator>::Entry parallelConstructEntry()
    {
        return { "ParallelConstruct", ModuleType::T_offspringgenerator,
            ParameterTemplate{ { {"inplace", ParamKind::Enum, 0, 1, false, 0, 0} } }, sizeof(GeneratorWithParallelConstruct),
            [](const double* p) -> OffspringGenerator* { return p ? new GeneratorWithParallelConstruct(p[0] != 0) : new GeneratorWithParallelConstruct(); },
            [](AssertList& L, const double*) { L.add(new Assert(ModuleType::T_learnstrategy, "constructive", 1, MatchType::equal)); },
            [](AssertList& L, const double*) { generatorStatePostAssert(L); } };
    }
    EVOFLOW_REGISTER(gen_generation,        OffspringGenerator, generationEntry());
    EVOFLOW_REGISTER(gen_generationnocheck, OffspringGenerator, generationNoCheckEntry());
    EVOFLOW_REGISTER(gen_orderedconstruct,  OffspringGenerator, orderedConstructEntry());
    EVOFLOW_REGISTER(gen_parallelconstruct, OffspringGenerator, parallelConstructEntry());
}
