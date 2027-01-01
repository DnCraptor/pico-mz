// SPDX-License-Identifier: GPL-3.0-or-later
#include "pico/MzTmds.h"
#include <array>
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <vector>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while (0)

static int ones(unsigned x) {
    int n = 0; while (x) { n += x & 1u; x >>= 1; } return n;
}
// Independent generic TMDS reference: supports every 8-bit value, not
// the RGB111 special-case equations in the production implementation.
static unsigned reference(unsigned v, int& rd) {
    unsigned q = v & 1u;
    const bool xnor = ones(v) > 4 || (ones(v) == 4 && !(v & 1));
    for (unsigned i = 1; i < 8; ++i)
        q |= (((q >> (i-1)) ^ (v >> i) ^ unsigned(xnor)) & 1u) << i;
    const int balance = 2*ones(q)-8;
    const unsigned m = !xnor;
    unsigned s;
    if (!rd || !balance) s = m ? q | 0x100u : (q ^ 0xffu) | 0x200u;
    else if ((rd > 0) == (balance > 0)) s = (q ^ 0xffu) | (m << 8) | 0x200u;
    else s = q | (m << 8);
    rd += 2*ones(s)-10;
    return s;
}
static void compare(const mz_tmds_table_t& t, const std::vector<uint8_t>& in) {
    const unsigned n = static_cast<unsigned>(in.size());
    std::vector<uint32_t> out(3*n+2, 0xdeadbeef);
    mz_tmds_encode_pairs(&t,in.data(),out.data()+1,n);
    CHECK(out.front()==0xdeadbeef && out.back()==0xdeadbeef);
    const unsigned shift[3] = {0,2,1}; // B,G,R physical TMDS order
    for (unsigned lane=0;lane<3;++lane) {
        int rd=0;
        for (unsigned i=0;i<n;++i) {
            const unsigned c=in[i] >> shift[lane];
            unsigned a=reference((c&1u)*255u,rd);
            unsigned b=reference(((c>>4)&1u)*255u,rd);
            CHECK(out[1+lane*n+i]==(a|(b<<10)));
            CHECK(rd>=-8 && rd<=8);
        }
    }
}
// DVI decoder (without the disparity rules).
static unsigned decode(unsigned s) {
    unsigned q = s & 0xffu;
    if (s & 0x200u) q ^= 0xffu;
    unsigned v = q & 1u;
    for (unsigned i = 1; i < 8; ++i)
        v |= (((q >> i) ^ (q >> (i-1)) ^ unsigned(!(s & 0x100u))) & 1u) << i;
    return v;
}
static void dviPairs() {
    mz_tmds_table_t t{}; mz_tmds_init_dvi(&t);
    std::vector<uint8_t> in(256);
    for (unsigned i=0;i<256;++i) in[i]=uint8_t(i);
    std::vector<uint32_t> out(3*256);
    mz_tmds_encode_pairs(&t,in.data(),out.data(),256);
    const unsigned shift[3] = {0,2,1};
    for (unsigned lane=0;lane<3;++lane) for (unsigned i=0;i<256;++i) {
        const unsigned w=out[lane*256+i], c=i>>shift[lane];
        CHECK(w < (1u<<20) && ones(w)==10); // zero disparity in every pair
        for (unsigned p=0;p<2;++p) {
            const unsigned v=decode((w>>(10*p))&0x3ffu);
            CHECK((c>>(4*p))&1u ? v>=254 : v<=1);
        }
        // Equal pixels: exactly the pico-mz700/pico-spec pair.
        if (!((c^(c>>4))&1u)) CHECK((w>>10)==((w&0x3ffu)^0xffu));
    }
}
int main() {
    dviPairs();
    mz_tmds_table_t t{}; mz_tmds_init(&t);
    for (unsigned d=0;d<9;++d) for (unsigned k=0;k<32;++k) {
        int rd=int(d)*2-8;
        unsigned a=reference((k&1u)*255u,rd);
        unsigned b=reference(((k>>4)&1u)*255u,rd);
        CHECK(t.step[d*32+k] == (a|(b<<10)|((unsigned(rd+8)/2u*32u)<<20)));
    }
    for (unsigned width : {640u,800u}) {
        std::vector<uint8_t> row(width/2);
        for (unsigned a=0;a<8;++a) for (unsigned b=0;b<8;++b) {
            std::fill(row.begin(),row.end(),uint8_t(a|(b<<4)));
            compare(t,row); // all uniform and alternating colours, entire line
        }
        uint32_t seed=0x12345678u;
        for (unsigned trial=0;trial<300;++trial) {
            for (auto& c : row) { seed=seed*1664525u+1013904223u; c=uint8_t(seed>>24); }
            if (width==800 && (trial&1)) { std::fill_n(row.begin(),40,0); std::fill_n(row.end()-40,40,0); }
            compare(t,row);
        }
    }
    std::array<uint8_t,320> a{},b{};
    CHECK(mz_tmds_rows_equal(a.data(),b.data(),320));
    for (unsigned i=0;i<320;++i) { b[i]=1; CHECK(!mz_tmds_rows_equal(a.data(),b.data(),320)); b[i]=0; }
    std::puts("exact TMDS transitions, full scanlines and cache equality: PASS");
}
