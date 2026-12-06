#pragma once
#include <algorithm>
#include <array>
#include <cmath>

constexpr int ThumbWidth=64, ThumbHeight=36;
using Signature=std::array<unsigned char,ThumbWidth*ThumbHeight*4>;

struct PictureChange {
    bool any=false;
    int left=ThumbWidth, right=-1, top=ThumbHeight;
    bool edgesOnly() const { return right<left; }

    bool nearSeekbar(double x,double y) const {
        return !edgesOnly() && y>=0.75 && y<=1 && x>=0 && x<=1
            && top>=ThumbHeight*0.40 && right-left+1<=ThumbWidth*0.40
            && x*ThumbWidth>=left-4 && x*ThumbWidth<=right+5;
    }
};

inline PictureChange FindChanges(const Signature& last,const Signature& current) {
    PictureChange change;
    for(int y=0;y<ThumbHeight;++y) for(int x=0;x<ThumbWidth;++x) {
        int i=(y*ThumbWidth+x)*4;
        if(last[i]==current[i] && last[i+1]==current[i+1] && last[i+2]==current[i+2]) continue;
        change.any=true;
        if(y<ThumbHeight/4 || y>=ThumbHeight-ThumbHeight/4) continue;
        change.left=std::min(change.left,x);
        change.right=std::max(change.right,x);
        change.top=std::min(change.top,y);
    }
    return change;
}

// Compare corresponding 8x6 blocks. A low-contrast cut can change the
// spatial layout over most of the image without a large mean RGB difference.
inline bool SceneCut(const Signature& last,const Signature& current) {
    constexpr int blocks=48;
    double sumA=0,sumB=0,sumAA=0,sumBB=0,sumAB=0;
    int difference=0, changed=0;
    for(int y=0;y<ThumbHeight;y+=6) for(int x=0;x<ThumbWidth;x+=8) {
        int a=0,b=0;
        for(int dy=0;dy<6;++dy) for(int dx=0;dx<8;++dx) {
            int i=((y+dy)*ThumbWidth+x+dx)*4;
            for(int c=0;c<3;++c) difference+=std::abs(int(last[i+c])-int(current[i+c]));
            a+=last[i]+2*last[i+1]+last[i+2];
            b+=current[i]+2*current[i+1]+current[i+2];
        }
        double u=a/192.0,v=b/192.0;
        if(std::abs(u-v)>std::max(3.0,(u+v)*0.05)) ++changed;
        sumA+=u; sumB+=v; sumAA+=u*u; sumBB+=v*v; sumAB+=u*v;
    }
    if(difference>=44*ThumbWidth*ThumbHeight*3) return true;
    double varA=sumAA-sumA*sumA/blocks, varB=sumBB-sumB*sumB/blocks;
    return changed>=blocks*0.60 && varA>blocks*4 && varB>blocks*4
        && sumAB-sumA*sumB/blocks < 0.20*std::sqrt(varA*varB);
}
