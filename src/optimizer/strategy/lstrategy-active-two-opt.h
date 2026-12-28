// SPDX-License-Identifier: BSD-3-Clause

// Fixed candidate / reverse-candidate wake-up inspired by Nagata's TKopt.
// One proposal per source per batch. Basic evaluates; Kinship Better accepts.
// Search state is committed only from update_s, after completed selection.
#pragma once
#include <cmath>
#include <limits>
#include <numeric>
#include "learning-strategy.h"
#include "feature-two-opt-memory.h"
#include "registry.h"

namespace EvoFlow {
namespace ActiveTwoOptDetail {
struct Move {
    int start=0, length=0;
    std::array<int,4> endpoints{{0,0,0,0}};
    bool valid=false;
};
// node IDs are label IDs; linear paths additionally use LEFT=n, RIGHT=n+1.
inline Move move(const std::vector<int>& tour,int u,int v,int direction,bool linear) {
    Move m; int n=int(tour.size());
    if (u==v || n<2 || u<0 || v<0 || u>=n+(linear?2:0) || v>=n+(linear?2:0)) return m;
    std::vector<int> pos(n+(linear?2:0));
    for(int i=0;i<n;++i) pos[tour[i]]=i;
    if(linear) {pos[n]=-1;pos[n+1]=n;}
    int l=direction ? pos[u]+1 : pos[u];
    int r=direction ? pos[v] : pos[v]-1;
    if(linear) {
        if(l<0 || r>=n || l>=r) return m;
        m.start=l;m.length=r-l+1;
        m.endpoints={l?tour[l-1]:n,tour[l],tour[r],r+1<n?tour[r+1]:n+1};
    } else {
        l=(l+n)%n;r=(r+n)%n;
        int length=(r-l+n)%n+1;
        if(length<2 || length>n-2) return m;
        m.start=l;m.length=length;
        m.endpoints={tour[(l+n-1)%n],tour[l],tour[r],tour[(r+1)%n]};
    }
    m.valid=true;return m;
}
inline void apply(std::vector<int>& tour,const Move& m) {
    for(int k=0;k<m.length/2;++k)
        std::swap(tour[(m.start+k)%tour.size()],tour[(m.start+m.length-1-k)%tour.size()]);
}
template<class Admit>
inline bool next(TwoOptMemoryFeature& state,const std::vector<int>& tour,bool linear,int wakeMode,Move& m,Admit admit) {
    m=Move{};
    if(state.phase==TwoOptMemoryFeature::Phase::Exhausted) return false;
    int nodes=int(state.active.size());
    for(;;) {
        for(int k=0;k<nodes;++k) {
            int u=state.scan;
            if(state.active[u]) {
                for(int dir=0;dir<2;++dir) {
                    int& cur=state.cursor[u][dir];
                    while(cur<int(state.candidates[u].size())) {
                        int v=state.candidates[u][cur++];
                        auto candidate=move(tour,u,v,dir,linear);
                        // Lists include random supplements: rejection cannot end the scan.
                        if(candidate.valid && admit(u,v,dir)) {m=candidate;return true;}
                    }
                }
                state.active[u]=0;
            }
            state.scan=(state.scan+1)%nodes;
        }
        if(!state.finishScan(wakeMode)) return false;
    }
}
inline bool next(TwoOptMemoryFeature& state,const std::vector<int>& tour,bool linear,int wakeMode,Move& m) {
    return next(state,tour,linear,wakeMode,m,[](int,int,int){return true;});
}
}

class ActiveTwoOpt final : public LearningStrategy {
    int _variable,_mode,_order,_count,_wake,_prune,_offset=0,_length=0,_parentCount=0;
    double _low=0,_high=0,_accuracy=1;
    std::string _kin="kinship";
    std::unique_ptr<ProblemHandle> _local;
    std::uint64_t _epoch=0,_serial=0;
    struct Pending {
        int source;
        std::uint64_t ticket;
        std::vector<double> base,trial;
        TwoOptMemoryFeature state;
        ActiveTwoOptDetail::Move move;
    };
    std::vector<Pending> _pending;
    TwoOptMemoryFeature& memory(Individual& i) const {
        auto* f=i.feature<TwoOptMemoryFeature>(featureKey("twoopt"));
        if(!f) throw std::invalid_argument("ActiveTwoOpt requires its memory feature");
        return *f;
    }
    static std::vector<double> decisions(Individual& i) {
        return {i.solution.result,i.solution.result+i.solution.getSolutionSize()};
    }
    std::vector<int> encode(const std::vector<double>& values,const std::vector<double>& labels) const {
        std::vector<int> tour;std::vector<bool> seen(labels.size(),false);
        for(int k=0;k<_length;++k) {
            double x=values[_offset+k];auto it=std::lower_bound(labels.begin(),labels.end(),x);
            if(!std::isfinite(x) || it==labels.end() || *it!=x || seen[it-labels.begin()])
                throw std::invalid_argument("ActiveTwoOpt requires distinct finite permutation labels");
            double grid=(x-_low)/_accuracy;
            if(x<_low || x>_high || !std::isfinite(grid) || std::fabs(grid-std::round(grid))>1e-7)
                throw std::invalid_argument("ActiveTwoOpt label is outside its discrete domain");
            int v=int(it-labels.begin());seen[v]=true;tour.push_back(v);
        }
        return tour;
    }
    // Freeze order from the real prefix in the relation-building solution.
    // At virtual boundaries / last position there is no queryable next dimension.
    void orderCandidates(const std::vector<double>& base,const std::vector<int>& tour,
                         const std::vector<double>& labels,int u,std::vector<int>& order) {
        for(int k=int(order.size())-1;k>0;--k) std::swap(order[k],order[get_int(0,k)]);
        if(!_order || u>=_length) return;
        int pos=int(std::find(tour.begin(),tour.end(),u)-tour.begin());
        if(pos+1>=_length) return;
        auto scratch=base;
        std::fill(scratch.begin()+_offset,scratch.begin()+_offset+_length,EMPTYVALUE);
        _local->prepareConstruction(scratch.data());_local->constrainReset();
        for(int d=0;d<_offset;++d) _local->constrainChange(d,scratch[d]);
        for(int k=0;k<=pos;++k) {
            scratch[_offset+k]=base[_offset+k];
            _local->constrainChange(_offset+k,scratch[_offset+k]);
        }
        int dim=_offset+pos+1, count=_local->getChoiceNumber(dim);
        if(count<=0 || count>1000000) return;
        std::vector<double> ranked(count,EMPTYVALUE);
        _local->getPrioriChoice(dim,count,ranked.data());
        std::vector<int> sorted;std::vector<bool> used(order.size()+1,false);
        for(double x:ranked) {
            if(!std::isfinite(x)) continue;
            auto it=std::lower_bound(labels.begin(),labels.end(),x);
            if(it!=labels.end() && *it==x) {
                int v=int(it-labels.begin());
                if(v!=u && !used[v]) {sorted.push_back(v);used[v]=true;}
            }
        }
        for(int v:order) if(!used[v]) sorted.push_back(v);
        order=std::move(sorted);
    }
    // Compare the first replacement edge in one CURRENT real-prefix context.
    // This is admission only, not a complete move gain or objective comparison.
    bool admitCandidate(const std::vector<double>& base,const std::vector<int>& tour,
                        const std::vector<double>& labels,int u,int v,int direction) {
        if(!_prune || u>=_length || v>=_length) return true;
        int pos=int(std::find(tour.begin(),tour.end(),u)-tour.begin());
        if(pos+1>=_length) return true;
        int oldPos=pos+(direction?1:-1);
        if(_mode && (oldPos<0 || oldPos>=_length)) return true;
        oldPos=(oldPos+_length)%_length;
        auto scratch=base;
        std::fill(scratch.begin()+_offset,scratch.begin()+_offset+_length,EMPTYVALUE);
        _local->prepareConstruction(scratch.data());_local->constrainReset();
        for(int d=0;d<_offset;++d) _local->constrainChange(d,scratch[d]);
        for(int k=0;k<=pos;++k) {
            scratch[_offset+k]=base[_offset+k];
            _local->constrainChange(_offset+k,scratch[_offset+k]);
        }
        int dim=_offset+pos+1;
        double oldScore=_local->getChoiceHeuristic(dim,labels[tour[oldPos]]);
        double newScore=_local->getChoiceHeuristic(dim,labels[v]);
        if(!std::isfinite(oldScore) || !std::isfinite(newScore))
            throw std::invalid_argument("ActiveTwoOpt pruning requires finite heuristic scores");
        return newScore>oldScore;
    }
    TwoOptMemoryFeature initial(const std::vector<double>& base) {
        TwoOptMemoryFeature s;s.ready=true;s.epoch=_epoch;s.baseline=base;s.relationBase=base;
        s.labels.assign(base.begin()+_offset,base.begin()+_offset+_length);
        std::sort(s.labels.begin(),s.labels.end());
        auto tour=encode(base,s.labels);
        int nodes=_length+(_mode?2:0);s.candidates.resize(nodes);
        for(int u=0;u<nodes;++u) {
            auto& list=s.candidates[u];for(int v=0;v<nodes;++v) if(v!=u) list.push_back(v);
            orderCandidates(base,tour,s.labels,u,list);
            if(_count>0 && int(list.size())>_count) list.resize(_count);
        }
        s.buildReverse();s.activateAll();s.scan=get_int(0,nodes-1);return s;
    }
public:
    ActiveTwoOpt(int variable=0,int mode=0,int order=1,int count=50,int wake=1,int prune=0)
        :_variable(variable),_mode(mode),_order(order),_count(count),_wake(wake),_prune(prune) {
        if(variable<0 || mode<0 || mode>1 || order<0 || order>1 || count<0 || wake<0 || wake>1 || prune<0 || prune>1)
            throw std::invalid_argument("Invalid ActiveTwoOpt parameters");
    }
    std::vector<FeatureDemand> featureDemands() const override {
        return {{"twoopt","twooptmemory",FeatureScope::Exclusive,{}},
                {"kinship","kinship",FeatureScope::Singular,{}}};
    }
    void setProblem(ProblemHandle* h) override {
        if(!h) throw std::invalid_argument("Missing ActiveTwoOpt problem");
        auto decoder=h->getSolutionDecoder();
        if(_variable>=decoder->getVariableNumber()) throw std::invalid_argument("Invalid ActiveTwoOpt variable");
        const auto& note=decoder->getNote(_variable);
        if(note._type==VariableType::continuous || note._length<1 || !std::isfinite(note._lowbound) ||
           !std::isfinite(note._upbound) || !std::isfinite(note._accuracy) || note._accuracy<=0 ||
           (note._upbound-note._lowbound)/note._accuracy>999999)
            throw std::invalid_argument("ActiveTwoOpt requires a finite discrete permutation segment");
        _offset=0;for(int i=0;i<_variable;++i) _offset+=decoder->getVariableSize(i);
        _length=note._length;_low=note._lowbound;_high=note._upbound;_accuracy=note._accuracy;
        _local=std::make_unique<ProblemHandle>(*h);++_epoch;_pending.clear();
    }
    void ini(ProblemHandle* h) override {setProblem(h);}
    void preparation_s(IndividualArray& population,Terminator*) override {
        // Previous incomplete batches have no update_s; discard their speculative journal.
        _pending.clear();_parentCount=population.getSize();
    }
    void getNewIndividual(Individual* child,Individual* parent,Solution**,ProblemHandle* h) override {
        if(!_local) setProblem(h);
        // Initializers evaluate fitness without setting Individual::has_evaluted.
        // That flag is an offspring-slot marker, not a parent validity predicate.
        if(child==parent || parent->solution.getObjectNumber()<1 || is_empty(parent->solution.fitness[0]) ||
           parent->getSolutionSize()!=_local->getProblemSize() ||
           child->getSolutionSize()!=parent->getSolutionSize())
            throw std::invalid_argument("ActiveTwoOpt requires evaluated parents and non-inplace generation");
        auto* kin=parent->feature<KinshipFeature>(_kin);
        if(!kin || kin->id<0 || kin->id>=_parentCount) throw std::invalid_argument("Invalid ActiveTwoOpt source ID");
        for(const auto& p:_pending) if(p.source==kin->id) throw std::invalid_argument("Duplicate ActiveTwoOpt source in batch");
        auto raw=decisions(*parent);
        auto base=raw;
        _local->interpretValues(base.data());
        for(double x:base) if(!std::isfinite(x)) throw std::invalid_argument("ActiveTwoOpt requires complete finite decisions");
        auto s=memory(*parent);
        if(!s.ready || s.epoch!=_epoch || s.baseline!=base) s=initial(base);
        auto tour=encode(base,s.labels);
        ActiveTwoOptDetail::Move move;
        if(ActiveTwoOptDetail::next(s,tour,_mode!=0,_wake,move,
            [&](int u,int v,int dir){return admitCandidate(base,tour,s.labels,u,v,dir);}))
            ActiveTwoOptDetail::apply(tour,move);
        child->solution.copy(parent->solution);
        for(int k=0;k<_length;++k) child->solution.result[_offset+k]=s.labels[tour[k]];
        if(_serial==std::numeric_limits<std::uint64_t>::max()) throw std::overflow_error("ActiveTwoOpt ticket exhausted");
        s.ticket=++_serial;memory(*child)=s;child->has_evaluted=false;
        auto* ck=child->feature<KinshipFeature>(_kin);
        if(!ck) throw std::invalid_argument("Missing ActiveTwoOpt child kinship");
        ck->parent_id=kin->id;
        _pending.push_back({int(kin->id),s.ticket,std::move(raw),decisions(*child),std::move(s),move});
    }
    void update_s(IndividualArray& population,IndividualArray& offspring,BestArchive*) override {
        if(population.getSize()!=_parentCount || offspring.getSize()!=int(_pending.size()))
            throw std::logic_error("ActiveTwoOpt selection batch mismatch");
        // Individual::swap does not swap has_evaluted; validate evaluated child
        // slots even when their accepted solutions/features have moved to parents.
        for(int j=0;j<offspring.getSize();++j) if(!offspring[j].has_evaluted)
            throw std::logic_error("ActiveTwoOpt requires a completely evaluated batch");
        std::vector<TwoOptMemoryFeature> commits;
        for(const auto& p:_pending) {
            auto& survivor=population[p.source];auto actual=decisions(survivor);
            bool accepted=memory(survivor).ticket==p.ticket;
            bool rejected=false;
            for(int j=0;j<offspring.getSize();++j) if(memory(offspring[j]).ticket==p.ticket) {
                if(!offspring[j].has_evaluted || decisions(offspring[j])!=p.trial)
                    throw std::logic_error("ActiveTwoOpt candidate was not evaluated or was rewritten");
                rejected=true;
            }
            if(accepted==rejected || actual!=(accepted?p.trial:p.base))
                throw std::logic_error("ActiveTwoOpt requires source-preserving selection feedback");
            auto s=p.state;s.ticket=0;
            if(accepted) {
                _local->interpretValues(actual.data());
                s.baseline=actual;
                if(p.move.valid) {s.wake(p.move.endpoints);s.scan=get_int(0,int(s.active.size())-1);}
            }
            commits.push_back(std::move(s));
        }
        // Validate the complete feedback before changing any persistent parent memory.
        for(size_t i=0;i<_pending.size();++i) memory(population[_pending[i].source])=std::move(commits[i]);
        _pending.clear();
    }
};
inline Registry<LearningStrategy>::Entry activeTwoOptEntry() {
    return {"ActiveTwoOpt",ModuleType::T_learnstrategy,
        ParameterTemplate{{{"variable_id",ParamKind::Int,0,1000000,false,0,0},
            {"neighborhood_mode",ParamKind::Enum,0,1,false,0,0},
            {"order_mode",ParamKind::Enum,0,1,false,1,1},
            {"candidate_count",ParamKind::Int,0,1000000,false,50,50},
            {"wake_mode",ParamKind::Enum,0,1,false,1,1},
            {"prune_mode",ParamKind::Enum,0,1,false,0,0}}},sizeof(ActiveTwoOpt),
        [](const double* p)->LearningStrategy* {return p?new ActiveTwoOpt(int(p[0]),int(p[1]),int(p[2]),int(p[3]),int(p[4]),int(p[5])):new ActiveTwoOpt();},
        [](AssertList&,const double*){},[](AssertList&,const double*){}};
}
EVOFLOW_REGISTER(lstrat_active_two_opt,LearningStrategy,activeTwoOptEntry());
}
