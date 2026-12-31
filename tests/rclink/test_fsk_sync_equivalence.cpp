// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/rclink/rc_fsk.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <algorithm>
using namespace dect2::rclink;
SyncHit referenceSync(const std::vector<float>& d, double sps, const std::vector<uint8_t>& pat, int maxErrors, bool invertedOk) {
    SyncHit best;
    const size_t L = pat.size();
    if (L == 0 || d.size() < (size_t)(L * sps) + 2) return best;
    // running sum for a boxcar of one symbol
    std::vector<double> run(d.size() + 1, 0.0);
    for (size_t i = 0; i < d.size(); i++) run[i + 1] = run[i] + d[i];
    const int w = std::max(1, (int)std::lround(sps));
    const int stepPts = std::max(1, (int)(sps / 8));
    const int64_t last = (int64_t)d.size() - (int64_t)((L + 2) * sps) - w;
    // where each symbol of the pattern starts after the trial position (a whole number of samples): the same for every position, and the last
    // position leaves room for all of them
    std::vector<size_t> at(L);
    for (size_t i = 0; i < L; i++) at[i] = (size_t)std::lround((double)i * sps);
    double bestScore = -1;
    std::vector<double> vals(L);
    for (int64_t p = 0; p <= last; p += stepPts) {
        double one = 0, zero = 0; int n1 = 0, n0 = 0;
        for (size_t i = 0; i < L; i++) {
            const double* r = &run[(size_t)p + at[i]];
            vals[i] = (r[w] - r[0]) / w;                           // mean over one symbol
            if (pat[i]) { one += vals[i]; n1++; } else { zero += vals[i]; n0++; }
        }
        if (!n1 || !n0) continue;
        const double m1 = one / n1, m0 = zero / n0, mid = 0.5 * (m1 + m0);
        const double sep = m1 - m0;
        if (std::fabs(sep) < 1e-6) continue;
        const bool inv = sep < 0;
        if (inv && !invertedOk) continue;
        int err = 0;
        for (size_t i = 0; i < L; i++) if (((vals[i] - mid) > 0) != ((pat[i] != 0) != inv)) err++;
        const double score = std::fabs(sep) * (double)(L - err);
        if (err <= maxErrors && score > bestScore) {
            bestScore = score;
            best.found = true;
            best.errors = err;
            best.position = (double)p + L * sps;
            best.offset = mid;
        }
    }
    return best;
}


int main() {
    std::mt19937 rng(1701); int cases=0;
    for (double sps : {3.0, 3.90625, 4.0, 5.208333333333, 7.8125, 8.0, 16.0})
    for (int length : {8, 16, 32, 64}) for (int type=0;type<4;type++)
    for (int errors : {0,1,2,5}) for (bool inv : {false,true}) {
        std::vector<uint8_t> pat(length);
        for(auto& p:pat)p=rng()&1;
        std::vector<float> d((size_t)(sps*(length+40)));
        for(auto& v:d) v=type==2 ? float(int(rng()%3)-1) : float(int(rng()%2001)-1000)/1000;
        if(type==1||type==3) {
            int start=17;
            for(int j=0;j<length;j++) {
                float v=(pat[j]?1.f:-1.f)*(type==3?-1.f:1.f)+0.4f;
                for(int k=0;k<(int)std::lround(sps);k++)d[start+(size_t)std::lround(j*sps)+k]=v;
            }
        }
        const auto a=referenceSync(d,sps,pat,errors,inv),b=findSync(d,sps,pat,errors,inv);
        if(a.found!=b.found || (a.found && (a.errors!=b.errors || a.position!=b.position || a.offset!=b.offset))) {
            printf("FAIL sps %.9f length %d type %d errors %d inv %d\n",sps,length,type,errors,int(inv));return 1;
        }
        cases++;
    }
    printf("PASS %d reference synchronizer equivalence cases\n",cases);return 0;
}
