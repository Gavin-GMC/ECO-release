//------------------------Description------------------------
// ECO 框架的累积(cumulative)约束族:Capacity / SequenceAccumulate / ScheduleAccumulate / Accumulate。

// SPDX-License-Identifier: BSD-3-Clause

#pragma once
#include <vector>
#include <memory>
#include <algorithm>
#include <limits>
#include <cmath>

#include "evoflow-constrain.h"   // Constrain base, ConstrianLevel, domain_view

namespace EvoFlow
{
    // Out-of-bounds amount: distance of `level` outside [L, U] (0 when satisfied).
    inline double accumulate_excess(double level, double L, double U)
    {
        double e = 0.0;
        if (level > U) e += level - U;
        if (level < L) e += L - level;
        return e;
    }

    // ---------------------------------------------------------------
    // Cross-node transfer model (shared by schedule / time track).
    // comm(p,i,np,ni) = data[p][i] * rate[np][ni]; same node -> rate 0.
    // ---------------------------------------------------------------
    struct CommModel
    {
        std::vector<std::vector<double>> data;   // [p][i] data volume on edge p->i
        std::vector<std::vector<double>> rate;   // [a][b] unit transfer cost (a==b -> 0)

        double of(int p, int i, int np, int ni) const
        {
            return data[p][i] * rate[np][ni];
        }
    };

    // ---------------------------------------------------------------
    // Capacity constraint: bin-packing style (specialised accumulate).
    // Per container, remaining capacity decreases by each item's volume.
    // (Moved here from evoflow-constrain.h.)
    // ---------------------------------------------------------------
    class ConstrainCapacity final : public Constrain
    {
    private:
        double* _capacity_ini;
        double* _capacity_left;
        double* _capacity_require;
        int     _size;
        int     _item_number;

        bool decodeContainer(double value, int& container) const noexcept
        {
            if (_size <= 0 || !std::isfinite(value) || value < 0.0 || value > double(_size - 1))
                return false;
            container = static_cast<int>(value);
            return container >= 0 && container < _size;
        }
    public:
        ConstrainCapacity(double penalty_w,
                          double* capacitys, int container_number,
                          double* volumes,   int item_number)
            : Constrain(penalty_w), _size(container_number),
              _item_number(item_number)
        {
            _capacity_ini     = new double[container_number];
            _capacity_left    = new double[container_number];
            _capacity_require = new double[item_number];
            memcpy(_capacity_ini,     capacitys, container_number * sizeof(double));
            memcpy(_capacity_require, volumes,   item_number      * sizeof(double));
        }

        ~ConstrainCapacity() override
        {
            delete[] _capacity_ini;
            delete[] _capacity_left;
            delete[] _capacity_require;
        }

        void ini() override
        {
            memcpy(_capacity_left, _capacity_ini, _size * sizeof(double));
        }

        bool meet(int demensionId, double value) override
        {
            int container = -1;
            return demensionId >= 0 && demensionId < _item_number &&
                   decodeContainer(value, container) &&
                   _capacity_left[container] >= _capacity_require[demensionId];
        }

        void update(int demensionId, double value) override
        {
            int container = -1;
            if (demensionId < 0 || demensionId >= _item_number || !decodeContainer(value, container))
                return;
            _capacity_left[container] -= _capacity_require[demensionId];
        }

        double violation(double* variables, int size) override
        {
            ini();
            double back = 0;
            int limit = std::min(size, _item_number);
            for (int did = 0; did < limit; did++)
            {
                int container = -1;
                if (!decodeContainer(variables[did], container))
                {
                    back += 1.0;
                    continue;
                }
                _capacity_left[container] -= _capacity_require[did];
            }
            if (size > _item_number) back += double(size - _item_number);
            for (int i = 0; i < _size; i++)
                if (_capacity_left[i] < 0) back -= _capacity_left[i];
            return back;
        }

        void regionReduction(int demensionId, domain_view& region) override
        {
            if (demensionId < 0 || demensionId >= _item_number) return;
            for (int i = 0; i < _size; i++)
                if (_capacity_left[i] < _capacity_require[demensionId])
                    region.remove_point(i);
        }

        ConstrianLevel getConstrainLevel() override { return constraints_discrete; }
        ConstrainType type() const override { return ConstrainType::capacity; }

        Constrain* clone() override
        {
            return new ConstrainCapacity(_w, _capacity_ini, _size,
                                         _capacity_require, _item_number);
        }
    };

    // ===============================================================
    // Resource-track kernel (full version)
    // ===============================================================

    inline bool accumulate_id(double v, size_t count)
    {
        return v >= 0.0 && v < double(count) && v == std::trunc(v);
    }

    // Abstract track: { state, update rule, bounds }, evolving along the sequence.
    // Protocol: reset() -> commit(k,v) in ascending k (returns step excess);
    //           probe(k,v) const = read-only trial excess given prior commits.
    class ResourceTrack
    {
    public:
        virtual ~ResourceTrack() {}
        virtual void reset() = 0;
        virtual bool ready(int) const { return true; }
        virtual bool accepts(double) const { return true; }
        virtual bool prepare(int k, double v) { return probe(k, v) <= 0.0; }
        virtual double commit(int k, double v) = 0;        // advance state, return step excess
        virtual double probe(int k, double v) const = 0;   // read-only trial step excess
        virtual ResourceTrack* clone() const = 0;
    };

    // Capacity track (⊕ = +): scalar prefix sum, delta may be ±.
    class CapacityTrack final : public ResourceTrack
    {
    private:
        std::vector<double> _delta;     // [node] increment (may be ±)
        double _L, _U, _init;
        double _run;                    // fixed-prefix accumulated level
        int _next = 0;
    public:
        CapacityTrack(std::vector<double> delta_by_value, double L, double U, double init)
            : _delta(std::move(delta_by_value)), _L(L), _U(U), _init(init), _run(init) {}

        void reset() override { _run = _init; _next = 0; }
        bool ready(int k) const override { return k == _next; }
        bool accepts(double v) const override { return accumulate_id(v, _delta.size()); }

        double commit(int k, double v) override
        {
            if (!ready(k) || !accepts(v)) return 1.0;
            ++_next;
            _run += _delta[static_cast<int>(v)];
            return accumulate_excess(_run, _L, _U);
        }
        double probe(int k, double v) const override
        {
            if (!ready(k) || !accepts(v)) return 1.0;
            return accumulate_excess(_run + _delta[static_cast<int>(v)], _L, _U);
        }
        ResourceTrack* clone() const override { return new CapacityTrack(*this); }
    };

    // Time track (⊕ = max-plus, parallelism = 1): DAG critical path + serial nodes.
    class TimeTrack final : public ResourceTrack
    {
    private:
        int _n, _node_count;
        std::vector<std::vector<int>>    _pred;
        std::vector<std::vector<double>> _exec;       // [i][node]
        CommModel                        _comm;
        std::vector<double>              _deadline;
        std::vector<double> _finish;
        std::vector<int>    _node;
        std::vector<double> _avail;

        // 仅复用本轨道同一状态下的最近一次试算。probe 仍只读，reset/commit 使试算失效。
        int _trialTask = -1;
        double _trialNode = 0, _trialFinish = 0;

        bool finish_at(int i, double v, double& f) const
        {
            if (i < 0 || i >= _n || !accepts(v)) return false;
            const int ni = static_cast<int>(v);
            double start = 0.0;
            for (int p : _pred[i])
            {
                if (p < 0 || p >= i || _node[p] < 0) return false;
                start = std::max(start, _finish[p] + _comm.of(p, i, _node[p], ni));
            }
            f = std::max(start, _avail[ni]) + _exec[i][ni];
            return true;
        }
    public:
        TimeTrack(int node_count,
                  std::vector<std::vector<int>>    pred,
                  std::vector<std::vector<double>> exec,
                  CommModel                        comm,
                  std::vector<double>              deadline)
            : _n(static_cast<int>(exec.size())), _node_count(node_count),
              _pred(std::move(pred)), _exec(std::move(exec)), _comm(std::move(comm)),
              _deadline(std::move(deadline)),
              _finish(_n, 0.0), _node(_n, -1), _avail(node_count, 0.0) {}

        void reset() override
        {
            _trialTask = -1;
            std::fill(_finish.begin(), _finish.end(), 0.0);
            std::fill(_node.begin(),   _node.end(),   -1);
            std::fill(_avail.begin(),  _avail.end(),  0.0);
        }

        bool ready(int i) const override
        {
            if (i < 0 || i >= _n) return false;
            if (i == _trialTask) return true;
            for (int p : _pred[i])
                if (p < 0 || p >= i || _node[p] < 0) return false;
            return true;
        }
        bool accepts(double v) const override { return accumulate_id(v, _node_count); }

        bool prepare(int i, double v) override
        {
            _trialTask = -1;
            if (!finish_at(i, v, _trialFinish)) return false;
            _trialTask = i;
            _trialNode = v;
            return _trialFinish <= _deadline[i];
        }

        double commit(int i, double v) override
        {
            double f;
            if (_trialTask >= 0 && _trialTask == i && _trialNode == v)
                f = _trialFinish;
            else if (!finish_at(i, v, f)) return 1.0;
            _trialTask = -1;
            const int ni = static_cast<int>(v);
            _finish[i] = f; _node[i] = ni; _avail[ni] = f;
            return accumulate_excess(f, -std::numeric_limits<double>::infinity(), _deadline[i]);
        }
        double probe(int i, double v) const override
        {
            double f;
            if (!finish_at(i, v, f)) return 1.0;
            return accumulate_excess(f,
                                     -std::numeric_limits<double>::infinity(), _deadline[i]);
        }
        ResourceTrack* clone() const override { return new TimeTrack(*this); }
    };

    // ===============================================================
    // Single-scenario constraints
    // ===============================================================

    // VRP load / inventory: capacity-type, ⊕ = +.
    // delta[node] = increment when visiting node (pickup +, delivery -);
    // level_k = level_{k-1} + delta[v_k], bound L <= level_k <= U.
    class ConstrainSequenceAccumulate final : public Constrain
    {
    private:
        std::vector<double> _delta;   // [node] per-value increment (may be ±)
        double _L, _U, _init;
        double _run;                  // accumulated level of the fixed prefix
        int _next = 0;
    public:
        ConstrainSequenceAccumulate(double penalty_w, std::vector<double> delta_by_value,
                                    double lower, double upper, double init = 0.0)
            : Constrain(penalty_w), _delta(std::move(delta_by_value)),
              _L(lower), _U(upper), _init(init), _run(init) {}

        void ini() override { _run = _init; _next = 0; }

        bool meet(int k, double v) override
        {
            if (k != _next || !accumulate_id(v, _delta.size())) return false;
            return accumulate_excess(_run + _delta[static_cast<int>(v)], _L, _U) <= 0.0;
        }

        void update(int k, double v) override
        {
            if (k != _next || !accumulate_id(v, _delta.size())) return;
            ++_next;
            _run += _delta[static_cast<int>(v)];     // advance prefix (relies on in-order update)
        }

        void regionReduction(int k, domain_view& region) override
        {
            if (k != _next) { region.set.clear(); return; }
            for (double v : region.enumerate())
                if (!meet(k, v)) region.remove_point(v);
        }

        double violation(double* x, int n) override
        {
            double level = _init, tot = 0.0;
            for (int k = 0; k < n; ++k)
            {
                if (!accumulate_id(x[k], _delta.size())) return tot + (n - k);
                level += _delta[static_cast<int>(x[k])];
                tot   += accumulate_excess(level, _L, _U);
            }
            return tot;
        }

        ConstrianLevel getConstrainLevel() override { return constraints_discrete; }
        ConstrainType type() const override { return ConstrainType::sequence_accumulate; }
        Constrain* clone() override { return new ConstrainSequenceAccumulate(*this); }
    };

    // DAG workflow w/ deadlines: time-type, ⊕ = max-plus, parallelism = 1.
    // v_i = node assigned to task i. finish_i = max(preds+comm, avail)+exec;
    // bound finish_i <= deadline_i. Tasks numbered in topological order.
    class ConstrainScheduleAccumulate final : public Constrain
    {
    private:
        TimeTrack _time;

    public:
        ConstrainScheduleAccumulate(double penalty_w, int node_count,
                                    std::vector<std::vector<int>>    pred,
                                    std::vector<std::vector<double>> exec,
                                    CommModel                        comm,
                                    std::vector<double>              deadline)
            : Constrain(penalty_w),
              _time(node_count, std::move(pred), std::move(exec), std::move(comm), std::move(deadline)) {}

        void ini() override { _time.reset(); }
        bool meet(int i, double v) override { return _time.prepare(i, v); }
        void update(int i, double v) override { _time.commit(i, v); }

        void regionReduction(int i, domain_view& region) override
        {
            if (!_time.ready(i)) { region.set.clear(); return; }
            for (double v : region.enumerate())
                if (!meet(i, v)) region.remove_point(v);
        }

        double violation(double* x, int n) override
        {
            ini();
            double tot = 0.0;
            for (int i = 0; i < n; ++i)
                tot += _time.commit(i, x[i]);
            return tot;
        }

        ConstrianLevel getConstrainLevel() override { return constraints_discrete; }
        ConstrainType type() const override { return ConstrainType::schedule_accumulate; }
        Constrain* clone() override { return new ConstrainScheduleAccumulate(*this); }
    };

    // ===============================================================
    // Full multi-track constraint (multi-resource / multi-vehicle)
    // ===============================================================
    // Holds several ResourceTracks evolving in parallel along the sequence.
    // Configure tracks after construction via addCapacityTrack / addTimeTrack.
    class ConstrainAccumulate final : public Constrain
    {
    private:
        std::vector<std::unique_ptr<ResourceTrack>> _tracks;

    public:
        explicit ConstrainAccumulate(double penalty_w) : Constrain(penalty_w) {}

        // Capacity track: prefix accumulation along the sequence (delta may be ±).
        void addCapacityTrack(std::vector<double> delta_by_value,
                              double lower, double upper, double init = 0.0)
        {
            _tracks.emplace_back(new CapacityTrack(std::move(delta_by_value), lower, upper, init));
        }

        // Time track: DAG max-plus time advance + serial nodes + deadlines.
        void addTimeTrack(int node_count,
                          std::vector<std::vector<int>>    pred,
                          std::vector<std::vector<double>> exec,
                          CommModel                        comm,
                          std::vector<double>              deadline)
        {
            _tracks.emplace_back(new TimeTrack(node_count, std::move(pred), std::move(exec),
                                               std::move(comm), std::move(deadline)));
        }

        void ini() override
        {
            for (auto& t : _tracks) t->reset();
        }

        bool meet(int k, double v) override
        {
            for (const auto& t : _tracks)
                if (!t->prepare(k, v)) return false;
            return true;
        }

        void update(int k, double v) override
        {
            // 先确认每条轨道都能推进,避免只提交部分轨道。超限量仍由 violation 独立重放。
            for (const auto& t : _tracks)
                if (!t->accepts(v) || !t->ready(k)) return;
            for (auto& t : _tracks) t->commit(k, v);
        }

        double violation(double* x, int n) override
        {
            for (auto& t : _tracks) t->reset();
            double tot = 0.0;
            for (int k = 0; k < n; ++k)
                for (auto& t : _tracks)
                    tot += t->commit(k, x[k]);
            return tot;
        }

        void regionReduction(int k, domain_view& region) override
        {
            for (const auto& t : _tracks)
                if (!t->ready(k)) { region.set.clear(); return; }
            for (double v : region.enumerate())
                if (!meet(k, v)) region.remove_point(v);
        }

        ConstrianLevel getConstrainLevel() override { return constraints_discrete; }
        ConstrainType type() const override { return ConstrainType::accumulate; }

        Constrain* clone() override
        {
            auto* c = new ConstrainAccumulate(_w);
            c->_tracks.reserve(_tracks.size());
            for (const auto& t : _tracks)
                c->_tracks.emplace_back(t->clone());
            return c;
        }
    };

} // namespace EvoFlow
