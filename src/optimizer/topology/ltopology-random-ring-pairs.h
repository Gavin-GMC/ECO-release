// 随机环形配对；每个源槽一次产生 K 个同父代对候选，批次不跨环形轮次。

// SPDX-License-Identifier: BSD-3-Clause

#pragma once
#include <algorithm>
#include <limits>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <vector>
#include "learning-topology.h"
#include "evoflow-rand.h"
#include "registry.h"
namespace EvoFlow {
class RandomRingPairs final : public LearningTopology {
    int _candidates, _pairs, _cursor=0;
    std::vector<int> _ring;
public:
    RandomRingPairs(int candidates=30, int pairs=1) : _candidates(candidates), _pairs(pairs) {
        if (candidates<1 || pairs<1) throw std::invalid_argument("RandomRingPairs requires positive counts");
    }
    void ini() override { _ring.clear(); _cursor=0; }
    LearningGraph* getTopology(IndividualArray** swarms, BestArchive**, const int,
                              IndividualArray*, LearningGraph*) override {
        auto& pop=*swarms[0]; int n=pop.getSize();
        if (n<2) throw std::invalid_argument("RandomRingPairs requires at least two parents");
        if (int(_ring.size())!=n || _cursor==n) {
            _ring.resize(n); std::iota(_ring.begin(),_ring.end(),0); _cursor=0;
            for (int i=n-1;i>0;--i) std::swap(_ring[i],_ring[get_int(0,i)]);
        }
        int pairs=(std::min)(_pairs,n-_cursor);
        if (pairs>std::numeric_limits<int>::max()/_candidates) throw std::overflow_error("Pair batch too large");
        auto graph=std::make_unique<LearningGraph>(pairs*_candidates,1);
        for (int p=0;p<pairs;++p,++_cursor) for (int k=0;k<_candidates;++k) {
            graph->addStart(&pop[_ring[_cursor]]);
            graph->addEnd(&pop[_ring[(_cursor+1)%n]].solution);
        }
        return graph.release();
    }
};
inline Registry<LearningTopology>::Entry randomRingPairsEntry() {
    return {"RandomRingPairs",ModuleType::T_learntopology,
        ParameterTemplate{{{"candidates",ParamKind::Int,1,1000000,false,30,30},
                            {"pairs_per_call",ParamKind::Int,1,1000000,false,1,1}}},sizeof(RandomRingPairs),
        [](const double* p)->LearningTopology* {return new RandomRingPairs(p?int(p[0]):30,p?int(p[1]):1);},
        [](AssertList&,const double*){},
        [](AssertList& l,const double*) {
            l.add(new Assert(ModuleType::T_learntopology,"objects",1,MatchType::postAssert));
            l.add(new Assert(ModuleType::T_learntopology,"coupled",0,MatchType::postAssert));
        }};
}
EVOFLOW_REGISTER(ltopo_random_ring_pairs,LearningTopology,randomRingPairsEntry());
}
