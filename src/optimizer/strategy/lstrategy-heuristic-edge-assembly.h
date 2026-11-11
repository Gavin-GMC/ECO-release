// 启发式边组装交叉：SingleAB / Block2 E-set + 基于现有启发式的子回路重连。
// Algorithm reference: Nagata & Kobayashi, INFORMS Journal on Computing 25(2), 2013.
// Structural Block2 search follows the published idea; reconnection is a framework variant,
// not the original distance-delta merge. No objective evaluation occurs in this strategy.

// SPDX-License-Identifier: BSD-3-Clause

#pragma once
#include <array>
#include <memory>
#include <numeric>
#include "learning-strategy.h"
#include "evoflow-rand.h"
#include "registry.h"
#include "edge-structure.h"

namespace EvoFlow {
// Strategy-local mechanics, deliberately not part of the shared edge utility API.
namespace EdgeAssemblyDetail {
using namespace EdgeStructure;
struct ABCycle { Edges red,blue; };
inline std::vector<ABCycle> decompose(int n,const Edges& a,const Edges& b) {
    std::vector<Edge> es; std::vector<int> color;
    for (auto e:a) if (!b.count(e)) {es.push_back(e);color.push_back(0);}
    for (auto e:b) if (!a.count(e)) {es.push_back(e);color.push_back(1);}
    std::vector<std::array<std::vector<int>,2>> incident(n);
    for (int i=0;i<int(es.size());++i) {
        incident[es[i].first][color[i]].push_back(i);
        incident[es[i].second][color[i]].push_back(i);
    }
    std::vector<std::array<int,2>> mate(es.size());
    for (int v=0;v<n;++v) {
        auto& r=incident[v][0];auto& s=incident[v][1];
        if (r.size()!=s.size()) throw std::logic_error("Unbalanced parent edge incidence");
        if (s.size()==2 && rand01()<0.5) std::swap(s[0],s[1]);
        for (size_t j=0;j<r.size();++j) {
            mate[r[j]][es[r[j]].first==v?0:1]=s[j];
            mate[s[j]][es[s[j]].first==v?0:1]=r[j];
        }
    }
    std::vector<bool> used(es.size(),false);std::vector<ABCycle> out;
    for (int start=0;start<int(es.size());++start) if (!used[start]) {
        ABCycle cycle;int e=start,v=es[start].first;
        do {
            if (used[e]) throw std::logic_error("Invalid alternating circuit");
            used[e]=true; (color[e]?cycle.blue:cycle.red).insert(es[e]);
            v=es[e].first==v?es[e].second:es[e].first;
            e=mate[e][es[e].first==v?0:1];
        } while (e!=start);
        if (v!=es[start].first || cycle.red.size()!=cycle.blue.size())
            throw std::logic_error("Unclosed alternating circuit");
        out.push_back(std::move(cycle));
    }
    return out;
}

// C counts vertices whose two affecting AB cycles lie on opposite sides of E-set.
// Common-edge paths propagate their boundary cycle IDs to all vertices on the path.
struct BlockWeights {
    std::vector<std::map<int,int>> links;
    std::vector<int> degree;
    BlockWeights(int n,const Edges& a,const Edges& b,const std::vector<ABCycle>& cycles)
        : links(cycles.size()),degree(cycles.size(),0) {
        std::vector<std::vector<int>> common(n),owners(n);
        for (auto e:a) if (b.count(e)) {common[e.first].push_back(e.second);common[e.second].push_back(e.first);}
        for (int i=0;i<int(cycles.size());++i) for (auto e:cycles[i].red) {
            owners[e.first].push_back(i);owners[e.second].push_back(i);
        }
        std::vector<bool> seen(n,false);
        for (int start=0;start<n;++start) if (!seen[start]) {
            std::vector<int> stack{start},ids;int count=0;seen[start]=true;
            while (!stack.empty()) {
                int v=stack.back();stack.pop_back();++count;
                ids.insert(ids.end(),owners[v].begin(),owners[v].end());
                for (int u:common[v]) if(!seen[u]) {seen[u]=true;stack.push_back(u);}
            }
            if (ids.empty()) continue; // Identical parent cycles.
            if (ids.size()!=2) throw std::logic_error("Invalid common-path boundary");
            if (ids[0]!=ids[1]) {
                links[ids[0]][ids[1]]+=count;links[ids[1]][ids[0]]+=count;
                degree[ids[0]]+=count;degree[ids[1]]+=count;
            }
        }
    }
    int count(const std::vector<bool>& selected) const {
        int c=0;
        for (int i=0;i<int(links.size());++i) for(auto kv:links[i])
            if(i<kv.first && selected[i]!=selected[kv.first]) c+=kv.second;
        return c;
    }
};
struct EsetState {
    const BlockWeights& weights;
    std::vector<bool> selected;
    std::vector<int> inside;
    int count=0;
    explicit EsetState(const BlockWeights& w):weights(w),selected(w.degree.size(),false),inside(w.degree.size(),0){}
    int delta(int i) const {return (selected[i]?-1:1)*(weights.degree[i]-2*inside[i]);}
    void toggle(int i) {
        count+=delta(i);int sign=selected[i]?-1:1;selected[i]=!selected[i];
        for(auto kv:weights.links[i]) inside[kv.first]+=sign*kv.second;
    }
};
inline std::vector<bool> block2(const BlockWeights& w,const std::vector<ABCycle>& cycles,int center) {
    EsetState state(w);state.toggle(center);
    for(auto kv:w.links[center])
        if(cycles[kv.first].red.size()<cycles[center].red.size() && rand01()<0.5) state.toggle(kv.first);
    auto best=state.selected;int bestCount=state.count,stagnation=0;
    std::vector<long long> taboo(cycles.size(),0);
    // Each improvement decreases a nonnegative integer C; at most 20 stagnant moves between improvements.
    const long long limit=20LL*(bestCount+1);
    for(long long step=1;step<=limit && stagnation<20;++step) {
        int move=-1,change=0;
        for(int i=0;i<int(cycles.size());++i) {
            if(i==center || (!state.selected[i] && !state.inside[i])) continue;
            int d=state.delta(i);
            if(step<=taboo[i] && state.count+d>=bestCount) continue;
            if(move<0 || d<change) {move=i;change=d;}
        }
        if(move<0) break;
        state.toggle(move);taboo[move]=step+get_int(1,10);
        if(state.count<bestCount) {best=state.selected;bestCount=state.count;stagnation=0;}
        else ++stagnation;
    }
    return best;
}
inline Edges exchange(const Edges& a,const std::vector<ABCycle>& cycles,const std::vector<bool>& selected) {
    Edges result=a;
    for(size_t i=0;i<cycles.size();++i) if(selected[i]) {
        for(auto e:cycles[i].red) result.erase(e);
        for(auto e:cycles[i].blue) result.insert(e);
    }
    return result;
}
}

class HeuristicEdgeAssembly final : public LearningStrategy {
    int _variable,_mode,_offset=0,_length=0;
    std::unique_ptr<ProblemHandle> _local;
    std::vector<double> _scratch;
    // Replay the actual prefix on a private handle. Other decision segments retain parent values.
    void replay(const Individual& parent,const std::vector<int>& prefix,const std::vector<double>& alphabet) {
        _scratch.assign(parent.solution.result,parent.solution.result+_local->getProblemSize());
        std::fill(_scratch.begin()+_offset,_scratch.begin()+_offset+_length,EMPTYVALUE);
        _local->setResult(_scratch.data());_local->constrainReset();
        for(int d=0;d<_offset;++d) _local->constrainChange(d,_scratch[d]);
        for(int i=0;i<int(prefix.size());++i) {
            _scratch[_offset+i]=alphabet[prefix[i]];
            _local->constrainChange(_offset+i,_scratch[_offset+i]);
        }
    }
    bool append(const std::vector<int>& fragment,std::vector<int>& path,const std::vector<double>& alphabet) {
        for(int v:fragment) {
            int d=_offset+int(path.size());double x=alphabet[v];
            if(!_local->constrainCheck(d,x)) return false;
            _scratch[d]=x;_local->constrainChange(d,x);path.push_back(v);
        }
        return true;
    }
    std::vector<int> reconnect(const Individual& parent,std::vector<std::vector<int>> parts,
                               const std::vector<double>& alphabet) {
        std::vector<int> path;
        replay(parent,path,alphabet);
        // Keep one exchanged cycle as the first path. Each subsequent fragment keeps its internal edges.
        if(!append(parts.front(),path,alphabet)) return {};
        parts.erase(parts.begin());
        while(!parts.empty()) {
            int d=_offset+int(path.size());int count=_local->getChoiceNumber(d);
            if(count==0) return {};
            if(count<1 || count>1000000) throw std::invalid_argument("Heuristic candidate domain must be finite and bounded");
            std::vector<double> order(count,EMPTYVALUE);
            _local->getPrioriChoice(d,count,order.data());
            // The ordered-choice API works for Normal/Stable/Random/Boundary heuristics alike.
            bool connected=false;
            for(double value:order) {
                if(is_empty(value)) continue;
                auto it=std::lower_bound(alphabet.begin(),alphabet.end(),value);
                if(it==alphabet.end() || *it!=value) continue;
                int head=int(it-alphabet.begin());
                for(size_t part=0;part<parts.size() && !connected;++part) {
                    auto pos=std::find(parts[part].begin(),parts[part].end(),head);
                    if(pos==parts[part].end()) continue;
                    const auto& cycle=parts[part];int m=int(cycle.size()),start=int(pos-cycle.begin());
                    int first=rand01()<0.5?1:-1;
                    for(int direction:{first,-first}) {
                        std::vector<int> fragment;
                        for(int k=0;k<m;++k) fragment.push_back(cycle[(start+direction*k+m)%m]);
                        auto trial=path;
                        replay(parent,path,alphabet);
                        if(append(fragment,trial,alphabet)) {
                            path=std::move(trial);parts.erase(parts.begin()+part);connected=true;break;
                        }
                    }
                }
                if(connected) break;
            }
            if(!connected) return {}; // Bounded fallback, no hidden evaluation or retry loop.
        }
        return path;
    }
public:
    HeuristicEdgeAssembly(int variable=0,int mode=0):_variable(variable),_mode(mode) {
        if(variable<0 || mode<0 || mode>1) throw std::invalid_argument("Invalid HeuristicEdgeAssembly parameters");
    }
    void setProblem(ProblemHandle* h) override {
        if(!h) throw std::invalid_argument("Missing problem handle");
        auto decoder=h->getSolutionDecoder();
        if(_variable>=decoder->getVariableNumber()) throw std::invalid_argument("Invalid decision variable ID");
        const auto& note=decoder->getNote(_variable);
        if(note._type==VariableType::continuous || note._length<1 || !std::isfinite(note._lowbound) ||
           !std::isfinite(note._upbound) || !std::isfinite(note._accuracy) || note._accuracy<=0 ||
           (note._upbound-note._lowbound)/note._accuracy>999999)
            throw std::invalid_argument("HeuristicEdgeAssembly requires a finite bounded discrete permutation domain");
        _offset=0;for(int i=0;i<_variable;++i) _offset+=decoder->getVariableSize(i);
        _length=note._length;_local=std::make_unique<ProblemHandle>(*h);
    }
    void ini(ProblemHandle* h) override {setProblem(h);}
    void getNewIndividual(Individual* child,Individual* parent,Solution** objects,ProblemHandle* h) override {
        using namespace EdgeStructure;
        using namespace EdgeAssemblyDetail;
        if(!_local) setProblem(h);
        if(!objects || !objects[0] || child->getSolutionSize()!=parent->getSolutionSize() ||
           parent->getSolutionSize()!=_local->getProblemSize() || objects[0]->getSolutionSize()!=parent->getSolutionSize())
            throw std::invalid_argument("HeuristicEdgeAssembly requires compatible parents and child");
        auto alphabet=labels(parent->solution.result+_offset,_length);
        auto a=encode(parent->solution.result+_offset,_length,alphabet);
        auto b=encode(objects[0]->result+_offset,_length,alphabet);
        // Verify the declared grid, independent of transient constraint state.
        const auto& note=_local->getSolutionDecoder()->getNote(_variable);
        for(double x:alphabet) {
            double grid=(x-note._lowbound)/note._accuracy;
            if(x<note._lowbound || x>note._upbound || std::fabs(grid-std::round(grid))>1e-7)
                throw std::invalid_argument("Permutation value outside declared grid");
        }
        std::vector<double> result(parent->solution.result,parent->solution.result+parent->getSolutionSize());
        if(_length>=3) {
            auto ae=edges(a),be=edges(b);auto ab=decompose(_length,ae,be);
            if(!ab.empty()) {
                int center=get_int(0,int(ab.size())-1);
                std::vector<bool> selected(ab.size(),false);selected[center]=true;
                if(_mode) selected=block2(BlockWeights(_length,ae,be,ab),ab,center);
                auto parts=cycles(_length,exchange(ae,ab,selected));
                auto order=reconnect(*parent,std::move(parts),alphabet);
                if(int(order.size())==_length) {
                    if(cycles(_length,edges(order)).size()!=1) throw std::logic_error("Reconnection did not form one cycle");
                    for(int i=0;i<_length;++i) result[_offset+i]=alphabet[order[i]];
                }
            }
        }
        std::copy(result.begin(),result.end(),child->solution.result);
        child->has_evaluted=false;
    }
};
inline Registry<LearningStrategy>::Entry heuristicEdgeAssemblyEntry() {
    return {"HeuristicEdgeAssembly",ModuleType::T_learnstrategy,
        ParameterTemplate{{{"variable_id",ParamKind::Int,0,1000000,false,0,0},{"eset_mode",ParamKind::Enum,0,1,false,0,0}}},
        sizeof(HeuristicEdgeAssembly),
        [](const double* p)->LearningStrategy* {return new HeuristicEdgeAssembly(p?int(p[0]):0,p?int(p[1]):0);},
        [](AssertList& l,const double*) {l.add(new Assert(ModuleType::T_learntopology,"objects",1,MatchType::notLess));},
        [](AssertList&,const double*){}};
}
EVOFLOW_REGISTER(lstrat_heuristic_edge_assembly,LearningStrategy,heuristicEdgeAssemblyEntry());
}
