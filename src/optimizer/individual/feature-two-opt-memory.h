// SPDX-License-Identifier: BSD-3-Clause

// Per-individual, value-owned state for a fixed-candidate two-opt search.
// No objective evaluation or acceptance decision belongs to this feature.
#pragma once
#include <array>
#include <cstdint>
#include "feature.h"

namespace EvoFlow {
struct TwoOptMemoryFeature final : Feature {
    enum class Phase { Local, Review, Exhausted };
    bool ready = false;
    std::uint64_t epoch = 0, revision = 0, ticket = 0;
    std::vector<double> labels, relationBase, baseline;
    std::vector<std::vector<int>> candidates, reverseCandidates;
    std::vector<unsigned char> active;
    std::vector<std::array<int,2>> cursor;
    int scan = 0;
    Phase phase = Phase::Local;

    Feature* clone() const override { return new TwoOptMemoryFeature(*this); }
    void copyFrom(const Feature& f) override { *this = static_cast<const TwoOptMemoryFeature&>(f); }
    bool inheritAtBirth() const override { return true; }
    void birthFrom(const Feature& f) override { copyFrom(f); ticket = 0; }
    void ini(const FeatureContext&) override { *this = TwoOptMemoryFeature(); }

    void buildReverse() {
        reverseCandidates.assign(candidates.size(), {});
        for (int u=0; u<int(candidates.size()); ++u)
            for (int v:candidates[u]) {
                if (v<0 || v>=int(candidates.size()) || v==u)
                    throw std::invalid_argument("Invalid two-opt candidate relation");
                reverseCandidates[v].push_back(u);
            }
    }
    void activateAll() {
        active.assign(candidates.size(), 1);
        cursor.assign(candidates.size(), {0,0});
    }
    void wake(const std::array<int,4>& endpoints) {
        for (int v:endpoints) {
            if (v<0 || v>=int(active.size())) throw std::logic_error("Invalid two-opt endpoint");
            active[v]=1; cursor[v]={0,0};
            for (int u:reverseCandidates[v]) { active[u]=1; cursor[u]={0,0}; }
        }
        phase=Phase::Local;
        ++revision;
    }
    // Returns true only when a single full review has just been started.
    bool finishScan(int wakeMode) {
        if (phase==Phase::Local && wakeMode==1) {
            phase=Phase::Review; activateAll(); return true;
        }
        phase=Phase::Exhausted; return false;
    }
};
inline Registry<Feature>::Entry twoOptMemoryEntry() {
    return {"twooptmemory",ModuleType::T_feature,ParameterTemplate{},sizeof(TwoOptMemoryFeature),
        [](const double*)->Feature* { return new TwoOptMemoryFeature(); },
        [](AssertList&,const double*){},[](AssertList&,const double*){}};
}
EVOFLOW_REGISTER(feat_twooptmemory,Feature,twoOptMemoryEntry());
}
