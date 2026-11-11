// 无向闭环排列的纯结构运算。无问题句柄、目标评价或算法控制状态。

// SPDX-License-Identifier: BSD-3-Clause

#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace EvoFlow { namespace EdgeStructure {
using Edge = std::pair<int, int>;
using Edges = std::set<Edge>;
using Frequencies = std::map<Edge, int>;
inline Edge edge(int a, int b) { return a < b ? Edge(a,b) : Edge(b,a); }

// Sorted labels are shared across parents/population; values need not be zero-based.
inline std::vector<double> labels(const double* values, int n) {
    if (n < 1 || !values) throw std::invalid_argument("Cycle requires a nonempty permutation");
    std::vector<double> out(values, values+n);
    for (double x : out) if (!std::isfinite(x)) throw std::invalid_argument("Nonfinite permutation value");
    std::sort(out.begin(), out.end());
    if (std::adjacent_find(out.begin(), out.end()) != out.end())
        throw std::invalid_argument("Duplicate permutation value");
    return out;
}
inline std::vector<int> encode(const double* values, int n, const std::vector<double>& alphabet) {
    if (labels(values,n) != alphabet) throw std::invalid_argument("Permutation element sets differ");
    std::vector<int> out;
    for (int i=0; i<n; ++i)
        out.push_back(int(std::lower_bound(alphabet.begin(),alphabet.end(),values[i])-alphabet.begin()));
    return out;
}
inline Edges edges(const std::vector<int>& order) {
    Edges out;
    // Tiny permutations have zero/one distinct undirected edges, not a degree-2 graph.
    if (order.size() > 1) for (size_t i=0; i<order.size(); ++i)
        out.insert(edge(order[i],order[(i+1)%order.size()]));
    return out;
}
inline std::vector<std::vector<int>> cycles(int n, const Edges& es) {
    if (n < 3) throw std::invalid_argument("Degree-two cycles require at least three vertices");
    std::vector<std::vector<int>> adj(n), out;
    for (auto e : es) {
        if (e.first < 0 || e.second >= n || e.first >= e.second)
            throw std::invalid_argument("Invalid undirected edge");
        adj[e.first].push_back(e.second); adj[e.second].push_back(e.first);
    }
    for (const auto& a : adj) if (a.size()!=2) throw std::invalid_argument("Cycle degree is not two");
    std::vector<bool> seen(n,false);
    for (int start=0; start<n; ++start) if (!seen[start]) {
        std::vector<int> path; int prev=-1, cur=start;
        do {
            if (seen[cur]) throw std::invalid_argument("Invalid cycle traversal");
            seen[cur]=true; path.push_back(cur);
            int next=adj[cur][0]==prev ? adj[cur][1] : adj[cur][0];
            prev=cur; cur=next;
        } while (cur!=start);
        out.push_back(std::move(path));
    }
    return out;
}
inline void accumulate(Frequencies& freq, const Edges& es, int delta) {
    for (auto e : es) {
        int count=freq[e]+delta;
        if (count<0) throw std::logic_error("Negative edge frequency");
        if (count) freq[e]=count; else freq.erase(e);
    }
}
inline double entropyTerm(int count, int population) {
    if (population<1 || count<0 || count>population) throw std::invalid_argument("Invalid edge frequency");
    if (!count) return 0;
    double p=double(count)/population; return -p*std::log(p);
}
inline double entropyLoss(const Frequencies& freq, int population, const Edges& before, const Edges& after) {
    std::map<Edge,int> delta;
    for (auto e:before) --delta[e];
    for (auto e:after) ++delta[e];
    double loss=0;
    for (auto change:delta) if (change.second) {
        auto it=freq.find(change.first); int count=it==freq.end()?0:it->second;
        loss+=entropyTerm(count,population)-entropyTerm(count+change.second,population);
    }
    return loss;
}
} }
