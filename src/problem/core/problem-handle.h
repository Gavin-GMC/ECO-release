//------------------------Description------------------------
// ProblemHandle:四域 XXManager 的组合 + 跨域编排,由 Problem::compile() 产出。

// SPDX-License-Identifier: BSD-3-Clause

#pragma once
#include <vector>
#include <string>
#include <cstring>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>

#include "variable-manager.h"
#include "objective-manager.h"
#include "constraint-manager.h"
#include "heuristic-manager.h"
#include "solution.h"
#include "solution-decoder.h"
#include "evoflow-math.h"        // equal(), intelliTrunc()
#include "evoflow-constant.h"

namespace EvoFlow
{
    class ProblemHandle final
    {
    private:
        std::string       _name;
        VariableManager   _var;
        ObjectiveManager  _obj;
        ConstraintManager _con;
        HeuristicManager  _heu;
        std::shared_ptr<SolutionDecoder> _decoder;

        static constexpr double invalid_magnitude = std::numeric_limits<double>::max() / 4.0;

        static bool nonFiniteValue(const double& value) noexcept
        {
#if defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__) && !defined(_M_ARM64EC)
            // MSVC x64: avoid a CRT classification call per dimension. Only
            // infinities and NaNs have an all-ones exponent in binary64.
            if constexpr (sizeof(double) == sizeof(std::uint64_t) &&
                          std::numeric_limits<double>::is_iec559 &&
                          std::numeric_limits<double>::digits == 53 &&
                          std::numeric_limits<double>::max_exponent == 1024)
            {
                constexpr std::uint64_t exponent = 0x7ff0000000000000ULL;
                std::uint64_t bits;
                std::memcpy(&bits, &value, sizeof bits);
                return (bits & exponent) == exponent;
            }
#endif
            return !std::isfinite(value);
        }

        // Only a sufficient test for an unchanged zero-origin unit-grid label.
        // Keep -0 on the regular path: evaluation and explicit projection
        // deliberately differ in how they retain the sign of zero.
        static bool isCanonicalUnitValue(double x) noexcept
        {
#if (defined(_M_X64) && !defined(_M_ARM64EC)) || defined(__x86_64__)
            if constexpr (sizeof(double) == sizeof(std::uint64_t) &&
                          std::numeric_limits<double>::is_iec559 &&
                          std::numeric_limits<double>::digits == 53 &&
                          std::numeric_limits<double>::max_exponent == 1024)
            {
                std::uint64_t bits;
                std::memcpy(&bits, &x, sizeof bits);
                // Include the sign in the exponent test to reject negative
                // values. For 0 <= e <= 30 the low 52-e bits must be zero.
                const unsigned e = static_cast<unsigned>(bits >> 52) - 1023u;
                return bits == 0 || (e <= 30 && (bits << (12 + e)) == 0);
            }
#endif
            // Portable fallback; no floating-to-integer conversion.
            return !nonFiniteValue(x) && !std::signbit(x) && x < 0x1p31 && std::trunc(x) == x;
        }

        bool hasNonFiniteDecision(const Solution& s) const noexcept
        {
            for (int dim = 0; dim < _var.getProblemSize(); ++dim)
                if (nonFiniteValue(s.result[dim])) return true;
            return false;
        }

        struct Segment {
            int end;
            bool discrete;
            DecisionGrid grid;
        };
        std::vector<Segment> _segments;
        bool _hasGrid = false;
        std::vector<double> _evaluation, _prefix;
        double* _bound = nullptr;
        bool _constructing = false;

        const Segment& segment(int d) const {
            return _segments[_var.variable_map_index[_var.getBelongVariableId(d)]];
        }

        // Skip unchanged labels and return the exclusive end of the next run to project.
        static int projectionLimit(const Segment& seg, const double* values, int& i) noexcept
        {
            const int end = seg.end;
            if (!seg.grid.unit) return end;
            while (end - i >= 4 &&
                   (isCanonicalUnitValue(values[i]) & isCanonicalUnitValue(values[i + 1]) &
                    isCanonicalUnitValue(values[i + 2]) & isCanonicalUnitValue(values[i + 3])))
                i += 4;
            while (i < end && isCanonicalUnitValue(values[i])) ++i;
            // Resume after an isolated miss. Adjacent misses switch the
            // remainder to ordinary projection (no more probes).
            return end - i > 1 && isCanonicalUnitValue(values[i + 1]) ? i + 1 : end;
        }

        // Fuse classification with the existing finite scan. Copy only on the
        // first changed coordinate; no callbacks until the whole row is safe.
        double* evaluationView(const Solution& s) {
            if (!_hasGrid) return hasNonFiniteDecision(s) ? nullptr : s.result;
            double* out = s.result;
            int i = 0;
            for (const auto& seg : _segments) {
                if (!seg.discrete) {
                    for (; i < seg.end; ++i) if (nonFiniteValue(s.result[i])) return nullptr;
                    continue;
                }
                while (i < seg.end) {
                    const int limit = projectionLimit(seg, s.result, i);
                    for (; i < limit; ++i) {
                        const double x = s.result[i];
                        if (nonFiniteValue(x)) return nullptr;
                        double y;
                        if (!seg.grid.project(x, y)) {
                            if (x < seg.grid.lo || x > seg.grid.hi) continue;
                            return nullptr;
                        }
                        if (x == y) continue;
                        if (out == s.result) {
                            _evaluation.assign(s.result, s.result + _var.getProblemSize());
                            out = _evaluation.data();
                        }
                        out[i] = y;
                    }
                }
            }
            return out;
        }

        struct EvaluationBinding {
            ProblemHandle& h;
            explicit EvaluationBinding(ProblemHandle& owner, double* values) : h(owner) {
                h._var.setResult(values);
            }
            ~EvaluationBinding() {
                if (h._bound) h._var.setResult(h._bound);
                else h._var.rebindOwned();
            }
        };

        void selfBuild()
        {
            std::vector<ElementNote> dnotes = _var.getDecisionVariableNotes();
            int end = 0;
            for (const auto& n : dnotes) {
                const bool grid = viewModeOf(n._type) == ViewMode::grid;
                _hasGrid |= grid;
                end += n._length;
                _segments.push_back({end, grid, DecisionGrid(n._lowbound, n._upbound, n._accuracy)});
            }
            _decoder = std::make_shared<SolutionDecoder>(
                dnotes.data(), _var.decision_variable_number,
                _obj.objectives, _obj.object_number);
        }

    public:
        ProblemHandle(VariableManager&& var, ObjectiveManager&& obj,
                      ConstraintManager&& con, HeuristicManager&& heu,
                      const std::string& name)
            : _name(name), _var(std::move(var)), _obj(std::move(obj)),
              _con(std::move(con)), _heu(std::move(heu)), _decoder(nullptr)
        {
            selfBuild();
        }

        ProblemHandle(const ProblemHandle& s)
            : _name(s._name), _var(s._var), _obj(s._obj), _con(s._con), _heu(s._heu),
              _decoder(nullptr)
        {
            selfBuild();
        }
        ProblemHandle& operator=(const ProblemHandle&) = delete;
        ~ProblemHandle() = default;

        // ---------------- accessors ----------------
        std::string getName()    { return _name; }
        int getProblemSize()     { return _var.getProblemSize(); }
        int getObjectNumber()    { return _obj.objectNumber(); }
        int getVariableNumber()  { return _var.getVariableNumber(); }
        int getBelongVariableId(int dim) { return _var.getBelongVariableId(dim); }
        int getWithinVariableId(int dim) { return _var.getWithinVariableId(dim); }
        int getVariableOffset(int vid)   { return _var.getVariableOffset(vid); }
        int getVariableLength(int vid)   { return _var.getVariableLength(vid); }
        VariableType getVariableType(int vid) { return _var.getVariableType(vid); }
        double getVariableUpbound(int dim)  { return _var.getVariableUpbound(dim); }
        double getVariableLowbound(int dim) { return _var.getVariableLowbound(dim); }

        std::shared_ptr<SolutionDecoder> getSolutionDecoder() { return _decoder; }
        Comparer* getSolutionComparer() { return _obj.getComparer(); }

        // ---------------- objective manager interfaces (delegated) ----------------
        int  getObjectiveId(const std::string& name) const { return _obj.getObjectiveId(name); }
        int  getObjectivePriority(int oid)           const { return _obj.getObjectivePriority(oid); }
        bool changePriority(int oid, int p)                { return _obj.changePriority(oid, p); }
        bool changePriority(const std::string& n, int p)   { return _obj.changePriority(n, p); }
        void setEvaluateMode(bool full)                    { _obj.setEvaluateMode(full); }
        bool getEvaluateMode() const                       { return _obj.getEvaluateMode(); }

        // ---------------- value binding (variable domain) ----------------
        // Low-level alias for a caller-maintained, already interpreted buffer.
        void setResult(const Solution& s) { setResult(s.result); }
        void setResult(double* s) {
            _constructing = false;
            _bound = s;
            _var.setResult(s);
        }

        static bool tryInterpretChoice(const ElementNote& note, double raw, double& actual) {
            actual = raw;
            if (viewModeOf(note._type) == ViewMode::measure)
                return !nonFiniteValue(raw) && raw >= note._lowbound && raw <= note._upbound;
            return DecisionGrid(note._lowbound, note._upbound, note._accuracy).project(raw, actual);
        }
        bool tryInterpretChoice(int d, double raw, double& actual) const {
            const auto& seg = segment(d);
            actual = raw;
            if (nonFiniteValue(raw)) return false;
            if (seg.discrete) return seg.grid.project(raw, actual);
            return raw >= seg.grid.lo && raw <= seg.grid.hi;
        }
        void interpretValues(double* values) const {
            if (!_hasGrid) return;
            int d = 0;
            for (const auto& seg : _segments) {
                if (!seg.discrete) { d = seg.end; continue; }
                while (d < seg.end) {
                    const int limit = projectionLimit(seg, values, d);
                    for (; d < limit; ++d) {
                        double v;
                        if (seg.grid.project(values[d], v)) values[d] = v;
                    }
                }
            }
        }

        // Fresh children can contain uninitialized memory. Only read a supplied
        // row when the caller explicitly declares its slots initialized.
        void beginConstruction(double* raw) {
            if (!_hasGrid) { setResult(raw); return; }
            _prefix.assign(_var.getProblemSize(), EMPTYVALUE);
            setResult(_prefix.data());
            _constructing = true;
        }
        void prepareConstruction(double* raw) {
            beginConstruction(raw);
            if (_constructing)
                for (int d=0; d<_var.getProblemSize(); ++d) stageChoice(d, raw[d]);
        }
        void stageChoice(int d, double raw) {
            if (_constructing) _prefix[d] = choiceDiscretized(d, raw);
        }
        void clearStagedChoices() {
            if (_constructing) std::fill(_prefix.begin(), _prefix.end(), EMPTYVALUE);
        }
        bool checkInterpretedChoice(int d, double actual) {
            return _con.constrainCheck(_var, d, actual);
        }
        void commitInterpretedChoice(int d, double actual) {
            _con.constrainChange(_var, d, actual);
            if (_constructing) _prefix[d] = actual;
        }
        void changeEnv(const double* values, int variableId)
        {
            std::memcpy(_var.variables[variableId].address, values,
                        _var.variables[variableId].getLength() * sizeof(double));
        }

        // ---------------- constraint workflow (constraint domain) ----------------
        void constrainReset()                          { _con.constrainReset(); }
        bool constrainCheck(int dim, double value) {
            if (is_empty(value)) return true;
            double actual;
            return tryInterpretChoice(dim, value, actual) && checkInterpretedChoice(dim, actual);
        }
        void constrainChange(int dim, double value) {
            double actual;
            if (tryInterpretChoice(dim, value, actual)) commitInterpretedChoice(dim, actual);
        }

        // 决策全部有限时，违反度 = **全部已注册约束**的**原始** violation 之和(**不乘惩罚权重、不看目标绑定**)。
        //   平台有**两条**约束通路,勿混:
        //     * `constraintViolation` / `solutionLegality` —— **用户 API**,原始违反量,**优化器不调用**;
        //     * `getPenalty4Object`(见 solutionEvaluate) —— **评估路径**,`violation × 权重`,且**仅算绑定到该目标**的约束。

        // **含变量域**:`compile()` 自动为每个决策变量补的 range 约束**计入**本值 ——
        //   变量域是用户在 `addVariable(name, lo, hi, ...)` 时**亲手声明**的,域外解确实违反了用户的声明。

        //   自动补的域约束 `penalty_w=0` 且未绑定目标 → **只收缩可行域、不进任何目标的惩罚**,仅在本值中体现。
        //   用户为某变量显式声明 range 时**不再自动补**(否则同一处越界被算两遍),详见 Problem::compile()。
        // 非有限决策不绑定、不回放约束。正标记值不是实际违反量。
        double constraintViolation(const Solution& s)
        {
            double* view = evaluationView(s);
            if (!view) return invalid_magnitude;
            EvaluationBinding binding(*this, view);
            return _con.constraintViolation(_var);
        }

        // 检查与 constraintViolation 相同的约束，遇到第一条违反即返回。
        bool solutionLegality(const Solution& s)
        {
            double* view = evaluationView(s);
            if (!view) return false;
            EvaluationBinding binding(*this, view);
            return _con.solutionLegality(_var);
        }

        // ---------------- evaluation (cross-domain: var + obj + con) ----------------
        void solutionEvaluate(Solution& solution)
        {
            bool full = _obj.getEvaluateMode();
            // EMPTYVALUE is valid during construction. At evaluation, neither
            // unfinished nor infinite decisions may reach objectives or constraints.
            double* view = evaluationView(solution);
            if (!view)
            {
                for (int oid = 0; oid < _obj.objectNumber(); oid++)
                {
                    if (!full && _obj.getObjectivePriority(oid) < 0)
                    { solution.fitness[oid] = EMPTYVALUE; continue; }
                    solution.fitness[oid] = _obj.isMin(oid) ? invalid_magnitude : -invalid_magnitude;
                }
                return;
            }

            EvaluationBinding binding(*this, view);
            for (int oid = 0; oid < _obj.objectNumber(); oid++)
            {
                // partial mode: non-participating (priority < 0) objectives are left
                // empty entirely -- no fitness, no constraint penalty (see docs F.2).
                if (!full && _obj.getObjectivePriority(oid) < 0)
                { solution.fitness[oid] = EMPTYVALUE; continue; }
                double fitness = _obj.getFitness(oid, _var);
                double penalty = _con.getPenalty4Object(_var, oid);
                const bool minimize = _obj.isMin(oid);
                if (!minimize) penalty *= -1.0;
                // Check the sum (including overflow) without penalizing other objectives.
                const double result = fitness + penalty;
                solution.fitness[oid] = nonFiniteValue(result)
                    ? (minimize ? invalid_magnitude : -invalid_magnitude)
                    : result;
            }
        }

        // ---------------- feasible-choice queries (constraint domain) ----------------
        // ⚠️ 长度提醒：getChoiceNumber 返回真实可行点数；getFeasibleList 受全局上限
        //    FEASIBLE_LIST_LIMIT 降采样，真实点数超限时其长度 < getChoiceNumber。
        //    二者长度不必一致，不要用 getChoiceNumber 当 getFeasibleList 的数组长度。
        int     getChoiceNumber(int dim)            { return _con.getChoiceNumber(_var, dim); }
        double* getFeasibleList(int dim)            { return _con.getFeasibleList(_var, dim); }
        // by-ref overload: fills list_buffer (caller owns -> delete[]) AND returns its size.
        // 注意：size 是降采样后的实际长度，可能 < getChoiceNumber(dim)（见上）。
        void    getFeasibleList(int dim, double*& list_buffer, int& size)
        { _con.ensureDem(_var, dim); list_buffer = _con.demView(_var, dim).enumerate_alloc_capped(FEASIBLE_LIST_LIMIT, size); }
        double  getCloseChoice(int dim, double v)   { return _con.getCloseChoice(_var, dim, v); }
        double  getBoundaryChoice(int dim, bool left = true) { return _con.getBoundaryChoice(_var, dim, left); }
        double  getRandomChoice(int dim)            { return _con.getRandomChoice(_var, dim); }
        double  getRandomChoiceInspace(int dim)     { return _con.getRandomChoiceInspace(_var, dim); }
        // Invalid raw values are not silently repaired into the declared domain.
        double choiceDiscretized(int dim, double value) const {
            if (!_hasGrid) return value;
            double actual;
            return tryInterpretChoice(dim, value, actual) ? actual : value;
        }

        // ---------------- heuristic choices (cross-domain: con region + heu) ----------------
        double getChoiceHeuristic(int dim, double choice)
        {
            _con.ensureDem(_var, dim);
            domain_view dv = _con.demView(_var, dim);
            if (!dv.is_measure() &&
                !(dv.lowbound == 0 && dv.accuracy == 1 && isCanonicalUnitValue(choice)))
                choice = choiceDiscretized(dim, choice);
            return _heu.getHeuristic(_var.getBelongVariableId(dim), dv, _var.getWithinVariableId(dim), choice, _var);
        }
        double getPrioriChoice(int dim)
        {
            _con.ensureDem(_var, dim);
            domain_view dv = _con.demView(_var, dim);
            return _heu.getPrioriDecision(_var.getBelongVariableId(dim), dv, _var.getWithinVariableId(dim), _var);
        }
        void getPrioriChoice(int dim, int size, double* output)
        {
            _con.ensureDem(_var, dim);
            domain_view dv = _con.demView(_var, dim);
            int bufsize;
            double* buf = _heu.getPrioriOrder(_var.getBelongVariableId(dim), dv, _var.getWithinVariableId(dim), bufsize, _var);
            if (bufsize < size) size = bufsize;
            std::memcpy(output, buf, size * sizeof(double));
            delete[] buf;
        }

        // ---------------- greedy construction (cross-domain) ----------------
        void getGreedyResult(Solution& solution)
        {
            struct Restore {
                ProblemHandle& h;
                double* bound;
                bool constructing;
                ~Restore() {
                    h._constructing = constructing;
                    h._bound = constructing ? h._prefix.data() : bound;
                    if (h._bound) h._var.setResult(h._bound);
                    else h._var.rebindOwned();
                }
            } restore{*this, _bound, _constructing};
            beginConstruction(solution.result);
            constrainReset();
            for (int i = 0; i < _var.getProblemSize(); i++)
            {
                solution[i] = getPrioriChoice(i);
                constrainChange(i, solution[i]);
            }
        }

    };
}
