// 同父代候选先归组，再基于固定亲本选一个胜者；可选闭环边熵损失评分。

// SPDX-License-Identifier: BSD-3-Clause

#pragma once
#include "selector.h"
#include "registry.h"
#include "edge-structure.h"
namespace EvoFlow {
class FamilyCompetition final : public EnvirSelect {
    int _mode, _variable;
    std::string _kin="kinship";
public:
    FamilyCompetition(int mode=1,int variable=0) : EnvirSelect(nullptr),_mode(mode),_variable(variable) {
        if (mode<0 || mode>1 || variable<0) throw std::invalid_argument("Invalid FamilyCompetition parameters");
    }
    std::vector<FeatureDemand> featureDemands() const override {
        return {{"kinship","kinship",FeatureScope::Singular,{}}};
    }
    void setFeatureKey(const std::string& role,const std::string& key) override {if(role=="kinship") _kin=key;}
    void update_subswarm(IndividualArray& parent,IndividualArray& offspring,Terminator*,BestArchive*) override {
        using namespace EdgeStructure;
        int n=parent.getSize(); if (!n) return;
        // Validate the entire batch before any replacement (no partial/unevaluated submission).
        std::vector<std::vector<int>> groups(n);
        for (int j=0;j<offspring.getSize();++j) {
            auto* kin=offspring[j].feature<KinshipFeature>(_kin);
            if (!kin || kin->getParentId()<0 || kin->getParentId()>=n || !offspring[j].has_evaluted)
                throw std::invalid_argument("FamilyCompetition requires evaluated children with valid parent IDs");
            groups[int(kin->getParentId())].push_back(j);
        }
        int offset=0,len=0; std::vector<double> alphabet;
        Frequencies freq; std::vector<Edges> pe(n),ce(offspring.getSize());
        if (_mode) {
            auto decoder=parent[0].solution.decoder_pointer;
            if (!decoder || _variable>=decoder->getVariableNumber() || parent[0].getObjectNumber()!=1)
                throw std::invalid_argument("Edge entropy mode requires one objective and a valid decision variable");
            for (int i=0;i<_variable;++i) offset+=decoder->getVariableSize(i);
            len=decoder->getVariableSize(_variable);
            const auto& note=decoder->getNote(_variable);
            std::vector<double> actual(len);
            auto project=[&](Individual& ind) {
                for(int d=0;d<len;++d)
                    if(!ProblemHandle::tryInterpretChoice(note,ind.solution.result[offset+d],actual[d]))
                        throw std::invalid_argument("Invalid permutation label for edge entropy");
                return actual.data();
            };
            alphabet=labels(project(parent[0]),len);
            auto extract=[&](Individual& ind) {
                if (ind.getObjectNumber()!=1 || ind.getSolutionSize()<offset+len || !std::isfinite(ind.solution.fitness[0]))
                    throw std::invalid_argument("Edge entropy mode requires finite scalar fitness and matching segments");
                return edges(encode(project(ind),len,alphabet));
            };
            for (int i=0;i<n;++i) {pe[i]=extract(parent[i]); accumulate(freq,pe[i],1);}
            for (int i=0;i<offspring.getSize();++i) ce[i]=extract(offspring[i]);
        }
        for (int i=0;i<n;++i) {
            int winner=-1; double best=0;
            for (int j:groups[i]) {
                if (!(offspring[j]<parent[i])) continue;
                if (!_mode) {if(winner<0 || offspring[j]<offspring[winner]) winner=j;}
                else {
                    double loss=entropyLoss(freq,n,pe[i],ce[j]);
                    double gain=std::fabs(offspring[j].solution.fitness[0]-parent[i].solution.fitness[0]);
                    if (!std::isfinite(gain)) throw std::overflow_error("Fitness gain overflow");
                    double score=gain/(std::max)(loss,1e-12);
                    if (score>best) {best=score;winner=j;}
                }
            }
            if (winner>=0) {
                if (_mode) {accumulate(freq,pe[i],-1);accumulate(freq,ce[winner],1);}
                parent[i].swap(offspring[winner]);
            }
        }
    }
};
inline Registry<EnvirSelect>::Entry familyCompetitionEntry() {
    return {"FamilyCompetition",ModuleType::T_selector,
        ParameterTemplate{{{"score_mode",ParamKind::Enum,0,1,false,1,1},{"variable_id",ParamKind::Int,0,1000000,false,0,0}}},
        sizeof(FamilyCompetition),
        [](const double* p)->EnvirSelect* {return new FamilyCompetition(p?int(p[0]):1,p?int(p[1]):0);},
        [](AssertList&,const double*){},[](AssertList&,const double*){}};
}
EVOFLOW_REGISTER(sel_family_competition,EnvirSelect,familyCompetitionEntry());
}
